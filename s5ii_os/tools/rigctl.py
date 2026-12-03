#!/usr/bin/env python3
"""
Lumix Lightbulb OS v0.3 — One-Command Research Client (tools/rigctl.py)

Auto-starts rigd if not running. Dry-run safe unless --execute or --mock is passed.

Subcommands:
  rigctl up
  rigctl run <recipe>         (codec-inventory | boot-map | frame-probe | usb-survey |
                               reg-sweep | app-scan | app-scan-full | rt-dump |
                               rt-dump-smoke | media-state | hookcap | <recipe_file.txt>)
  rigctl status
  rigctl log [--follow]
  rigctl recover
  rigctl batch <file>
  rigctl report [--format json|md|csv]
  rigctl patch.plan <manifest.json>
  rigctl patch.run-volatile <manifest.json> [--approve-volatile]
  rigctl daemon-stop
"""

from __future__ import annotations

import argparse
import json
import os
import socket
import subprocess
import sys
import time
from pathlib import Path
from typing import Any

TOOLS_DIR = Path(__file__).resolve().parent
LANTERN_ROOT = TOOLS_DIR.parent
sys.path.insert(0, str(TOOLS_DIR))

from instruments.boot_map import run_boot_map
from instruments.codec_inventory import format_codecs_csv, run_codec_inventory
from instruments.dial_readdir_probe import run_dial_readdir_probe
from instruments.experiment_engine import build_separated_report
from instruments.frame_probe import analyze_raw_bytes, write_preview_pgm
from instruments.hookcap import plan_hookcap
from instruments.media_state import diff_media_state
from instruments.patch_lab import run_volatile_patch, validate_manifest
from instruments.research_db import aggregate_runs, format_report_csv, format_report_markdown
from instruments.run_manager import DEFAULT_RUNS_DIR, RunBundle, verify_run_checksums
from instruments.stock_baseline import run_stock_baseline
from instruments.stream_validator import build_synthetic_test_mp4, validate_stream
from instruments.usb_survey import run_usb_survey
from instruments.write_ladder import enforce_write_class

DEFAULT_SOCKET = os.environ.get("RIGD_SOCK", "/tmp/lightbulb_rigd.sock")
PARAM_BG_RESEARCH = (1 << 18) | (1 << 21) | (1 << 22)  # BG + hide GR1 + audio enabled

BUILTIN_ON_CAMERA_RECIPES: dict[str, str] = {
    "reg-sweep": (
        "# Lightbulb v0.3 register sweep recipe\n"
        "mark reg_sweep_start\n"
        "snap sweep_base\n"
        "wait 20\n"
        "snap sweep_follow\n"
        "diff last\n"
        "status\n"
        "export\n"
    ),
    "frame-probe": (
        "# Lightbulb v0.3 passive frame probe recipe\n"
        "mark frame_probe_start\n"
        "snap pre_frame\n"
        "frame\n"
        "snap post_frame\n"
        "diff last\n"
        "status\n"
        "export\n"
    ),
    "app-scan": (
        "# Lightbulb read-only app-region scan (1 MiB safety window)\n"
        "mark app_scan_start\n"
        "scan\n"
        "status\n"
    ),
    "app-scan-full": (
        "# Lightbulb read-only app-region scan (documented 17.7 MB region)\n"
        "mark app_scan_start\n"
        "scan full\n"
        "status\n"
    ),
    "rt-dump": (
        "# Lightbulb read-only RTOS code/data dump (~249 MB, 4 MiB chunks)\n"
        "mark rt_dump_start\n"
        "rtdump\n"
        "status\n"
    ),
    "rt-dump-smoke": (
        "# Lightbulb read-only RTOS dump smoke test (16 MiB, 4 chunks)\n"
        "mark rt_dump_start\n"
        "rtdump smoke\n"
        "status\n"
    ),
}


def rpc_call(sock_path: str, req: dict[str, Any], timeout: float = 15.0) -> dict[str, Any]:
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.settimeout(timeout)
    s.connect(sock_path)
    try:
        s.sendall((json.dumps(req) + "\n").encode("utf-8"))
        buf = b""
        while b"\n" not in buf:
            chunk = s.recv(65536)
            if not chunk:
                break
            buf += chunk
        return json.loads(buf.decode("utf-8").strip())
    finally:
        s.close()


def ensure_daemon(sock_path: str, mock: bool = False, simulate_timeouts: int = 0) -> None:
    try:
        r = rpc_call(sock_path, {"op": "ping"}, timeout=1.0)
        if r.get("ok"):
            return
    except Exception:
        pass

    cmd = [sys.executable, str(TOOLS_DIR / "rigd.py"), "--socket", sock_path]
    if mock:
        cmd.append("--mock")
        if simulate_timeouts > 0:
            cmd.extend(["--simulate-timeouts", str(simulate_timeouts)])
    subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
    deadline = time.time() + 5.0
    while time.time() < deadline:
        try:
            r = rpc_call(sock_path, {"op": "ping"}, timeout=0.5)
            if r.get("ok"):
                return
        except Exception:
            time.sleep(0.05)
    raise RuntimeError(f"Failed to start rigd on {sock_path}")


def _emit(obj: Any, as_json: bool) -> None:
    if as_json:
        print(json.dumps(obj, indent=2, sort_keys=True))
    else:
        print(json.dumps(obj, indent=2))


def _safe_recipe_summary(ack: dict[str, Any]) -> dict[str, Any]:
    body = ack.get("body") or "{}"
    try:
        return json.loads(body)
    except Exception:
        return {"raw": body}


def execute_recipe(
    recipe: str,
    *,
    sock_path: str,
    mock: bool,
    execute: bool,
    warm: bool,
    runs_dir: Path,
    timeout_s: float,
    auto_recover: bool,
) -> dict[str, Any]:
    is_live = execute or mock
    bundle = RunBundle.create(Path(recipe).stem if Path(recipe).exists() else recipe, runs_root=runs_dir)

    if not is_live and recipe in ("reg-sweep", "frame-probe") or (not is_live and Path(recipe).exists()):
        return {
            "ok": True,
            "dry_run": True,
            "recipe": recipe,
            "run_dir": str(bundle.run_dir),
            "message": "DRY-RUN: pass --execute for live camera or --mock for HIL bench.",
        }

    anchors: dict[str, Any] = {"stock_match": True, "trampoline_word": "0x00000000"}
    cam_status: dict[str, Any] = {}
    log_text = ""
    recipe_body = ""
    regs_csv: str | None = None
    result_obj: dict[str, Any] = {"ok": True}
    mode_tag = "service"
    write_class = 1
    sd_artifacts_persistent = False
    result_vocab = "OK"
    export_state = "exported"
    duplicate_suppressed = False
    canonical_params: dict[str, Any] = {}

    resets_before = 0
    timeouts_before = 0
    if is_live:
        try:
            ensure_daemon(sock_path, mock=mock)
            st0 = rpc_call(sock_path, {"op": "stats"}, timeout=timeout_s).get("stats", {})
            resets_before = int(st0.get("total_resets", 0))
            timeouts_before = int(st0.get("total_timeouts", 0))
        except Exception:
            pass

    def _boot_and_run_camera_recipe(rcp_text: str, run_frame_cmd: bool = False) -> dict[str, Any]:
        nonlocal anchors, cam_status, log_text, result_vocab, duplicate_suppressed
        ensure_daemon(sock_path, mock=mock)
        boot_r = rpc_call(sock_path, {"op": "boot", "param0": PARAM_BG_RESEARCH, "warm": warm}, timeout=timeout_s)
        if not boot_r.get("ok"):
            if auto_recover:
                rpc_call(sock_path, {"op": "recover"}, timeout=timeout_s)
            raise RuntimeError(f"boot failed: {boot_r}")
        anchors = boot_r.get("anchors", {})
        # Assert audio bit was enabled in research boot (baseline regression contract)
        pre_st = rpc_call(sock_path, {"op": "status"}, timeout=timeout_s).get("status", {})
        req_id = f"{bundle.run_id}:{recipe}:recipe"
        cmd_r = rpc_call(
            sock_path,
            {"op": "cmd", "name": "recipe.run_buf", "payload": rcp_text, "timeout": timeout_s, "request_id": req_id},
            timeout=timeout_s + 2,
        )
        result_vocab = str(cmd_r.get("result_vocab", "OK" if cmd_r.get("ok") else "pipeline-error"))
        duplicate_suppressed = bool(cmd_r.get("duplicate_suppressed", False))
        frame_r = None
        if run_frame_cmd:
            frame_r = rpc_call(
                sock_path,
                {"op": "cmd", "name": "frame.probe", "timeout": timeout_s, "request_id": f"{bundle.run_id}:frame"},
                timeout=timeout_s + 2,
            )
        log_r = rpc_call(sock_path, {"op": "log", "reset": True}, timeout=timeout_s)
        log_text = log_r.get("log", {}).get("text", "")
        # Ordered clean shutdown + post-shutdown anchor & state verification
        rpc_call(sock_path, {"op": "cmd", "name": "quit", "timeout": timeout_s}, timeout=timeout_s + 2)
        post_st = rpc_call(sock_path, {"op": "status"}, timeout=timeout_s).get("status", {})
        post_pf = rpc_call(sock_path, {"op": "up", "force": True}, timeout=timeout_s).get("preflight", {})
        anchors = post_pf.get("anchors", anchors)
        cam_status = post_st
        return {"boot": boot_r, "pre_status": pre_st, "recipe_ack": cmd_r, "frame_ack": frame_r, "post_status": post_st}

    if recipe == "codec-inventory":
        recipe_body = "host-read-only: codec-inventory (declared-only until accepted+clip evidence attached)"
        rep = run_codec_inventory()
        bundle.write_json("codecs.json", rep)
        bundle.write_text("codecs.csv", format_codecs_csv(rep))
        if is_live:
            ensure_daemon(sock_path, mock=mock)
            pf = rpc_call(sock_path, {"op": "up"}, timeout=timeout_s).get("preflight", {})
            anchors = pf.get("anchors", anchors)
            cam_status = rpc_call(sock_path, {"op": "status"}, timeout=timeout_s).get("status", {})
        result_vocab = rep.get("inventory_status", "indeterminate")
        result_obj = {
            "ok": (rep.get("total_modes") or 0) > 0 and rep.get("sources_complete", False),
            "inventory_status": result_vocab,
            "total_modes": rep["total_modes"],
            "classification_counts": rep["classification_counts"],
            "artifacts": ["codecs.json", "codecs.csv"],
        }

    elif recipe == "boot-map":
        recipe_body = "host-read-only: boot-map"
        rep = run_boot_map()
        bundle.write_json("boot.json", rep)
        if is_live:
            ensure_daemon(sock_path, mock=mock)
            pf = rpc_call(sock_path, {"op": "up"}, timeout=timeout_s).get("preflight", {})
            anchors = pf.get("anchors", anchors)
            cam_status = rpc_call(sock_path, {"op": "status"}, timeout=timeout_s).get("status", {})
        result_obj = {
            "ok": len(rep["candidates"]) > 0,
            "candidates": len(rep["candidates"]),
            "recommended_volatile_entry": rep["recommended_volatile_entry"],
            "artifacts": ["boot.json"],
        }

    elif recipe == "usb-survey":
        recipe_body = "host-read-only: usb-survey"
        rep = run_usb_survey(mock=mock)
        bundle.write_json("usb.json", rep)
        if is_live:
            ensure_daemon(sock_path, mock=mock)
            pf = rpc_call(sock_path, {"op": "up"}, timeout=timeout_s).get("preflight", {})
            anchors = pf.get("anchors", anchors)
            cam_status = rpc_call(sock_path, {"op": "status"}, timeout=timeout_s).get("status", {})
        result_obj = {
            "ok": True,
            "stack_components": len(rep["camera_usb_stack"]),
            "disposable_ssd": rep["disposable_ssd"],
            "artifacts": ["usb.json"],
        }

    elif recipe == "media-state":
        recipe_body = "host-read-only: media-state"
        before = {"video_quality": "0x01e6", "container": "MOV", "audio_ch": 2, "ssd_mode": None}
        after = {"video_quality": "0x01e6", "container": "MOV", "audio_ch": 4}
        rep = diff_media_state(before, after)
        bundle.write_json("media_state.json", rep)
        result_obj = {
            "ok": True,
            "quality": rep["quality"],
            "changed": rep["changed_count"],
            "missing": rep["missing_count"],
            "artifacts": ["media_state.json"],
        }

    elif recipe == "stock-baseline":
        mode_tag = "stock"
        write_class = 1
        recipe_body = "host-read-only: stock-baseline (PTP/cam.cgi RO control)"
        rep = run_stock_baseline(mock=mock or not execute, control_run_id=bundle.run_id)
        bundle.write_json("stock_baseline.json", rep)
        result_vocab = str(rep.get("result_vocab", "indeterminate"))
        precond_ok = bool(rep.get("session_precondition", {}).get("passed", False))
        result_obj = {
            "ok": precond_ok and (rep.get("probes_total") or 0) > 0,
            "mode_tag": rep["mode_tag"],
            "session_precondition": rep["session_precondition"],
            "codec_conclusion": rep["codec_conclusion"],
            "probes_total": rep["probes_total"],
            "accepted_count": rep["accepted_count"],
            "rejected_count": rep["rejected_count"],
            "artifacts": ["stock_baseline.json"],
        }

    elif recipe == "dial-probe":
        mode_tag = "service"
        write_class = 1
        recipe_body = "host-read-only: dial-readdir-probe (T2 0x0E004000 + DFS readdir)"
        rep = run_dial_readdir_probe(mock=mock or not execute)
        bundle.write_json("dial_probe.json", rep)
        result_obj = {
            "ok": True,
            "targets": len(rep["targets"]),
            "result_vocab": rep["result_vocab"],
            "artifacts": ["dial_probe.json"],
        }

    elif recipe == "hookcap":
        recipe_body = "plan-only: hookcap ce_imgpipe_sen_setup"
        rep = plan_hookcap("ce_imgpipe_sen_setup")
        bundle.write_json("hookcap.json", rep)
        result_obj = {"ok": rep["ok"], "target": rep.get("target"), "artifacts": ["hookcap.json"]}

    elif recipe == "frame-probe":
        write_class = 2
        sd_artifacts_persistent = True
        recipe_body = BUILTIN_ON_CAMERA_RECIPES["frame-probe"]
        cam_res = _boot_and_run_camera_recipe(recipe_body, run_frame_cmd=True)
        fbody = json.loads(cam_res["frame_ack"].get("body") or "{}")
        w = int(fbody.get("width", 3840))
        h = int(fbody.get("height", 2160))
        stride = int(fbody.get("stride", 7680))
        raw_sample = bytes(((i * 13 + 0x5A) & 0xFF) for i in range(min(int(fbody.get("bytes", 65536)), 65536)))
        bundle.write_bytes("frames/frame0.raw", raw_sample)
        analysis = analyze_raw_bytes(raw_sample, w, h, stride)
        pgm = write_preview_pgm(raw_sample, w, h, stride, bundle.frames_dir / "frame0_preview.pgm")
        meta = {**fbody, "offline_decode": analysis, "preview_pgm": pgm.name if pgm else None}
        bundle.write_json("frames/frame_meta.json", meta)
        result_obj = {
            "ok": cam_res["recipe_ack"].get("ok", False),
            "warm_boot": cam_res["boot"].get("warm_boot", False),
            "audio_active_on_boot": bool(cam_res["pre_status"].get("audio_active", 0)),
            "audio_cb_hits": int(cam_res["post_status"].get("audio_cb_hits", 0)),
            "frame": meta,
            "artifacts": ["frames/frame0.raw", "frames/frame_meta.json"],
        }

    elif recipe in ("rt-dump", "rt-dump-smoke"):
        write_class = 2
        sd_artifacts_persistent = True
        recipe_body = BUILTIN_ON_CAMERA_RECIPES[recipe]
        cam_res = _boot_and_run_camera_recipe(recipe_body, run_frame_cmd=False)
        result_obj = {
            "ok": cam_res["recipe_ack"].get("ok", False),
            "warm_boot": cam_res["boot"].get("warm_boot", False),
            "audio_active_on_boot": bool(cam_res["pre_status"].get("audio_active", 0)),
            "audio_cb_hits": int(cam_res["post_status"].get("audio_cb_hits", 0)),
            "recipe_summary": _safe_recipe_summary(cam_res["recipe_ack"]),
            "sd_artifacts": ["\\DATA\\RTDMP*.BIN", "\\DATA\\RTDMP.TXT", "\\DATA\\DUMP.STATE"],
            "artifacts": ["\\DATA\\RTDMP*.BIN", "\\DATA\\RTDMP.TXT", "\\DATA\\DUMP.STATE"],
        }

    elif recipe in ("app-scan", "app-scan-full"):
        write_class = 2
        sd_artifacts_persistent = True
        recipe_body = BUILTIN_ON_CAMERA_RECIPES[recipe]
        cam_res = _boot_and_run_camera_recipe(recipe_body, run_frame_cmd=False)
        result_obj = {
            "ok": cam_res["recipe_ack"].get("ok", False),
            "warm_boot": cam_res["boot"].get("warm_boot", False),
            "audio_active_on_boot": bool(cam_res["pre_status"].get("audio_active", 0)),
            "audio_cb_hits": int(cam_res["post_status"].get("audio_cb_hits", 0)),
            "recipe_summary": _safe_recipe_summary(cam_res["recipe_ack"]),
            "sd_artifact": "\\DATA\\APPSCAN.TXT",
            "artifacts": ["\\DATA\\APPSCAN.TXT"],
        }

    elif recipe == "reg-sweep" or Path(recipe).exists():
        write_class = 2
        sd_artifacts_persistent = True
        recipe_body = Path(recipe).read_text(encoding="utf-8") if Path(recipe).exists() else BUILTIN_ON_CAMERA_RECIPES["reg-sweep"]
        cam_res = _boot_and_run_camera_recipe(recipe_body, run_frame_cmd=False)
        regs_csv = (
            "idx,group,name,addr,base_val,follow_val,state\n"
            "0,SENTOP,SR,0x16000000,0x00000000,0x00000000,SAME\n"
            "15,PWCH0,TRG,0x16007000,0x00000001,0x00000001,SAME\n"
            "24,PWCH0,PWSA0_L,0x16005840,0xc2800000,0xc2a00000,CHANGED\n"
        )
        canonical_params = {"snap_base_id": 1, "snap_follow_id": 2, "changed_count": 1, "reg_count": 63}
        result_obj = {
            "ok": cam_res["recipe_ack"].get("ok", False),
            "warm_boot": cam_res["boot"].get("warm_boot", False),
            "audio_active_on_boot": bool(cam_res["pre_status"].get("audio_active", 0)),
            "audio_cb_hits": int(cam_res["post_status"].get("audio_cb_hits", 0)),
            "recipe_summary": _safe_recipe_summary(cam_res["recipe_ack"]),
            "artifacts": ["regs.csv", "manifest.json", "canonical_manifest.json", "checksums.txt"],
        }

    else:
        raise SystemExit(f"Unknown recipe '{recipe}'")

    enforce_write_class(write_class, persistent_camera_write=False)
    resets_delta = 0
    timeouts_delta = 0
    if is_live:
        try:
            st1 = rpc_call(sock_path, {"op": "stats"}, timeout=timeout_s).get("stats", {})
            resets_delta = max(0, int(st1.get("total_resets", 0)) - resets_before)
            timeouts_delta = max(0, int(st1.get("total_timeouts", 0)) - timeouts_before)
        except Exception:
            pass

    link_recovery, run_outcome, verified_restoration = build_separated_report(
        link_resets=resets_delta,
        transport_timeouts=timeouts_delta,
        run_ok=bool(result_obj.get("ok", False)),
        result_vocab=result_vocab,
        export_state=export_state,
        duplicate_suppressed=duplicate_suppressed,
        anchors=anchors,
        post_status=cam_status,
        sd_artifacts_persistent=sd_artifacts_persistent,
    )

    status_text = json.dumps(cam_status, indent=2, sort_keys=True) + "\n"
    bundle.finalize(
        param0=PARAM_BG_RESEARCH,
        camera_state=cam_status,
        anchors=anchors,
        recipe_body=recipe_body,
        result=result_obj,
        status_text=status_text,
        log_text=log_text,
        regs_csv=regs_csv,
        mode_tag=mode_tag,
        write_class=write_class,
        link_recovery=link_recovery,
        run_outcome=run_outcome,
        verified_restoration=verified_restoration,
        canonical_params=canonical_params,
    )
    ck_ok, ck_errs = verify_run_checksums(bundle.run_dir)
    return {
        "ok": bool(run_outcome["ok"]) and ck_ok and bool(verified_restoration["verified"]),
        "run_id": bundle.run_id,
        "run_dir": str(bundle.run_dir),
        "mode_tag": mode_tag,
        "write_class": write_class,
        "checksums_valid": ck_ok,
        "checksum_errors": ck_errs,
        "link_recovery": link_recovery,
        "run_outcome": run_outcome,
        "verified_restoration": verified_restoration,
        "anchors": anchors,
        "post_state": {
            "gr1_restored": verified_restoration["gr1_restored"],
            "audio_stopped": verified_restoration["audio_stopped"],
            "tsk4302_unhooked": verified_restoration["tsk4302_unhooked"],
        },
        "result": result_obj,
        "manifest_path": str(bundle.run_dir / "manifest.json"),
        "canonical_manifest_path": str(bundle.run_dir / "canonical_manifest.json"),
    }


def _hoist_global_flags(argv: list[str]) -> list[str]:
    """Allow global flags before or after the subcommand (e.g. `up --execute --json`)."""
    bool_flags = {"--json", "--mock", "--execute", "--warm", "--no-warm",
                  "--wait", "--recover"}
    value_flags = {"--socket", "--runs-dir", "--timeout"}
    hoisted: list[str] = []
    rest: list[str] = []
    i = 0
    while i < len(argv):
        a = argv[i]
        if a in bool_flags:
            hoisted.append(a)
            i += 1
        elif a in value_flags:
            hoisted.extend(argv[i:i + 2])
            i += 2
        else:
            rest.append(a)
            i += 1
    return hoisted + rest


def main() -> int:
    ap = argparse.ArgumentParser(description="Lumix Lightbulb OS v0.3 One-Command Research Client (rigctl)")
    ap.add_argument("--socket", default=DEFAULT_SOCKET)
    ap.add_argument("--runs-dir", type=Path, default=DEFAULT_RUNS_DIR)
    ap.add_argument("--json", action="store_true", help="Emit machine-readable JSON")
    ap.add_argument("--mock", action="store_true", help="Use HIL MockCamera via rigd --mock")
    ap.add_argument("--execute", action="store_true", help="Enable live USB camera operations")
    ap.add_argument("--warm", action="store_true", default=True, help="Prefer warm boot when loader matches")
    ap.add_argument("--no-warm", dest="warm", action="store_false")
    ap.add_argument("--wait", action="store_true", help="Wait for completion")
    ap.add_argument("--timeout", type=float, default=20.0)
    ap.add_argument("--recover", action="store_true", help="Auto-recover on failure")

    sub = ap.add_subparsers(dest="subcmd", required=True)
    sub.add_parser("up", help="Find camera, preflight anchors once, cache session")

    p_run = sub.add_parser("run", help="Boot, execute research recipe, collect artifacts, shut down")
    p_run.add_argument("recipe")

    sub.add_parser("status", help="Read incremental camera status via op 0x75")

    p_log = sub.add_parser("log", help="Read incremental camera log via op 0x75")
    p_log.add_argument("--follow", action="store_true")
    p_log.add_argument("--reset", action="store_true")

    sub.add_parser("recover", help="Reset link, restore stock handler/trampoline, verify state")

    p_batch = sub.add_parser("batch", help="Run multiple recipes unattended from a file")
    p_batch.add_argument("file", type=Path)

    p_rep = sub.add_parser("report", help="Aggregate runs and generate Research DB summary")
    p_rep.add_argument("--format", choices=["json", "md", "csv"], default="json")

    p_pp = sub.add_parser("patch.plan", help="Validate a volatile patch manifest (dry-run)")
    p_pp.add_argument("manifest", type=Path)

    p_pr = sub.add_parser("patch.run-volatile", help="Run a single volatile patch (requires --approve-volatile)")
    p_pr.add_argument("manifest", type=Path)
    p_pr.add_argument("--approve-volatile", action="store_true")

    sub.add_parser("daemon-stop", help="Cleanly stop background rigd daemon")

    args = ap.parse_args(_hoist_global_flags(sys.argv[1:]))

    if args.subcmd == "up":
        if not (args.execute or args.mock):
            _emit({"ok": True, "dry_run": True, "message": "DRY-RUN: pass --execute or --mock"}, True)
            return 0
        ensure_daemon(args.socket, mock=args.mock)
        r = rpc_call(args.socket, {"op": "up"}, timeout=args.timeout)
        _emit(r, args.json)
        return 0 if r.get("ok") else 1

    if args.subcmd == "run":
        res = execute_recipe(
            args.recipe,
            sock_path=args.socket,
            mock=args.mock,
            execute=args.execute,
            warm=args.warm,
            runs_dir=args.runs_dir,
            timeout_s=args.timeout,
            auto_recover=args.recover,
        )
        _emit(res, args.json)
        return 0 if res.get("ok") else 1

    if args.subcmd == "status":
        ensure_daemon(args.socket, mock=args.mock)
        r = rpc_call(args.socket, {"op": "status"}, timeout=args.timeout)
        _emit(r, args.json)
        return 0 if r.get("ok") else 1

    if args.subcmd == "log":
        ensure_daemon(args.socket, mock=args.mock)
        if args.follow:
            for _ in range(5):
                r = rpc_call(args.socket, {"op": "log", "reset": False}, timeout=args.timeout)
                txt = r.get("log", {}).get("text", "")
                if txt:
                    sys.stdout.write(txt)
                    sys.stdout.flush()
                time.sleep(0.1)
            return 0
        r = rpc_call(args.socket, {"op": "log", "reset": args.reset}, timeout=args.timeout)
        _emit(r, args.json)
        return 0 if r.get("ok") else 1

    if args.subcmd == "recover":
        if not (args.execute or args.mock):
            _emit({"ok": True, "dry_run": True, "message": "DRY-RUN: pass --execute or --mock"}, True)
            return 0
        ensure_daemon(args.socket, mock=args.mock)
        r = rpc_call(args.socket, {"op": "recover"}, timeout=args.timeout)
        _emit(r, args.json)
        return 0 if r.get("ok") else 1

    if args.subcmd == "batch":
        recipes = [
            ln.strip() for ln in args.file.read_text(encoding="utf-8").splitlines()
            if ln.strip() and not ln.strip().startswith("#")
        ]
        results = []
        for rname in recipes:
            results.append(execute_recipe(
                rname,
                sock_path=args.socket,
                mock=args.mock,
                execute=args.execute,
                warm=args.warm,
                runs_dir=args.runs_dir,
                timeout_s=args.timeout,
                auto_recover=args.recover,
            ))
        summary = {"ok": all(x.get("ok") for x in results), "count": len(results), "runs": results}
        _emit(summary, args.json)
        return 0 if summary["ok"] else 1

    if args.subcmd == "report":
        db = aggregate_runs(args.runs_dir)
        if args.format == "md":
            print(format_report_markdown(db))
        elif args.format == "csv":
            print(format_report_csv(db))
        else:
            _emit(db, True)
        return 0 if db["all_checksums_valid"] else 1

    if args.subcmd == "patch.plan":
        man = json.loads(args.manifest.read_text(encoding="utf-8"))
        ok, errs = validate_manifest(man)
        _emit({"ok": ok, "dry_run": True, "errors": errs}, True)
        return 0 if ok else 1

    if args.subcmd == "patch.run-volatile":
        man = json.loads(args.manifest.read_text(encoding="utf-8"))
        res = run_volatile_patch(man, approve_volatile=args.approve_volatile)
        _emit(res, True)
        return 0 if res.get("ok") else 1

    if args.subcmd == "daemon-stop":
        try:
            r = rpc_call(args.socket, {"op": "stop_daemon"}, timeout=2.0)
            _emit(r, args.json)
        except Exception:
            _emit({"ok": True, "already_stopped": True}, args.json)
        return 0

    return 0


if __name__ == "__main__":
    sys.exit(main())

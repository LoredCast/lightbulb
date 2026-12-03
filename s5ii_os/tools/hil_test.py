#!/usr/bin/env python3
"""
Lumix Lightbulb OS v0.4 — HIL Bench & 13-Gate Acceptance Verification Suite

Verifies every v0.4 Acceptance Gate offline with MockCamera, simulated USB
timeouts, guardrail/write-ladder negative tests, C-vs-Python byte-for-byte
manifest parity, independent artifact consumer validation, and warm-boot /
stale-CMD / indeterminate / duplicate-suppression regressions.
"""

from __future__ import annotations

import csv
import hashlib
import io
import json
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parent
LANTERN_ROOT = TOOLS_DIR.parent
REPO_ROOT = LANTERN_ROOT.parent
sys.path.insert(0, str(TOOLS_DIR))

import rigctl
import rigd
from instruments.codec_inventory import (
    CSV_COLUMNS,
    evaluate_mode_evidence,
    format_codecs_csv,
    run_codec_inventory,
)
from instruments.experiment_engine import format_canonical_manifest
from instruments.hookcap import plan_hookcap
from instruments.media_state import MISSING_SENTINEL, diff_media_state
from instruments.patch_lab import run_volatile_patch, validate_manifest
from instruments.stock_baseline import (
    _camcgi_ro_get,
    extract_accepted_evidence,
    run_stock_baseline,
)
from instruments.stream_validator import (
    TARGET_BODY,
    TARGET_FW_ID,
    VALIDATOR_VERSION,
    build_synthetic_test_mp4,
    validate_stream,
)
from instruments.write_ladder import enforce_write_class

FAILURES = 0


def check(cond: bool, msg: str) -> None:
    global FAILURES
    if cond:
        print(f"  PASS: {msg}")
    else:
        print(f"  FAIL: {msg}", file=sys.stderr)
        FAILURES += 1


def run_rigctl(sock: str, runs_dir: Path, *extra: str, flags_after: bool = False) -> dict:
    if flags_after:
        cmd = [
            sys.executable, str(TOOLS_DIR / "rigctl.py"),
            *extra,
            "--socket", sock, "--runs-dir", str(runs_dir), "--mock", "--json",
        ]
    else:
        cmd = [
            sys.executable, str(TOOLS_DIR / "rigctl.py"),
            "--socket", sock, "--runs-dir", str(runs_dir),
            "--mock", "--json", *extra,
        ]
    out = subprocess.check_output(cmd, text=True)
    return json.loads(out)


def run_independent_consumer(run_dir: Path) -> tuple[int, dict]:
    p = subprocess.run(
        [sys.executable, str(TOOLS_DIR / "instruments" / "artifact_consumer.py"), str(run_dir)],
        capture_output=True, text=True, check=False,
    )
    return p.returncode, json.loads(p.stdout)


def main() -> int:
    print("=== Lumix Lightbulb OS v0.4 HIL Bench & 13-Gate Acceptance Suite ===")

    with tempfile.TemporaryDirectory(prefix="lightbulb_v04_hil_") as tmp:
        tmp_p = Path(tmp)
        sock = str(tmp_p / "rigd.sock")
        runs_dir = tmp_p / "runs"

        # ------------------------------------------------------------------
        # Gate #3: Byte-for-byte Manifest Parity (On-Camera C vs Host Python)
        # ------------------------------------------------------------------
        print("\n--- Gate #3: Canonical Manifest Byte-for-Byte Parity (C vs Python) ---")
        c_manifest_path = tmp_p / "c_manifest.json"
        host_bin = LANTERN_ROOT / "build" / "lantern_host_test"
        wad_path = REPO_ROOT / "doom" / "freedoom1.wad"
        if host_bin.exists() and wad_path.exists():
            subprocess.check_call(
                [str(host_bin), str(wad_path), "--dump-manifest", str(c_manifest_path)],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
            )
            c_bytes = c_manifest_path.read_bytes()
            py_bytes = format_canonical_manifest(
                run_id="RUN01",
                recipe="pwch-diff",
                mode_tag="service",
                control_run_id="RUN00",
                snap_base_id=1,
                snap_follow_id=2,
                capture_status="COMPLETE",
                changed_count=3,
                missing_count=0,
                missing_bitmap_hi=0,
                missing_bitmap_lo=0,
                reg_count=67,
                overrun_flags=0,
                export_state="exported",
                result_vocab="OK",
            ).encode("utf-8")
            c_sha = hashlib.sha256(c_bytes).hexdigest()
            py_sha = hashlib.sha256(py_bytes).hexdigest()
            check(c_bytes == py_bytes and c_sha == py_sha,
                  f"Workbench C and rigctl Python produce byte-identical lightbulb-manifest-v0.4 (SHA {c_sha[:16]}..)")
        else:
            check(False, f"Missing host test binary ({host_bin}) or WAD ({wad_path}) for parity proof")

        # ------------------------------------------------------------------
        # Gate #11: Guardrails & Write-Class Ladder Negative Tests
        # ------------------------------------------------------------------
        print("\n--- Gate #11: Guardrail & Write-Class Ladder Negative Tests ---")
        for desc, fn in [
            ("op 0x48 strictly blocked on high ring (>=0x1_C000_0000)", lambda: rigd.assert_op48_anchor_only(0x1_C8C0_F000)),
            ("write to 0x1FCF2230 strictly blocked", lambda: rigd.assert_write_allowed(0x1_1FCF_2230, 4)),
            ("write to 0x1FCF0400+ strictly blocked", lambda: rigd.assert_write_allowed(0x1_1FCF_0400, 4)),
            ("flash/EEPROM persistent camera write permanently blocked",
             lambda: enforce_write_class(1, persistent_camera_write=True)),
            ("op 0x9C permanently blocked", lambda: enforce_write_class(2, op_name=0x9C)),
            ("S5 Mark I legacy VA 0x40000000 blocked", lambda: enforce_write_class(2, target_va=0x4000_0000)),
            ("write_class=4 blocked without approved=True", lambda: enforce_write_class(4, approved=False)),
        ]:
            try:
                fn()
                check(False, f"Expected PermissionError: {desc}")
            except PermissionError:
                check(True, desc)
        check(enforce_write_class(4, approved=True).allowed, "write_class=4 accepted with approved=True")

        # ------------------------------------------------------------------
        # Start rigd --mock with 2 injected USB timeouts
        # ------------------------------------------------------------------
        proc = subprocess.Popen(
            [sys.executable, str(TOOLS_DIR / "rigd.py"),
             "--socket", sock, "--mock", "--simulate-timeouts", "2", "--pace-ms", "2.0"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
        )
        try:
            for _ in range(50):
                if Path(sock).exists():
                    break
                time.sleep(0.05)

            print("\n--- CLI Flag Order Regression & Timeout Auto-Reset ---")
            up_before = run_rigctl(sock, runs_dir, "up", flags_after=False)
            up_after = run_rigctl(sock, runs_dir, "up", flags_after=True)
            check(up_before.get("ok") and up_before["preflight"]["ok"] and up_after.get("ok"),
                  "rigctl accepts global flags both BEFORE and AFTER subcommand & recovered from timeout")

            print("\n--- Core Recipes, Stock Baseline (C9), Dial Probe (C10) & Gate #6 Separation ---")
            r_codec = run_rigctl(sock, runs_dir, "run", "codec-inventory")
            cc = r_codec["result"]["classification_counts"]
            check(r_codec["ok"] and r_codec["checksums_valid"] and r_codec["result"]["total_modes"] == 179 and
                  cc.get("available-stock", 0) == 0 and cc.get("declared-stock", 0) == 93 and
                  cc.get("declared-gated", 0) == 86,
                  f"C1.1: rigctl run codec-inventory -> 179 modes (93 declared-stock, 86 declared-gated, 0 available-stock)")

            # ------------------------------------------------------------------
            # C1.1, C1.2 & C9.1 Codec Evidence Taxonomy + Clip Validation + Stock Baseline
            # ------------------------------------------------------------------
            print("\n--- C1.1 / C1.2 / C9.1: Codec Evidence Taxonomy, Reference Clips & Stock Baseline ---")
            # Test 1: XML-only mode -> declared-stock, NOT available-stock
            inv_xml_only = run_codec_inventory()
            m_01e6_xml = next(m for m in inv_xml_only["modes"] if m["id_hex"].lower() == "0x01e6")
            check(m_01e6_xml["declared_s5ii"] is True and m_01e6_xml["accepted"] is None and
                  m_01e6_xml["produced"] is None and m_01e6_xml["classification"] == "declared-stock",
                  "C1.1 #1: XML-only S5 II mode -> declared-stock (NEVER available-stock)")

            # Test 2: PTP accepted, no clip -> accepted-not-produced
            sb_mixed = run_stock_baseline(mock=True, mock_scenario="mixed", control_run_id="RUN_CTRL_01")
            acc_ev = extract_accepted_evidence(sb_mixed)
            inv_acc_only = run_codec_inventory(accepted_evidence=acc_ev, mode_tag="stock")
            m_01e6_acc = next(m for m in inv_acc_only["modes"] if m["id_hex"].lower() == "0x01e6")
            m_01e4_rej = next(m for m in inv_acc_only["modes"] if m["id_hex"].lower() == "0x01e4")
            check(m_01e6_acc["accepted"] is True and m_01e6_acc["produced"] is None and
                  m_01e6_acc["classification"] == "accepted-not-produced" and
                  m_01e6_acc["control_run_id"] == "RUN_CTRL_01",
                  "C1.1 #2: PTP accepted without clip -> accepted-not-produced (produced=None)")
            check(m_01e4_rej["accepted"] is False and m_01e4_rej["classification"] == "declared-gated",
                  "C1.1 #2b: S5 IIX mode rejected by PTP stays declared-gated with accepted=False")

            # Test 3 (C1.1 #3 & C1.2): PTP accepted + matching validated S5 II clip -> available-stock
            good_c4k_lgop = build_synthetic_test_mp4(
                tmp_p / "s5ii_01e6_c4k_lgop.mov",
                all_intra=False, frames=8, fourcc=b"hvc1", width=4096, height=2160, chroma="422", bit_depth=10,
            )
            clip_ok = validate_stream(
                good_c4k_lgop,
                mode_id="0x01e6",
                source_body=TARGET_BODY,
                source_fw_id=TARGET_FW_ID,
                control_run_id="RUN_CTRL_01",
            )
            inv_prod = run_codec_inventory(clip_validations=[clip_ok], accepted_evidence=acc_ev, mode_tag="stock")
            m_01e6_ok = next(m for m in inv_prod["modes"] if m["id_hex"].lower() == "0x01e6")
            check(m_01e6_ok["accepted"] is True and m_01e6_ok["produced"] is True and
                  m_01e6_ok["classification"] == "available-stock" and
                  m_01e6_ok["produced_clip"]["clip_sha256"] == clip_ok["clip_sha256"] and
                  m_01e6_ok["produced_clip"]["validator_version"] == VALIDATOR_VERSION and
                  m_01e6_ok["produced_clip"]["raster"] == "4096x2160" and
                  m_01e6_ok["produced_clip"]["chroma"] == "4:2:2" and
                  m_01e6_ok["produced_clip"]["bit_depth"] == 10,
                  "C1.1 #3 + C1.2: PTP accepted + matching S5 II clip -> available-stock with SHA-256 & stream metrics")

            # C1.2 Reference clip from different body/firmware -> reference, NOT S5 II produced!
            clip_ref = validate_stream(
                good_c4k_lgop,
                mode_id="0x01e6",
                source_body="DC-S5M2X (MC8223X)",
                source_fw_id="MC8223X-FW2.0",
            )
            inv_ref = run_codec_inventory(clip_validations=[clip_ref], accepted_evidence=acc_ev, mode_tag="stock")
            m_01e6_ref = next(m for m in inv_ref["modes"] if m["id_hex"].lower() == "0x01e6")
            check(m_01e6_ref["produced"] is None and
                  m_01e6_ref["produced_clip"]["evidence_role"] == "reference" and
                  m_01e6_ref["classification"] == "accepted-not-produced",
                  "C1.2: Clip from different body/FW (S5M2X) tagged 'reference', NEVER upgrades S5 II produced")

            # C1.2 Unlabelled clip -> unmatched_clips (no fuzzy guessing)
            clip_unlabelled = validate_stream(good_c4k_lgop, source_body=TARGET_BODY, source_fw_id=TARGET_FW_ID)
            inv_unm = run_codec_inventory(clip_validations=[clip_unlabelled])
            check(len(inv_unm["unmatched_clips"]) == 1 and
                  inv_unm["classification_counts"].get("available-stock", 0) == 0,
                  "C1.2: Unlabelled clip goes to unmatched_clips (zero fuzzy matching)")

            # Test 4: Clip exists but raster/frame_type mismatches -> indeterminate
            bad_clip_path = build_synthetic_test_mp4(
                tmp_p / "wrong_fhd_alli.mov",
                all_intra=True, frames=6, fourcc=b"hvc1", width=1920, height=1080, chroma="420", bit_depth=8,
            )
            clip_bad = validate_stream(
                bad_clip_path,
                mode_id="0x01e6",
                source_body=TARGET_BODY,
                source_fw_id=TARGET_FW_ID,
            )
            inv_mismatch = run_codec_inventory(clip_validations=[clip_bad], accepted_evidence=acc_ev)
            m_01e6_mis = next(m for m in inv_mismatch["modes"] if m["id_hex"].lower() == "0x01e6")
            check(m_01e6_mis["produced"] is False and m_01e6_mis["classification"] == "indeterminate" and
                  len(m_01e6_mis["produced_clip"]["mismatches"]) >= 3,
                  "C1.1 #4: Clip with mismatched raster/chroma/bit_depth/frame_type -> indeterminate")

            # Test 5: Contradictory accepted/produced evidence -> indeterminate
            good_01e4_alli = build_synthetic_test_mp4(
                tmp_p / "s5ii_01e4_c4k_alli.mov",
                all_intra=True, frames=6, fourcc=b"hvc1", width=4096, height=2160, chroma="422", bit_depth=10,
            )
            clip_01e4 = validate_stream(
                good_01e4_alli, mode_id="0x01e4", source_body=TARGET_BODY, source_fw_id=TARGET_FW_ID,
            )
            inv_contra = run_codec_inventory(clip_validations=[clip_01e4], accepted_evidence=acc_ev)
            m_01e4_c = next(m for m in inv_contra["modes"] if m["id_hex"].lower() == "0x01e4")
            check(m_01e4_c["accepted"] is False and m_01e4_c["produced"] is True and
                  m_01e4_c["evidence_state"] == "contradictory" and
                  m_01e4_c["classification"] == "indeterminate",
                  "C1.1 #5: Contradictory accepted=False + produced=True -> indeterminate")

            # Test 6: Missing XML/table entries -> indeterminate, unknown counts preserved as None (not 0!)
            inv_missing_xml = run_codec_inventory(xml_s5ii=tmp_p / "nonexistent.xml")
            m_miss_row = evaluate_mode_evidence(
                {"id_hex": "0x9999", "name": "ghost_mode"},
                declared_s5ii=False, declared_s5iix=False, psm_present=False,
            )
            check(inv_missing_xml["inventory_status"] == "indeterminate" and
                  inv_missing_xml["s5ii_xml_mode_count"] is None and
                  all(m["classification"] == "indeterminate" for m in inv_missing_xml["modes"]) and
                  m_miss_row["classification"] == "indeterminate",
                  "C1.1 #6: Missing XML/table sources -> indeterminate and unknown counts=None (never 0)")

            # Test 7: CSV and JSON carry the exact same evidence fields
            csv_text = format_codecs_csv(inv_prod)
            csv_rows = list(csv.DictReader(io.StringIO(csv_text)))
            csv_01e6 = next(r for r in csv_rows if r["id_hex"].lower() == "0x01e6")
            csv_01e4 = next(r for r in csv_rows if r["id_hex"].lower() == "0x01e4")
            check(list(csv_rows[0].keys()) == list(CSV_COLUMNS) and
                  csv_01e6["classification"] == "available-stock" and
                  csv_01e6["accepted"] == "true" and csv_01e6["produced"] == "true" and
                  csv_01e4["produced"] == "unknown" and csv_01e4["accepted"] == "false",
                  "C1.1 #7: codecs.csv and codecs.json carry identical 18 evidence fields (unknown preserved)")

            # C9.1 Stock-mode read-only baseline tests (accepted / rejected / precondition_failed + RO guard)
            sb_acc = run_stock_baseline(mock=True, mock_scenario="accepted")
            sb_rej = run_stock_baseline(mock=True, mock_scenario="rejected")
            sb_fail = run_stock_baseline(mock=True, mock_scenario="precondition_failed")
            check(sb_acc["mode_tag"] == "stock" and sb_acc["write_class"] == 1 and
                  sb_acc["session_precondition"]["passed"] is True and sb_acc["accepted_count"] == 1 and
                  sb_acc["probes"][0]["produced"] is None,
                  "C9.1: stock-baseline accepted scenario tagged stock/wc=1, produced=None")
            check(sb_rej["mode_tag"] == "stock" and sb_rej["write_class"] == 1 and
                  sb_rej["session_precondition"]["passed"] is True and sb_rej["rejected_count"] == 3,
                  "C9.1: stock-baseline rejected scenario recorded 3 rejections cleanly")
            check(sb_fail["mode_tag"] == "stock" and sb_fail["write_class"] == 1 and
                  sb_fail["session_precondition"]["passed"] is False and
                  sb_fail["result_vocab"] == "indeterminate" and
                  sb_fail["codec_conclusion"] is None and sb_fail["probes_total"] is None,
                  "C9.1: failed session precondition emits indeterminate & codec_conclusion=None (no guess)")
            try:
                _camcgi_ro_get("127.0.0.1", {"mode": "setsetting", "type": "videoquality", "value": "x"})
                check(False, "C9.1: setsetting must be blocked in read-only stock_baseline")
            except PermissionError:
                check(True, "C9.1: stock_baseline strictly blocks non-RO cam.cgi 'setsetting' writes")

            r_boot = run_rigctl(sock, runs_dir, "run", "boot-map")
            check(r_boot["ok"] and r_boot["result"]["recommended_volatile_entry"] == "svc_op66_cave",
                  "rigctl run boot-map -> scored candidate graph + boot.json")

            r_stock = run_rigctl(sock, runs_dir, "run", "stock-baseline")
            check(r_stock["ok"] and r_stock["mode_tag"] == "stock" and r_stock["write_class"] == 1 and
                  r_stock["result"]["accepted_count"] == 1 and r_stock["result"]["rejected_count"] == 3,
                  "C9: rigctl run stock-baseline -> mode_tag='stock', write_class=1 (0x01E6 OK, 3 S5IIX modes rejected)")

            r_dial = run_rigctl(sock, runs_dir, "run", "dial-probe")
            check(r_dial["ok"] and r_dial["write_class"] == 1 and r_dial["result"]["targets"] == 2,
                  "C10: rigctl run dial-probe -> read-only T2 rotary + DFS readdir probe spec")

            # Gate #4: Inject stale QUIT into retained CMD page BEFORE booting frame-probe!
            print("\n--- Gate #4, #9, #10: Stale CMD Page, Audio Boot, Cold Pacing & Warm-Boot Guard ---")
            rigctl.rpc_call(sock, {"op": "mock.inject_stale_cmd"})
            r_frame = run_rigctl(sock, runs_dir, "run", "frame-probe")
            check(r_frame["ok"] and r_frame["checksums_valid"] and r_frame["result"]["frame"]["status"] == 1,
                  "Gate #4: Stale retained CMD page (QUIT) scrubbed on boot; frame-probe completed cleanly")
            check(r_frame["result"]["audio_active_on_boot"] and r_frame["result"]["audio_cb_hits"] > 0,
                  f"Gate #9: Research boot enabled audio bit (cb_hits={r_frame['result']['audio_cb_hits']})")
            check(isinstance(r_frame.get("link_recovery"), dict) and
                  isinstance(r_frame.get("run_outcome"), dict) and
                  isinstance(r_frame.get("verified_restoration"), dict) and
                  r_frame["verified_restoration"]["verified"],
                  "Gate #6: link_recovery, run_outcome, and verified_restoration reported as separate fields")

            st_after_cold = rigctl.rpc_call(sock, {"op": "stats"})["stats"]
            check(st_after_cold["cold_uploads"] == 1 and st_after_cold["last_upload_pace_ms"] == 2.0,
                  f"Gate #10: Cold upload used conservative 2.0 ms/word pacing (cold_uploads={st_after_cold['cold_uploads']})")

            r_reg_warm = run_rigctl(sock, runs_dir, "run", "reg-sweep")
            check(r_reg_warm["ok"] and r_reg_warm["result"]["warm_boot"] is True,
                  "Gate #10: Warm boot succeeded when BOTH first4 and \\BUL marker matched")

            # Now corrupt cave+0x210 to old v0.1 '\\LANTERN' marker -> warm boot MUST be rejected!
            rigctl.rpc_call(sock, {"op": "mock.inject_old_loader_marker"})
            r_reg_reject = run_rigctl(sock, runs_dir, "run", "reg-sweep")
            st_after_reject = rigctl.rpc_call(sock, {"op": "stats"})["stats"]
            check(r_reg_reject["ok"] and r_reg_reject["result"]["warm_boot"] is False and
                  st_after_reject["cold_uploads"] == 2,
                  "Gate #10: Old \\LAN loader marker rejected; fell back to paced cold upload")

            # Gate #5: Timeout -> explicit 'indeterminate' + idempotent duplicate suppression
            print("\n--- Gate #5: Timeout -> Indeterminate & Duplicate-Suppression Regression ---")
            rigctl.rpc_call(sock, {"op": "boot", "param0": rigctl.PARAM_BG_RESEARCH, "warm": True})
            rigctl.rpc_call(sock, {"op": "mock.drop_next_ack"})
            exec_before = rigctl.rpc_call(sock, {"op": "stats"})["stats"]["cmd_exec_count"]
            t_resp = rigctl.rpc_call(
                sock,
                {"op": "cmd", "name": "mod.list", "timeout": 0.15, "request_id": "idem-gate5-001"},
                timeout=5.0,
            )
            exec_after_first = rigctl.rpc_call(sock, {"op": "stats"})["stats"]["cmd_exec_count"]
            dup_resp = rigctl.rpc_call(
                sock,
                {"op": "cmd", "name": "mod.list", "timeout": 0.15, "request_id": "idem-gate5-001"},
                timeout=5.0,
            )
            exec_after_dup = rigctl.rpc_call(sock, {"op": "stats"})["stats"]["cmd_exec_count"]
            check(not t_resp["ok"] and t_resp.get("result_vocab") == "indeterminate",
                  "Gate #5: Dropped ACK timeout returned explicit result_vocab='indeterminate'")
            check(dup_resp.get("duplicate_suppressed") is True and exec_after_first == exec_before + 1 and
                  exec_after_dup == exec_after_first,
                  "Gate #5: Retried request_id suppressed duplicate execution cleanly")
            rigctl.rpc_call(sock, {"op": "cmd", "name": "quit", "timeout": 2.0})

            # Gate #7: Independent Artifact Consumer (zero rigctl imports)
            print("\n--- Gate #7: Independent Artifact Consumer Validation ---")
            for label, run_res in [
                ("codec-inventory", r_codec),
                ("stock-baseline", r_stock),
                ("frame-probe", r_frame),
                ("reg-sweep", r_reg_warm),
            ]:
                rc, cons = run_independent_consumer(Path(run_res["run_dir"]))
                check(rc == 0 and cons["ok"] and cons["verified_restoration"] is True,
                      f"Gate #7: artifact_consumer.py independently validated {label} ({cons['verified_files']} files)")

            # Negative tamper check on independent consumer
            tampered_dir = tmp_p / "RUN_TAMPERED"
            shutil.copytree(r_reg_warm["run_dir"], tampered_dir)
            (tampered_dir / "regs.csv").write_text("tampered\n", encoding="utf-8")
            rc_t, cons_t = run_independent_consumer(tampered_dir)
            check(rc_t != 0 and not cons_t["ok"] and any("checksum mismatch" in e for e in cons_t["errors"]),
                  "Gate #7: artifact_consumer.py caught tampered regs.csv via SHA-256 mismatch")

            print("\n--- Remaining Recipes, Batch, Recovery & Research DB Report ---")
            r_usb = run_rigctl(sock, runs_dir, "run", "usb-survey")
            check(r_usb["ok"] and r_usb["result"]["disposable_ssd"]["present"], "rigctl run usb-survey OK")

            batch_file = tmp_p / "batch.txt"
            batch_file.write_text("media-state\nhookcap\n", encoding="utf-8")
            r_batch = run_rigctl(sock, runs_dir, "batch", str(batch_file))
            check(r_batch["ok"] and r_batch["count"] == 2, "rigctl batch ran 2 recipes unattended")

            r_rec = run_rigctl(sock, runs_dir, "recover")
            check(r_rec["ok"] and r_rec["anchors"]["stock_match"] and r_rec["gr1_restored"] and r_rec["audio_stopped"],
                  "rigctl recover preserved emergency log, reset link & verified stock state")

            r_db = run_rigctl(sock, runs_dir, "report", "--format", "json")
            check(r_db["total_runs"] == 10 and r_db["all_checksums_valid"] and r_db["all_restorations_verified"],
                  f"Research DB aggregated {r_db['total_runs']} runs (100% checksums valid, 100% restorations verified)")

            # Instrument unit checks
            mp4_alli = build_synthetic_test_mp4(tmp_p / "alli.mov", all_intra=True, frames=6)
            mp4_lgop = build_synthetic_test_mp4(tmp_p / "lgop.mov", all_intra=False, frames=6)
            v1 = validate_stream(mp4_alli)
            v2 = validate_stream(mp4_lgop)
            check(v1["valid"] and v1["frame_type"] == "All-I" and v2["valid"] and "Long-GOP" in v2["frame_type"],
                  "Stream validator distinguished All-I vs Long-GOP clips")

            md = diff_media_state({"a": 1, "b": 2}, {"a": 1, "c": 3})
            check(md["quality"] == "PARTIAL" and md["missing_count"] == 2 and
                  any(f["state"] == "MISSING_AFTER" and f["after"] == MISSING_SENTINEL for f in md["fields"]),
                  "Media State diff flags missing fields explicitly without collapsing to zero")

            bad_patch = {
                "target": "0x11FCF2230", "expected_stock_bytes": "00000000", "proposed_bytes": "11111111",
                "context": "unsupported", "restore": "none", "evidence": "test", "risk": "high",
                "approval": "explicit-volatile-ok",
            }
            good_patch = {
                "target": "0x11D0ABA10", "expected_stock_bytes": "ACFCFF97", "proposed_bytes": "ACFCFF97",
                "context": "TSK4302 site A volatile no-op", "restore": "write 0x97FFFCAC + ic ialluis",
                "evidence": "s5ii_doom verified", "risk": "low", "approval": "explicit-volatile-ok",
            }
            check(not validate_manifest(bad_patch)[0] and
                  run_volatile_patch(good_patch, approve_volatile=False)["dry_run"] and
                  run_volatile_patch(good_patch, approve_volatile=True)["auto_restored"],
                  "Patch Manifest Lab enforces write-class ladder, dry-run default & auto-restore")

            check(not plan_hookcap("im_pro_vd_isr")["ok"] and plan_hookcap("ce_imgpipe_sen_setup")["ok"],
                  "Hookcap bans per-frame ISR hooks and permits config-frequency targets only")

            # ------------------------------------------------------------------
            # P0: Resumable Streaming Dump Status (rig.py + rigd) & Assembly Gate
            # ------------------------------------------------------------------
            print("\n--- P0: Resumable Streaming Dump Progress & Multi-Segment Reassembly ---")
            import rig as rig_cli
            import struct as _struct
            r_rtdump = run_rigctl(sock, runs_dir, "run", "rt-dump")
            r_st = run_rigctl(sock, runs_dir, "status")
            st_d = r_st.get("status", {})
            check(r_rtdump["ok"] and st_d.get("dump_chunks") == 63 and
                  st_d.get("dump_bytes") == 261105648 and st_d.get("dump_total") == 261105648 and
                  st_d.get("dump_active") == 0 and st_d.get("dump_errors") == 0,
                  "P0: rigctl run rt-dump + status exports 152 B status page dump progress fields")

            # Verify rig.py decode_status matches 152 B C layout (including >4 GiB u64 dump_bytes/total)
            raw_152 = _struct.pack(
                "<18Ii13I2Q2I",
                0x4C424F01, 77, 4200, 0xFFFFFFFF, 0,
                0, 1, 2, 128, 412000,
                0x00640000, 10, 8192, 0, 1,
                1, 1, 5, 0,
                0, 1, 0, 0, 0, 1, 0,
                100, 200, 12, 0,
                1, 31, 0x1_4000_0000, 0x2_0000_0000, 0, 12345,
            )
            dec_rig = rig_cli.decode_status(raw_152)
            check(dec_rig["dump_active"] == 1 and dec_rig["dump_chunks"] == 31 and
                  dec_rig["dump_bytes"] == 0x1_4000_0000 and dec_rig["dump_total"] == 0x2_0000_0000 and
                  dec_rig["dump_errors"] == 0 and dec_rig["dump_eta_ms"] == 12345,
                  "P0: rig.py decode_status parses 152 B status page with 64-bit dump progress & ETA")

            # End-to-end 2-segment resumed dump reassembly via rtdump_assemble.py
            from instruments.rtdump_assemble import fnv1a as _rtd_fnv
            sd_sim = tmp_p / "sd_rtdump"
            sd_sim.mkdir()
            c0 = bytes((i * 7 + 3) & 0xFF for i in range(4096))
            c1 = bytes((i * 11 + 5) & 0xFF for i in range(4096))
            c2 = bytes((i * 13 + 9) & 0xFF for i in range(2048))
            (sd_sim / "RTDMP00.BIN").write_bytes(c0 + c1)
            (sd_sim / "RTDMP01.BIN").write_bytes(c2)
            (sd_sim / "RTDMP.TXT").write_text(
                f"file=\\DATA\\RTDMP00.BIN start=0x10f926000 len=0x1000 range=program fnv=0x{_rtd_fnv(c0):08x} offset=0x0 chunk=0\n"
                f"file=\\DATA\\RTDMP00.BIN start=0x10f927000 len=0x1000 range=program fnv=0x{_rtd_fnv(c1):08x} offset=0x1000 chunk=1\n"
                f"file=\\DATA\\RTDMP01.BIN start=0x11464e280 len=0x800 range=bss fnv=0x{_rtd_fnv(c2):08x} offset=0x0 chunk=2\n"
                "summary files=2 chunks=3 bytes=10240 errors=0\n",
                encoding="utf-8",
            )
            out_pref = tmp_p / "assembled" / "s5ii_rtdump"
            rc_asm = subprocess.run(
                [sys.executable, str(TOOLS_DIR / "instruments" / "rtdump_assemble.py"),
                 str(sd_sim), str(out_pref)],
                capture_output=True, text=True, check=False,
            )
            asm_img = out_pref.with_suffix(".bin")
            asm_rng = out_pref.with_name(out_pref.name + "_ranges.json")
            check(rc_asm.returncode == 0 and asm_img.read_bytes() == (c0 + c1 + c2) and
                  json.loads(asm_rng.read_text())["chunks"] == 3,
                  "P0: rtdump_assemble.py reassembled 2-segment resumed stream byte-for-byte")

            # Corrupt chunk byte -> rtdump_assemble.py must fail loudly on FNV mismatch
            (sd_sim / "RTDMP01.BIN").write_bytes(bytes([c2[0] ^ 0xFF]) + c2[1:])
            rc_bad = subprocess.run(
                [sys.executable, str(TOOLS_DIR / "instruments" / "rtdump_assemble.py"),
                 str(sd_sim), str(tmp_p / "assembled_bad" / "s5ii_rtdump")],
                capture_output=True, text=True, check=False,
            )
            check(rc_bad.returncode != 0 and "checksum mismatch" in rc_bad.stderr,
                  "P0: rtdump_assemble.py caught corrupted chunk byte via FNV-1a mismatch")

            run_rigctl(sock, runs_dir, "daemon-stop")
        finally:
            if proc.poll() is None:
                proc.terminate()
            proc.wait(timeout=3)

    print(f"\n=== Lightbulb OS v0.4 HIL Suite: {'ALL 13 GATES PASSED' if FAILURES == 0 else 'FAILED'} (failures={FAILURES}) ===")
    return 0 if FAILURES == 0 else 1


if __name__ == "__main__":
    sys.exit(main())

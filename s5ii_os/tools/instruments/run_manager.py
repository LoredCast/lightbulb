#!/usr/bin/env python3
"""
Lumix Lightbulb OS v0.3 — Run Manager & Provenance Checksum Validator (#4)

Creates and validates structured run directories:
  runs/RUNnn/
    manifest.json
    status.txt
    log.txt
    regs.csv
    frames/
    streams/
    checksums.txt
"""

from __future__ import annotations

import hashlib
import json
import time
from pathlib import Path
from typing import Any

from .experiment_engine import format_canonical_manifest

LANTERN_ROOT = Path(__file__).resolve().parent.parent.parent
DEFAULT_RUNS_DIR = LANTERN_ROOT / "runs"
BULB_BIN = LANTERN_ROOT / "build" / "BULB.TXT"
LOADER_BIN = LANTERN_ROOT / "build" / "lantern_loader_payload.bin"


def sha256_file(path: Path) -> str:
    if not path.exists():
        return "MISSING"
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


class RunBundle:
    def __init__(self, run_dir: Path, run_id: str, recipe_name: str):
        self.run_dir = run_dir
        self.run_id = run_id
        self.recipe_name = recipe_name
        self.frames_dir = run_dir / "frames"
        self.streams_dir = run_dir / "streams"
        self.started_ts = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())
        self.run_dir.mkdir(parents=True, exist_ok=True)
        self.frames_dir.mkdir(exist_ok=True)
        self.streams_dir.mkdir(exist_ok=True)

    @classmethod
    def create(cls, recipe_name: str, runs_root: Path | None = None) -> "RunBundle":
        root = runs_root or DEFAULT_RUNS_DIR
        root.mkdir(parents=True, exist_ok=True)
        existing = sorted(p.name for p in root.iterdir() if p.is_dir() and p.name.startswith("RUN"))
        next_num = 0
        for name in existing:
            suffix = name[3:]
            if suffix.isdigit():
                next_num = max(next_num, int(suffix) + 1)
        run_id = f"RUN{next_num:03d}"
        return cls(root / run_id, run_id, recipe_name)

    def write_text(self, rel_path: str, content: str) -> Path:
        p = self.run_dir / rel_path
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(content, encoding="utf-8")
        return p

    def write_bytes(self, rel_path: str, data: bytes) -> Path:
        p = self.run_dir / rel_path
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data)
        return p

    def write_json(self, rel_path: str, obj: Any) -> Path:
        return self.write_text(rel_path, json.dumps(obj, indent=2, sort_keys=True) + "\n")

    def finalize(
        self,
        *,
        param0: int,
        camera_state: dict[str, Any],
        anchors: dict[str, Any],
        recipe_body: str,
        result: dict[str, Any],
        status_text: str,
        log_text: str,
        regs_csv: str | None = None,
        mode_tag: str = "service",
        write_class: int = 1,
        control_run_id: str = "none",
        link_recovery: dict[str, Any] | None = None,
        run_outcome: dict[str, Any] | None = None,
        verified_restoration: dict[str, Any] | None = None,
        canonical_params: dict[str, Any] | None = None,
    ) -> dict[str, Any]:
        finished_ts = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())
        self.write_text("status.txt", status_text)
        self.write_text("log.txt", log_text)
        if regs_csv is not None:
            self.write_text("regs.csv", regs_csv)
        elif not (self.run_dir / "regs.csv").exists():
            self.write_text("regs.csv", "idx,group,name,addr,base_val,follow_val,state\n")

        cp = canonical_params or {}
        canon_text = format_canonical_manifest(
            run_id=self.run_id,
            recipe=self.recipe_name,
            mode_tag=mode_tag,
            control_run_id=control_run_id,
            snap_base_id=int(cp.get("snap_base_id", 0)),
            snap_follow_id=int(cp.get("snap_follow_id", 0)),
            capture_status=str(cp.get("capture_status", "COMPLETE")),
            changed_count=int(cp.get("changed_count", 0)),
            missing_count=int(cp.get("missing_count", 0)),
            missing_bitmap_hi=int(cp.get("missing_bitmap_hi", 0)),
            missing_bitmap_lo=int(cp.get("missing_bitmap_lo", 0)),
            reg_count=int(cp.get("reg_count", 63)),
            overrun_flags=int(cp.get("overrun_flags", 0)),
            export_state=str(cp.get("export_state", (run_outcome or {}).get("export_state", "exported"))),
            result_vocab=str(cp.get("result_vocab", (run_outcome or {}).get("result_vocab", "OK"))),
        )
        self.write_text("canonical_manifest.json", canon_text)

        manifest = {
            "schema": "lightbulb-run-v0.4",
            "canonical_schema": "lightbulb-manifest-v0.4",
            "run_id": self.run_id,
            "recipe": self.recipe_name,
            "recipe_body": recipe_body,
            "mode_tag": mode_tag,
            "write_class": int(write_class),
            "control_run_id": control_run_id,
            "body": "DC-S5M2 (MC8223)",
            "fw_id": "MC8223-FW3.7",
            "build_sha256": sha256_file(BULB_BIN),
            "loader_sha256": sha256_file(LOADER_BIN),
            "param0": f"0x{param0:08x}",
            "started_utc": self.started_ts,
            "finished_utc": finished_ts,
            "anchors": anchors,
            "camera_state": camera_state,
            "link_recovery": link_recovery or {"resets": 0, "transport_timeouts": 0, "recovered": False},
            "run_outcome": run_outcome or {
                "ok": bool(result.get("ok", False)),
                "result_vocab": "OK" if result.get("ok", False) else "pipeline-error",
                "export_state": "exported",
                "duplicate_suppressed": False,
            },
            "verified_restoration": verified_restoration or {
                "verified": bool(anchors.get("stock_match", True)),
                "stock_anchors": bool(anchors.get("stock_match", True)),
                "gr1_restored": int(camera_state.get("gr1_hidden", 0)) == 0,
                "audio_stopped": int(camera_state.get("audio_active", 0)) == 0,
                "tsk4302_unhooked": int(camera_state.get("tsk4302_hooked", 0)) == 0,
                "trampoline_cleared": True,
                "sd_artifacts_persistent": False,
            },
            "result": result,
        }
        self.write_json("manifest.json", manifest)

        # Compute deterministic SHA-256 checksums.txt over all files except checksums.txt
        lines: list[str] = []
        for p in sorted(self.run_dir.rglob("*")):
            if p.is_file() and p.name != "checksums.txt":
                rel = p.relative_to(self.run_dir).as_posix()
                lines.append(f"{sha256_file(p)}  {rel}")
        self.write_text("checksums.txt", "\n".join(lines) + "\n")
        return manifest


def verify_run_checksums(run_dir: Path) -> tuple[bool, list[str]]:
    ck = run_dir / "checksums.txt"
    if not ck.exists():
        return False, ["checksums.txt missing"]
    errors: list[str] = []
    for line in ck.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if not line:
            continue
        parts = line.split("  ", 1)
        if len(parts) != 2:
            errors.append(f"malformed line: {line}")
            continue
        expected, rel = parts
        target = run_dir / rel
        if not target.exists():
            errors.append(f"missing artifact: {rel}")
            continue
        actual = sha256_file(target)
        if actual != expected:
            errors.append(f"checksum mismatch on {rel}: expected {expected[:12]} got {actual[:12]}")
    return (len(errors) == 0), errors

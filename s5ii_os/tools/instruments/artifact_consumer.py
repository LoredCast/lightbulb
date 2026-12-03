#!/usr/bin/env python3
"""
Lumix Lightbulb OS v0.4 — Independent Artifact Consumer (Gate #7)

ZERO imports from rigctl, rigd, or run_manager (stdlib only).
Validates a produced `runs/RUNnn/` directory independently against the v0.4
artifact & provenance specification:
  1. Required core files exist: manifest.json, canonical_manifest.json,
     status.txt, log.txt, regs.csv, checksums.txt.
  2. Every line in checksums.txt matches the real SHA-256 of the file on disk.
  3. canonical_manifest.json strictly matches `lightbulb-manifest-v0.4` (all 19 keys,
     sorted-key formatting, FW 3.7, 24 MHz clock, valid result_vocab & export_state).
  4. manifest.json cleanly separates `link_recovery`, `run_outcome`, and
     `verified_restoration`, and tags `write_class` (1..5) and `mode_tag`.
  5. regs.csv (and optional codecs.csv) parse cleanly with expected headers.
"""

from __future__ import annotations

import csv
import hashlib
import json
import sys
from pathlib import Path
from typing import Any

REQUIRED_CORE_FILES = (
    "manifest.json",
    "canonical_manifest.json",
    "status.txt",
    "log.txt",
    "regs.csv",
    "checksums.txt",
)

CANONICAL_REQUIRED_KEYS = (
    "body",
    "capture_status",
    "changed_count",
    "cntvct_hz",
    "control_run_id",
    "export_state",
    "fw_id",
    "missing_bitmap",
    "missing_count",
    "mode_tag",
    "os",
    "overrun_flags",
    "recipe",
    "reg_count",
    "result_vocab",
    "run_id",
    "schema",
    "snap_base_id",
    "snap_follow_id",
)

VALID_RESULT_VOCAB = {
    "OK",
    "UNAVAILABLE",
    "sensor-reject",
    "pipeline-error",
    "indeterminate",
    "unsupported-transition",
}

VALID_EXPORT_STATES = {
    "not-applicable",
    "captured-not-exported",
    "exported",
    "export-failed",
}


def _sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def consume_run_dir(run_dir: Path) -> dict[str, Any]:
    errors: list[str] = []
    warnings: list[str] = []

    if not run_dir.is_dir():
        return {"ok": False, "run_dir": str(run_dir), "errors": ["run_dir does not exist"], "warnings": []}

    # 1. Core files present
    for rel in REQUIRED_CORE_FILES:
        if not (run_dir / rel).is_file():
            errors.append(f"missing core artifact: {rel}")

    # 2. Independent SHA-256 checksums.txt verification
    verified_files = 0
    ck_path = run_dir / "checksums.txt"
    if ck_path.is_file():
        for lineno, raw_line in enumerate(ck_path.read_text(encoding="utf-8").splitlines(), start=1):
            line = raw_line.strip()
            if not line:
                continue
            parts = line.split("  ", 1)
            if len(parts) != 2:
                errors.append(f"checksums.txt:{lineno}: malformed line")
                continue
            expected, rel = parts
            target = run_dir / rel
            if not target.is_file():
                errors.append(f"checksums.txt:{lineno}: missing file {rel}")
                continue
            actual = _sha256(target)
            if actual != expected:
                errors.append(f"checksum mismatch on {rel}: expected {expected[:12]} got {actual[:12]}")
            else:
                verified_files += 1

    # 3. Validate canonical_manifest.json (lightbulb-manifest-v0.4)
    canon_obj: dict[str, Any] = {}
    canon_path = run_dir / "canonical_manifest.json"
    if canon_path.is_file():
        raw_canon = canon_path.read_text(encoding="utf-8")
        try:
            canon_obj = json.loads(raw_canon)
        except json.JSONDecodeError as exc:
            errors.append(f"canonical_manifest.json invalid JSON: {exc}")
        else:
            if list(canon_obj.keys()) != list(CANONICAL_REQUIRED_KEYS):
                errors.append("canonical_manifest.json keys do not match exact sorted 19-key schema")
            if canon_obj.get("schema") != "lightbulb-manifest-v0.4":
                errors.append(f"unexpected canonical schema: {canon_obj.get('schema')}")
            if canon_obj.get("fw_id") != "MC8223-FW3.7":
                errors.append(f"unexpected fw_id: {canon_obj.get('fw_id')}")
            if canon_obj.get("cntvct_hz") != 24000000:
                errors.append(f"unexpected cntvct_hz: {canon_obj.get('cntvct_hz')}")
            if canon_obj.get("result_vocab") not in VALID_RESULT_VOCAB:
                errors.append(f"invalid result_vocab: {canon_obj.get('result_vocab')}")
            if canon_obj.get("export_state") not in VALID_EXPORT_STATES:
                errors.append(f"invalid export_state: {canon_obj.get('export_state')}")
            # Re-serialize and verify exact canonical byte formatting
            expected_bytes = json.dumps(canon_obj, indent=2, sort_keys=True) + "\n"
            if raw_canon != expected_bytes:
                errors.append("canonical_manifest.json formatting is not byte-canonical")

    # 4. Validate manifest.json separated fields & write_class
    man_obj: dict[str, Any] = {}
    man_path = run_dir / "manifest.json"
    if man_path.is_file():
        try:
            man_obj = json.loads(man_path.read_text(encoding="utf-8"))
        except json.JSONDecodeError as exc:
            errors.append(f"manifest.json invalid JSON: {exc}")
        else:
            for field in ("link_recovery", "run_outcome", "verified_restoration"):
                if not isinstance(man_obj.get(field), dict):
                    errors.append(f"manifest.json missing separated object '{field}'")
            wc = man_obj.get("write_class")
            if not isinstance(wc, int) or not (1 <= wc <= 5):
                errors.append(f"manifest.json invalid write_class: {wc}")
            if man_obj.get("mode_tag") not in ("service", "stock", "offline-host"):
                errors.append(f"manifest.json invalid mode_tag: {man_obj.get('mode_tag')}")

    # 5. Parse regs.csv (and codecs.csv if present)
    regs_rows = 0
    regs_path = run_dir / "regs.csv"
    if regs_path.is_file():
        with regs_path.open("r", encoding="utf-8", newline="") as f:
            reader = csv.DictReader(f)
            expected_cols = ["idx", "group", "name", "addr", "base_val", "follow_val", "state"]
            if reader.fieldnames != expected_cols:
                errors.append(f"regs.csv header mismatch: {reader.fieldnames}")
            else:
                regs_rows = sum(1 for _ in reader)

    codecs_rows = 0
    codecs_path = run_dir / "codecs.csv"
    if codecs_path.is_file():
        req_codec_cols = {
            "id_hex", "name", "declared_s5ii", "declared_s5iix", "psm_present",
            "accepted", "accepted_source", "produced", "produced_source",
            "control_run_id", "mode_tag", "evidence_state", "classification", "reason",
        }
        valid_codec_cls = {
            "available-stock", "accepted-not-produced", "declared-stock",
            "declared-gated", "backend-candidate", "backend-absent",
            "hardware-limited", "indeterminate",
        }
        with codecs_path.open("r", encoding="utf-8", newline="") as f:
            reader = csv.DictReader(f)
            fnames = set(reader.fieldnames or [])
            missing_cols = sorted(req_codec_cols - fnames)
            if missing_cols:
                errors.append(f"codecs.csv missing C1.1 evidence columns: {missing_cols}")
            else:
                for row in reader:
                    codecs_rows += 1
                    cls = row.get("classification", "")
                    if cls not in valid_codec_cls:
                        errors.append(f"codecs.csv invalid classification '{cls}' for {row.get('id_hex')}")
                    if cls == "available-stock" and (row.get("accepted") != "true" or row.get("produced") != "true"):
                        errors.append(
                            f"codecs.csv over-claim: {row.get('id_hex')} labelled available-stock "
                            f"without accepted=true AND produced=true"
                        )

    return {
        "ok": len(errors) == 0,
        "consumer": "independent-artifact-consumer-v0.4",
        "run_dir": str(run_dir),
        "run_id": man_obj.get("run_id") or canon_obj.get("run_id") or run_dir.name,
        "recipe": man_obj.get("recipe") or canon_obj.get("recipe"),
        "mode_tag": man_obj.get("mode_tag"),
        "write_class": man_obj.get("write_class"),
        "verified_files": verified_files,
        "regs_rows": regs_rows,
        "codecs_rows": codecs_rows,
        "verified_restoration": man_obj.get("verified_restoration", {}).get("verified"),
        "errors": errors,
        "warnings": warnings,
    }


def main() -> int:
    if len(sys.argv) < 2:
        print("Usage: artifact_consumer.py <run_dir>", file=sys.stderr)
        return 2
    res = consume_run_dir(Path(sys.argv[1]))
    print(json.dumps(res, indent=2, sort_keys=True))
    return 0 if res["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())

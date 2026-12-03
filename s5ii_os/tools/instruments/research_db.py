#!/usr/bin/env python3
"""
Lumix Lightbulb OS v0.3 — Research DB & Multi-Run Report Generator (#15)

Aggregates runs/RUNnn/manifest.json by body/firmware/build, verifies SHA-256
checksums.txt on every run, and emits JSON, CSV, and Markdown summaries.
"""

from __future__ import annotations

import csv
import io
import json
from pathlib import Path
from typing import Any

from .run_manager import DEFAULT_RUNS_DIR, verify_run_checksums


def aggregate_runs(runs_root: Path | None = None) -> dict[str, Any]:
    root = runs_root or DEFAULT_RUNS_DIR
    records: list[dict[str, Any]] = []
    if root.exists():
        for rdir in sorted(root.iterdir()):
            man_path = rdir / "manifest.json"
            if not rdir.is_dir() or not man_path.exists():
                continue
            man = json.loads(man_path.read_text(encoding="utf-8"))
            ck_ok, ck_errs = verify_run_checksums(rdir)
            records.append({
                "run_id": man.get("run_id", rdir.name),
                "recipe": man.get("recipe", "unknown"),
                "mode_tag": man.get("mode_tag", "service"),
                "write_class": man.get("write_class", 1),
                "body": man.get("body", "unknown"),
                "fw_id": man.get("fw_id", "unknown"),
                "build_sha256": str(man.get("build_sha256", ""))[:12],
                "started_utc": man.get("started_utc", ""),
                "ok": bool(man.get("result", {}).get("ok", False)),
                "result_vocab": man.get("run_outcome", {}).get("result_vocab", "OK"),
                "link_resets": int(man.get("link_recovery", {}).get("resets", 0)),
                "verified_restoration": bool(man.get("verified_restoration", {}).get("verified", False)),
                "checksums_valid": ck_ok,
                "checksum_errors": ck_errs,
                "anchors_stock": bool(man.get("anchors", {}).get("stock_match", False)),
            })

    return {
        "instrument": "research-db",
        "schema": "lightbulb-research-db-v0.4",
        "runs_dir": str(root),
        "total_runs": len(records),
        "all_checksums_valid": all(r["checksums_valid"] for r in records),
        "all_restorations_verified": all(r["verified_restoration"] for r in records),
        "runs": records,
    }


def format_report_markdown(db: dict[str, Any]) -> str:
    lines = [
        "# Lumix Lightbulb OS v0.4 — Research Run Summary",
        "",
        f"- **Runs aggregated:** {db['total_runs']}",
        f"- **All checksums valid:** {'PASS' if db['all_checksums_valid'] else 'FAIL'}",
        f"- **All restorations verified:** {'PASS' if db.get('all_restorations_verified', False) else 'WARN'}",
        "",
        "| Run | Recipe | Mode | WC | Result | Link Resets | Restoration | Checksums |",
        "|---|---|---|---|---|---|---|---|",
    ]
    for r in db["runs"]:
        lines.append(
            f"| {r['run_id']} | `{r['recipe']}` | `{r['mode_tag']}` | {r['write_class']} | "
            f"{'PASS' if r['ok'] else 'FAIL'} (`{r['result_vocab']}`) | {r['link_resets']} | "
            f"{'VERIFIED' if r['verified_restoration'] else 'WARN'} | "
            f"{'OK' if r['checksums_valid'] else 'ERR'} |"
        )
    return "\n".join(lines) + "\n"


def format_report_csv(db: dict[str, Any]) -> str:
    buf = io.StringIO()
    cols = [
        "run_id", "recipe", "mode_tag", "write_class", "body", "fw_id",
        "build_sha256", "started_utc", "ok", "result_vocab", "link_resets",
        "verified_restoration", "anchors_stock", "checksums_valid",
    ]
    w = csv.DictWriter(buf, fieldnames=cols, extrasaction="ignore")
    w.writeheader()
    for r in db["runs"]:
        w.writerow(r)
    return buf.getvalue()

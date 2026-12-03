#!/usr/bin/env python3
"""
Lumix Lightbulb OS v0.3 — Media State Snapshot & Explicit-Missing Diff (#7)

Read-only psm/nwa/cam.cgi/PTP state comparison before/after a controlled action.
Explicitly distinguishes MISSING_BEFORE / MISSING_AFTER / MISSING_BOTH —
NEVER collapses unknown or missing fields to zero!
"""

from __future__ import annotations

from typing import Any

MISSING_SENTINEL = "__MISSING__"


def diff_media_state(before: dict[str, Any], after: dict[str, Any]) -> dict[str, Any]:
    keys = sorted(set(before.keys()) | set(after.keys()))
    rows: list[dict[str, Any]] = []
    changed = 0
    missing = 0

    for k in keys:
        has_b = k in before and before[k] is not None
        has_a = k in after and after[k] is not None
        vb = before.get(k) if has_b else MISSING_SENTINEL
        va = after.get(k) if has_a else MISSING_SENTINEL

        if not has_b and not has_a:
            state = "MISSING_BOTH"
            missing += 1
        elif not has_b:
            state = "MISSING_BEFORE"
            missing += 1
        elif not has_a:
            state = "MISSING_AFTER"
            missing += 1
        elif vb != va:
            state = "CHANGED"
            changed += 1
        else:
            state = "SAME"

        rows.append({"field": k, "before": vb, "after": va, "state": state})

    quality = "COMPLETE" if missing == 0 else "PARTIAL"
    return {
        "instrument": "media-state",
        "read_only": True,
        "quality": quality,
        "total_fields": len(rows),
        "changed_count": changed,
        "missing_count": missing,
        "fields": rows,
    }

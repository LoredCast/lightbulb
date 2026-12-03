#!/usr/bin/env python3
"""Compare two Stage B3c check logs and report the active_hits delta.

The B3c run started while the camera was on the playback screen, so the
cumulative active_mask/max_lsize fields are contaminated by the playback
PWLSIZE sentinel (0xFFFFFFF8). The clean metric is the delta in active_hits
between the live-view baseline and the post-recording readback.
"""
from __future__ import annotations
import json
import sys
from pathlib import Path


def load(path: Path) -> dict:
    text = path.read_text()
    start = text.find("{")
    if start < 0:
        raise SystemExit(f"no JSON object in {path}")
    return json.JSONDecoder().raw_decode(text[start:])[0]


def main() -> int:
    if len(sys.argv) != 3:
        raise SystemExit(f"usage: {sys.argv[0]} BASELINE.json AFTER.json")
    before = load(Path(sys.argv[1]))
    after = load(Path(sys.argv[2]))
    b = before["snapshot"]
    a = after["snapshot"]
    fields = ["counter", "samples", "active_hits", "active_mask",
              "max_lsize", "last_ch", "last_lsize"]
    print(f"{'field':14s} {'baseline':>12s} {'after':>12s} {'delta':>12s}")
    for field in fields:
        if field == "counter":
            x, y = before["counter"], after["counter"]
        else:
            x, y = b[field], a[field]
        print(f"{field:14s} {x:12d} {y:12d} {y - x:12d}")
    delta = a["active_hits"] - b["active_hits"]
    print("VERDICT:", "NO_NEW_ACTIVE" if delta == 0 else "NEW_ACTIVE")
    return 0 if delta == 0 else 1


if __name__ == "__main__":
    sys.exit(main())

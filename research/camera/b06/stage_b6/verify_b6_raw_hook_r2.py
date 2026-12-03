#!/usr/bin/env python3
"""Host-only checks for the B6 R2 raw hook payload.

Checks size, the MOVZ/MOVK sequences that build the two branch words and the
marker, the direct return branch, and key VAs. Does not contact the camera.
"""
import json, struct
from pathlib import Path

BIN = Path(__file__).with_name("stage_b6_raw_hook_r2.bin")
SIZE = 0x2D0
RET = 0x176A0F42

def words(*ws):
    return b"".join(struct.pack("<I", w) for w in ws)

CHECKS = [
    ("size", lambda b: len(b) == SIZE, len),
    ("op_handler_mov64", lambda b: words(0xD2805A09, 0xF2A3F9E9) in b, None),
    ("site_a_mov64", lambda b: words(0xD29B0A09, 0xF2A3A5C9) in b, None),
    ("site_b_mov64", lambda b: words(0xD287FA09, 0xF2A3AEE9) in b, None),
    ("branch_a_mov64", lambda b: words(0xD281478A, 0xF2A2950A) in b, None),
    ("branch_b_mov64", lambda b: words(0xD29E140A, 0xF2A292AA) in b, None),
    ("marker_mov64", lambda b: words(0xD296C04A, 0xF2B81BCA) in b, None),
    ("return_branch_at_2cc", lambda b: struct.unpack_from("<I", b, 0x2CC)[0] == RET,
     lambda b: hex(struct.unpack_from("<I", b, 0x2CC)[0])),
]

def main():
    b = BIN.read_bytes()
    out = []
    for name, fn, gotfn in CHECKS:
        ok = fn(b)
        got = gotfn(b) if gotfn else ok
        out.append({"name": name, "ok": ok, "got": got})
    ok = all(c["ok"] for c in out)
    print(json.dumps({"ok": ok, "size": len(b), "checks": out}, indent=2))
    return 0 if ok else 1

if __name__ == "__main__":
    raise SystemExit(main())

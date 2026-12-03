#!/usr/bin/env python3
"""Read-only Service Mode snapshot (04DA:2370, op 0x75).

Reads the stock patch anchors and candidate geometry blocks. It never sends a
write opcode. The 720-byte cave read is deliberately skipped because the
preflight timed out there; the seven patch words are read individually.

Outputs under evidence/live_service_mode/:
  anchors.txt
  geometry.txt
  snapshot.json
"""
from __future__ import annotations

import json
import struct
import sys
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(REPO))
from s5ii_usb_check import S5IIReadOnly  # noqa: E402
from s5ii_poke76 import index_from_va, read16  # noqa: E402

OUT = Path(__file__).resolve().parents[1] / "evidence" / "live_service_mode"

ANCHORS = [
    ("model", 0x1_0F93_601C, 4),
    ("fw", 0x1_0F93_6008, 4),
    ("sysfreq", 0x1_16D2_DBB4, 4),
    ("active_fmt", 0x1_1609_1ADA, 4),
    ("proxy", 0x1_1609_26B2, 4),
    ("handler", 0x1_1FCF_02D0, 4),
    ("master_0158", 0x1_0FA52138, 40),
    ("descriptor_3b1", 0x1_1E6CA8D8, 60),
    ("gate", 0x1_1D063FCC, 4),
    ("p001", 0x1_1E757108, 4),
    ("p001_sentinel", 0x1_1E75722C, 4),
    ("p002_first", 0x1_1E757230, 4),
    ("ui", 0x1_0FA016D8, 4),
    ("fmtbuf", 0x1_0F9F_EF48, 4),
    ("eep_fmt", 0x1_0F81_F0C6, 2),
    ("eep_qual", 0x1_0F81_FB80, 2),
]

GEOMETRY = [
    ("fmtblk_0000", 0x1_1715_0000, 0x40),
    ("fmtblk_00a0", 0x1_1715_00A0, 0x40),
    ("quality_2580", 0x1_1609_2580, 0x20),
    ("active_1ad0", 0x1_1609_1AD0, 0x10),
    ("raster_0fa6f930", 0x1_0FA6F930, 0x280),
]


def rd(cam, va: int, n: int) -> bytes:
    out = bytearray()
    for off in range(0, n, 2):
        value, _ = read16(cam, index_from_va(va + off))
        out += struct.pack("<H", value)
    return bytes(out)


def main() -> int:
    OUT.mkdir(parents=True, exist_ok=True)
    result = {"read_only": True, "device_pid": "04DA:2370", "anchors": {}, "geometry": {}}
    cam = S5IIReadOnly(cfg_val=0, timeout=2500)
    try:
        for name, va, n in ANCHORS:
            try:
                b = rd(cam, va, n)
                result["anchors"][name] = {"va": f"0x{va:x}", "hex": b.hex()}
            except Exception as exc:
                result["anchors"][name] = {"va": f"0x{va:x}", "error": f"{type(exc).__name__}: {exc}"}
                time.sleep(0.2)
        for name, va, n in GEOMETRY:
            try:
                b = rd(cam, va, n)
                result["geometry"][name] = {"va": f"0x{va:x}", "hex": b.hex()}
            except Exception as exc:
                result["geometry"][name] = {"va": f"0x{va:x}", "error": f"{type(exc).__name__}: {exc}"}
                time.sleep(0.2)
    finally:
        cam.close()

    (OUT / "snapshot.json").write_text(json.dumps(result, indent=2) + "\n")

    lines = ["Read-only Service Mode snapshot (04DA:2370, op 0x75)", ""]
    for name, entry in result["anchors"].items():
        lines.append(f"{name:14s} {entry['va']} {entry.get('hex', entry.get('error'))}")
    (OUT / "anchors.txt").write_text("\n".join(lines) + "\n")

    lines = ["Read-only geometry blocks, current 3.8K MP4 Lite mode", ""]
    for name, entry in result["geometry"].items():
        lines.append(f"== {name} {entry['va']} ==")
        if "hex" in entry:
            b = bytes.fromhex(entry["hex"])
            for off in range(0, len(b), 16):
                chunk = b[off:off + 16]
                hexs = " ".join(f"{x:02x}" for x in chunk)
                u16 = " ".join(f"{struct.unpack_from('<H', chunk, i)[0]:04x}" for i in range(0, len(chunk), 2))
                lines.append(f"{entry['va']} +{off:#04x}  {hexs}  | {u16}")
        else:
            lines.append(entry["error"])
        lines.append("")
    (OUT / "geometry.txt").write_text("\n".join(lines) + "\n")
    print("\n".join(lines))
    print("No write opcode was sent.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

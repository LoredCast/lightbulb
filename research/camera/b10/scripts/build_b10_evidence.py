#!/usr/bin/env python3
"""Regenerate B10 descriptor/mode evidence from the FW 3.7 RTOS dump."""
from __future__ import annotations

import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "s5ii_os" / "tools" / "instruments"))
from rtdump_index import DEFAULT_IMAGE, DEFAULT_RANGES, RtdumpIndex  # noqa: E402

OUT = Path(__file__).resolve().parents[1] / "evidence"
BASE = 0x1_1E6CA8D8
REC = 0x3C
MODE_TABLE = 0x1_1DC30000
MODE_TABLE_END = 0x1_1DC40000


def cstr(idx: RtdumpIndex, va: int, n: int = 96) -> str:
    return idx.read_va(va, n).split(b"\x00", 1)[0].decode("latin1", "replace")


def parse_table(idx: RtdumpIndex):
    rows = []
    for i in range(200):
        va = BASE + i * REC
        w = list(struct.unpack("<15I", idx.read_va(va, REC)))
        tag = struct.pack("<I", w[13]).decode("latin1", "replace").rstrip("\x00")
        if not tag.startswith("R"):
            break
        rows.append((i, va, w, tag))
    return rows


def main() -> int:
    OUT.mkdir(parents=True, exist_ok=True)
    with RtdumpIndex(DEFAULT_IMAGE, DEFAULT_RANGES) as idx:
        rows = parse_table(idx)

        lines = [
            "Contiguous descriptor table at 0x1_1E6CA8D8",
            "Record 0x3C bytes; fields: id +0x00, w1 +0x04, w2 +0x08, w3 +0x0C,",
            "w4 +0x10, w5 +0x14, bitrate +0x18, w7 +0x1C, w8 +0x20, w9 +0x24,",
            "w10 +0x28, w11 +0x2C, w12 +0x30, tag +0x34, profile +0x38.",
            f"Records: {len(rows)}  IDs: {rows[0][2][0]:#06x}..{rows[-1][2][0]:#06x}",
            "",
        ]
        for i, va, w, tag in rows:
            lines.append(
                f"i={i:3d} va={va:#x} id={w[0]:#06x} tag={tag} p={w[14]:#x} "
                f"w1={w[1]:#x} w2={w[2]:#x} w3={w[3]:#x} w4={w[4]:#x} "
                f"w5={w[5]:#x} bps={w[6]:#x} ({w[6]/1e6:.1f}M) "
                f"w7={w[7]:#x} w8={w[8]:#x} w9={w[9]:#x} w10={w[10]:#x} "
                f"w11={w[11]:#06x} w12={w[12]:#06x}"
            )
        (OUT / "descriptor_table_full.txt").write_text("\n".join(lines) + "\n")

        # 0x4C/0x4D pairs: same w1,w2,w3,w4, both profiles; emit both clusters.
        pairs = []
        for a in rows:
            if a[2][14] != 0x4C:
                continue
            for b in rows:
                if b[2][14] != 0x4D:
                    continue
                if a[2][1:5] != b[2][1:5]:
                    continue
                # pair only when the bitrate ratio is ~2/3; avoids cross-cluster matches
                if abs(b[2][6] / a[2][6] - 2 / 3) < 0.01:
                    pairs.append((a, b))
        lines = ["0x4C/0x4D pairs, same w1/w2/w3/w4 and ~2/3 bitrate", ""]
        for a, b in pairs:
            lines.append(
                f"{a[2][0]:#06x} {a[3]} p={a[2][14]:#x} {a[2][6]/1e6:.1f}M "
                f"-> {b[2][0]:#06x} {b[3]} p={b[2][14]:#x} {b[2][6]/1e6:.1f}M "
                f"ratio={b[2][6]/a[2][6]:.4f} w5 {a[2][5]}->{b[2][5]}"
            )
        (OUT / "descriptor_4c4d_pairs.txt").write_text("\n".join(lines) + "\n")

        lines = ["Exactly-1000-Mbps group (16 records)", ""]
        for i, va, w, tag in rows:
            if w[6] == 1_000_000_000:
                lines.append(
                    f"{w[0]:#06x} {tag} p={w[14]:#x} w1={w[1]:#x} w2={w[2]:#x} "
                    f"w3={w[3]:#x} w4={w[4]:#x} w5={w[5]:#x} w8={w[8]:#x}"
                )
        (OUT / "descriptor_1000m_group.txt").write_text("\n".join(lines) + "\n")

        next_va = BASE + len(rows) * REC
        nw = list(struct.unpack("<15I", idx.read_va(next_va, REC)))
        ntag = struct.pack("<I", nw[13]).decode("latin1", "replace").rstrip("\x00")
        lines = [
            f"Last descriptor: {rows[-1][2][0]:#06x} {rows[-1][3]} p={rows[-1][2][14]:#x} "
            f"{rows[-1][2][6]/1e6:.1f}M at {rows[-1][1]:#x}",
            f"Next 0x3C slot: {next_va:#x} id={nw[0]:#06x} tag={ntag!r} p={nw[14]:#x} "
            f"bps={nw[6]:#x}",
            "The next slot is not an R* descriptor; the table ends at the last record above.",
        ]
        (OUT / "descriptor_end.txt").write_text("\n".join(lines) + "\n")

        # 3840x2560 mode records
        modes = []
        for va in range(MODE_TABLE, MODE_TABLE_END, 0x60):
            w = list(struct.unpack("<24I", idx.read_va(va, 0x60)))
            if w[10] != 0x190 or not (1000 <= w[11] <= 8000 and 500 <= w[12] <= 5000):
                continue
            if (w[11], w[12]) == (3840, 2560):
                modes.append((va, w))
        lines = ["3840x2560 mode-table records at 0x1_1DC30000, 0x60-byte stride", ""]
        for va, w in modes:
            lines.append(
                f"{va:#x} {w[11]}x{w[12]} f34={w[13]:#x} f38={w[14]:#x} "
                f"f3c={w[15]:#x} f40={w[16]:#x} f44={w[17]:#x} f48={w[18]:#x} "
                f"f4c={w[19]:#x} f50={w[20]:#x} bps={w[21]:#x} ({w[21]/1e6:.1f}M) "
                f"f58={w[22]:#x} f5c={w[23]:#x}"
            )
        (OUT / "mode_table_3_8k.txt").write_text("\n".join(lines) + "\n")

        lines = ["3840x2560 RCP mode names", ""]
        for va in range(0x1_1DC1B400, 0x1_1DC1B600, 0x8):
            s = cstr(idx, va, 80)
            if s.startswith("RCP_MODE_3840x2560"):
                lines.append(f"{va:#x} {s}")
        (OUT / "rcp_names_3_8k.txt").write_text("\n".join(lines) + "\n")

    print("B10 evidence written to", OUT)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

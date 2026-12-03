#!/usr/bin/env python3
"""Build the B12 quality -> master -> descriptor -> encoder-mode join."""
from __future__ import annotations
import struct, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "s5ii_os" / "tools" / "instruments"))
from rtdump_index import DEFAULT_IMAGE, DEFAULT_RANGES, RtdumpIndex  # noqa: E402
from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM  # noqa: E402

OUT = Path(__file__).resolve().parents[1] / "evidence"
TABLE = 0x1_1E7480EC
BASE = 0x1_1CF7DDD8
DESC = 0x1_1E6CA8D8
MASTER = 0x1_0FA4ECE0
RASTER = {0xA: (5000, 6000, 2800, 4200),
          6: (3700, 4200, 1600, 3100),
          4: (1800, 2100, 1000, 1200)}


def main() -> int:
    OUT.mkdir(parents=True, exist_ok=True)
    md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
    with RtdumpIndex(DEFAULT_IMAGE, DEFAULT_RANGES) as idx:
        desc = {}
        for i in range(98):
            w = struct.unpack("<15I", idx.read_va(DESC + i * 0x3C, 0x3C))
            tag = struct.pack("<I", w[13]).decode("latin1", "replace").rstrip("\x00")
            desc[w[0]] = (tag, w[14])

        rows = []
        for base, hi in ((0x1_1DC26000, 0x1_1DC2E000), (0x1_1DC30000, 0x1_1DC3E000)):
            d = idx.read_va(base, hi - base)
            for off in range(0, len(d) - 0x60, 0x60):
                w, h = struct.unpack_from("<II", d, off + 0x2C)
                f34, f38, f3c, f40, f44, f48, f4c, f50, bps, f58 = struct.unpack_from(
                    "<10I", d, off + 0x34)
                if f40 == 0xA and f50 == 1 and 50_000_000 < bps < 5_000_000_000:
                    rows.append((base + off, w, h, f3c, bps))

        masters = {}
        for i in range(459):
            w = struct.unpack("<10I", idx.read_va(MASTER + i * 0x28, 0x28))
            if w[0] == 0x81FA:
                break
            masters[w[0]] = w

        lines = [
            "B12 quality -> master -> descriptor -> 0x60-byte encoder mode row",
            "raster classes: f2=0xA 5.7K, f2=6 4K, f2=4 FHD",
            "",
            f'{"qid":>7} {"desc":>6} {"tag":>4} {"prof":>5} {"f2":>4} {"f3":>4} '
            f'{"Mbps":>5} {"f8":>3} {"f9":>3}  mode row',
        ]
        for qid in range(0x1FA):
            m = masters.get(qid)
            if not m or m[1] != 9:
                continue
            ent = struct.unpack("<h", idx.read_va(TABLE + qid * 2, 2))[0]
            tgt = BASE + (ent << 2)
            did = None
            for ins in md.disasm(idx.read_va(tgt - 0x10, 0x20), tgt - 0x10):
                if ins.address > tgt + 4:
                    break
                if ins.mnemonic == "mov" and ins.op_str.startswith("w1, #"):
                    try:
                        did = int(ins.op_str.split("#")[1], 16)
                    except ValueError:
                        pass
            if did not in desc:
                continue
            tag, prof = desc[did]
            target_bps = m[5] * 1_000_000
            raster = RASTER.get(m[2])
            cand = []
            if raster:
                for r in rows:
                    if (abs(r[4] - target_bps) <= 2_500_000
                            and raster[0] <= r[1] <= raster[1]
                            and raster[2] <= r[2] <= raster[3]):
                        cand.append(r)
            joined = "; ".join(
                f"{r[0]:#x} {r[1]}x{r[2]} f3c={r[3]:#x} {r[4]/1e6:.1f}M" for r in cand[:3])
            lines.append(
                f"{qid:#07x} {did:#06x} {tag:>4} {prof:#5x} {m[2]:#4x} {m[3]:#4x} "
                f"{m[5]:5d} {m[8]:3d} {m[9]:3d}  {joined}")
        (OUT / "quality_mode_join.txt").write_text("\n".join(lines) + "\n")
    print("wrote", OUT / "quality_mode_join.txt")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

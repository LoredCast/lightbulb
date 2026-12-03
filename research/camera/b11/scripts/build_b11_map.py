#!/usr/bin/env python3
"""Regenerate the B11 quality-ID -> descriptor-ID map from the FW 3.7 dump."""
from __future__ import annotations
import struct, sys
from pathlib import Path
ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "s5ii_os" / "tools" / "instruments"))
from rtdump_index import DEFAULT_IMAGE, DEFAULT_RANGES, RtdumpIndex
from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM

OUT = Path(__file__).resolve().parents[1] / "evidence"
TABLE = 0x1_1E7480EC
BASE = 0x1_1CF7DDD8
DESC = 0x1_1E6CA8D8
MASTER = 0x1_0FA4ECE0

def main() -> int:
    md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
    OUT.mkdir(parents=True, exist_ok=True)
    with RtdumpIndex(DEFAULT_IMAGE, DEFAULT_RANGES) as idx:
        desc = {}
        for i in range(98):
            w = list(struct.unpack("<15I", idx.read_va(DESC + i * 0x3C, 0x3C)))
            tag = struct.pack("<I", w[13]).decode("latin1", "replace").rstrip("\x00")
            desc[w[0]] = (tag, w[14], w[6])
        masters = {}
        for i in range(459):
            w = list(struct.unpack("<10I", idx.read_va(MASTER + i * 0x28, 0x28)))
            if w[0] == 0x81FA:
                break
            masters[w[0]] = w
        rows = []
        for qid in range(0x1FA):
            ent = struct.unpack("<h", idx.read_va(TABLE + qid * 2, 2))[0]
            tgt = BASE + (ent << 2)
            val = None
            for ins in md.disasm(idx.read_va(tgt - 0x10, 0x20), tgt - 0x10):
                if ins.address > tgt + 4:
                    break
                if ins.mnemonic == "mov" and ins.op_str.startswith("w1, #"):
                    try:
                        val = int(ins.op_str.split("#")[1], 16)
                    except ValueError:
                        pass
            rows.append((qid, val))
        lines = ["qid -> descriptor id/tag/profile/bitrate", ""]
        for qid, val in rows:
            if val in desc:
                tag, prof, bps = desc[val]
                lines.append(f"{qid:#06x} -> {val:#06x} {tag} p={prof:#x} {bps/1e6:.1f}M")
        (OUT / "quality_to_descriptor_full.txt").write_text("\n".join(lines) + "\n")
        lines = ["qid master(f1,f2,f3,f5,f8,f9) -> descriptor", ""]
        for qid, val in rows:
            if val not in desc:
                continue
            m = masters.get(qid)
            tag, prof, bps = desc[val]
            ms = (f"f1={m[1]:#x} f2={m[2]:#x} f3={m[3]:#x} f5={m[5]} "
                  f"f8={m[8]:#x} f9={m[9]:#x}" if m else "NO MASTER")
            lines.append(f"{qid:#06x} {ms} -> {val:#06x} {tag} p={prof:#x} {bps/1e6:.0f}M")
        (OUT / "quality_family_map.txt").write_text("\n".join(lines) + "\n")
    print("B11 map written to", OUT)
    return 0

if __name__ == "__main__":
    raise SystemExit(main())

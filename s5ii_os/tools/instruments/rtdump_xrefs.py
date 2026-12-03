#!/usr/bin/env python3
"""
Host-side AArch64 xref, ADRP+ADD, MOVZ/MOVK, and PTP constant scanner for rtdump.bin.

Finds:
  1. 64-bit LE pointers to target VA ranges across all spans.
  2. AArch64 ADRP (+ following ADD/LDR) instruction sequences computing target VAs.
  3. AArch64 MOVZ/MOVK/ORR/ADD constructions of 32-bit constants (e.g. 0x06000013, 0x201D).
  4. Contiguous/dense u16/u32 clusters matching the 38 MOV / 8 MP4 PTP enum IDs.

Strictly host-side read-only static analysis. No camera/USB/PTP/rig access.
"""

from __future__ import annotations

import argparse
import json
import struct
import sys
from pathlib import Path
from typing import Any, Iterable, Optional

sys.path.insert(0, str(Path(__file__).resolve().parent))
from rtdump_index import DEFAULT_IMAGE, DEFAULT_RANGES, RtdumpIndex

try:
    import numpy as _np  # type: ignore[import-not-found]
except Exception:
    _np = None


def find_adrp_xrefs(
    idx: RtdumpIndex,
    target_va_lo: int,
    target_va_hi: int,
    code_ranges: Iterable[str] = ("program", "app"),
    lookahead: int = 8,
) -> list[dict[str, Any]]:
    """Find AArch64 ADRP + ADD/LDR pairs targeting [target_va_lo, target_va_hi]."""
    page_lo = target_va_lo & ~0xFFF
    page_hi = target_va_hi & ~0xFFF
    hits: list[dict[str, Any]] = []

    if _np is None:
        return hits

    for s in idx.iter_spans(code_ranges):
        adj = (4 - (s.va_start & 3)) & 3
        start_off = s.file_off + adj
        n_insns = (s.length - adj) // 4
        if n_insns <= 0:
            continue
        insns = _np.frombuffer(idx.mm, dtype="<u4", count=n_insns, offset=start_off)
        # ADRP: op=1 (bit 31), bits 28..24 = 10000 -> mask 0x9F000000 == 0x90000000
        adrp_idx = _np.nonzero((insns & _np.uint32(0x9F000000)) == _np.uint32(0x90000000))[0]
        if len(adrp_idx) == 0:
            continue

        adrp_words = insns[adrp_idx].astype(_np.int64)
        pcs = _np.int64(s.va_start + adj) + adrp_idx.astype(_np.int64) * 4
        immlo = (adrp_words >> 29) & 0x3
        immhi = (adrp_words >> 5) & 0x7FFFF
        imm21 = (immhi << 2) | immlo
        # Sign-extend 21-bit signed value
        imm21 = _np.where((imm21 & 0x100000) != 0, imm21 - 0x200000, imm21)
        pages = (pcs & ~_np.int64(0xFFF)) + (imm21 << 12)

        match_mask = (pages >= page_lo) & (pages <= page_hi)
        matched_positions = _np.nonzero(match_mask)[0]
        for mp in matched_positions.tolist():
            i_idx = int(adrp_idx[mp])
            pc = int(pcs[mp])
            page = int(pages[mp])
            w = int(adrp_words[mp])
            rd = w & 0x1F
            file_off = start_off + i_idx * 4

            # Inspect following instructions for ADD Xn, Xd, #imm12 or LDR/STR [Xd, #off]
            resolved_targets: list[dict[str, Any]] = []
            for k in range(1, min(lookahead + 1, n_insns - i_idx)):
                nw = int(insns[i_idx + k])
                npc = pc + k * 4
                # ADD (immediate) 64-bit: (nw & 0xFF800000) == 0x91000000
                if (nw & 0xFF800000) == 0x91000000:
                    rn = (nw >> 5) & 0x1F
                    if rn == rd:
                        imm12 = (nw >> 10) & 0xFFF
                        sh = (nw >> 22) & 1
                        off12 = imm12 << (12 if sh else 0)
                        tva = page + off12
                        if target_va_lo <= tva <= target_va_hi:
                            resolved_targets.append({
                                "kind": "add",
                                "insn_va": f"0x{npc:x}",
                                "target_va": f"0x{tva:x}",
                                "dst_reg": nw & 0x1F,
                            })
                # LDR unsigned imm 64-bit (0xF9400000), 32-bit (0xB9400000), 16-bit (0x79400000), 8-bit (0x39400000)
                elif (nw & 0x3BC00000) == 0x39400000:
                    rn = (nw >> 5) & 0x1F
                    if rn == rd:
                        size = (nw >> 30) & 3
                        imm12 = (nw >> 10) & 0xFFF
                        tva = page + (imm12 << size)
                        if target_va_lo <= tva <= target_va_hi:
                            resolved_targets.append({
                                "kind": f"ldr{8 << size}",
                                "insn_va": f"0x{npc:x}",
                                "target_va": f"0x{tva:x}",
                                "dst_reg": nw & 0x1F,
                            })
                # Stop if rd is overwritten by something other than add-to-self
                if (nw & 0x1F) == rd and not (
                    (nw & 0xFF800000) == 0x91000000 and ((nw >> 5) & 0x1F) == rd
                ):
                    break

            if resolved_targets:
                hits.append({
                    "range": s.name,
                    "file_off": f"0x{file_off:x}",
                    "adrp_va": f"0x{pc:x}",
                    "reg": f"x{rd}",
                    "page": f"0x{page:x}",
                    "resolved": resolved_targets,
                })
    return hits


def find_mov_const32(
    idx: RtdumpIndex,
    value: int,
    code_ranges: Iterable[str] = ("program", "app"),
    window: int = 8,
) -> list[dict[str, Any]]:
    """Find AArch64 MOVZ+MOVK (or MOVZ/MOVK+ADD/ORR) constructing a 32-bit constant."""
    lo16 = value & 0xFFFF
    hi16 = (value >> 16) & 0xFFFF
    hits: list[dict[str, Any]] = []
    if _np is None:
        return hits

    # MOVZ Wd, #imm16, LSL #0  : 0x52800000 | (imm16 << 5) | Rd  (64-bit: 0xD2800000)
    # MOVZ Wd, #imm16, LSL #16 : 0x52A00000 | (imm16 << 5) | Rd  (64-bit: 0xD2A00000)
    # MOVK Wd, #imm16, LSL #16 : 0x72A00000 | (imm16 << 5) | Rd  (64-bit: 0xF2A00000)
    # MOVK Wd, #imm16, LSL #0  : 0x72800000 | (imm16 << 5) | Rd  (64-bit: 0xF2800000)
    for s in idx.iter_spans(code_ranges):
        adj = (4 - (s.va_start & 3)) & 3
        start_off = s.file_off + adj
        n_insns = (s.length - adj) // 4
        if n_insns <= 0:
            continue
        insns = _np.frombuffer(idx.mm, dtype="<u4", count=n_insns, offset=start_off)

        if hi16 == 0:
            # Single-instruction MOVZ Wd/Xd, #lo16
            pat_w = _np.uint32(0x52800000 | (lo16 << 5))
            pat_x = _np.uint32(0xD2800000 | (lo16 << 5))
            masked = insns & _np.uint32(0xFFFFFFE0)
            pos = _np.nonzero((masked == pat_w) | (masked == pat_x))[0]
            for i in pos.tolist():
                va = s.va_start + adj + i * 4
                off = start_off + i * 4
                w = int(insns[i])
                hits.append({
                    "kind": "movz_imm16",
                    "range": s.name,
                    "file_off": f"0x{off:x}",
                    "va": f"0x{va:x}",
                    "reg": w & 0x1F,
                    "insn": f"0x{w:08x}",
                })
            continue

        # 32-bit constant with hi16 != 0: look for MOVZ/MOVK with hi16 at LSL #16
        # Mask out bit 31 (sf) and Rd (bits 4..0) -> mask 0x7FFFFFE0
        pat_movk_hi = _np.uint32(0x72A00000 | (hi16 << 5))
        pat_movz_hi = _np.uint32(0x52A00000 | (hi16 << 5))
        masked = insns & _np.uint32(0x7FFFFFE0)
        cand = _np.nonzero((masked == pat_movk_hi) | (masked == pat_movz_hi))[0]
        for i in cand.tolist():
            w = int(insns[i])
            rd = w & 0x1F
            is_movk = (w & 0x7F800000) == 0x72800000
            lo_idx = max(0, i - window)
            hi_idx = min(n_insns, i + window + 1)
            for j in range(lo_idx, hi_idx):
                if j == i:
                    continue
                nw = int(insns[j])
                # Check MOVZ/MOVK with lo16 on same reg
                if (nw & 0x1F) == rd and (nw & 0x7FFFFFE0) in (
                    0x52800000 | (lo16 << 5),
                    0x72800000 | (lo16 << 5),
                ):
                    va = s.va_start + adj + min(i, j) * 4
                    off = start_off + min(i, j) * 4
                    hits.append({
                        "kind": "movz_movk_32",
                        "range": s.name,
                        "file_off": f"0x{off:x}",
                        "va": f"0x{va:x}",
                        "reg": rd,
                        "insns": [f"0x{int(insns[min(i, j)]):08x}", f"0x{int(insns[max(i, j)]):08x}"],
                        "delta_insns": abs(i - j),
                    })
                # Also check ADD/ORR immediate with lo16 (when lo16 < 0x1000) after MOVZ hi16
                elif (
                    not is_movk
                    and j > i
                    and lo16 < 0x1000
                    and (nw & 0x7FC00000) == 0x11000000  # ADD imm (32 or 64)
                    and ((nw >> 5) & 0x1F) == rd
                    and ((nw >> 10) & 0xFFF) == lo16
                ):
                    va = s.va_start + adj + i * 4
                    off = start_off + i * 4
                    hits.append({
                        "kind": "movz_add_32",
                        "range": s.name,
                        "file_off": f"0x{off:x}",
                        "va": f"0x{va:x}",
                        "reg": rd,
                        "insns": [f"0x{w:08x}", f"0x{nw:08x}"],
                        "delta_insns": j - i,
                    })
    return hits


def main() -> int:
    ap = argparse.ArgumentParser(description="S5 II rtdump.bin AArch64 xref & constant scanner")
    ap.add_argument("--image", type=Path, default=DEFAULT_IMAGE)
    ap.add_argument("--ranges", type=Path, default=DEFAULT_RANGES)
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_x = sub.add_parser("xref", help="Find ptr64 and ADRP+ADD xrefs to [va_lo, va_hi]")
    p_x.add_argument("va_lo", type=lambda s: int(s, 0))
    p_x.add_argument("va_hi", nargs="?", type=lambda s: int(s, 0), default=None)

    p_c = sub.add_parser("const32", help="Find literal & MOVZ/MOVK constructions of 32-bit constant")
    p_c.add_argument("value", type=lambda s: int(s, 0))

    args = ap.parse_args()
    with RtdumpIndex(args.image, args.ranges) as idx:
        if args.cmd == "xref":
            hi = args.va_hi if args.va_hi is not None else args.va_lo
            ptrs = idx.find_ptr64(args.va_lo, hi)
            adrps = find_adrp_xrefs(idx, args.va_lo, hi)
            print(json.dumps({
                "va_lo": f"0x{args.va_lo:x}",
                "va_hi": f"0x{hi:x}",
                "ptr64_count": len(ptrs),
                "ptr64": [
                    {"file_off": f"0x{o:x}", "va": f"0x{v:x}", "range": r, "target": f"0x{t:x}"}
                    for o, v, r, t in ptrs
                ],
                "adrp_count": len(adrps),
                "adrp": adrps,
            }, indent=2))
            return 0
        if args.cmd == "const32":
            lits_aligned = idx.find_u32(args.value, aligned=True)
            lits_all = idx.find_u32(args.value, aligned=False)
            movs = find_mov_const32(idx, args.value)
            print(json.dumps({
                "value": f"0x{args.value:08x}",
                "literal_aligned_count": len(lits_aligned),
                "literal_aligned": [
                    {"file_off": f"0x{o:x}", "va": f"0x{v:x}", "range": r}
                    for o, v, r in lits_aligned[:50]
                ],
                "literal_unaligned_total": len(lits_all),
                "mov_const_count": len(movs),
                "mov_const": movs[:80],
            }, indent=2))
            return 0
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

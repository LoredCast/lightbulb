#!/usr/bin/env python3
"""
Host-side read-only offset <-> VA <-> range index for S5 II RTOS dumps.

Maps every byte of ``rtdump.bin`` (using ``s5ii_rtdump_full_ranges.json``) via
read-only ``mmap`` without modifying or repeatedly reloading the 261 MB image.

Strictly host-side static analysis only. No camera/USB/PTP/rig access; no writes.
"""

from __future__ import annotations

import argparse
import bisect
import json
import mmap
import struct
import subprocess
import tempfile
from dataclasses import dataclass
from pathlib import Path
from typing import Iterable, Iterator, Optional

try:
    import numpy as _np  # type: ignore[import-not-found]
except Exception:
    _np = None

DEFAULT_DUMP_DIR = (
    Path(__file__).resolve().parents[3]
    / "dumps"
    / "full_ram_dump_261MB_2026-11-28"
)
DEFAULT_IMAGE = DEFAULT_DUMP_DIR / "rtdump.bin"
DEFAULT_RANGES = DEFAULT_DUMP_DIR / "s5ii_rtdump_full_ranges.json"


@dataclass(frozen=True)
class Segment:
    index: int
    name: str
    file_off: int
    va_start: int
    length: int
    fnv_ok: Optional[bool] = None

    @property
    def file_end(self) -> int:
        return self.file_off + self.length

    @property
    def va_end(self) -> int:
        return self.va_start + self.length


class RtdumpIndex:
    """Read-only mmap-backed offset <-> VA index and chunked scanner."""

    def __init__(
        self,
        image_path: Path = DEFAULT_IMAGE,
        ranges_path: Path = DEFAULT_RANGES,
    ) -> None:
        self.image_path = Path(image_path)
        self.ranges_path = Path(ranges_path)
        meta = json.loads(self.ranges_path.read_text(encoding="utf-8"))
        self.total_bytes = int(meta["bytes"])
        self.fnv_mismatches = int(meta.get("fnv_mismatches", 0))

        self.chunks: list[Segment] = []
        file_pos = 0
        for row in meta["ranges"]:
            length = int(row["len"])
            va_start = int(row["start"])
            name = str(row["range"])
            seg = Segment(
                index=int(row.get("index", len(self.chunks))),
                name=name,
                file_off=file_pos,
                va_start=va_start,
                length=length,
                fnv_ok=row.get("fnv_ok"),
            )
            self.chunks.append(seg)
            file_pos += length

        if file_pos != self.total_bytes:
            raise ValueError(
                f"Range sum {file_pos} != header bytes {self.total_bytes}"
            )

        # Merge contiguous same-name chunks into contiguous spans for fast lookup/scan
        self.spans: list[Segment] = []
        for ch in self.chunks:
            if (
                self.spans
                and self.spans[-1].name == ch.name
                and self.spans[-1].file_end == ch.file_off
                and self.spans[-1].va_end == ch.va_start
            ):
                prev = self.spans[-1]
                self.spans[-1] = Segment(
                    index=prev.index,
                    name=prev.name,
                    file_off=prev.file_off,
                    va_start=prev.va_start,
                    length=prev.length + ch.length,
                    fnv_ok=None,
                )
            else:
                self.spans.append(
                    Segment(
                        index=len(self.spans),
                        name=ch.name,
                        file_off=ch.file_off,
                        va_start=ch.va_start,
                        length=ch.length,
                        fnv_ok=None,
                    )
                )

        self._off_starts = [s.file_off for s in self.spans]
        self._va_spans = sorted(self.spans, key=lambda s: s.va_start)
        self._va_starts = [s.va_start for s in self._va_spans]

        self._fp = self.image_path.open("rb")
        self._mm = mmap.mmap(self._fp.fileno(), 0, access=mmap.ACCESS_READ)
        if len(self._mm) != self.total_bytes:
            self.close()
            raise ValueError(
                f"Image size {len(self._mm)} != ranges bytes {self.total_bytes}"
            )

    def close(self) -> None:
        if getattr(self, "_mm", None) is not None:
            self._mm.close()
            self._mm = None  # type: ignore[assignment]
        if getattr(self, "_fp", None) is not None:
            self._fp.close()
            self._fp = None  # type: ignore[assignment]

    def __enter__(self) -> "RtdumpIndex":
        return self

    def __exit__(self, *args: object) -> None:
        self.close()

    @property
    def mm(self) -> mmap.mmap:
        return self._mm

    def span_for_off(self, off: int) -> Optional[Segment]:
        if off < 0 or off >= self.total_bytes:
            return None
        idx = bisect.bisect_right(self._off_starts, off) - 1
        if idx < 0:
            return None
        seg = self.spans[idx]
        return seg if seg.file_off <= off < seg.file_end else None

    def span_for_va(self, va: int) -> Optional[Segment]:
        idx = bisect.bisect_right(self._va_starts, va) - 1
        if idx < 0:
            return None
        seg = self._va_spans[idx]
        return seg if seg.va_start <= va < seg.va_end else None

    def off_to_va(self, off: int) -> Optional[int]:
        seg = self.span_for_off(off)
        return None if seg is None else seg.va_start + (off - seg.file_off)

    def va_to_off(self, va: int) -> Optional[int]:
        seg = self.span_for_va(va)
        return None if seg is None else seg.file_off + (va - seg.va_start)

    def off_to_range(self, off: int) -> Optional[str]:
        seg = self.span_for_off(off)
        return None if seg is None else seg.name

    def va_to_range(self, va: int) -> Optional[str]:
        seg = self.span_for_va(va)
        return None if seg is None else seg.name

    def chunk_for_off(self, off: int) -> Optional[Segment]:
        for ch in self.chunks:
            if ch.file_off <= off < ch.file_end:
                return ch
        return None

    def read_off(self, off: int, length: int) -> bytes:
        if off < 0 or length < 0 or off + length > self.total_bytes:
            raise ValueError(f"read_off out of bounds: 0x{off:x}+{length}")
        return self._mm[off : off + length]

    def read_va(self, va: int, length: int) -> bytes:
        seg = self.span_for_va(va)
        if seg is None or va + length > seg.va_end:
            raise ValueError(f"read_va out of mapped span: 0x{va:x}+{length}")
        off = seg.file_off + (va - seg.va_start)
        return self._mm[off : off + length]

    def read_u16(self, va: int) -> int:
        return struct.unpack("<H", self.read_va(va, 2))[0]

    def read_u32(self, va: int) -> int:
        return struct.unpack("<I", self.read_va(va, 4))[0]

    def read_u64(self, va: int) -> int:
        return struct.unpack("<Q", self.read_va(va, 8))[0]

    def iter_spans(self, ranges: Optional[Iterable[str]] = None) -> Iterator[Segment]:
        wanted = set(ranges) if ranges is not None else None
        for s in self.spans:
            if wanted is None or s.name in wanted:
                yield s

    def find_bytes(
        self,
        needle: bytes,
        aligned: int = 1,
        ranges: Optional[Iterable[str]] = None,
    ) -> list[tuple[int, int, str]]:
        """Return list of (file_off, va, range_name) matching ``needle``."""
        hits: list[tuple[int, int, str]] = []
        for s in self.iter_spans(ranges):
            pos = s.file_off
            end = s.file_end
            while True:
                idx = self._mm.find(needle, pos, end)
                if idx == -1:
                    break
                va = s.va_start + (idx - s.file_off)
                if aligned <= 1 or (va % aligned) == 0:
                    hits.append((idx, va, s.name))
                pos = idx + 1
        return hits

    def find_u32(
        self,
        value: int,
        aligned: bool = True,
        ranges: Optional[Iterable[str]] = None,
    ) -> list[tuple[int, int, str]]:
        return self.find_bytes(
            struct.pack("<I", value & 0xFFFFFFFF),
            aligned=4 if aligned else 1,
            ranges=ranges,
        )

    def find_u16_pair(
        self,
        v0: int,
        v1: int,
        aligned: bool = True,
        ranges: Optional[Iterable[str]] = None,
    ) -> list[tuple[int, int, str]]:
        return self.find_bytes(
            struct.pack("<HH", v0 & 0xFFFF, v1 & 0xFFFF),
            aligned=4 if aligned else 1,
            ranges=ranges,
        )

    def find_ptr64(
        self,
        va_lo: int,
        va_hi: Optional[int] = None,
        aligned: bool = True,
        ranges: Optional[Iterable[str]] = None,
    ) -> list[tuple[int, int, str, int]]:
        """Find 64-bit LE pointers in [va_lo, va_hi].

        Returns list of (file_off, va, range_name, target_va).
        """
        if va_hi is None or va_hi == va_lo:
            return [
                (off, va, r, va_lo)
                for off, va, r in self.find_bytes(
                    struct.pack("<Q", va_lo & 0xFFFFFFFFFFFFFFFF),
                    aligned=8 if aligned else 1,
                    ranges=ranges,
                )
            ]

        hits: list[tuple[int, int, str, int]] = []
        step = 8 if aligned else 1
        if _np is not None and aligned:
            for s in self.iter_spans(ranges):
                # Align start to 8-byte VA boundary
                delta = (8 - (s.va_start & 7)) & 7
                start_off = s.file_off + delta
                n_qwords = (s.file_end - start_off) // 8
                if n_qwords <= 0:
                    continue
                arr = _np.frombuffer(
                    self._mm, dtype="<u8", count=n_qwords, offset=start_off
                )
                idxs = _np.nonzero((arr >= va_lo) & (arr <= va_hi))[0]
                for i in idxs.tolist():
                    off = start_off + i * 8
                    va = s.va_start + (off - s.file_off)
                    hits.append((off, va, s.name, int(arr[i])))
            return hits

        # Pure-stdlib chunked fallback
        chunk_bytes = 4 * 1024 * 1024
        for s in self.iter_spans(ranges):
            delta = (step - (s.va_start % step)) % step if step > 1 else 0
            cur = s.file_off + delta
            while cur + 8 <= s.file_end:
                end = min(s.file_end, cur + chunk_bytes)
                end = cur + ((end - cur) // 8) * 8
                buf = self._mm[cur:end]
                for rel in range(0, len(buf), 8):
                    val = struct.unpack_from("<Q", buf, rel)[0]
                    if va_lo <= val <= va_hi:
                        off = cur + rel
                        va = s.va_start + (off - s.file_off)
                        hits.append((off, va, s.name, val))
                cur = end
        return hits

    def disassemble_va(self, va: int, length: int) -> str:
        """Disassemble AArch64 bytes at ``va`` using llvm-objcopy + llvm-objdump."""
        data = self.read_va(va, length)
        with tempfile.TemporaryDirectory() as td:
            raw_p = Path(td) / "chunk.bin"
            elf_p = Path(td) / "chunk.elf"
            raw_p.write_bytes(data)
            subprocess.check_call(
                [
                    "llvm-objcopy",
                    "-I", "binary",
                    "-O", "elf64-littleaarch64",
                    "--rename-section", ".data=.text,alloc,load,readonly,code",
                    str(raw_p),
                    str(elf_p),
                ],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
            out = subprocess.check_output(
                [
                    "llvm-objdump",
                    "-d",
                    f"--adjust-vma=0x{va:x}",
                    str(elf_p),
                ],
                text=True,
                stderr=subprocess.DEVNULL,
            )
        return out


def verify_known_points(idx: RtdumpIndex) -> dict:
    """Verify offset <-> VA mapping against documented known points."""
    checks: list[dict] = []

    # 1. Program start header: program + 0x10000 = 0x1_0F93_6000; model at 0x1_0F93_601C == 0x0157
    prog_start_va = idx.off_to_va(0)
    model_off = idx.va_to_off(0x1_0F93_601C)
    model_val = idx.read_u16(0x1_0F93_601C) if model_off is not None else None
    ver_val = idx.read_u16(0x1_0F93_6008) if idx.va_to_off(0x1_0F93_6008) is not None else None
    checks.append({
        "name": "program_start_and_model_header",
        "prog_start_va": f"0x{prog_start_va:x}" if prog_start_va is not None else None,
        "model_va": "0x10f93601c",
        "model_off": f"0x{model_off:x}" if model_off is not None else None,
        "model_u16": f"0x{model_val:04x}" if model_val is not None else None,
        "version_u16": f"0x{ver_val:04x}" if ver_val is not None else None,
        "ok": prog_start_va == 0x1_0F92_6000 and model_val == 0x0157,
    })

    # 2. Known NetValue pair cluster around VA 0x1_1E757050
    tbl_va = 0x1_1E757050
    tbl_off = idx.va_to_off(tbl_va)
    tbl_words = list(struct.unpack("<8H", idx.read_va(tbl_va, 16))) if tbl_off is not None else []
    # Also check exact byte match against companion netvalue_table_1e757000.bin if present
    win_file = idx.image_path.parent / "netvalue_table_1e757000.bin"
    win_match = None
    if win_file.is_file() and idx.va_to_off(0x1_1E757000) is not None:
        win_match = idx.read_va(0x1_1E757000, win_file.stat().st_size) == win_file.read_bytes()
    checks.append({
        "name": "netvalue_table_1e757050",
        "va": f"0x{tbl_va:x}",
        "file_off": f"0x{tbl_off:x}" if tbl_off is not None else None,
        "range": idx.va_to_range(tbl_va),
        "first_8_u16": [f"0x{w:04x}" for w in tbl_words],
        "window_1e757000_exact_match": win_match,
        "ok": tbl_off is not None and idx.off_to_va(tbl_off) == tbl_va and (win_match in (True, None)),
    })

    # 3. Aligned 0x201D app hit at VA 0x1_1E6C6C54 (file offset 0xE2F8144)
    hit_va = 0x1_1E6C6C54
    hit_off = idx.va_to_off(hit_va)
    hit_u32 = idx.read_u32(hit_va) if hit_off is not None else None
    checks.append({
        "name": "app_201d_hit_1e6c6c54",
        "va": f"0x{hit_va:x}",
        "file_off": f"0x{hit_off:x}" if hit_off is not None else None,
        "range": idx.va_to_range(hit_va),
        "u32": f"0x{hit_u32:08x}" if hit_u32 is not None else None,
        "ok": hit_off == 0xE2F8144 and hit_u32 == 0x201D,
    })

    # 4. Known stock TSK4302 / NwabTaskMain anchors in app region
    nwa_va = 0x1_1CB697C0
    nwa_off = idx.va_to_off(nwa_va)
    site_a_va = 0x1_1D0ABA10
    site_a_u32 = idx.read_u32(site_a_va) if idx.va_to_off(site_a_va) is not None else None
    site_b_va = 0x1_1D0ABB80
    site_b_u32 = idx.read_u32(site_b_va) if idx.va_to_off(site_b_va) is not None else None
    checks.append({
        "name": "app_known_anchors",
        "nwa_va": f"0x{nwa_va:x}",
        "nwa_off": f"0x{nwa_off:x}" if nwa_off is not None else None,
        "tsk4302_site_a_u32": f"0x{site_a_u32:08x}" if site_a_u32 is not None else None,
        "tsk4302_site_b_u32": f"0x{site_b_u32:08x}" if site_b_u32 is not None else None,
        "ok": nwa_off is not None and site_b_u32 == 0x97F09EBC,
    })

    return {
        "image": str(idx.image_path),
        "bytes": idx.total_bytes,
        "spans": [
            {
                "name": s.name,
                "file_off": f"0x{s.file_off:x}",
                "file_end": f"0x{s.file_end:x}",
                "va_start": f"0x{s.va_start:x}",
                "va_end": f"0x{s.va_end:x}",
                "length": s.length,
            }
            for s in idx.spans
        ],
        "checks": checks,
        "all_ok": all(c["ok"] for c in checks),
    }


def main() -> int:
    ap = argparse.ArgumentParser(description="S5 II rtdump.bin read-only offset <-> VA index")
    ap.add_argument("--image", type=Path, default=DEFAULT_IMAGE)
    ap.add_argument("--ranges", type=Path, default=DEFAULT_RANGES)
    sub = ap.add_subparsers(dest="cmd", required=True)

    sub.add_parser("verify", help="Verify offset <-> VA mapping against known anchors")

    p_o2v = sub.add_parser("off2va", help="Convert file offset to VA")
    p_o2v.add_argument("offset", type=lambda s: int(s, 0))

    p_v2o = sub.add_parser("va2off", help="Convert VA to file offset")
    p_v2o.add_argument("va", type=lambda s: int(s, 0))

    p_u32 = sub.add_parser("find-u32", help="Search for 32-bit LE value")
    p_u32.add_argument("value", type=lambda s: int(s, 0))
    p_u32.add_argument("--unaligned", action="store_true")

    p_p64 = sub.add_parser("find-ptr64", help="Search for 64-bit LE pointers in [lo, hi]")
    p_p64.add_argument("va_lo", type=lambda s: int(s, 0))
    p_p64.add_argument("va_hi", nargs="?", type=lambda s: int(s, 0), default=None)

    p_dis = sub.add_parser("disasm", help="Disassemble AArch64 window at VA")
    p_dis.add_argument("va", type=lambda s: int(s, 0))
    p_dis.add_argument("length", type=lambda s: int(s, 0), default=64, nargs="?")

    args = ap.parse_args()
    with RtdumpIndex(args.image, args.ranges) as idx:
        if args.cmd == "verify":
            res = verify_known_points(idx)
            print(json.dumps(res, indent=2))
            return 0 if res["all_ok"] else 1
        if args.cmd == "off2va":
            va = idx.off_to_va(args.offset)
            print(json.dumps({"file_off": f"0x{args.offset:x}", "va": f"0x{va:x}" if va is not None else None, "range": idx.off_to_range(args.offset)}))
            return 0 if va is not None else 1
        if args.cmd == "va2off":
            off = idx.va_to_off(args.va)
            print(json.dumps({"va": f"0x{args.va:x}", "file_off": f"0x{off:x}" if off is not None else None, "range": idx.va_to_range(args.va)}))
            return 0 if off is not None else 1
        if args.cmd == "find-u32":
            hits = idx.find_u32(args.value, aligned=not args.unaligned)
            print(json.dumps([{"file_off": f"0x{o:x}", "va": f"0x{v:x}", "range": r} for o, v, r in hits], indent=2))
            return 0
        if args.cmd == "find-ptr64":
            hits = idx.find_ptr64(args.va_lo, args.va_hi)
            print(json.dumps([{"file_off": f"0x{o:x}", "va": f"0x{v:x}", "range": r, "target": f"0x{t:x}"} for o, v, r, t in hits], indent=2))
            return 0
        if args.cmd == "disasm":
            print(idx.disassemble_va(args.va, args.length))
            return 0
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

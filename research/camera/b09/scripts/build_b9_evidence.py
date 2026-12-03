#!/usr/bin/env python3
"""Regenerate B9 evidence text files from the FW 3.7 RTOS dump.

Host-only and read-only. Requires:
  research/evidence/rtdump_full_2026-11-28/rtdump.bin
  research/evidence/rtdump_full_2026-11-28/s5ii_rtdump_full_ranges.json
"""
from __future__ import annotations

import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "s5ii_os" / "tools" / "instruments"))
from rtdump_index import DEFAULT_IMAGE, DEFAULT_RANGES, RtdumpIndex  # noqa: E402

OUT = Path(__file__).resolve().parents[1] / "evidence"

RASTER = 0x1_0FA534C0
MASTER = 0x1_0FA4ECE0
RAW_DESC = 0x1_1E6CA8D8
PRORES_DESC = 0x1_1E6CB800
MODE_TABLE = 0x1_1DC30000
MODE_TABLE_END = 0x1_1DC40000


def cstr(idx: RtdumpIndex, va: int, maxlen: int = 160) -> str:
    raw = idx.read_va(va, maxlen)
    return raw.split(b"\x00", 1)[0].decode("latin1", "replace")


def parse_rasters(idx: RtdumpIndex):
    rows = []
    for i in range(200):
        va = RASTER + i * 0xC
        rid, w, h = struct.unpack("<III", idx.read_va(va, 0xC))
        rows.append((va, rid, w, h))
        if rid == 0x32:
            break
    return rows


def parse_master(idx: RtdumpIndex):
    rows = []
    for i in range(600):
        va = MASTER + i * 0x28
        words = list(struct.unpack("<10I", idx.read_va(va, 0x28)))
        if words[0] == 0x81FA:
            break
        rows.append((va, words))
    return rows


def parse_raw_descriptors(idx: RtdumpIndex):
    rows = []
    for i in range(80):
        va = RAW_DESC + i * 0x3C
        w = list(struct.unpack("<15I", idx.read_va(va, 0x3C)))
        if not (0x3B1 <= w[0] <= 0x3F1):
            break
        tag = struct.pack("<I", w[13]).decode("latin1", "replace").rstrip("\x00")
        rows.append((va, w, tag))
    return rows


def parse_prores_descriptors(idx: RtdumpIndex):
    rows = []
    for i in range(40):
        va = PRORES_DESC + i * 0x3C
        w = list(struct.unpack("<15I", idx.read_va(va, 0x3C)))
        tag = struct.pack("<I", w[3]).decode("latin1", "replace").rstrip("\x00")
        if not tag.startswith(("RG", "RH", "RI", "RJ")):
            break
        rows.append((va, w, tag))
    return rows


def parse_mode_records(idx: RtdumpIndex):
    rows = []
    for va in range(MODE_TABLE, MODE_TABLE_END, 0x60):
        w = list(struct.unpack("<24I", idx.read_va(va, 0x60)))
        if w[10] != 0x190 or not (1000 <= w[11] <= 8000 and 500 <= w[12] <= 5000):
            continue
        rows.append((va, w))
    return rows


def write_text(name: str, lines: list[str]):
    (OUT / name).write_text("\n".join(lines) + "\n", encoding="utf-8")


def main() -> int:
    OUT.mkdir(parents=True, exist_ok=True)
    with RtdumpIndex(DEFAULT_IMAGE, DEFAULT_RANGES) as idx:
        rasters = parse_rasters(idx)
        lines = [
            "Raster table at 0x1_0FA534C0, entries {u32 id, u32 width, u32 height}, 0xC bytes",
            f"Entries incl. sentinel: {len(rasters)}",
            "",
        ]
        for va, rid, w, h in rasters:
            lines.append(f"{va:#x} id={rid:#04x} {w}x{h}")
        write_text("raster_full.txt", lines)

        master = parse_master(idx)
        counts = {}
        for _, w in master:
            counts[w[2]] = counts.get(w[2], 0) + 1
        lines = [
            "Master quality table at 0x1_0FA4ECE0, 0x28-byte records, sentinel 0x81FA",
            f"Records: {len(master)}",
            "",
            "w2 counts:",
        ]
        for k in sorted(counts):
            lines.append(f"  w2={k:#04x} count={counts[k]}")
        lines.append("")
        lines.append("Known FHD ProRes and RAW records:")
        for va, w in master:
            if w[0] in (0x0157, 0x0158, 0x0167, 0x01EE, 0x01EF):
                lines.append(
                    f"  id={w[0]:#06x} f1={w[1]:#x} w2={w[2]:#x} f3={w[3]:#x} "
                    f"f4={w[4]:#x} bps={w[5]:#x} ({w[5]} Mbps) f6={w[6]:#x} "
                    f"f7={w[7]:#x} f8={w[8]:#x} f9={w[9]:#x}"
                )
        write_text("master_fhd.txt", lines)

        raw = parse_raw_descriptors(idx)
        lines = [
            "RAW descriptor family at 0x1_1E6CA8D8, 0x3C-byte records",
            "Tag at +0x34, profile at +0x38, bitrate at +0x18",
            f"Records: {len(raw)}",
            "",
        ]
        for va, w, tag in raw:
            lines.append(
                f"id={w[0]:#06x} tag={tag} p={w[14]:#x} w1={w[1]:#x} "
                f"w2={w[2]:#x} w3={w[3]:#x} w4={w[4]:#x} w5={w[5]:#x} "
                f"bps={w[6]:#x} ({w[6]/1e6:.1f}M) w7={w[7]:#x} w8={w[8]:#x} "
                f"w9={w[9]:#x} id2={w[11]:#06x}"
            )
        write_text("raw_descriptor_family.txt", lines)

        prores = parse_prores_descriptors(idx)
        lines = [
            "ProRes 422 descriptor family at 0x1_1E6CB800, 0x3C-byte records",
            "Tag at +0x0C, profile at +0x10, id at +0x14, bitrate at +0x2C",
            "The first record shares its tag/profile header with RAW 0x3F1.",
            f"Records: {len(prores)}",
            "",
        ]
        for va, w, tag in prores:
            lines.append(
                f"id={w[5]:#06x} tag={tag} p={w[4]:#x} w1={w[6]:#x} "
                f"w2={w[7]:#x} w3={w[8]:#x} w4={w[9]:#x} w5={w[10]:#x} "
                f"bps={w[11]:#x} ({w[11]/1e6:.1f}M) w7={w[12]:#x} "
                f"w8={w[13]:#x} w9={w[14]:#x}"
            )
        write_text("prores_descriptor_family.txt", lines)

        modes = parse_mode_records(idx)
        lines = [
            "RCP recording mode table around 0x1_1DC30000, 0x60-byte records",
            "Record fields used here: +0x28=0x190, +0x2C=width, +0x30=height,",
            "+0x34=fps code, +0x3C=codec field, +0x40=profile/level,",
            "+0x44=chroma/bit field, +0x48=GOP/bit field, +0x54=bitrate bps.",
            f"Records with the 0x190 marker: {len(modes)}",
            "",
        ]
        wanted = {
            (3840, 2560), (3840, 2160), (4096, 2160), (5728, 3024),
            (5376, 3024), (5376, 4032), (4800, 3600), (3392, 2544),
            (5952, 3968), (5376, 3584),
        }
        for va, w in modes:
            if (w[11], w[12]) in wanted:
                lines.append(
                    f"{va:#x} {w[11]}x{w[12]} f34={w[13]:#x} f38={w[14]:#x} "
                    f"f3c={w[15]:#x} f40={w[16]:#x} f44={w[17]:#x} "
                    f"f48={w[18]:#x} f4c={w[19]:#x} f50={w[20]:#x} "
                    f"bps={w[21]:#x} ({w[21]/1e6:.1f}M) f58={w[22]:#x} "
                    f"f5c={w[23]:#x}"
                )
        write_text("mode_table_4k32.txt", lines)

        names = [
            0x1_1DC1B458, 0x1_1DC1B488, 0x1_1DC1B4B8, 0x1_1DC1B4E8,
            0x1_1DC1F440, 0x1_1DC1F468, 0x1_1DC1E400, 0x1_1DC1E428,
            0x1_1DC1E7C0, 0x1_1DC1E7E8,
        ]
        lines = ["Selected RCP mode-name strings:"]
        for va in names:
            lines.append(f"{va:#x} {cstr(idx, va)}")
        lines.append("")
        lines.append("All 3840x2560 RCP names:")
        for va in range(0x1_1DC1B400, 0x1_1DC1B600, 0x8):
            s = cstr(idx, va, 80)
            if s.startswith("RCP_MODE_3840x2560"):
                lines.append(f"{va:#x} {s}")
        lines.append("")
        lines.append("3840x2160 / 4K ProRes RAW names:")
        for va in range(0x1_1DC1E000, 0x1_1DC20000, 0x8):
            s = cstr(idx, va, 96)
            if s.startswith("RCP_MODE_") and "PRORES_RAW" in s and (
                "3840x2160" in s or "4096x2160" in s
            ):
                lines.append(f"{va:#x} {s}")
        write_text("rcp_names_4k32.txt", lines)

    print("B9 evidence written to", OUT)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

#!/usr/bin/env python3
"""Verify the six-write ProRes RAW table patch against the FW 3.7 dump.

Host-side, read-only. This does not contact the camera. It checks every byte
that the patch would change and emits a machine-readable plan with the exact
stock and proposed values.

Usage:
  python3 tools/verify_prores_raw_patch.py
  python3 tools/verify_prores_raw_patch.py --json /tmp/patch.json
"""
from __future__ import annotations

import argparse
import hashlib
import json
import struct
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DUMP_DIR = ROOT.parent / "dumps" / "full_ram_dump_261MB_2026-11-28"
DUMP = DUMP_DIR / "rtdump.bin"
RANGES = DUMP_DIR / "s5ii_rtdump_full_ranges.json"

MASTER_VA = 0x1_0FA52138
DESCRIPTOR_VA = 0x1_1E6CA8D8
GATE_IMM_VA = 0x1_1D063FCC
P001_INSERT_VA = 0x1_1E75722C
P001_PAIR10_VA = 0x1_1E757108
P001_PAIR1_VA = 0x1_1E7570E4
P001_NEXT_TABLE_VA = 0x1_1E757230
UI_HIDDEN_VA = 0x1_0FA016D8
UI_VISIBLE_VA = 0x1_0FA016C8
FMT_VA = 0x1_0F9F_EF48
MODEL_VA = 0x1_0F93_601C
FW_VA = 0x1_0F93_6008

STOCK_MASTER = [0x0158, 9, 0xA, 0, 1, 0x8A7, 1, 2, 3, 2]
PATCH_MASTER = [0x0158, 9, 4, 0, 1, 250, 1, 2, 3, 2]
STOCK_DESC_RATE = 0x840637C0
PATCH_DESC_RATE = 0x0EE6B280
STOCK_GATE = 0xD2804861  # mov x1, #0x243
PATCH_GATE = 0xD2804821  # mov x1, #0x241
STOCK_P001 = (0x0038, 0x8038)
STOCK_P001_SENTINEL = 0x0000FFFF
PATCH_P001_SENTINEL = 0xFFFF0158
STOCK_UI = (0x81EF, 1, 1)
PATCH_UI = (0x0158, 1, 1)
STOCK_FMT = 0x0004000B  # bytes 0b 00 04 00: fmt=0x000B, vis=0x0004
PATCH_FMT = 0x00040009  # bytes 09 00 04 00: fmt=0x0009, vis=0x0004


def load_dump():
    ranges = json.loads(RANGES.read_text())["ranges"]
    data = DUMP.read_bytes()
    return data, ranges


def read_va(data: bytes, ranges, va: int, size: int) -> bytes:
    for r in ranges:
        if r["start"] <= va < r["start"] + r["len"]:
            off = r["offset"] + va - r["start"]
            end = min(off + size, r["offset"] + r["len"])
            return data[off:end]
    return b""


def u32(b: bytes, off: int = 0) -> int:
    return struct.unpack_from("<I", b, off)[0]


def u16s(b: bytes):
    return struct.unpack("<%dH" % (len(b) // 2), b)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--json", metavar="PATH", help="write the patch plan as JSON")
    args = ap.parse_args()

    data, ranges = load_dump()
    failures: list[str] = []
    plan: dict = {"dump": str(DUMP), "writes": [], "checks": []}
    check_sha = hashlib.sha256(data).hexdigest()
    plan["dump_sha256"] = check_sha
    if check_sha != "b38ad07a5566b1ac523efb3ba98084da14d4e12da4cabe015d27d03acf1e44d2":
        failures.append(f"dump SHA-256 mismatch: {check_sha}")

    def check(name: str, got, expect) -> None:
        ok = got == expect
        plan["checks"].append({"name": name, "ok": ok, "got": got, "expect": expect})
        if not ok:
            failures.append(f"{name}: got {got!r}, expect {expect!r}")

    model = u32(read_va(data, ranges, MODEL_VA, 4)) & 0xFFFF
    fw = u32(read_va(data, ranges, FW_VA, 4))
    check("model", model, 0x0157)
    check("firmware_low16", fw & 0xFFFF, 0x0374)

    master_raw = read_va(data, ranges, MASTER_VA, 40)
    master = list(struct.unpack("<10I", master_raw))
    check("master record", master, STOCK_MASTER)
    check("master ID", master[0], 0x0158)
    check("master raster f2", master[2], 0xA)  # 5.7K
    check("master fps f3", master[3], 0)       # 23.98p
    check("master bitrate", master[5], 0x8A7)  # 2215 Mbps

    desc_raw = read_va(data, ranges, DESCRIPTOR_VA, 60)
    desc = list(struct.unpack("<15I", desc_raw))
    check("descriptor ID", desc[0], 0x3B1)
    check("descriptor bitrate +0x18", desc[6], STOCK_DESC_RATE)

    gate_raw = read_va(data, ranges, GATE_IMM_VA, 16)
    gate_word = u32(gate_raw)
    check("gate immediate word", gate_word, STOCK_GATE)
    # The predicate is at 0x1D063FB0; this immediate is the mask.
    stock_mask = 0x243
    patch_mask = 0x241
    ids = [0x157 + i for i in range(10)]
    stock_allowed = [i for i in ids if (1 << (i - 0x157)) & stock_mask]
    patch_allowed = [i for i in ids if (1 << (i - 0x157)) & patch_mask]
    check("gate stock predicate set", stock_allowed, [0x157, 0x158, 0x15D, 0x160])
    check("gate patched predicate set", patch_allowed, [0x157, 0x15D, 0x160])
    check("gate instruction before", u32(read_va(data, ranges, GATE_IMM_VA - 4, 4)), 0x9AC02020)  # lsl x0, x1, x0
    check("gate instruction tst", u32(read_va(data, ranges, GATE_IMM_VA + 4, 4)), 0xEA01001F)
    check("gate instruction cset", u32(read_va(data, ranges, GATE_IMM_VA + 8, 4)), 0x1A9F07E0)
    check("gate instruction ret", u32(read_va(data, ranges, GATE_IMM_VA + 12, 4)), 0xD65F03C0)

    p1 = u16s(read_va(data, ranges, P001_PAIR1_VA, 4))
    p10 = u16s(read_va(data, ranges, P001_PAIR10_VA, 4))
    check("P001 pair[1]", p1, STOCK_P001)
    check("P001 pair[10] duplicate", p10, STOCK_P001)
    check("P001 sentinel+padding", u32(read_va(data, ranges, P001_INSERT_VA, 4)), STOCK_P001_SENTINEL)
    check("P001 next table", u16s(read_va(data, ranges, P001_NEXT_TABLE_VA, 4)),
          (0x01F9, 0x81F9))

    ui_vis = struct.unpack("<HBB", read_va(data, ranges, UI_VISIBLE_VA, 4))
    ui_hid = struct.unpack("<HBB", read_va(data, ranges, UI_HIDDEN_VA, 4))
    check("UI visible 0x01EF", ui_vis, (0x01EF, 1, 1))
    check("UI hidden 0x81EF", ui_hid, STOCK_UI)

    fmt = u32(read_va(data, ranges, FMT_VA, 4))
    check("format buffer", fmt, STOCK_FMT)
    check("format pre-sentinel", u32(read_va(data, ranges, FMT_VA - 0x10, 4)), 0x0000FFFF)
    check("format post-sentinel", u32(read_va(data, ranges, FMT_VA + 0x30, 4)), 0x0000FFFF)

    try:
        import numpy as np
        count = 0
        for r in ranges:
            if r["range"] not in ("program", "app") or r["len"] < 4:
                continue
            n = r["len"] // 4
            a = np.frombuffer(data, dtype="<u4", count=n, offset=r["offset"])
            idx = np.nonzero((a >> 26) == 0x25)[0]
            if len(idx) == 0:
                continue
            w = a[idx]
            imm = (w & 0x3FFFFFF).astype(np.int64)
            imm = np.where(imm & 0x2000000, imm - 0x4000000, imm)
            pc = r["start"] + idx.astype(np.int64) * 4
            count += int((pc + (imm << 2) == 0x1_1D063FB0).sum())
        check("gate BL callers", count, 12)
    except ImportError:
        plan["gate_bl_callers_note"] = "numpy unavailable; caller count not rechecked"
    if not failures:
        patched_master = bytearray(master_raw)
        struct.pack_into("<I", patched_master, 0x08, PATCH_MASTER[2])
        struct.pack_into("<I", patched_master, 0x14, PATCH_MASTER[5])
        patched_desc = bytearray(desc_raw)
        struct.pack_into("<I", patched_desc, 0x18, PATCH_DESC_RATE)

        plan["writes"] = [
            {
                "name": "master 0x0158",
                "va": f"0x{MASTER_VA:x}",
                "offset": f"+0x{0x08:x}",
                "stock": f"0x{STOCK_MASTER[2]:08x}",
                "patch": f"0x{PATCH_MASTER[2]:08x}",
                "note": "raster f2 0xA (5.7K) -> 4 (FHD)",
            },
            {
                "name": "master 0x0158 bitrate",
                "va": f"0x{MASTER_VA:x}",
                "offset": "+0x14",
                "stock": f"0x{STOCK_MASTER[5]:08x}",
                "patch": f"0x{PATCH_MASTER[5]:08x}",
                "note": "2215 -> 250 Mbps",
            },
            {
                "name": "descriptor 0x3B1 bitrate",
                "va": f"0x{DESCRIPTOR_VA:x}",
                "offset": "+0x18",
                "stock": f"0x{STOCK_DESC_RATE:08x}",
                "patch": f"0x{PATCH_DESC_RATE:08x}",
                "note": "2215 -> 250 Mbps",
            },
            {
                "name": "four-ID reject predicate",
                "va": f"0x{GATE_IMM_VA:x}",
                "stock": f"0x{STOCK_GATE:08x}",
                "patch": f"0x{PATCH_GATE:08x}",
                "note": "mask 0x243 -> 0x241; removes 0x0158; requires I-cache invalidate",
            },
            {
                "name": "P001 sentinel",
                "va": f"0x{P001_INSERT_VA:x}",
                "stock": "ff ff 00 00",
                "patch": "58 01 ff ff",
                "note": "u16 0x0158 then 0xFFFF; flat scanner stops before P002",
            },
            {
                "name": "UI hidden alternate",
                "va": f"0x{UI_HIDDEN_VA:x}",
                "stock": "ef 81 01 01",
                "patch": "58 01 01 01",
                "note": "replaces 0x81EF, preserves visible 0x01EF",
            },
            {
                "name": "ProRes format buffer",
                "va": f"0x{FMT_VA:x}",
                "stock": "0b 00 04 00",
                "patch": "09 00 04 00",
                "note": "fmt=9 ProRes; static and Stage 3a agree",
            },
        ]
        plan["patched_master_hex"] = patched_master.hex()
        plan["patched_descriptor_hex"] = patched_desc.hex()

    plan["ok"] = not failures
    plan["failures"] = failures
    print(json.dumps(plan, indent=2))
    if args.json:
        Path(args.json).parent.mkdir(parents=True, exist_ok=True)
        Path(args.json).write_text(json.dumps(plan, indent=2) + "\n")
    return 0 if not failures else 1


if __name__ == "__main__":
    raise SystemExit(main())

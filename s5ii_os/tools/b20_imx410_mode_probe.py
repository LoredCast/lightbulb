#!/usr/bin/env python3
"""B20 Stride 2: Strictly read-only IMX410 live sensor mode & readout probe.

Uses ONLY Service Mode op 0x75 (DRAM) and op 0x48 (ISP/sensor MMIO). Performs
ZERO writes, ZERO op 0x76, and ZERO op 0x66 execution.

Captures the proven MC8223 FW 3.7 live sensor mode anchors:
  - 0x1_172B_1140..0x1_172B_123F (256 B): live IMX410 timing/state struct
      +0x14 (0x1_172B_1154): INCK kHz (96000)
      +0x34 (0x1_172B_1174): frame period / timing word
      +0x38 (0x1_172B_1178): pixel/line timing word
      +0x4C (0x1_172B_118C): HMAX / line length
      +0xE0 (0x1_172B_1220): active IMX410 mode_ptr (0x1_1EAD_94B0 + idx*0xC0)
  - 0x1_172B_1498..0x1_172B_14A7 (16 B): committed & shadow IMX410 mode_ptr
  - 0x1_172C_1FC0..0x1_172C_200F (80 B): active crop/geometry block
      +0x18 (0x1_172C_1FD8): active IMX410 mode_ptr
      +0x38 (0x1_172C_1FF8): active sensor output width (u32, e.g. 2000)
      +0x3C (0x1_172C_1FFC): active sensor output height (u32, e.g. 1336)
  - 0x1_1609_1ADA (16 B): active_fmt recording format token
  - 0x1_0F81_FB80 (16 B): eep_qual quality mirror
  - 0x1_10C8_9898 (0xE0 B): pq_r2y_main_ctx (+0xD8 active a74 PQ mode bucket)
  - 0x1_10C8_5C68 (0x140 B): corrected pq_pro_b2b ELF sub-struct (+0x34 elf_en, +0x7C..+0x12E)
  - Optional MMIO (--with-mmio, default True): SENTOP, ComboPHY, P2M ch0/1, PWCH ch0..7, PRCH

Usage:
  # Capture current camera mode (strictly read-only):
  python3 b20_imx410_mode_probe.py capture --mode-name stock_6k30 --out /tmp/mode_6k30.json

  # Diff two or more captured modes side by side (100% offline):
  python3 b20_imx410_mode_probe.py diff /tmp/mode_6k30.json /tmp/mode_4k60_apsc.json /tmp/mode_fhd120.json

  # Inspect a single JSON snapshot offline:
  python3 b20_imx410_mode_probe.py inspect /tmp/mode_6k30.json
"""

from __future__ import annotations

import argparse
import hashlib
import json
import struct
import sys
import time
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parents[2]
DEFAULT_IMX_MAP = (
    Path(__file__).resolve().parents[2]
    / "research"
    / "evidence"
    / "b18_offline"
    / "imx410_mode_selector_map.json"
)

SCHEMA = "s5ii-b20-imx410-mode-snapshot-v1"
DIFF_SCHEMA = "s5ii-b20-imx410-mode-diff-v1"

# Identity anchors
MODEL_VA = 0x1_0F93_601C
FW_VA = 0x1_0F93_6008

# Proven IMX410 ROM descriptor table bounds (24 x 0xC0)
IMX410_MODES_BASE_VA = 0x1_1EAD_94B0
IMX410_MODE_STRIDE = 0xC0
IMX410_MODE_COUNT = 24
IMX410_MODES_END_VA = IMX410_MODES_BASE_VA + IMX410_MODE_COUNT * IMX410_MODE_STRIDE

# Proven live DRAM read-only targets (op 0x75)
DRAM_REGIONS: list[tuple[str, int, int]] = [
    ("imx410_timing_bss", 0x1_172B_1140, 0x100),   # +0xE0 = 0x1_172B_1220 active mode_ptr
    ("imx410_commit_ptrs", 0x1_172B_1498, 0x10),   # +0x00 = 0x1_172B_1498, +0x08 = 0x1_172B_14A0
    ("imx410_crop_bss", 0x1_172C_1FC0, 0x50),      # +0x18 = 0x1_172C_1FD8 mode_ptr, +0x38/+0x3C = W/H
    ("active_fmt", 0x1_1609_1ADA, 0x10),
    ("eep_qual", 0x1_0F81_FB80, 0x10),
    ("pq_r2y_main_ctx", 0x1_10C8_9898, 0xE0),      # +0x00 flag, +0x04 tick, +0xD8 active a74 bucket
    ("pq_pro_b2b_elf_ctx", 0x1_10C8_5C68, 0x140),  # +0x34 elf_en, +0x7C..+0x12E ELF NR
]


def mmio_regions() -> list[tuple[str, int, int]]:
    regs = [
        ("sentop", 0x1600_0000, 0x400),
        ("combo_phy", 0x1600_0400, 0x400),
        ("p2m_ch0", 0x1600_6800, 0x100),
        ("p2m_ch1", 0x1600_6900, 0x100),
    ]
    regs.extend((f"pwch_ch{ch}", 0x1600_7000 + ch * 0x100, 0x100) for ch in range(8))
    regs.append(("prch", 0x1600_F500, 0x100))
    return regs


def region_entry(name: str, va: int, data: bytes) -> dict[str, Any]:
    return {
        "name": name,
        "va": va,
        "va_hex": f"0x{va:x}",
        "length": len(data),
        "sha256": hashlib.sha256(data).hexdigest(),
        "bytes": data.hex(),
    }


def load_imx410_catalog(map_path: Path = DEFAULT_IMX_MAP) -> dict[int, dict[str, Any]]:
    """Build mode_index -> metadata dict from b18_offline/imx410_mode_selector_map.json."""
    catalog: dict[int, dict[str, Any]] = {}
    if not map_path.exists():
        return catalog
    raw = json.loads(map_path.read_text(encoding="utf-8"))
    for dm in raw.get("drive_modes", []):
        mi = int(dm["mode_index"])
        ent = catalog.setdefault(
            mi,
            {
                "mode_index": mi,
                "mode_va_hex": f"0x{IMX410_MODES_BASE_VA + mi * IMX410_MODE_STRIDE:09x}",
                "active_w": dm["active_w"],
                "active_h": dm["active_h"],
                "bits": dm["bits"],
                "bin": dm["bin"],
                "f50_line_ticks": dm["f50_line_ticks"],
                "f82_vtotal": dm["f82_vtotal"],
                "dispatch_ids": [],
                "drv_modes": [],
                "stock_wired": True,
            },
        )
        if dm["dispatch_id"] not in ent["dispatch_ids"]:
            ent["dispatch_ids"].append(dm["dispatch_id"])
        ent["drv_modes"].append({"drv_mode": dm["drv_mode"], "fps_x100": dm["fps_raw_u16"]})
    for u in raw.get("unused_imx410_dispatches", []):
        mi = int(u["mode_index"])
        ent = catalog.setdefault(
            mi,
            {
                "mode_index": mi,
                "mode_va_hex": u["mode_va_hex"],
                "active_w": u["active_w"],
                "active_h": u["active_h"],
                "bits": u["bits"],
                "bin": [u["bin_h"], u["bin_v"]],
                "f50_line_ticks": u["f50_line_ticks"],
                "f82_vtotal": u["f82_vtotal"],
                "inferred_max_fps": u.get("inferred_max_fps"),
                "inferred_active_readout_ms": u.get("inferred_active_readout_ms"),
                "dispatch_ids": [],
                "drv_modes": [],
                "stock_wired": False,
            },
        )
        if u["dispatch_id"] not in ent["dispatch_ids"]:
            ent["dispatch_ids"].append(u["dispatch_id"])
    return catalog


def decode_mode_ptr(ptr: int, catalog: dict[int, dict[str, Any]]) -> dict[str, Any]:
    out: dict[str, Any] = {"ptr_hex": f"0x{ptr:09x}", "valid_imx410_mode": False}
    if IMX410_MODES_BASE_VA <= ptr < IMX410_MODES_END_VA:
        rel = ptr - IMX410_MODES_BASE_VA
        if rel % IMX410_MODE_STRIDE == 0:
            mi = rel // IMX410_MODE_STRIDE
            out["valid_imx410_mode"] = True
            out["mode_index"] = mi
            if mi in catalog:
                out["descriptor"] = catalog[mi]
    return out


def decode_snapshot(snap: dict[str, Any], map_path: Path = DEFAULT_IMX_MAP) -> dict[str, Any]:
    """Extract structured sensor mode, geometry, PQ bucket, and ELF status from a snapshot."""
    catalog = load_imx410_catalog(map_path)
    regs = snap.get("regions", {})

    def reg_bytes(name: str) -> bytes | None:
        r = regs.get(name)
        return bytes.fromhex(r["bytes"]) if r and "bytes" in r else None

    ptrs: dict[str, int] = {}
    timing_summary: dict[str, Any] = {}
    tb = reg_bytes("imx410_timing_bss")
    if tb and len(tb) >= 0xE8:
        ptrs["bss_172b1220"] = struct.unpack_from("<Q", tb, 0xE0)[0]
        timing_summary = {
            "inck_khz": struct.unpack_from("<I", tb, 0x14)[0],
            "timing_34": struct.unpack_from("<I", tb, 0x34)[0],
            "timing_38": struct.unpack_from("<I", tb, 0x38)[0],
            "hmax_4c": struct.unpack_from("<I", tb, 0x4C)[0],
        }

    cb = reg_bytes("imx410_commit_ptrs")
    if cb and len(cb) >= 0x10:
        ptrs["bss_172b1498"] = struct.unpack_from("<Q", cb, 0x00)[0]
        ptrs["bss_172b14a0"] = struct.unpack_from("<Q", cb, 0x08)[0]

    crop_summary: dict[str, Any] = {}
    gb = reg_bytes("imx410_crop_bss")
    if gb and len(gb) >= 0x40:
        ptrs["bss_172c1fd8"] = struct.unpack_from("<Q", gb, 0x18)[0]
        crop_summary = {
            "out_w": struct.unpack_from("<I", gb, 0x38)[0],
            "out_h": struct.unpack_from("<I", gb, 0x3C)[0],
        }

    unique_ptrs = sorted(set(ptrs.values()))
    primary_ptr = ptrs.get("bss_172b1220") or (unique_ptrs[0] if unique_ptrs else 0)
    decoded_primary = decode_mode_ptr(primary_ptr, catalog)

    pq_summary: dict[str, Any] = {}
    r2y = reg_bytes("pq_r2y_main_ctx")
    if r2y and len(r2y) >= 0xDC:
        pq_summary["r2y_flag"] = r2y[0]
        pq_summary["r2y_tick_hex"] = f"0x{struct.unpack_from('<I', r2y, 4)[0]:x}"
        pq_summary["a74_bucket"] = struct.unpack_from("<I", r2y, 0xD8)[0]

    b2b = reg_bytes("pq_pro_b2b_elf_ctx")
    if b2b and len(b2b) >= 0x130:
        pq_summary["b2b_elf_en_34_hex"] = f"0x{struct.unpack_from('<I', b2b, 0x34)[0]:08x}"
        pq_summary["b2b_elf_scaled_9e_nonzero"] = sum(
            1 for x in struct.unpack_from("<18H", b2b, 0x9E) if x != 0
        )

    fmt_b = reg_bytes("active_fmt")
    eep_b = reg_bytes("eep_qual")

    return {
        "label": snap.get("label"),
        "mode_ptrs_hex": {k: f"0x{v:09x}" for k, v in ptrs.items()},
        "all_mode_ptrs_agree": len(unique_ptrs) == 1,
        "active_imx410_mode": decoded_primary,
        "timing": timing_summary,
        "crop_geometry": crop_summary,
        "active_fmt_hex": fmt_b.hex() if fmt_b else None,
        "eep_qual_hex": eep_b.hex() if eep_b else None,
        "pq": pq_summary,
    }


def make_mock_snapshot(
    mode_name: str = "mock_mode9",
    mode_index: int = 9,
    crop_w: int = 2000,
    crop_h: int = 1336,
    a74_bucket: int = 16,
    with_mmio: bool = True,
) -> dict[str, Any]:
    """Explicit host-only synthetic snapshot for unit tests."""
    ptr = IMX410_MODES_BASE_VA + mode_index * IMX410_MODE_STRIDE
    regions: dict[str, dict[str, Any]] = {}

    tb = bytearray(0x100)
    struct.pack_into("<I", tb, 0x14, 96000)
    struct.pack_into("<I", tb, 0x34, 33271)
    struct.pack_into("<I", tb, 0x38, 193050)
    struct.pack_into("<I", tb, 0x4C, 3520)
    struct.pack_into("<Q", tb, 0xE0, ptr)
    regions["imx410_timing_bss"] = region_entry("imx410_timing_bss", 0x1_172B_1140, bytes(tb))

    cb = struct.pack("<2Q", ptr, ptr)
    regions["imx410_commit_ptrs"] = region_entry("imx410_commit_ptrs", 0x1_172B_1498, cb)

    gb = bytearray(0x50)
    struct.pack_into("<Q", gb, 0x18, ptr)
    struct.pack_into("<2I", gb, 0x38, crop_w, crop_h)
    regions["imx410_crop_bss"] = region_entry("imx410_crop_bss", 0x1_172C_1FC0, bytes(gb))

    regions["active_fmt"] = region_entry("active_fmt", 0x1_1609_1ADA, bytes(0x10))
    regions["eep_qual"] = region_entry("eep_qual", 0x1_0F81_FB80, bytes(0x10))

    r2y = bytearray(0xE0)
    r2y[0] = 1
    struct.pack_into("<I", r2y, 4, 0x123)
    struct.pack_into("<I", r2y, 0xD8, a74_bucket)
    regions["pq_r2y_main_ctx"] = region_entry("pq_r2y_main_ctx", 0x1_10C8_9898, bytes(r2y))
    regions["pq_pro_b2b_elf_ctx"] = region_entry("pq_pro_b2b_elf_ctx", 0x1_10C8_5C68, bytes(0x140))

    if with_mmio:
        for name, va, length in mmio_regions():
            regions[name] = region_entry(name, va, bytes(length))

    return {
        "schema": SCHEMA,
        "mock": True,
        "label": mode_name,
        "model": "0x157",
        "fw_low16": "0x374",
        "regions": regions,
        "errors": [],
        "note": "HOST-ONLY MOCK. Not a camera measurement.",
    }


def capture_live(args: argparse.Namespace) -> dict[str, Any]:
    if args.mock:
        return make_mock_snapshot(
            mode_name=args.mode_name,
            mode_index=args.mock_mode_index,
            with_mmio=not args.no_mmio,
        )

    sys.path.insert(0, str(REPO_ROOT))
    from s5ii_usb_check import S5IIReadOnly  # noqa: E402
    import s5ii_m5_fbscan as fb  # noqa: E402

    cam = S5IIReadOnly(timeout=args.timeout)
    regions: dict[str, dict[str, Any]] = {}
    errors: list[str] = []
    pace_s = max(0.0, args.pace_ms / 1000.0)
    try:
        model_u16 = struct.unpack("<H", fb.read_bytes75(cam, MODEL_VA, 2))[0]
        fw_low16 = struct.unpack("<I", fb.read_bytes75(cam, FW_VA, 4))[0] & 0xFFFF
        if model_u16 != 0x0157 or fw_low16 != 0x0374:
            raise RuntimeError(f"unexpected body/FW: model=0x{model_u16:04x}, fw_low16=0x{fw_low16:04x}")

        for name, va, length in DRAM_REGIONS:
            try:
                data = fb.read_bytes75(cam, va, length)
                regions[name] = region_entry(name, va, data)
                if pace_s > 0:
                    time.sleep(pace_s)
            except Exception as exc:  # pragma: no cover
                errors.append(f"{name} @ 0x{va:x}: {type(exc).__name__}: {exc}")

        if not args.no_mmio:
            for name, va, length in mmio_regions():
                try:
                    buf = bytearray()
                    for off in range(0, length, 4):
                        buf += fb.read32(cam, va + off).to_bytes(4, "little")
                    regions[name] = region_entry(name, va, bytes(buf))
                except Exception as exc:  # pragma: no cover
                    errors.append(f"{name} @ 0x{va:x}: {type(exc).__name__}: {exc}")
    finally:
        cam.close()

    snap = {
        "schema": SCHEMA,
        "mock": False,
        "label": args.mode_name,
        "model": f"0x{model_u16:x}",
        "fw_low16": f"0x{fw_low16:x}",
        "regions": regions,
        "errors": errors,
        "note": "Read-only op 0x75 + op 0x48 IMX410 sensor mode snapshot.",
    }
    snap["decoded"] = decode_snapshot(snap)
    return snap


def diff_snapshots(snaps: list[dict[str, Any]], map_path: Path = DEFAULT_IMX_MAP) -> dict[str, Any]:
    if len(snaps) < 2:
        raise ValueError("diff requires at least 2 snapshots")
    decoded = [decode_snapshot(s, map_path=map_path) for s in snaps]
    base_regs = snaps[0].get("regions", {})
    mmio_changes: dict[str, list[dict[str, Any]]] = {}
    for s in snaps[1:]:
        lbl = s.get("label", "?")
        changed_regs: list[dict[str, Any]] = []
        for rname, rmeta in s.get("regions", {}).items():
            if rname not in base_regs:
                continue
            if rmeta.get("sha256") != base_regs[rname].get("sha256"):
                b0 = bytes.fromhex(base_regs[rname]["bytes"])
                b1 = bytes.fromhex(rmeta["bytes"])
                word_diffs = []
                for off in range(0, min(len(b0), len(b1)) - 3, 4):
                    w0 = struct.unpack_from("<I", b0, off)[0]
                    w1 = struct.unpack_from("<I", b1, off)[0]
                    if w0 != w1:
                        word_diffs.append({
                            "off_hex": f"0x{off:03x}",
                            "base_hex": f"0x{w0:08x}",
                            "curr_hex": f"0x{w1:08x}",
                        })
                changed_regs.append({
                    "region": rname,
                    "changed_words_count": len(word_diffs),
                    "first_word_diffs": word_diffs[:16],
                })
        mmio_changes[lbl] = changed_regs

    return {
        "schema": DIFF_SCHEMA,
        "base_label": snaps[0].get("label"),
        "modes": decoded,
        "region_diffs_vs_base": mmio_changes,
    }


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_cap = sub.add_parser("capture", help="Read-only capture of live IMX410 sensor mode + MMIO")
    p_cap.add_argument("--mode-name", required=True, help="Label (e.g. stock_6k30, stock_4k60_apsc, stock_fhd120)")
    p_cap.add_argument("--no-mmio", action="store_true", help="Skip SENTOP/ComboPHY/P2M/PWCH MMIO reads (DRAM only)")
    p_cap.add_argument("--pace-ms", type=float, default=5.0)
    p_cap.add_argument("--timeout", type=int, default=8000)
    p_cap.add_argument("--mock", action="store_true", help="Host-only synthetic snapshot")
    p_cap.add_argument("--mock-mode-index", type=int, default=9)
    p_cap.add_argument("--out", type=Path, default=None)

    p_ins = sub.add_parser("inspect", help="Decode a captured JSON snapshot offline")
    p_ins.add_argument("snapshot", type=Path)
    p_ins.add_argument("--imx-map", type=Path, default=DEFAULT_IMX_MAP)

    p_dif = sub.add_parser("diff", help="Diff 2+ captured JSON snapshots offline")
    p_dif.add_argument("snapshots", type=Path, nargs="+")
    p_dif.add_argument("--imx-map", type=Path, default=DEFAULT_IMX_MAP)
    p_dif.add_argument("--out", type=Path, default=None)

    args = ap.parse_args(argv)

    if args.cmd == "capture":
        result = capture_live(args)
        if "decoded" not in result:
            result["decoded"] = decode_snapshot(result)
    elif args.cmd == "inspect":
        snap = json.loads(args.snapshot.read_text(encoding="utf-8"))
        result = decode_snapshot(snap, map_path=args.imx_map)
    elif args.cmd == "diff":
        snaps = [json.loads(p.read_text(encoding="utf-8")) for p in args.snapshots]
        result = diff_snapshots(snaps, map_path=args.imx_map)
    else:
        raise AssertionError(f"Unhandled cmd {args.cmd}")

    text = json.dumps(result, indent=2) + "\n"
    out_path = getattr(args, "out", None)
    if out_path is not None:
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_text(text, encoding="utf-8")
    print(text, end="")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

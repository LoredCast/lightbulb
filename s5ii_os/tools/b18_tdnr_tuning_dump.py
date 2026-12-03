#!/usr/bin/env python3
"""Read-only B18 TDNR / ISP / pq_3dnr tuning capture, offline parser, and diff tool.

Camera mode uses ONLY Service Mode op 0x75 for DRAM and op 0x48 for ISP MMIO
(0x1600_0000..0x16FF_FFFF). It performs ZERO writes, ZERO op 0x76, and ZERO
op 0x66 execution. ``parse-offline`` and ``diff`` are 100% host-only.

Day-1 read-only workflow examples:
  # 1. Capture live ISP MMIO + pq_3dnr ctx + 128 KiB low-DRAM PQ tuning window:
  python3 b18_tdnr_tuning_dump.py capture --label vlog_iso640 --include-low-dram \
      --out /tmp/b18_vlog_iso640.json

  # 2. Capture a second condition (e.g. Standard or NR -5 or ISO 4000):
  python3 b18_tdnr_tuning_dump.py capture --label std_iso640 \
      --out /tmp/b18_std_iso640.json

  # 3. Parse all 30 pq_3dnr 7-ISO curves & verify BLD slope math offline:
  python3 b18_tdnr_tuning_dump.py parse-offline /tmp/b18_vlog_iso640.json \
      --out /tmp/b18_vlog_parsed.json

  # 4. Diff two or more snapshots across TDNR0, LTM, CNR, B2B_ELF, R2Y, pq_3dnr:
  python3 b18_tdnr_tuning_dump.py diff /tmp/b18_std_iso640.json /tmp/b18_vlog_iso640.json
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
DEFAULT_LAYOUT = Path(__file__).resolve().parents[2] / "research" / "evidence" / "b18_offline" / "pq_3dnr_layout.json"

SNAPSHOT_SCHEMA = "s5ii-b18-tdnr-snapshot-v1"
PARSED_SCHEMA = "s5ii-b18-tdnr-parsed-v1"
DIFF_SCHEMA = "s5ii-b18-tdnr-diff-v1"

# Identity anchors (same as b15_video_nr_diff.py)
MODEL_VA = 0x1_0F93_601C
FW_VA = 0x1_0F93_6008

# Proven DRAM targets (op 0x75)
LOW_DRAM_BASE_VA = 0x1_0F87_0000
LOW_DRAM_SIZE = 0x20000  # 128 KiB: 0x1_0F87_0000..0x1_0F88_FFFF
LOW_DRAM_CHUNK = 0x200  # 512 B paced read (op 0x75 is 2 B/request)

PQ_DRV_CTX_BASE_VA = 0x1_10C8_3000
PQ_DRV_CTX_STRIDE = 0x9A00
PQ_PRO_B2B_CTX_OFF = 0x2500     # 0x1_1D22_3764 (+0x100) + 0x1_1D22_89D4 (+0x2400); verified by 0x1_1D23_11FC (-0x2500)
PQ_PRO_B2B_CTX_LEN = 0x10       # header +0x00 flag, +0x04 tick
PQ_PRO_B2B_ELF_OFF = 0x2C68     # 0x1_10C8_5500 + 0x768 (0x1_1D23_1510: add x20, x28, #0x768) = 0x1_10C8_5C68 (+0x34 elf_en, +0x7C..+0x12E scaled ELF)
PQ_PRO_B2B_ELF_LEN = 0x140
PQ_PRO_B2B_PRNG_OFF = 0x2E00    # 0x1_10C8_5500 + 0x900 (0x1_1D23_12A4) = 0x1_10C8_5E00 (+0x20..+0x2C live 128-bit PRNG/LFSR seed, +0x34 zeroed)
PQ_PRO_B2B_PRNG_LEN = 0x50
PQ_R2Y_BIT1_CTX_OFF = 0x6200    # 0x1_1D22_3764 (+0x100) + 0x1_1D22_8A18 (+0x6100)
PQ_R2Y_BIT1_CTX_LEN = 0x40
PQ_3DNR_CTX_OFF = 0x6638        # verified live (TDNR0 mirror)
PQ_3DNR_CTX_LEN = 0xB0
PQ_R2Y_MAIN_CTX_OFF = 0x6898    # 0x1_1D22_38BC -> 0x1_1D24_A7B0 (+0x00 flag, +0x04 tick, +0xD8 active a74 mode)
PQ_R2Y_MAIN_CTX_LEN = 0xE0
PQ_R2Y_HEDGE_LUT_OFF = 0x8000   # 0x1_10C8_9898 + 0xE0 + 0x166C + 0x1C = 0x1_10C8_B000 (+0x53..+0x152 HighEdge Sharpness LUT)
PQ_R2Y_HEDGE_LUT_LEN = 0x160
PQ_R2Y_MEDGE_LUT_OFF = 0x8900   # 0x1_10C8_B000 + 0x900 = 0x1_10C8_B900 (+0x2F..+0x12E MediumEdge Sharpness LUT)
PQ_R2Y_MEDGE_LUT_LEN = 0x140

ISP_REC_ARR_VA = 0x1_1786_FB38
ISP_REC_STRIDE = 0x2D0
ISP_REC_READ_LEN = 0x140  # covers +0x28 nested R2Y, +0x2D TDNR alpha flag, +0x128 TDNRFRM mask

# Proven ISP MMIO windows (op 0x48, 32-bit aligned)
TDNR0_BASE = 0x162C_0000
TDNR_UNIT_STRIDE = 0x1000
LTM_BASE = 0x1624_0000
CNR_BASE = 0x1640_0000
B2B_ELF_BASE = 0x1620_0800
R2Y_BASE = 0x1630_0000
R2Y_PIPE_STRIDE = 0x80000


def is_mmio_va(va: int) -> bool:
    return 0x1600_0000 <= va < 0x1700_0000


def is_dram_va(va: int) -> bool:
    return (0x1_0000_0000 <= va < 0x2_0000_0000) or (0x4_0000_0000 <= va < 0x5_0000_0000)


def region_entry(name: str, va: int, data: bytes) -> dict[str, Any]:
    return {
        "name": name,
        "va": va,
        "va_hex": f"0x{va:x}",
        "length": len(data),
        "sha256": hashlib.sha256(data).hexdigest(),
        "bytes": data.hex(),
    }


def mmio_spec_for_pipe(pipe: int = 0) -> list[tuple[str, int, int]]:
    """Return list of (region_name, mmio_va, byte_length) for a pipe (0 or 1)."""
    tdnr_base = TDNR0_BASE + (pipe & 1) * TDNR_UNIT_STRIDE
    r2y_base = R2Y_BASE + (pipe & 1) * R2Y_PIPE_STRIDE
    b2b_base = B2B_ELF_BASE + (pipe & 1) * 0x8000
    return [
        ("tdnr_ctrl_if", tdnr_base + 0x040, 0x08),        # +0x040 TDNRFRM, +0x044 Input IF
        ("tdnr_core_ctrl", tdnr_base + 0x400, 0x08),      # +0x400 core ctrl
        ("tdnr_mvdet_bld", tdnr_base + 0x468, 0x24),      # +0x468 MVDET, +0x470..+0x478 BLD thr, +0x480..+0x488 BLD alpha
        ("tdnr_wght", tdnr_base + 0x490, 0x8C),           # +0x490..+0x518 BLD tail + IM_3DNR_Set_Wght Ch0/1/2 curves & slopes
        ("tdnr_pmsk", tdnr_base + 0x640, 0x28),           # +0x640..+0x664 IM_3DNR_Set_Pmsk
        ("tdnr_spnr", tdnr_base + 0x6BC, 0x84),           # +0x6BC..+0x73C SPNR
        ("tdnr_alpha", tdnr_base + 0x780, 0x08),          # +0x780..+0x784 ALPHA
        ("tdnr_tail", tdnr_base + 0x7C4, 0x1C),           # +0x7C4..+0x7DC tail ctrl
        ("ltm_hf_strength", LTM_BASE + 0x0A3C, 0x04),     # LTM HF strength
        ("ltm_blend_ctrl", LTM_BASE + 0x0A90, 0x04),      # LTM blend ctrl
        ("ltm_blend_lut", LTM_BASE + 0x0B3C, 0x18),       # LTM blend +0xB3C..+0xB50
        ("cnr_ofl_ctrl", CNR_BASE + 0x2D00, 0x08),        # CNR OFL Y-en bit 0
        ("cnr_otf_ctrl", CNR_BASE + 0x5D00, 0x08),        # CNR OTF Y-en bit 0
        ("b2b_elf", b2b_base, 0x40),                      # B2B ELF block header (+0x1C ctrl)
        ("r2y_ynr", r2y_base + 0x2F00, 0x20),             # IM_R2Y_Ctrl_Ynr (Y spatial NR)
        ("r2y_params", r2y_base + 0x2F88, 0x60),          # IM_R2Y_Ctrl_Edge_NR / HighEdge (matches B15)
        ("r2y_med_edge", r2y_base + 0x3000, 0x60),        # IM_R2Y_Ctrl_MediumEdge (Sharpness mid-band)
        ("r2y_low_edge", r2y_base + 0x3080, 0x60),        # IM_R2Y_Ctrl_LowEdge (Sharpness low-band)
        ("r2y_edge_blend", r2y_base + 0x3200, 0x10),      # IM_R2Y_Ctrl_EdgeBlend
    ]


def compute_bld_alphaval_segment(thr_lo: int, thr_hi: int, dy: int) -> int:
    """Exact ARM64 fixed-point slope quantization verified at pq_3dnr.c 0x1_1D21_77C8..0x1_1D21_7888.

    In ARM64:
      dx = thr_hi - thr_lo
      if dx == 0 or dy <= 0: return 0
      if dx < 0: return 0  (clamped at 0x11d217870: cmp w26, #0; b.le -> 0)
      q = ((dx << 16) + (dy >> 1)) // dy
      q_clamped = min(max(q, 0), 0xFFF000)
      return (q_clamped + 0x800) >> 12
    """
    dx = thr_hi - thr_lo
    if dx <= 0 or dy <= 0:
        return 0
    q = ((dx << 16) + (dy >> 1)) // dy
    if q > 0xFFF000:
        q = 0xFFF000
    return (q + 0x800) >> 12


def compute_bld_alphaval_triad(bld_thr: list[int], bld_y: list[int]) -> list[int]:
    """Compute first 3 bld_alphaval slopes from 4 u8 thresholds and 3 u8 y-points."""
    assert len(bld_thr) == 4 and len(bld_y) == 3
    return [
        compute_bld_alphaval_segment(bld_thr[0], bld_thr[1], bld_y[0]),
        compute_bld_alphaval_segment(bld_thr[1], bld_thr[2], bld_y[1] - bld_y[0]),
        compute_bld_alphaval_segment(bld_thr[2], bld_thr[3], bld_y[2] - bld_y[1]),
    ]


def unpack_tdnr_bld_alphaval_mmio(reg480: int, reg484: int, reg488: int) -> list[int]:
    """Unpack 5 x 12-bit bld_alphaval[0..4] packed across TDNR0 +0x480, +0x484, +0x488.

    Proven bit-packing from IM_3DNR_Set_Bld (16-bit halfword lanes, 12-bit masked):
      +0x480: [11:0] = alpha[0], [27:16] = alpha[1]
      +0x484: [11:0] = alpha[2], [27:16] = alpha[3]
      +0x488: [11:0] = alpha[4]
    """
    return [
        reg480 & 0xFFF,
        (reg480 >> 16) & 0xFFF,
        reg484 & 0xFFF,
        (reg484 >> 16) & 0xFFF,
        reg488 & 0xFFF,
    ]


def make_mock_snapshot(
    label: str = "mock-vlog-iso640",
    setting_name: str = "profile",
    setting_value: str = "vlog",
    pipe: int = 0,
    include_low_dram: bool = True,
    alpha_scale: int = 1,
) -> dict[str, Any]:
    """Explicit host-only synthetic snapshot; never emitted unless --mock is passed."""
    regions: dict[str, dict[str, Any]] = {}

    # Build synthetic TDNR MMIO
    tdnr_base = TDNR0_BASE + (pipe & 1) * TDNR_UNIT_STRIDE
    r2y_base = R2Y_BASE + (pipe & 1) * R2Y_PIPE_STRIDE
    b2b_base = B2B_ELF_BASE + (pipe & 1) * 0x8000

    # Synthetic bld_thr and bld_y consistent with 0x1_1D21_77C8 formula
    bld_thr = [16, 48, 96, 160]
    bld_y = [8 * alpha_scale, 24 * alpha_scale, 56 * alpha_scale]
    alphas = compute_bld_alphaval_triad(bld_thr, bld_y) + [0x100 * alpha_scale, 0x080 * alpha_scale]
    reg480 = (alphas[0] & 0xFFF) | ((alphas[1] & 0xFFF) << 16)
    reg484 = (alphas[2] & 0xFFF) | ((alphas[3] & 0xFFF) << 16)
    reg488 = alphas[4] & 0xFFF

    mvdet_bld = bytearray(0x24)
    struct.pack_into("<I", mvdet_bld, 0x00, 0x0000_0101)  # +0x468 MVDET
    struct.pack_into("<4B", mvdet_bld, 0x08, *bld_thr)    # +0x470 BLD thr
    struct.pack_into("<3I", mvdet_bld, 0x18, reg480, reg484, reg488)  # +0x480..+0x488

    regions["tdnr_ctrl_if"] = region_entry(
        "tdnr_ctrl_if", tdnr_base + 0x040, struct.pack("<2I", 0x0000_0100, 0x0000_0001)
    )
    regions["tdnr_core_ctrl"] = region_entry("tdnr_core_ctrl", tdnr_base + 0x400, bytes(8))
    regions["tdnr_mvdet_bld"] = region_entry("tdnr_mvdet_bld", tdnr_base + 0x468, bytes(mvdet_bld))
    wght_mmio = bytearray(0x8C)
    # Populate synthetic Ch0/Ch1/Ch2 IM_3DNR_Set_Wght points at +0x4B0/+0x4C0/+0x4D0 (off 0x20/0x30/0x40)
    w_pts = [0x400 * alpha_scale, 0x140 * alpha_scale, 0x100 * alpha_scale, 0x500 * alpha_scale, 0x500 * alpha_scale]
    for ch_off in (0x20, 0x30, 0x40):
        struct.pack_into("<5H", wght_mmio, ch_off, *(p & 0x7FF for p in w_pts))
    regions["tdnr_wght"] = region_entry("tdnr_wght", tdnr_base + 0x490, bytes(wght_mmio))
    regions["tdnr_pmsk"] = region_entry("tdnr_pmsk", tdnr_base + 0x640, bytes(0x28))
    regions["tdnr_spnr"] = region_entry("tdnr_spnr", tdnr_base + 0x6BC, bytes(0x84))
    regions["tdnr_alpha"] = region_entry(
        "tdnr_alpha", tdnr_base + 0x780, struct.pack("<2I", 0x0000_0010 * alpha_scale, 0)
    )
    regions["tdnr_tail"] = region_entry("tdnr_tail", tdnr_base + 0x7C4, bytes(0x1C))
    regions["ltm_hf_strength"] = region_entry(
        "ltm_hf_strength", LTM_BASE + 0x0A3C, struct.pack("<I", 0x40 * alpha_scale)
    )
    regions["ltm_blend_ctrl"] = region_entry("ltm_blend_ctrl", LTM_BASE + 0x0A90, struct.pack("<I", 1))
    regions["ltm_blend_lut"] = region_entry("ltm_blend_lut", LTM_BASE + 0x0B3C, bytes(0x18))
    regions["cnr_ofl_ctrl"] = region_entry("cnr_ofl_ctrl", CNR_BASE + 0x2D00, struct.pack("<2I", 1, 0))
    regions["cnr_otf_ctrl"] = region_entry("cnr_otf_ctrl", CNR_BASE + 0x5D00, struct.pack("<2I", 1, 0))
    regions["b2b_elf"] = region_entry("b2b_elf", b2b_base, bytes(0x40))
    regions["r2y_ynr"] = region_entry("r2y_ynr", r2y_base + 0x2F00, bytes(0x20))
    regions["r2y_params"] = region_entry("r2y_params", r2y_base + 0x2F88, bytes(0x60))
    regions["r2y_med_edge"] = region_entry("r2y_med_edge", r2y_base + 0x3000, bytes(0x60))
    regions["r2y_low_edge"] = region_entry("r2y_low_edge", r2y_base + 0x3080, bytes(0x60))
    regions["r2y_edge_blend"] = region_entry("r2y_edge_blend", r2y_base + 0x3200, bytes(0x10))

    # Synthetic live pq_pro_b2b (+0x2500 hdr, +0x2E00 ELF), pq_r2y (+0x6200, +0x6898, +0x8000, +0x8900), and pq_3dnr (+0x6638)
    slot_base = PQ_DRV_CTX_BASE_VA + (pipe & 1) * PQ_DRV_CTX_STRIDE
    regions["pq_pro_b2b_live_ctx"] = region_entry(
        "pq_pro_b2b_live_ctx", slot_base + PQ_PRO_B2B_CTX_OFF, bytes(PQ_PRO_B2B_CTX_LEN)
    )
    regions["pq_pro_b2b_elf_ctx"] = region_entry(
        "pq_pro_b2b_elf_ctx", slot_base + PQ_PRO_B2B_ELF_OFF, bytes(PQ_PRO_B2B_ELF_LEN)
    )
    regions["pq_pro_b2b_prng_ctx"] = region_entry(
        "pq_pro_b2b_prng_ctx", slot_base + PQ_PRO_B2B_PRNG_OFF, bytes(PQ_PRO_B2B_PRNG_LEN)
    )
    regions["pq_r2y_bit1_ctx"] = region_entry(
        "pq_r2y_bit1_ctx", slot_base + PQ_R2Y_BIT1_CTX_OFF, bytes(PQ_R2Y_BIT1_CTX_LEN)
    )
    regions["pq_r2y_main_ctx"] = region_entry(
        "pq_r2y_main_ctx", slot_base + PQ_R2Y_MAIN_CTX_OFF, bytes(PQ_R2Y_MAIN_CTX_LEN)
    )
    regions["pq_r2y_hedge_lut_ctx"] = region_entry(
        "pq_r2y_hedge_lut_ctx", slot_base + PQ_R2Y_HEDGE_LUT_OFF, bytes(PQ_R2Y_HEDGE_LUT_LEN)
    )
    regions["pq_r2y_medge_lut_ctx"] = region_entry(
        "pq_r2y_medge_lut_ctx", slot_base + PQ_R2Y_MEDGE_LUT_OFF, bytes(PQ_R2Y_MEDGE_LUT_LEN)
    )
    pq_ctx = bytearray(PQ_3DNR_CTX_LEN)
    pq_ctx[0x36] = 1
    pq_ctx[0x3E:0x42] = bytes(bld_thr)
    struct.pack_into("<5H", pq_ctx, 0x44, *alphas)
    pq_ctx[0x4F:0x52] = bytes(bld_y)
    pq_va = slot_base + PQ_3DNR_CTX_OFF
    regions["pq_3dnr_live_ctx"] = region_entry("pq_3dnr_live_ctx", pq_va, bytes(pq_ctx))

    # Synthetic shared ISP pipe record at 0x1_1786_FB38 + pipe*0x2D0
    isp_rec = bytearray(ISP_REC_READ_LEN)
    isp_rec[0x2D] = 1
    struct.pack_into("<I", isp_rec, 0x128, 0x1)
    regions["shared_isp_record"] = region_entry(
        "shared_isp_record", ISP_REC_ARR_VA + pipe * ISP_REC_STRIDE, bytes(isp_rec)
    )

    if include_low_dram:
        low = bytearray(LOW_DRAM_SIZE)
        # Populate the 4 known scalar BLD blocks
        for idx_b, off in enumerate((0x10B4E, 0x10BE4, 0x10CAC, 0x10CDE)):
            struct.pack_into("<H", low, off, 1 + idx_b)
            low[off + 2 : off + 6] = bytes(bld_thr)
            low[off + 6 : off + 9] = bytes(bld_y)
        # Populate ISO breakpoints & synthetic curve data if layout exists
        if DEFAULT_LAYOUT.exists():
            layout = json.loads(DEFAULT_LAYOUT.read_text())
            iso_steps = [100, 200, 400, 800, 1600, 3200, 6400]
            for ti, tbl in enumerate(layout.get("curve_tables", [])):
                n_u16 = tbl["payload_u16_count"]
                for si, ent in enumerate(tbl["entries"]):
                    ioff = ent["iso_bp_off"]
                    doff = ent["data_off"]
                    struct.pack_into("<h", low, ioff, iso_steps[si])
                    vals = [(ti * 10 + si * 2 + k) * alpha_scale & 0xFFFF for k in range(n_u16)]
                    struct.pack_into(f"<{n_u16}H", low, doff, *vals)
        regions["low_dram_pq_window"] = region_entry("low_dram_pq_window", LOW_DRAM_BASE_VA, bytes(low))

    return {
        "schema": SNAPSHOT_SCHEMA,
        "mock": True,
        "label": label,
        "setting": {"name": setting_name, "value": setting_value},
        "model": "0x157",
        "fw_low16": "0x374",
        "pipe": pipe,
        "regions": regions,
        "errors": [],
        "note": "HOST-ONLY MOCK. Not a camera measurement.",
    }


def capture_snapshot(args: argparse.Namespace) -> dict[str, Any]:
    if args.mock:
        return make_mock_snapshot(
            label=args.label or f"mock-{args.setting_name}-{args.setting_value}",
            setting_name=args.setting_name,
            setting_value=args.setting_value,
            pipe=args.pipe,
            include_low_dram=args.include_low_dram,
            alpha_scale=args.mock_alpha_scale,
        )

    # Delay camera imports so host-only tests and offline parser never require pyusb.
    sys.path.insert(0, str(REPO_ROOT))
    from s5ii_usb_check import S5IIReadOnly  # noqa: E402
    import s5ii_m5_fbscan as fb  # noqa: E402

    cam = S5IIReadOnly(timeout=args.timeout)
    errors: list[str] = []
    regions: dict[str, dict[str, Any]] = {}

    def read_region(name: str, va: int, length: int) -> None:
        try:
            if is_mmio_va(va):
                buf = bytearray()
                for off in range(0, length, 4):
                    buf += fb.read32(cam, va + off).to_bytes(4, "little")
                regions[name] = region_entry(name, va, bytes(buf))
            elif is_dram_va(va):
                buf = bytearray()
                pos = 0
                while pos < length:
                    chunk_len = min(args.low_dram_chunk, length - pos)
                    buf += fb.read_bytes75(cam, va + pos, chunk_len)
                    pos += chunk_len
                    if args.pace_ms:
                        time.sleep(args.pace_ms / 1000.0)
                regions[name] = region_entry(name, va, bytes(buf))
            else:
                errors.append(f"{name}: unsupported VA space 0x{va:x}")
        except Exception as exc:  # pragma: no cover - hardware error path
            errors.append(f"{name} @ 0x{va:x} ({length}B): {exc}")

    try:
        model_u16 = int.from_bytes(fb.read_bytes75(cam, MODEL_VA, 2), "little")
        fw_u32 = int.from_bytes(fb.read_bytes75(cam, FW_VA, 4), "little")

        for name, va, length in mmio_spec_for_pipe(args.pipe):
            read_region(name, va, length)

        slot_base = PQ_DRV_CTX_BASE_VA + (args.pipe & 1) * PQ_DRV_CTX_STRIDE
        read_region("pq_pro_b2b_live_ctx", slot_base + PQ_PRO_B2B_CTX_OFF, PQ_PRO_B2B_CTX_LEN)
        read_region("pq_pro_b2b_elf_ctx", slot_base + PQ_PRO_B2B_ELF_OFF, PQ_PRO_B2B_ELF_LEN)
        read_region("pq_pro_b2b_prng_ctx", slot_base + PQ_PRO_B2B_PRNG_OFF, PQ_PRO_B2B_PRNG_LEN)
        read_region("pq_r2y_bit1_ctx", slot_base + PQ_R2Y_BIT1_CTX_OFF, PQ_R2Y_BIT1_CTX_LEN)
        read_region("pq_3dnr_live_ctx", slot_base + PQ_3DNR_CTX_OFF, PQ_3DNR_CTX_LEN)
        read_region("pq_r2y_main_ctx", slot_base + PQ_R2Y_MAIN_CTX_OFF, PQ_R2Y_MAIN_CTX_LEN)
        read_region("pq_r2y_hedge_lut_ctx", slot_base + PQ_R2Y_HEDGE_LUT_OFF, PQ_R2Y_HEDGE_LUT_LEN)
        read_region("pq_r2y_medge_lut_ctx", slot_base + PQ_R2Y_MEDGE_LUT_OFF, PQ_R2Y_MEDGE_LUT_LEN)

        rec_va = ISP_REC_ARR_VA + args.pipe * ISP_REC_STRIDE
        read_region("shared_isp_record", rec_va, ISP_REC_READ_LEN)

        if args.include_low_dram:
            read_region("low_dram_pq_window", LOW_DRAM_BASE_VA, LOW_DRAM_SIZE)
    finally:
        cam.close()

    return {
        "schema": SNAPSHOT_SCHEMA,
        "mock": False,
        "label": args.label or f"{args.setting_name}-{args.setting_value}",
        "setting": {"name": args.setting_name, "value": args.setting_value},
        "model": f"0x{model_u16:x}",
        "fw_low16": f"0x{fw_u32 & 0xFFFF:x}",
        "pipe": args.pipe,
        "regions": regions,
        "errors": errors,
    }


def parse_low_dram_buffer(low_dram: bytes, layout: dict[str, Any]) -> dict[str, Any]:
    """Decode all 30 pq_3dnr 7-ISO curves and 4 scalar BLD headers from a 128 KiB buffer."""
    if len(low_dram) < LOW_DRAM_SIZE:
        raise ValueError(f"Expected at least {LOW_DRAM_SIZE} bytes for low-DRAM window, got {len(low_dram)}")

    decoded_scalars = []
    for blk in layout.get("scalar_bld_blocks", []):
        off = blk["window_off"]
        hdr_u16 = struct.unpack_from("<H", low_dram, off)[0]
        bld_thr = list(low_dram[off + 2 : off + 6])
        bld_y = list(low_dram[off + 6 : off + 9])
        pred_alpha = compute_bld_alphaval_triad(bld_thr, bld_y)
        decoded_scalars.append({
            "lowdram_va_hex": blk["lowdram_va_hex"],
            "window_off_hex": f"0x{off:x}",
            "hdr_u16": hdr_u16,
            "bld_thr": bld_thr,
            "bld_y": bld_y,
            "predicted_bld_alphaval_0_2": pred_alpha,
        })

    decoded_curves = []
    for tbl in layout.get("curve_tables", []):
        n_u16 = tbl["payload_u16_count"]
        steps = []
        for ent in tbl["entries"]:
            ioff = ent["iso_bp_off"]
            doff = ent["data_off"]
            iso_bp = struct.unpack_from("<h", low_dram, ioff)[0]
            vals = list(struct.unpack_from(f"<{n_u16}H", low_dram, doff))
            steps.append({
                "iso_step_index": ent["iso_step_index"],
                "iso_bp_s16": iso_bp,
                "data_va_hex": ent["data_va_hex"],
                "u16_values": vals,
            })
        decoded_curves.append({
            "table_va_hex": tbl["table_va_hex"],
            "kind": tbl["kind"],
            "record_stride_bytes": tbl["record_stride_bytes"],
            "steps": steps,
        })

    # Decode full 21-entry {u8 denom_lo, u8 numer_hi} scale tables at 0x1_0F88_3E00..0x1_0F88_3EA7
    def decode_scale_table(off: int) -> list[dict[str, Any]]:
        vals = struct.unpack_from("<21H", low_dram, off)
        rows = []
        for idx_s, raw_u16 in enumerate(vals):
            lo = raw_u16 & 0xFF
            hi = (raw_u16 >> 8) & 0xFF
            ratio = round(hi / lo, 6) if lo else None
            rows.append({"idx": idx_s, "raw_hex": f"0x{raw_u16:04x}", "numer_hi": hi, "denom_lo": lo, "ratio": ratio})
        return rows

    return {
        "low_dram_sha256": hashlib.sha256(low_dram[:LOW_DRAM_SIZE]).hexdigest(),
        "scalar_bld_blocks": decoded_scalars,
        "curve_table_count": len(decoded_curves),
        "curve_tables": decoded_curves,
        "b2b_scale_table_a_0x13e00": decode_scale_table(0x13E00),
        "tdnr_scale_table_0_0x13e2a": decode_scale_table(0x13E2A),
        "b2b_scale_table_b_0x13e54": decode_scale_table(0x13E54),
        "tdnr_scale_table_1_movie_0x13e7e": decode_scale_table(0x13E7E),
        "r2y_sharp_scale_still_0x17ba8": decode_scale_table(0x17BA8),
        "r2y_sharp_scale_movie_0x17bd2": decode_scale_table(0x17BD2),
    }


def parse_snapshot_offline(snapshot: dict[str, Any], layout: dict[str, Any]) -> dict[str, Any]:
    """Parse live TDNR MMIO, pq_3dnr ctx, shared ISP record, and optional 128 KiB low-DRAM."""
    regions = snapshot.get("regions", {})
    out: dict[str, Any] = {
        "schema": PARSED_SCHEMA,
        "mock": bool(snapshot.get("mock", False)),
        "label": snapshot.get("label"),
        "setting": snapshot.get("setting"),
        "pipe": snapshot.get("pipe", 0),
    }

    # Decode TDNR MMIO
    tdnr_summary: dict[str, Any] = {}
    if "tdnr_ctrl_if" in regions:
        b = bytes.fromhex(regions["tdnr_ctrl_if"]["bytes"])
        r40, r44 = struct.unpack_from("<2I", b, 0)
        tdnr_summary["tdnrfrm_reg_hex"] = f"0x{r40:08x}"
        tdnr_summary["tdnrfrm_en_bit8"] = bool((r40 >> 8) & 1)
        tdnr_summary["input_if_hex"] = f"0x{r44:08x}"

    if "tdnr_mvdet_bld" in regions:
        b = bytes.fromhex(regions["tdnr_mvdet_bld"]["bytes"])
        mvdet = struct.unpack_from("<I", b, 0x00)[0]
        r470, r474, r478 = struct.unpack_from("<3I", b, 0x08)
        r480, r484, r488 = struct.unpack_from("<3I", b, 0x18)
        tdnr_summary["mvdet_hex"] = f"0x{mvdet:08x}"
        tdnr_summary["bld_thr_regs_hex"] = [f"0x{r470:08x}", f"0x{r474:08x}", f"0x{r478:08x}"]
        tdnr_summary["bld_alphaval_5x12b"] = unpack_tdnr_bld_alphaval_mmio(r480, r484, r488)

    if "tdnr_wght" in regions:
        b = bytes.fromhex(regions["tdnr_wght"]["bytes"])
        tdnr_summary["bld_tail_490_hex"] = f"0x{struct.unpack_from('<I', b, 0x00)[0]:08x}"
        tdnr_summary["wght_ch0_pts_4b0"] = list(struct.unpack_from("<5H", b, 0x20))
        tdnr_summary["wght_ch1_pts_4c0"] = list(struct.unpack_from("<5H", b, 0x30))
        tdnr_summary["wght_ch2_pts_4d0"] = list(struct.unpack_from("<5H", b, 0x40))

    if "tdnr_alpha" in regions:
        b = bytes.fromhex(regions["tdnr_alpha"]["bytes"])
        r780, r784 = struct.unpack_from("<2I", b, 0)
        tdnr_summary["alpha_780_hex"] = f"0x{r780:08x}"
        tdnr_summary["alpha_784_hex"] = f"0x{r784:08x}"

    if "cnr_ofl_ctrl" in regions and "cnr_otf_ctrl" in regions:
        ofl = struct.unpack_from("<I", bytes.fromhex(regions["cnr_ofl_ctrl"]["bytes"]), 0)[0]
        otf = struct.unpack_from("<I", bytes.fromhex(regions["cnr_otf_ctrl"]["bytes"]), 0)[0]
        tdnr_summary["cnr_ofl_y_en"] = bool(ofl & 1)
        tdnr_summary["cnr_otf_y_en"] = bool(otf & 1)

    out["mmio_decoded"] = tdnr_summary

    # Decode live pq_3dnr ctx (0x1_10C8_9638)
    if "pq_3dnr_live_ctx" in regions:
        ctx = bytes.fromhex(regions["pq_3dnr_live_ctx"]["bytes"])
        bld_thr = list(ctx[0x3E:0x42])
        bld_y = list(ctx[0x4F:0x52])
        live_alphas = list(struct.unpack_from("<5H", ctx, 0x44))
        pred_alphas = compute_bld_alphaval_triad(bld_thr, bld_y)
        out["pq_3dnr_live_ctx_decoded"] = {
            "pq_drv_update_counter_0x04": struct.unpack_from("<I", ctx, 0x04)[0],
            "hdr_byte_0x36": ctx[0x36],
            "bld_thr_0x3e_0x41": bld_thr,
            "bld_y_0x4f_0x51": bld_y,
            "bld_tail_iso_param_0x52": ctx[0x52],
            "live_bld_alphaval_0x44_0x4d": live_alphas,
            "predicted_bld_alphaval_0_2": pred_alphas,
            "formula_matches_live_0_2": (live_alphas[:3] == pred_alphas),
            "wght_ch0_pts_0x5e_0x66": list(struct.unpack_from("<5H", ctx, 0x5E)),
            "wght_ch1_pts_0x68_0x70": list(struct.unpack_from("<5H", ctx, 0x68)),
            "wght_ch2_pts_0x72_0x7a": list(struct.unpack_from("<5H", ctx, 0x72)),
            "wght_ch0_slopes_0x7c_0x80": list(struct.unpack_from("<3H", ctx, 0x7C)),
        }

    # Decode shared ISP record
    if "shared_isp_record" in regions:
        rec = bytes.fromhex(regions["shared_isp_record"]["bytes"])
        out["shared_isp_record_decoded"] = {
            "tdnr_alpha_flag_0x2d": rec[0x2D],
            "tdnr_frame_enable_mask_0x128_hex": f"0x{struct.unpack_from('<I', rec, 0x128)[0]:08x}",
        }

    # Decode optional 128 KiB low-DRAM window
    if "low_dram_pq_window" in regions:
        low_bytes = bytes.fromhex(regions["low_dram_pq_window"]["bytes"])
        out["low_dram_decoded"] = parse_low_dram_buffer(low_bytes, layout)

    return out


def diff_snapshots(snapshots: list[dict[str, Any]]) -> dict[str, Any]:
    """Compare 2+ B18 snapshots across every captured MMIO and DRAM region."""
    if len(snapshots) < 2:
        raise ValueError("diff requires at least 2 snapshots")

    common_names = sorted(set.intersection(*(set(s.get("regions", {}).keys()) for s in snapshots)))
    region_diffs: dict[str, Any] = {}

    for name in common_names:
        blobs = [bytes.fromhex(s["regions"][name]["bytes"]) for s in snapshots]
        min_len = min(len(b) for b in blobs)
        changed_bytes = []
        for off in range(min_len):
            vals = [b[off] for b in blobs]
            if len(set(vals)) > 1:
                changed_bytes.append({"offset": off, "offset_hex": f"0x{off:x}", "values": vals})

        changed_u32 = []
        for off in range(0, min_len - (min_len % 4), 4):
            vals = [struct.unpack_from("<I", b, off)[0] for b in blobs]
            if len(set(vals)) > 1:
                inc = all(vals[i] <= vals[i + 1] for i in range(len(vals) - 1))
                dec = all(vals[i] >= vals[i + 1] for i in range(len(vals) - 1))
                changed_u32.append({
                    "offset": off,
                    "offset_hex": f"0x{off:x}",
                    "values": vals,
                    "values_hex": [f"0x{v:08x}" for v in vals],
                    "monotonic": inc or dec,
                })

        region_diffs[name] = {
            "va_hex": snapshots[0]["regions"][name]["va_hex"],
            "length": min_len,
            "changed": bool(changed_bytes),
            "changed_byte_count": len(changed_bytes),
            "changed_u32le_count": len(changed_u32),
            "changed_u32le": changed_u32[:64],
            "changed_bytes_sample": changed_bytes[:64],
        }

    return {
        "schema": DIFF_SCHEMA,
        "mock": any(bool(s.get("mock", False)) for s in snapshots),
        "labels": [s.get("label") for s in snapshots],
        "settings": [s.get("setting") for s in snapshots],
        "regions": region_diffs,
    }


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Read-only B18 TDNR/ISP/pq_3dnr dumper, offline parser, and diff.")
    sub = ap.add_subparsers(dest="cmd", required=True)

    cap = sub.add_parser("capture", help="Capture read-only MMIO + DRAM snapshot (or --mock).")
    cap.add_argument("--label", default=None)
    cap.add_argument("--setting-name", default="profile")
    cap.add_argument("--setting-value", default="vlog")
    cap.add_argument("--pipe", type=int, default=0, choices=(0, 1))
    cap.add_argument("--include-low-dram", action="store_true", help="Also read 128 KiB 0x1_0F87_0000..0x1_0F88_FFFF via op 0x75")
    cap.add_argument("--low-dram-chunk", type=lambda s: int(s, 0), default=LOW_DRAM_CHUNK,
                     help="DRAM read chunk in bytes; default 512 (paced to avoid op-0x75 bursts)")
    cap.add_argument("--pace-ms", type=float, default=5.0,
                     help="sleep between DRAM chunks in ms; default 5.0")
    cap.add_argument("--timeout", type=int, default=5000)
    cap.add_argument("--mock", action="store_true", help="Emit explicit host-only synthetic mock snapshot")
    cap.add_argument("--mock-alpha-scale", type=int, default=1)
    cap.add_argument("--out", type=Path, required=True)

    prs = sub.add_parser("parse-offline", help="Parse a captured snapshot JSON or raw 128 KiB low-DRAM binary offline.")
    prs.add_argument("input", type=Path, help="Snapshot JSON (or raw 128 KiB .bin with --raw-low-dram)")
    prs.add_argument("--raw-low-dram", action="store_true", help="Treat input as raw 128 KiB binary starting at 0x1_0F87_0000")
    prs.add_argument("--layout", type=Path, default=DEFAULT_LAYOUT)
    prs.add_argument("--out", type=Path, default=None)

    dif = sub.add_parser("diff", help="Diff two or more B18 snapshot JSON files offline.")
    dif.add_argument("snapshots", nargs="+", type=Path)
    dif.add_argument("--out", type=Path, default=None)

    args = ap.parse_args(argv)

    if args.cmd == "capture":
        result = capture_snapshot(args)
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_text(json.dumps(result, indent=2) + "\n")
        print(f"Wrote {args.out} (mock={result['mock']}, regions={len(result['regions'])}, errors={len(result['errors'])})")
        return 0 if not result["errors"] else 1

    if args.cmd == "parse-offline":
        layout = json.loads(args.layout.read_text())
        if args.raw_low_dram:
            result = {
                "schema": PARSED_SCHEMA,
                "mock": False,
                "low_dram_decoded": parse_low_dram_buffer(args.input.read_bytes(), layout),
            }
        else:
            snap = json.loads(args.input.read_text())
            result = parse_snapshot_offline(snap, layout)
        txt = json.dumps(result, indent=2) + "\n"
        if args.out:
            args.out.parent.mkdir(parents=True, exist_ok=True)
            args.out.write_text(txt)
            print(f"Wrote parsed output to {args.out}")
        else:
            print(txt)
        return 0

    if args.cmd == "diff":
        snaps = [json.loads(p.read_text()) for p in args.snapshots]
        result = diff_snapshots(snaps)
        txt = json.dumps(result, indent=2) + "\n"
        if args.out:
            args.out.parent.mkdir(parents=True, exist_ok=True)
            args.out.write_text(txt)
            print(f"Wrote diff to {args.out}")
        else:
            print(txt)
        return 0

    return 2


if __name__ == "__main__":
    raise SystemExit(main())

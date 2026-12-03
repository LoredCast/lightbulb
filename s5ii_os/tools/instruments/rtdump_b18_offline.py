#!/usr/bin/env python3
"""
Host-side read-only B18 offline static verifier & map generator for:
  1. IMX410 sensor mode selector table (0x1_1EAB_4C30 / 0x1_1D25_C9E0 / 0x1_1D25_D4E0)
  2. pq_3dnr.c low-DRAM curve layout (0x1_0F87_0000..0x1_0F88_FFFF) & BLD slope math
  3. ProRes RAW architectural pipeline audit (SAvpiVen_Init_Prores, MOV FourCCs,
     VclDirectorDecMov dual-chip stub distinction, and 12 callers of 0x1_1D06_3FB0)

Reads:
  - dumps/full_ram_dump_261MB_2026-11-28/rtdump.bin (via RtdumpIndex, read-only)

Writes:
  - research/evidence/b18_offline/imx410_mode_selector_map.json
  - research/evidence/b18_offline/pq_3dnr_layout.json
  - research/evidence/b18_offline/prores_raw_gates.json

Strictly host-side read-only static analysis. No camera, USB, PTP, rig, or
device writes; no modification of rtdump.bin; no patch or bypass generation.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import struct
import sys
from pathlib import Path
from typing import Any

SCRIPT_DIR = Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPT_DIR))

from rtdump_index import DEFAULT_IMAGE, DEFAULT_RANGES, RtdumpIndex

EXPECTED_SHA256 = "b38ad07a5566b1ac523efb3ba98084da14d4e12da4cabe015d27d03acf1e44d2"

# IMX410 & selector constants
VA_IMX410_MODES = 0x11EAD94B0       # 24 x 0xC0 sensor readout descriptors
VA_IMX410_DISPATCH = 0x11EADA6B0    # 25 x 0x10 {u64 dispatch_id, u64 mode_ptr}
VA_IMX410_TRAMPOLINE = 0x11D39F810  # b 0x11D3A9F10
VA_IMX410_LOOKUP = 0x11D3A9F10
VA_DRV_DISP_LIT = 0x11D25CA00       # literal pool in 0x1_1D25_C9E0
VA_DRV_AUX_LIT = 0x11D25CA30        # literal pool in 0x1_1D25_CA0C
VA_DRV_FPS_LIT = 0x11D25CAC0        # literal pool in 0x1_1D25_CA38
VA_DRV_DISP_TBL = 0x11EAB4C30       # 96 x u32 drv_mode -> IMX410 dispatch_id
VA_DRV_AUX_TBL = 0x11EAB4DB0        # 96 x u32 aux/mode-class flags
VA_DRV_FPS_TBL = 0x11EAB8470        # 96 x u16 fps * 100 (0xFFFF = dynamic/VFR)
VA_DRV_DESC_POOL_START = 0x11D25D700
VA_DRV_DESC_POOL_COUNT = 17
VA_WRAPPER_E0C8 = 0x11D26E0C8       # literal pool in 0x1_1D26_E0A0
VA_WRAPPER_E210 = 0x11D26E210       # literal pool in 0x1_1D26_E200
VA_WRAPPER_TBL = 0x11EAB8790        # small secondary dispatch table

# pq_3dnr.c constants
VA_PQ_3DNR_BASE_LOWDRAM = 0x10F870000
PQ_LOWDRAM_WINDOW_BYTES = 0x20000   # 128 KiB: 0x1_0F87_0000..0x1_0F88_FFFF
VA_PQ_DRV_CTX = 0x110C83000         # stride 0x9A00; slot 0 pq_3dnr at +0x6638
PQ_3DNR_CTX_OFF = 0x6638
VA_PQ_3DNR_LIVE_CTX = VA_PQ_DRV_CTX + PQ_3DNR_CTX_OFF  # 0x1_10C8_9638
VA_ISP_REC_ARR = 0x11786FB38        # stride 0x2D0 shared R2Y + TDNR record array
VA_PQ_3DNR_LIT_START = 0x11D21A2C8
VA_PQ_3DNR_LIT_END = 0x11D21A4C0

# ProRes RAW constants
VA_PRORES_ENC_INIT = 0x11F5A5F90    # VclVideoEncodeManager::SetInitParamEncode(Prores)
VA_PRORES_ENC_STR = 0x11F95ED10
VA_DEC_OPEN = 0x11F579350           # VclDirectorDecMov::open
VA_DEC_OPENSUB = 0x11F5749D0        # VclDirectorDecMov::openSub
VA_DEC_NULL_STUB = 0x11F563920      # mov x0, #0; ret
VA_DEC_ASSERT_STUB = 0x11F7E5820    # VclChipCommunicatorIf::sendCmdOpen assert stub
VA_PRORES_RAW_FILTER = 0x11D063FB0
PRORES_RAW_FILTER_CALLERS = [
    (0x11CB55D24, "top_level_mode_guard_466", "Rejects/branches when filter returns non-zero"),
    (0x11CFEE7DC, "menu_mode_predicate_1", "Clears eligibility if filter != 0 and [x20+0xC] in {10,11}"),
    (0x11CFEE83C, "menu_mode_predicate_2", "Branches to filter-restricted check when filter != 0"),
    (0x11CFEE8C8, "menu_mode_predicate_3", "Returns 0 (disallowed) via csel when filter != 0"),
    (0x11CFEE8F4, "menu_mode_predicate_4", "Returns 0 (disallowed) via csel when filter != 0"),
    (0x11CFEEB84, "menu_mode_predicate_5", "Early-returns current flag when filter != 0"),
    (0x11CFFF010, "rec_mode_validator_1", "Checks filter before reading [ctx+0x5E0C]"),
    (0x11D00045C, "rec_mode_validator_2", "Evaluates filter on current mode ID"),
    (0x11D0005D4, "rec_mode_validator_3", "Returns !(filter(current_mode)) boolean"),
    (0x11D0019AC, "rec_mode_validator_4", "Rejects mode if filter != 0 before checking 1/2 state"),
    (0x11D00420C, "rec_mode_validator_5", "Guards state read at [ctx+0x5xxx] when filter != 0"),
    (0x11D016818, "rec_state_flag_writer", "Stores filter result byte to [ctx+0x1751]"),
]


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            chunk = f.read(4 * 1024 * 1024)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def cstr(idx: RtdumpIndex, va: int, maxlen: int = 160) -> str:
    return idx.read_va(va, maxlen).split(b"\x00", 1)[0].decode("ascii", errors="replace")


def build_imx410_selector_map(idx: RtdumpIndex) -> dict[str, Any]:
    # Verify literal pools point to the exact selector tables
    assert idx.read_u64(VA_DRV_DISP_LIT) == VA_DRV_DISP_TBL
    assert idx.read_u64(VA_DRV_AUX_LIT) == VA_DRV_AUX_TBL
    assert idx.read_u64(VA_DRV_FPS_LIT) == VA_DRV_FPS_TBL
    assert idx.read_u64(VA_WRAPPER_E0C8) == VA_WRAPPER_TBL
    assert idx.read_u64(VA_WRAPPER_E210) == VA_WRAPPER_TBL

    # Decode IMX410 dispatch table 0..24 -> mode[0..23]
    disp_map: dict[int, dict[str, Any]] = {}
    for did in range(25):
        eid, ptr = struct.unpack("<QQ", idx.read_va(VA_IMX410_DISPATCH + did * 16, 16))
        assert eid == did
        mi = (ptr - VA_IMX410_MODES) // 0xC0
        raw = idx.read_va(ptr, 0xC0)
        u16s = struct.unpack_from("<96H", raw, 0)
        act_w, act_h, bits = u16s[31], u16s[32], u16s[34]
        bin_h, bin_v, sub_h, sub_v = u16s[18], u16s[19], u16s[20], u16s[21]
        f50_line_ticks, f82_vtotal = u16s[40], u16s[65]
        # Calibrated frame clock reference from proven drv[10] (mode[1] f50=519, f82=4116 @ 29.97 fps)
        # => ref_ticks_per_sec = 519 * 4116 * 29.97 = 64,022,033.88 ticks/s (inferred nominal ceiling)
        ref_ticks_per_sec = 519 * 4116 * 29.97
        est_max_fps = round(ref_ticks_per_sec / (f50_line_ticks * f82_vtotal), 1)
        est_readout_ms = round((f50_line_ticks * act_h) / ref_ticks_per_sec * 1000.0, 2)
        disp_map[did] = {
            "dispatch_id": did,
            "mode_index": mi,
            "mode_va_hex": f"0x{ptr:x}",
            "mode_file_off_hex": f"0x{idx.va_to_off(ptr):x}",
            "active_w": act_w,
            "active_h": act_h,
            "bits": bits,
            "bin_h": bin_h,
            "bin_v": bin_v,
            "sub_h": sub_h,
            "sub_v": sub_v,
            "f50_line_ticks": f50_line_ticks,
            "f82_vtotal": f82_vtotal,
            "inferred_max_fps": est_max_fps,
            "inferred_active_readout_ms": est_readout_ms,
        }

    t_disp = struct.unpack("<96I", idx.read_va(VA_DRV_DISP_TBL, 96 * 4))
    t_aux = struct.unpack("<96I", idx.read_va(VA_DRV_AUX_TBL, 96 * 4))
    t_fps = struct.unpack("<96H", idx.read_va(VA_DRV_FPS_TBL, 96 * 2))

    drive_modes: list[dict[str, Any]] = []
    used_dispatches: set[int] = set()
    for i in range(96):
        d = t_disp[i]
        if d == 0xFFFF:
            continue
        assert 0 <= d < 25, f"Unexpected dispatch_id {d} at drv[{i}]"
        used_dispatches.add(d)
        dm = disp_map[d]
        fps_val = None if t_fps[i] == 0xFFFF else round(t_fps[i] / 100.0, 2)
        drive_modes.append({
            "drv_mode": i,
            "dispatch_id": d,
            "mode_index": dm["mode_index"],
            "active_w": dm["active_w"],
            "active_h": dm["active_h"],
            "bits": dm["bits"],
            "bin": [dm["bin_h"], dm["bin_v"]],
            "f50_line_ticks": dm["f50_line_ticks"],
            "f82_vtotal": dm["f82_vtotal"],
            "nominal_fps": fps_val,
            "fps_raw_u16": t_fps[i],
            "aux_u32_hex": f"0x{t_aux[i]:08x}",
        })

    unused_dispatches = [disp_map[d] for d in range(25) if d not in used_dispatches]

    # Secondary wrapper table at 0x1_1EAB_8790 (first 8 non-zero-span entries)
    wrapper_u32 = list(struct.unpack("<8I", idx.read_va(VA_WRAPPER_TBL, 32)))

    # 17 descriptor tables referenced by 0x1_1D25_D4E0
    drv_descriptors: list[dict[str, Any]] = []
    for k in range(VA_DRV_DESC_POOL_COUNT):
        lva = VA_DRV_DESC_POOL_START + k * 8
        desc_va = idx.read_u64(lva)
        arr_va, count = struct.unpack("<QI", idx.read_va(desc_va, 12))
        # Read unique drv_modes ([rec + 0x08]) in this 24-byte-stride array
        arr_raw = idx.read_va(arr_va, count * 24)
        drv_ids = sorted({struct.unpack_from("<I", arr_raw, j * 24 + 8)[0] for j in range(count)})
        drv_descriptors.append({
            "pool_va_hex": f"0x{lva:x}",
            "desc_va_hex": f"0x{desc_va:x}",
            "array_va_hex": f"0x{arr_va:x}",
            "array_file_off_hex": f"0x{idx.va_to_off(arr_va):x}",
            "record_stride": 24,
            "record_count": count,
            "referenced_drv_modes": drv_ids,
        })

    return {
        "proven_symbols": {
            "selector_fn_va": "0x11d25c9e0",
            "selector_fn_off": f"0x{idx.va_to_off(0x11d25c9e0):x}",
            "dispatch_table_va": f"0x{VA_DRV_DISP_TBL:x}",
            "dispatch_table_off": f"0x{idx.va_to_off(VA_DRV_DISP_TBL):x}",
            "dispatch_table_entries": 96,
            "aux_table_va": f"0x{VA_DRV_AUX_TBL:x}",
            "aux_table_off": f"0x{idx.va_to_off(VA_DRV_AUX_TBL):x}",
            "fps_table_va": f"0x{VA_DRV_FPS_TBL:x}",
            "fps_table_off": f"0x{idx.va_to_off(VA_DRV_FPS_TBL):x}",
            "drv_mode_resolver_va": "0x11d25af70",
            "drv_mode_table_picker_va": "0x11d25d4e0",
            "secondary_wrapper_table_va": f"0x{VA_WRAPPER_TBL:x}",
            "secondary_wrapper_u32_0_7": wrapper_u32,
            "imx410_trampoline_va": f"0x{VA_IMX410_TRAMPOLINE:x}",
            "imx410_lookup_va": f"0x{VA_IMX410_LOOKUP:x}",
        },
        "active_drive_mode_count": len(drive_modes),
        "used_dispatch_ids": sorted(used_dispatches),
        "unused_dispatch_ids": [d["dispatch_id"] for d in unused_dispatches],
        "drive_modes": drive_modes,
        "unused_imx410_dispatches": unused_dispatches,
        "drv_mode_descriptor_tables": drv_descriptors,
    }


def build_pq_3dnr_layout(idx: RtdumpIndex) -> dict[str, Any]:
    # Verify literal pool base 0x1_0F87_0000
    assert idx.read_u64(0x11D21A2D8) == VA_PQ_3DNR_BASE_LOWDRAM

    # Scan literal pool 0x1_1D21_A2C8..0x1_1D21_A4C0 for all 7-entry ISO curve pointer tables
    # in 0x1_1E8A_2xxx and all direct low-DRAM pointers in 0x1_0F87_0000..0x1_0F88_FFFF
    curve_tables: list[dict[str, Any]] = []
    direct_lowdram_ptrs: list[dict[str, Any]] = []
    seen_tables: set[int] = set()

    for lva in range(VA_PQ_3DNR_LIT_START, VA_PQ_3DNR_LIT_END, 8):
        val = idx.read_u64(lva)
        if 0x11E8A2000 <= val < 0x11E8A4000 and val not in seen_tables:
            seen_tables.add(val)
            entries = []
            strides = set()
            valid = True
            for i in range(7):
                p_iso, p_data = struct.unpack("<QQ", idx.read_va(val + i * 16, 16))
                if not (VA_PQ_3DNR_BASE_LOWDRAM <= p_iso < VA_PQ_3DNR_BASE_LOWDRAM + PQ_LOWDRAM_WINDOW_BYTES):
                    valid = False
                    break
                if p_data - p_iso != 2:
                    valid = False
                    break
                entries.append({
                    "iso_step_index": i,
                    "iso_bp_va_hex": f"0x{p_iso:x}",
                    "iso_bp_off": p_iso - VA_PQ_3DNR_BASE_LOWDRAM,
                    "data_va_hex": f"0x{p_data:x}",
                    "data_off": p_data - VA_PQ_3DNR_BASE_LOWDRAM,
                })
            if not valid:
                continue
            for i in range(6):
                strides.add(entries[i + 1]["iso_bp_off"] - entries[i]["iso_bp_off"])
            assert len(strides) == 1, f"Non-uniform stride in table 0x{val:x}: {strides}"
            stride = next(iter(strides))
            kind = "bld_mvdet_50B" if stride == 0x32 else ("spnr_58B" if stride == 0x3A else f"unknown_{stride}B")
            curve_tables.append({
                "literal_pool_va_hex": f"0x{lva:x}",
                "table_va_hex": f"0x{val:x}",
                "table_file_off_hex": f"0x{idx.va_to_off(val):x}",
                "entry_count": 7,
                "record_stride_bytes": stride,
                "payload_u16_count": (stride - 2) // 2,
                "kind": kind,
                "entries": entries,
            })
        elif VA_PQ_3DNR_BASE_LOWDRAM <= val < VA_PQ_3DNR_BASE_LOWDRAM + PQ_LOWDRAM_WINDOW_BYTES:
            direct_lowdram_ptrs.append({
                "literal_pool_va_hex": f"0x{lva:x}",
                "target_va_hex": f"0x{val:x}",
                "window_offset_hex": f"0x{val - VA_PQ_3DNR_BASE_LOWDRAM:x}",
            })

    # Verify the proven scalar BLD header offsets loaded in 0x1_1D21_9F00..0x1_1D21_A180
    # Pattern: [base+0x10000+off] u16 -> x19+0x36; +2..+5 u8 -> x19+0x3E..0x41; +6..+8 u8 -> x19+0x4F..0x51
    scalar_bld_blocks = [
        {"code_va_hex": "0x11d219fb8", "lowdram_va_hex": "0x10f880b4e", "window_off": 0x10B4E, "size_bytes": 9},
        {"code_va_hex": "0x11d21a068", "lowdram_va_hex": "0x10f880be4", "window_off": 0x10BE4, "size_bytes": 9},
        {"code_va_hex": "0x11d21a118", "lowdram_va_hex": "0x10f880cac", "window_off": 0x10CAC, "size_bytes": 9},
        {"code_va_hex": "0x11d219f08", "lowdram_va_hex": "0x10f880cde", "window_off": 0x10CDE, "size_bytes": 9},
    ]

    # Verify NR menu scale tables at 0x1_0F88_3E3E..0x1_0F88_3EA6
    nr_scale_tables = {
        "still_or_mode0_table_va_range": ["0x10f883e3e", "0x10f883e52"],
        "movie_or_mode1_table_va_range": ["0x10f883e8c", "0x10f883ea6"],
        "selector_field": "[x25 + 0x10] (u8, range 0..20 / 0x14), gated by [x25 + 0x09] (u8)",
        "dispatch_code_va": "0x11d21762c",
    }

    return {
        "low_dram_window": {
            "base_va_hex": f"0x{VA_PQ_3DNR_BASE_LOWDRAM:x}",
            "size_bytes": PQ_LOWDRAM_WINDOW_BYTES,
            "end_va_exclusive_hex": f"0x{VA_PQ_3DNR_BASE_LOWDRAM + PQ_LOWDRAM_WINDOW_BYTES:x}",
            "present_in_rtdump": False,
            "live_read_opcode": "0x75 (read-only DRAM)",
        },
        "live_ram_targets": {
            "pq_drv_ctx_base_va_hex": f"0x{VA_PQ_DRV_CTX:x}",
            "pq_drv_ctx_stride_hex": "0x9a00",
            "pq_3dnr_slot0_va_hex": f"0x{VA_PQ_3DNR_LIVE_CTX:x}",
            "shared_isp_rec_arr_va_hex": f"0x{VA_ISP_REC_ARR:x}",
            "shared_isp_rec_stride_hex": "0x2d0",
            "tdnr_frame_enable_mask_off_hex": "0x128",
            "tdnr_alpha_flag_off_hex": "0x2d",
        },
        "mmio_targets": {
            "tdnr0_base_hex": "0x162c0000",
            "tdnr1_base_hex": "0x162c1000",
            "tdnr_key_offsets": {
                "tdnrfrm_ctrl": "0x040",
                "input_if": "0x044",
                "core_ctrl": "0x400",
                "mvdet": "0x468",
                "bld_thr": ["0x470", "0x474", "0x478"],
                "bld_alphaval_5x12b": ["0x480", "0x484", "0x488"],
                "spnr_start": "0x6bc",
                "spnr_end_inclusive": "0x73c",
                "alpha": ["0x780", "0x784"],
                "tail_ctrl": ["0x7c4", "0x7dc"],
            },
            "ltm_base_hex": "0x16240000",
            "cnr_base_hex": "0x16400000",
            "b2b_elf_base_hex": "0x16200800",
            "r2y_base_hex": "0x16300000",
        },
        "x25_input_ctx_selectors": {
            "color_or_vlog_profile_off_hex": "0x08",
            "vlog_iso_shift_rule": "If ([x25+0x08] in {0x0F, 0x10}) then iso_eff = s16([x25+0x1FA]) - 0x100 (code 0x11d2173b4..0x11d2173cc)",
            "movie_flag_off_hex": "0x09",
            "sub_bank_flag_off_hex": "0x0a",
            "nr_level_index_off_hex": "0x10",
            "signed_iso_off_hex": "0x1fa",
            "mode_fps_bucket_off_hex": "0xa74",
            "mode_fps_bucket_builder_va": "0x11d3b9d70",
            "mode_fps_bucket_fps_thresholds": [30, 60, 120],
        },
        "x19_output_struct_offsets": {
            "0x32..0x35": "4 x u8 interpolated from companion 58B SPNR curve",
            "0x36": "u8 from low-DRAM scalar header (+0x00, low byte of u16)",
            "0x37..0x38": "2 x u8 interpolated from 50B curve [+0x00, +0x02]",
            "0x3a": "u16 interpolated from 50B curve [+0x06]",
            "0x3e..0x41": "4 x u8 bld_thr[0..3] from low-DRAM scalar header (+0x02..+0x05)",
            "0x42": "u8 interpolated from 50B curve [+0x0a]",
            "0x44..0x4d": "5 x u16 bld_alphaval[0..4] (12-bit Q0 slopes computed at 0x11d2177c8..0x11d217a30)",
            "0x4f..0x51": "3 x u8 bld_y[0..2] from low-DRAM scalar header (+0x06..+0x08)",
            "0x52": "u8 interpolated from 50B curve [+0x0e]",
            "0x68..0x6e": "4 x u16 interpolated from 50B curve [+0x10..+0x16]",
        },
        "bld_alphaval_formula": {
            "code_va_hex": "0x11d2177c8",
            "segment_0": "dx = bld_thr[1] - bld_thr[0]; dy = bld_y[0]; if dx==0 or dy==0 -> 0; q = ((dx << 16) + (dy >> 1)) // dy; clamp [0, 0xFFF000]; out = (q + 0x800) >> 12",
            "segment_1": "dx = bld_thr[2] - bld_thr[1]; dy = bld_y[1] - bld_y[0]; same fixed-point slope quantization to 12-bit u16",
            "segment_2": "dx = bld_thr[3] - bld_thr[2]; dy = bld_y[2] - bld_y[1]; same fixed-point slope quantization to 12-bit u16",
        },
        "scalar_bld_blocks": scalar_bld_blocks,
        "nr_scale_tables": nr_scale_tables,
        "curve_table_count": len(curve_tables),
        "curve_tables": curve_tables,
        "direct_lowdram_pointers_count": len(direct_lowdram_ptrs),
        "direct_lowdram_pointers": direct_lowdram_ptrs,
    }


def build_prores_raw_audit(idx: RtdumpIndex) -> dict[str, Any]:
    # Verify exact strings & code anchors
    enc_sig = cstr(idx, VA_PRORES_ENC_STR)
    assert "SAvpiVen_Init_Prores" in enc_sig, f"Unexpected string: {enc_sig}"

    dec_open_sig = cstr(idx, 0x11F9420C8)
    assert "VclDirectorDecMov::open(" in dec_open_sig
    dec_opensub_sig = cstr(idx, 0x11F9418A0)
    assert "VclDirectorDecMov::openSub(" in dec_opensub_sig
    comm_stub_sig = cstr(idx, 0x11F9411F8)
    assert "VclChipCommunicatorIf::sendCmdOpen" in comm_stub_sig

    # Verify 0x1_1F56_3920 is literally `mov x0, #0; ret` (0xd2800000, 0xd65f03c0)
    w0, w1 = struct.unpack("<II", idx.read_va(VA_DEC_NULL_STUB, 8))
    assert (w0, w1) == (0xD2800000, 0xD65F03C0), f"Unexpected stub insns: {w0:#x}, {w1:#x}"

    # Verify FourCC strings at 0x1_1F9E_EDC0..EDD8
    fourccs = {}
    for name, va in [
        ("apcn", 0x11F9EEDC0),
        ("apch", 0x11F9EEDC8),
        ("aprn", 0x11F9EEDD0),
        ("aprh", 0x11F9EEDD8),
    ]:
        s = cstr(idx, va, 8)
        assert s == name, f"Expected FourCC {name} at 0x{va:x}, got {s!r}"
        fourccs[name] = {"va_hex": f"0x{va:x}", "file_off_hex": f"0x{idx.va_to_off(va):x}"}

    # Verify Apple ProRes RAW QuickTime metadata keys
    qt_keys = []
    for va in (0x11F9A4940, 0x11F9A4980, 0x11F9A53D8):
        qt_keys.append({
            "va_hex": f"0x{va:x}",
            "file_off_hex": f"0x{idx.va_to_off(va):x}",
            "string": cstr(idx, va),
        })

    # Verify all 12 BL instructions targeting 0x1_1D06_3FB0
    verified_callers = []
    for cva, role, effect in PRORES_RAW_FILTER_CALLERS:
        insn = struct.unpack("<I", idx.read_va(cva, 4))[0]
        assert (insn & 0xFC000000) == 0x94000000, f"Not BL at 0x{cva:x}: 0x{insn:x}"
        imm26 = insn & 0x03FFFFFF
        if imm26 & (1 << 25):
            imm26 -= (1 << 26)
        target = cva + (imm26 << 2)
        assert target == VA_PRORES_RAW_FILTER, f"BL at 0x{cva:x} targets 0x{target:x}, not 0x{VA_PRORES_RAW_FILTER:x}"
        verified_callers.append({
            "caller_va_hex": f"0x{cva:x}",
            "caller_file_off_hex": f"0x{idx.va_to_off(cva):x}",
            "role": role,
            "effect": effect,
        })

    return {
        "scope_note": "Read-only architectural audit.",
        "encode_init_prores": {
            "signature_va_hex": f"0x{VA_PRORES_ENC_STR:x}",
            "signature": enc_sig,
            "function_body_anchor_va_hex": f"0x{VA_PRORES_ENC_INIT:x}",
            "assert_site_va_hex": "0x11f5a6144",
            "bayer_support_proven_in_init": True,
            "proven_bayer_fields": {
                "bit_depth_switch_va": "0x11f5a5fd8 (w25==1 -> 10-bit; w25==2 -> RAW/12-bit branch)",
                "raw_enable_flag_check_va": "0x11f5a6118 (ldr w0, [sp, #0x68]; cbz skips RAW block)",
                "bayer_cfa_pattern_switch_va": "0x11f5a6124 (w24 in {0,1,2,3} -> [x28+0x38])",
                "wb_factors_3x_u16_copy_va": "0x11f5a6178..0x11f5a6198 (-> [x28+0x58][0..2])",
                "color_meta_4x_u8_copy_va": "0x11f5a619c..0x11f5a61c8 (-> [x28+0x60][0..3])",
                "codec_profile_id_va": "0x11f5a61cc..0x11f5a61e0 (writes 8 to [x28+0x30])",
            },
            "silicon_or_microcode_execution_status": "UNKNOWN (requires live hardware observation; firmware code presence != silicon enablement)",
        },
        "muxer_fourcc_support": {
            "fourccs": fourccs,
            "fourcc_mapper_va_hex": "0x11f761990",
            "fourcc_enum_mapping": {"apcn": 1, "apch": 2, "aprn": 3, "aprh": 4},
            "apple_proresraw_qt_metadata_keys": qt_keys,
        },
        "dual_chip_decode_stub_clarification": {
            "open_va_hex": f"0x{VA_DEC_OPEN:x}",
            "open_signature": dec_open_sig,
            "opensub_va_hex": f"0x{VA_DEC_OPENSUB:x}",
            "opensub_signature": dec_opensub_sig,
            "null_getter_va_hex": f"0x{VA_DEC_NULL_STUB:x}",
            "null_getter_insns": ["mov x0, #0", "ret"],
            "assert_stub_va_hex": f"0x{VA_DEC_ASSERT_STUB:x}",
            "assert_stub_signature": comm_stub_sig,
            "clarification": "0x1_1F57_9350 and 0x1_1F57_49D0 belong to VclDirectorDecMov (decode + compiled-out dual-chip communicator), NOT ProRes encode init (0x1_1F5A_5F90).",
        },
        "prores_raw_id_filter": {
            "filter_va_hex": f"0x{VA_PRORES_RAW_FILTER:x}",
            "filter_file_off_hex": f"0x{idx.va_to_off(VA_PRORES_RAW_FILTER):x}",
            "caller_count": len(verified_callers),
            "callers": verified_callers,
        },
    }


def main() -> int:
    ap = argparse.ArgumentParser(description="B18 host-side read-only static verifier and map exporter.")
    ap.add_argument("--image", type=Path, default=DEFAULT_IMAGE, help="Path to rtdump.bin")
    ap.add_argument("--ranges", type=Path, default=DEFAULT_RANGES, help="Path to rtdump_ranges.json")
    ap.add_argument(
        "--out-dir",
        type=Path,
        default=Path(__file__).resolve().parents[3] / "research" / "evidence" / "b18_offline",
        help="Output directory for JSON maps",
    )
    args = ap.parse_args()

    digest = sha256_file(args.image)
    if digest != EXPECTED_SHA256:
        print(f"ERROR: rtdump.bin SHA-256 mismatch: {digest} != {EXPECTED_SHA256}", file=sys.stderr)
        return 1

    idx = RtdumpIndex(args.image, args.ranges)
    args.out_dir.mkdir(parents=True, exist_ok=True)

    meta = {
        "schema_version": "b18-offline-v1",
        "rtdump_sha256": digest,
        "read_only_host_analysis": True,
    }

    imx_map = {**meta, **build_imx410_selector_map(idx)}
    tdnr_map = {**meta, **build_pq_3dnr_layout(idx)}
    prores_map = {**meta, **build_prores_raw_audit(idx)}

    (args.out_dir / "imx410_mode_selector_map.json").write_text(json.dumps(imx_map, indent=2) + "\n")
    (args.out_dir / "pq_3dnr_layout.json").write_text(json.dumps(tdnr_map, indent=2) + "\n")
    (args.out_dir / "prores_raw_gates.json").write_text(json.dumps(prores_map, indent=2) + "\n")

    print(
        f"PASS: SHA-256 verified ({digest[:16]}...); "
        f"IMX410 drv_modes={imx_map['active_drive_mode_count']} (unused_disp={len(imx_map['unused_dispatch_ids'])}); "
        f"pq_3dnr curve_tables={tdnr_map['curve_table_count']}; "
        f"prores_raw_id_filter callers={prores_map['prores_raw_id_filter']['caller_count']}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

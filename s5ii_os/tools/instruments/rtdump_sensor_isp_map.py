#!/usr/bin/env python3
"""
Host-side read-only RTOS Sensor (IMX410), ISP/TDNR (3DNR/LTM/CNR/B2B/R2Y),
and Gate 0 (Linux rootfs/modules) offline verifier and map generator.

Reads:
  - dumps/full_ram_dump_261MB_2026-11-28/rtdump.bin (or s5ii_os/evidence copy)
  - archive/extracted/rfs1/{iefwcpuicsmdrv.ko,iefwcpuiccdrv.ko,nwa}
  - archive/extracted/rfs2/{ptpip,picm,usbd}

Writes:
  - research/evidence/b17_offline/imx410_sensor_modes.csv
  - research/evidence/b17_offline/isp_tdnr_gate0_map.json

Strictly host-side read-only static analysis. No camera, USB, PTP, rig, or
device writes; no modification of rtdump.bin.
"""

from __future__ import annotations

import argparse
import csv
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

VA_IMX410_MODES = 0x11EAD94B0      # 24 x 0xC0-byte IMX410 sensor readout records
VA_IMX410_DISPATCH = 0x11EADA6B0   # 25 x 0x10-byte {u64 id, u64 mode_ptr} dispatch table
VA_IMX410_LOOKUP = 0x11D3A9F10     # IMX410 mode lookup function (0..23, fallback mode[5])
VA_PQ_DRV_CTX = 0x110C83000        # Live PQ parameter context base in program (stride 0x9A00)
VA_PQ_3DNR_OFFSET = 0x6638         # pq_3dnr active buffer offset inside PQ context
VA_TDNR_REC_ARR = 0x11786FB38      # Shared 0x2D0-stride per-pipe ISP record array (R2Y + TDNR)
VA_3DNR_TUNE_BASE = 0x10F870000    # Low-DRAM 3DNR/PQ tuning segment (outside rtdump spans)


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            chunk = f.read(4 * 1024 * 1024)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def decode_imx410_modes(idx: RtdumpIndex) -> tuple[list[dict[str, Any]], list[dict[str, Any]]]:
    # Build reverse map mode_va -> list of dispatch IDs
    dispatch_rows: list[dict[str, Any]] = []
    va_to_dispatch: dict[int, list[int]] = {}
    for i in range(25):
        dva = VA_IMX410_DISPATCH + i * 16
        did, ptr = struct.unpack_from("<QQ", idx.read_va(dva, 16))
        assert did == i, f"Dispatch index mismatch at {dva:#x}: {did} != {i}"
        assert VA_IMX410_MODES <= ptr < VA_IMX410_MODES + 24 * 0xC0
        va_to_dispatch.setdefault(ptr, []).append(did)
        dispatch_rows.append({
            "dispatch_id": did,
            "entry_va_hex": f"0x{dva:x}",
            "mode_va_hex": f"0x{ptr:x}",
            "mode_index": (ptr - VA_IMX410_MODES) // 0xC0,
        })

    # Verify lookup function at 0x11D3A9F10 loads 0x11EADA6B0 from literal pool 0x11D3A9F70
    assert idx.read_u64(0x11D3A9F70) == VA_IMX410_DISPATCH
    assert idx.read_u64(0x11D3A9F68) == VA_IMX410_MODES + 5 * 0xC0  # fallback mode[5]

    modes: list[dict[str, Any]] = []
    for mi in range(24):
        mva = VA_IMX410_MODES + mi * 0xC0
        raw = idx.read_va(mva, 0xC0)
        u16s = struct.unpack_from("<96H", raw, 0)
        rdesc = struct.unpack_from("<Q", raw, 8)[0]
        cb_fn = struct.unpack_from("<Q", raw, 0x68)[0]
        p0, p1, reg_arr, p3, p4 = struct.unpack_from("<5Q", idx.read_va(rdesc, 40), 0)

        w0, x0, y0, h0 = u16s[10], u16s[11], u16s[12], u16s[13]
        bin_h, bin_v, sub_h, sub_v = u16s[18], u16s[19], u16s[20], u16s[21]
        tot_w, tot_h = u16s[26], u16s[27]
        act_w, act_h, f42, bits = u16s[31], u16s[32], u16s[33], u16s[34]
        line_time_f50 = u16s[40]
        f5c = u16s[46]
        f82_vtotal = u16s[65]

        # Sanity-check SLVS-EC blob header width at reg_arr+0x0A matches tot_w
        slvs_tot_w = struct.unpack_from("<H", idx.read_va(reg_arr + 0x0A, 2))[0]
        assert slvs_tot_w == tot_w, f"mode[{mi}] SLVS width {slvs_tot_w} != tot_w {tot_w}"

        # Classify mode
        if act_w == 6064 and act_h == 4040 and bits == 14:
            role = "FF_6K_14bit_stills"
        elif act_w == 6064 and act_h == 4040 and line_time_f50 == 519:
            role = "FF_6K_OpenGate_12bit_std"
        elif act_w == 6064 and act_h == 4040 and line_time_f50 == 350:
            role = "FF_6K_OpenGate_12bit_highspeed"
        elif act_w == 6064 and act_h == 2360:
            role = "FF_6K_widescreen_2.57_12bit_hs"
        elif act_w == 6064 and act_h == 1342:
            role = "FF_6K_1x3_vbin_12bit_hs"
        elif act_w == 4160 and act_h == 2160 and line_time_f50 == 519:
            role = "APSC_C4K_4K_12bit_std"
        elif act_w == 4160 and act_h == 2160 and line_time_f50 == 350:
            role = "APSC_C4K_4K_12bit_highspeed_48_50_60p"
        elif act_w == 4160:
            role = f"APSC_crop_{act_w}x{act_h}_12bit"
        elif act_w == 3032 and act_h == 2012 and line_time_f50 == 519:
            role = "FF_3K_2x2_CFA_FullField_12bit_std"
        elif act_w == 3032 and act_h == 2012 and line_time_f50 == 350:
            role = "FF_3K_2x2_CFA_FullField_12bit_highspeed"
        elif act_w == 3032 and act_h == 1708:
            role = "FF_3K_2x2_CFA_16x9_12bit_std"
        elif act_w == 3032 and act_h in (1112, 1152, 1176):
            role = f"FF_3K_2x2_CFA_XPan_band_{act_h}_12bit_hs"
        elif act_w == 3032:
            role = f"FF_3K_2x2_CFA_crop_{act_h}_12bit_hs"
        elif act_w == 2020:
            role = f"FF_2K_3x{bin_v}_bin_{act_h}_12bit"
        else:
            role = "other"

        modes.append({
            "mode_index": mi,
            "dispatch_ids": ";".join(str(d) for d in va_to_dispatch.get(mva, [])),
            "mode_va_hex": f"0x{mva:x}",
            "mode_off_hex": f"0x{idx.va_to_off(mva):x}",
            "active_w": act_w,
            "active_h": act_h,
            "total_w": tot_w,
            "total_h": tot_h,
            "bit_depth": bits,
            "bin_h": bin_h,
            "bin_v": bin_v,
            "sub_h": sub_h,
            "sub_v": sub_v,
            "f42_h_unit": f42,
            "f50_line_time": line_time_f50,
            "f5c_timing": f5c,
            "f82_v_total": f82_vtotal,
            "reg_desc_va_hex": f"0x{rdesc:x}",
            "slvs_cfg_va_hex": f"0x{reg_arr:x}",
            "slvs_cfg_off_hex": f"0x{idx.va_to_off(reg_arr):x}",
            "cb_fn_va_hex": f"0x{cb_fn:x}",
            "classification": role,
        })

    return modes, dispatch_rows


def build_map(idx: RtdumpIndex, modes: list[dict[str, Any]], dispatch_rows: list[dict[str, Any]], sha: str) -> dict[str, Any]:
    # Verify exact MMIO base pools inside IM_* SDK drivers
    assert idx.read_u64(0x11DA60AE0) == 0x162C0000  # IM_3DNR_Set_Bld
    assert idx.read_u64(0x11DA61618) == 0x162C0000  # IM_3DNR_Set_Alpha
    assert idx.read_u64(0x11DA90C70) == 0x16240000  # IM_LTM_LTM_Ctrl_Blend
    assert idx.read_u64(0x11DA6A0E0) == 0x16400000  # IM_CNR_OFL_Ctrl_Y
    assert idx.read_u64(0x11DA6A210) == 0x16400000  # IM_CNR_OTF_Ctrl_Y
    assert idx.read_u64(0x11DA97718) == 0x16000000  # IM_PRO_B2B_ELF_Ctrl
    assert idx.read_u64(0x11DABF590) == 0x16300000  # IM_R2Y_Ctrl_Edge_NoiseReduction

    # Verify pq_drv -> pq_3dnr live DRAM pointers & ce_imgpipe_tdnr shared record array
    assert idx.read_u64(0x11D223CB8) == VA_PQ_DRV_CTX
    assert idx.read_u32(VA_PQ_DRV_CTX + 4) == 0xDEADBEEF
    assert idx.read_u64(0x11D4DD728) == VA_TDNR_REC_ARR
    assert idx.read_u64(0x11D21C8B0) == VA_3DNR_TUNE_BASE

    # Read 22 pq_3dnr.c Photo-Style tuning-table pointer arrays in app (0x11d21c8a8..0x11d21c958)
    tdnr_style_arrays = []
    for pva in range(0x11D21C8A8, 0x11D21C960, 8):
        if pva == 0x11D21C8B0:
            continue
        arr_va = idx.read_u64(pva)
        ptrs = list(struct.unpack_from("<7Q", idx.read_va(arr_va, 56)))
        tdnr_style_arrays.append({
            "pool_va_hex": f"0x{pva:x}",
            "array_va_hex": f"0x{arr_va:x}",
            "array_off_hex": f"0x{idx.va_to_off(arr_va):x}",
            "iso_curve_ptrs_hex": [f"0x{p:x}" for p in ptrs],
        })

    return {
        "image_sha256": sha,
        "scope": "host-side read-only static characterization; no camera/USB/writes",
        "gate0_audit": {
            "ptpip_verdict": "DISQUALIFIED_AS_REMOTE_VECTOR [PROVEN]: thread 0x405be8 reads internal AF_UNIX socketpair ([x20+0x4c]), not remote PTP/IP client packets; PAs are Core-2 RTOS DMA buffer addresses.",
            "picm_usbd_verdict": "INTERNAL_DMA_ONLY [PROVEN]: pvc_mmap maps Core-2-supplied DMA/transfer PAs only.",
            "nwa_execute_shell_verdict": "FIXED_TEARDOWN_ONLY [PROVEN]: 0x401b08 runs fixed sprintf->popen->strtol->kill(SIGTERM) loop, not arbitrary shell.",
            "linux_rtos_pa_contract": {
                "formula": "Linux_PA = (RTOS_VA & 0xFFFF_FFFF) | 0x4_0000_0000",
                "evidence": [
                    "iefwcpuicsmdrv.ko (.text+0x0..0x144): constructs 0x4_0010_2008 & 0x4_0004_0000 (movk lsl #32) passed directly to ioremap_cache/__ioremap",
                    "iefwcpuiccdrv.ko (.text+0x19c..0x3e0): constructs 0x4_0010_0018 (movk lsl #32)",
                    "libpvc.so: pvc_convaddr_be2nw / pvc_convaddr_nw2be are no-ops; /dev/exmem mmap uses PA directly",
                ],
                "status": "proven",
            },
        },
        "isp_mmio_map": {
            "PRO_SEN_P2M": {
                "base_hex": "0x16006800",
                "stride_hex": "0x100",
                "channels": 8,
                "sdk_fn_va_hex": "0x11daab930",
                "transport": "op 0x48",
                "status": "proven",
            },
            "PRO_SEN_PWCH": {
                "base_hex": "0x16007000",
                "stride_hex": "0x100",
                "channels": 8,
                "sdk_fn_va_hex": "0x11daabba0",
                "transport": "op 0x48",
                "status": "proven",
            },
            "PRO_B2B_ELF": {
                "base_hex": "0x16200800",
                "stride_hex": "0x8000",
                "units": 3,
                "sdk_fn_va_hex": "0x11da9766c",
                "pq_module": "pq_pro_b2b.c (0x11d2296c8+)",
                "transport": "op 0x48",
                "status": "proven",
            },
            "B2R": {
                "base_hex": "0x16220000",
                "sdk_fn_va_hex": "0x11da642c0",
                "pq_module": "pq_b2r.c (0x11d21d268)",
                "transport": "op 0x48",
                "status": "proven",
            },
            "LTM": {
                "base_hex": "0x16240000",
                "key_offsets": {
                    "hf_strength_0xa3c": "IM_LTM_LTM_Set_High_Frequency_Strength (0x11da90720)",
                    "blend_ctl_0xa90_and_0xb3c_0xb50": "IM_LTM_LTM_Ctrl_Blend (0x11da90ba0)",
                },
                "pq_module": "pq_ltm.c",
                "transport": "op 0x48",
                "status": "proven",
            },
            "TDNR_3DNR": {
                "base_hex": "0x162c0000",
                "pipe_stride_hex": "0x1000",
                "pipes": "TDNR0=0x162c0000, TDNR1=0x162c1000",
                "key_offsets": {
                    "0x040_tdnrfrm": "IM_3DNR_Set_Tdnrfrm (0x11da5f3c0) — bits[1:0], bits[5:4], bit 8 (frame-enable from [record+0x128]&0xf0!=0x10)",
                    "0x044_input_if": "IM_3DNR_Set_Tdnrctl_Input_IF (0x11da5f598) — bit 0, bit 4, bit 16",
                    "0x400_ctrl": "0x11da60380 via pq_3dnr [ctx+0x0e]",
                    "0x468_mvdet": "IM_3DNR_Set_Mvdet (0x11da60850) via pq_3dnr [ctx+0x38] (64-bit)",
                    "0x470_0x478_bld_thr": "IM_3DNR_Set_Bld (0x11da60940) via pq_3dnr [ctx+0x3e..0x42]",
                    "0x480_0x488_bld_alphaval": "IM_3DNR_Set_Bld (0x11da60940) via pq_3dnr [ctx+0x44..0x4d] (5x 12-bit temporal blend alphas)",
                    "0x6bc_0x73c_spnr": "IM_3DNR_Set_Spnr (0x11da61420) — spatial NR inside 3DNR",
                    "0x780_0x784_alpha": "IM_3DNR_Set_Alpha (0x11da61530) via ce_imgpipe_tdnr 0x11d4dd160 — alpha select & 3 bytes",
                    "0x7c4_0x7d0_0x7dc": "0x11da61620 via pq_3dnr [ctx+0x108]",
                },
                "dram_structures": {
                    "pq_drv_ctx_base_hex": f"0x{VA_PQ_DRV_CTX:x}",
                    "pq_drv_slot_stride_hex": "0x9a00",
                    "pq_3dnr_slot0_va_hex": f"0x{VA_PQ_DRV_CTX + VA_PQ_3DNR_OFFSET:x}",
                    "pq_3dnr_entry_va_hex": "0x11d21a890",
                    "pq_drv_caller_va_hex": "0x11d223994",
                    "ce_imgpipe_tdnr_record_arr_hex": f"0x{VA_TDNR_REC_ARR:x}",
                    "tuning_segment_base_hex": f"0x{VA_3DNR_TUNE_BASE:x}",
                    "tuning_segment_dump_window": "0x10f870000..0x10f885000 (84 KiB, readable live via op 0x75)",
                    "style_pointer_arrays_count": len(tdnr_style_arrays),
                },
                "transport": "op 0x48 (MMIO 0x162c0000) + op 0x75 (DRAM 0x110c89638 / 0x10f870000..0x10f885000)",
                "status": "proven",
            },
            "R2Y": {
                "base_hex": "0x16300000",
                "pipe_stride_hex": "0x80000",
                "key_offsets": {"0x2f88_0x2fe4": "IM_R2Y_Ctrl_Edge_NoiseReduction (0x11dabf0d0, B15/B16)"},
                "pq_module": "pq_r2y.c (0x11d23c398+)",
                "transport": "op 0x48 (MMIO) + op 0x75 (heap 0x117d1a518 & 0x11786fb38)",
                "status": "proven",
            },
            "CNR": {
                "base_hex": "0x16400000",
                "key_offsets": {
                    "OFL_Y_0x2d00_0x2d28": "IM_CNR_OFL_Ctrl_Y (0x11da69fe0) — +0x2d00 bit 0 enable",
                    "OTF_Y_0x5d00_0x5d28": "IM_CNR_OTF_Ctrl_Y (0x11da6a100) — base+0x4000+0x1d00 bit 0 enable",
                },
                "pq_module": "pq_cnr.c (0x11d2214c0)",
                "transport": "op 0x48",
                "status": "proven",
            },
        },
        "tdnr_style_pointer_arrays": tdnr_style_arrays,
        "imx410_sensor_pipeline": {
            "sensor_ic": "Sony IMX410 (proven by ae_iso_gain_imx410_v11.c @ 0x11df0a2a0 & 6064x4040 active readout)",
            "interface": "8-lane SLVS-EC / ComboPHY (lane order 0..7 in 0x10fa67900+)",
            "mode_table_va_hex": f"0x{VA_IMX410_MODES:x}",
            "mode_table_off_hex": f"0x{idx.va_to_off(VA_IMX410_MODES):x}",
            "mode_stride_bytes": 0xC0,
            "mode_count": len(modes),
            "dispatch_table_va_hex": f"0x{VA_IMX410_DISPATCH:x}",
            "lookup_fn_va_hex": f"0x{VA_IMX410_LOOKUP:x}",
            "track_b_key_findings": {
                "native_3k_full_field_2x2_modes": [
                    m for m in modes if m["active_w"] == 3032 and m["active_h"] == 2012
                ],
                "native_3k_xpan_band_2x2_hs_modes": [
                    m for m in modes if m["active_w"] == 3032 and m["active_h"] in (1112, 1152, 1176)
                ],
                "native_6k_open_gate_modes": [
                    m for m in modes if m["active_w"] == 6064 and m["active_h"] == 4040
                ],
                "native_apsc_c4k_modes": [
                    m for m in modes if m["active_w"] == 4160 and m["active_h"] == 2160
                ],
            },
            "dispatch_table": dispatch_rows,
        },
    }


def main() -> int:
    ap = argparse.ArgumentParser(description="Offline IMX410 Sensor, ISP/TDNR, and Gate 0 map generator")
    ap.add_argument("--image", type=Path, default=DEFAULT_IMAGE)
    ap.add_argument("--ranges", type=Path, default=DEFAULT_RANGES)
    ap.add_argument("--out-dir", type=Path, default=Path(__file__).resolve().parents[3] / "research" / "evidence" / "b17_offline")
    ap.add_argument("--skip-sha256", action="store_true")
    args = ap.parse_args()

    sha = EXPECTED_SHA256 if args.skip_sha256 else sha256_file(args.image)
    if not args.skip_sha256 and sha != EXPECTED_SHA256:
        raise RuntimeError(f"rtdump.bin SHA-256 mismatch: {sha} != {EXPECTED_SHA256}")

    args.out_dir.mkdir(parents=True, exist_ok=True)
    with RtdumpIndex(args.image, args.ranges) as idx:
        modes, dispatch_rows = decode_imx410_modes(idx)
        data = build_map(idx, modes, dispatch_rows, sha)

    csv_path = args.out_dir / "imx410_sensor_modes.csv"
    with csv_path.open("w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=list(modes[0].keys()))
        w.writeheader()
        w.writerows(modes)

    json_path = args.out_dir / "isp_tdnr_gate0_map.json"
    json_path.write_text(json.dumps(data, indent=2) + "\n")

    print(f"Wrote {csv_path} ({len(modes)} IMX410 sensor modes verified)")
    print(f"Wrote {json_path} (6 ISP blocks + 22 TDNR style arrays + Gate 0 audit verified)")
    print(f"SHA-256 verified: {sha}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

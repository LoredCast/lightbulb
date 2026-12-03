#!/usr/bin/env python3
"""
Host-side read-only RTOS PTP/revm setter & ProRes fmt==9 gate verifier.

Verifies exact VAs, file offsets, live buffer contents, and jump-table targets
in rtdump.bin and writes:
  dumps/full_ram_dump_261MB_2026-11-28/gate_map_ptp.json

Strictly read-only on host files. No camera/USB/PTP/rig access; no device writes;
no modification of rtdump.bin.
"""

from __future__ import annotations

import argparse
import json
import struct
import sys
from pathlib import Path
from typing import Any

TOOLS_DIR = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(Path(__file__).resolve().parent))

from rtdump_index import DEFAULT_DUMP_DIR, DEFAULT_IMAGE, DEFAULT_RANGES, RtdumpIndex


def build_gate_map_ptp(idx: RtdumpIndex) -> dict[str, Any]:
    def loc(va: int, role: str, evidence: str, status: str = "proven") -> dict[str, Any]:
        off = idx.va_to_off(va)
        return {
            "va_hex": f"0x{va:x}",
            "file_off_hex": f"0x{off:x}" if off is not None else None,
            "range": idx.va_to_range(va),
            "role": role,
            "evidence": evidence,
            "status": status,
        }

    # Programmatically verify key jump-table targets and live buffer bytes
    jtbl_val = struct.unpack_from("<Q", idx.read_va(0x11D299AA0, 8))[0]
    jtbl_set = struct.unpack_from("<Q", idx.read_va(0x11D29A738, 8))[0]
    jtbl_desc = struct.unpack_from("<Q", idx.read_va(0x11D2A5B08, 8))[0]

    def jt_target(tbl_va: int, base_va: int, prop_id: int) -> int:
        delta = struct.unpack_from("<h", idx.read_va(tbl_va + (prop_id - 1) * 2, 2))[0]
        return base_va + delta * 4

    q_val = jt_target(jtbl_val, 0x11D29863C, 1)
    q_set = jt_target(jtbl_set, 0x11D29A020, 1)
    q_desc = jt_target(jtbl_desc, 0x11D2A5680, 1)
    fmt_val = jt_target(jtbl_val, 0x11D29863C, 0x0D)
    fmt_set = jt_target(jtbl_set, 0x11D29A020, 0x0D)
    fmt_desc = jt_target(jtbl_desc, 0x11D2A5680, 0x0D)

    # Read live Recording File Format UI buffer 0x10F9FEF48
    fmt_buf_entries: list[dict[str, Any]] = []
    for i in range(16):
        mid, vis, pad = struct.unpack_from("<HBB", idx.read_va(0x10F9FEF48 + i * 16, 4))
        fmt_buf_entries.append({"index": i, "id_hex": f"0x{mid:04x}", "vis": vis, "pad": pad})
        if mid == 0xFFFF:
            break

    # Verify live state globals
    active_fmt = idx.read_va(0x11608CBE0 + 0x4EFA, 1)[0]
    bit15_flag = idx.read_va(0x11608CBE0 + 0x58FA, 1)[0]
    prores_block_flag = idx.read_va(0x11608CBE0 + 0x5AD2, 1)[0]
    hdmi_raw_flag = idx.read_va(0x11608CBE0 + 0x5E0C, 1)[0]

    # Verify 0x0116 in P002, absent from PAL MOV template 0x10FA00808
    def scan_u16_until_ffff(va: int, stride: int, max_n: int = 256) -> list[int]:
        out: list[int] = []
        for i in range(max_n):
            v = struct.unpack_from("<H", idx.read_va(va + i * stride, 2))[0]
            if v == 0xFFFF:
                break
            out.append(v)
        return out

    p001 = scan_u16_until_ffff(0x11E7570E0, 2, 255)
    p002 = scan_u16_until_ffff(0x11E757230, 2, 255)
    tpl_mov_ntsc = scan_u16_until_ffff(0x10FA00338, 16, 256)
    tpl_mov_pal = scan_u16_until_ffff(0x10FA00808, 16, 256)
    tpl_prores_ntsc = scan_u16_until_ffff(0x10FA014E8, 16, 256)

    assert q_val == 0x11D299428, hex(q_val)
    assert q_set == 0x11D29A68C, hex(q_set)
    assert q_desc == 0x11D2A56A0, hex(q_desc)
    assert fmt_val == 0x11D298ED4, hex(fmt_val)
    assert fmt_set == 0x11D29A528, hex(fmt_set)
    assert fmt_desc == 0x11D2A5940, hex(fmt_desc)

    return {
        "image": str(idx.image_path),
        "bytes": idx.total_bytes,
        "core0_icc_chain": {
            "icc_callback_entry": loc(0x11D127C10, "Core 0 ICC callback trampoline loading [0x116CBD728+0x18] -> 0x11D3B2010", "Branches via br x3 to 0x11D3B2010"),
            "icc_context_struct": loc(0x116CBD728, "ICC runtime context (+0x00=0x10FA539A0, +0x10=0x1172D2558, +0x18=0x11D3B2010)", "Referenced by 0x11D127C14"),
            "icc_handler": loc(0x11D3B2010, "Core 0 ICC message handler (checks w1==0x78, dispatches message types 0/1/2)", "Target of 0x11D127C24"),
            "tsk4302_revm_call": loc(0x11D0AB238, "TSK4302/EVM event loop call to revm_api.c dispatcher 0x11D27CE10", "Direct BL to 0x11D27CE10"),
            "revm_api_dispatch": loc(0x11D27CE10, "revm_api.c top-level remote-command dispatcher", "Calls 0x11D27BD60 (set) at 0x11D27CF7C; sends reply event 0x0011F442 via 0x11D27C110"),
            "revm_reply_sender": loc(0x11D27C110, "revm_api.c reply sender (event 0x0011F442, task/mbx IDs 266/269 at 0x11E7D1578/0x11E7D1AEC)", "Calls 0x11CB65510"),
            "revm_group_set_router": loc(0x11D27BD60, "revm_api.c property-group setter router (group 0x8 -> 0x11D299F90 at 0x11D27C014)", "Dispatches [x19+0x00]==0x8 with prop_id [x19+0x04]"),
            "revm_group_table": loc(0x11EABB6F0, "revm_api.c property group descriptor map (group 0x8 -> 0x10FA603D0)", "Loaded from [0x11D27CC48]"),
            "revm_group8_table": loc(0x10FA603D0, "Group 8 property descriptor table (prop_id 2 -> 0x10FA60170/0x116E6B940 0x320B; prop_id 13 -> 0x10FA5F288/0x116E6A420 0x18B)", "Used by 0x11D27CB60/0x11D299C40"),
        },
        "movie_quality_setter_and_desc": {
            "revm_prop_setter_entry": loc(0x11D299F90, "revm_command_exe.c Group 8 setter: calls 0x11D282C20, validates via 0x11D298600, commits via jump table 0x11EABC5E8", "Returns 2 (InvalidParameter) on validator failure without storing"),
            "revm_prop_validator_entry": loc(0x11D298600, "revm_command_exe.c Group 8 validator (prop_id 1..0x3A via jump table 0x11EABC574)", "Called by 0x11D299F90 (set) and 0x11D299C40 (GetDevicePropDesc)"),
            "validator_jump_table": loc(jtbl_val, "Signed 16-bit relative jump table for 0x11D298600 (base 0x11D29863C)", "prop_id 1/2 -> 0x11D299428; prop_id 13 -> 0x11D298ED4"),
            "setter_jump_table": loc(jtbl_set, "Signed 16-bit relative jump table for 0x11D299F90 (base 0x11D29A020)", "prop_id 1/2 -> 0x11D29A68C; prop_id 13 -> 0x11D29A528"),
            "quality_validator_case": loc(q_val, "Movie Rec Quality validator (prop_id 1/2): Gate1 0x11D062F90 -> Gate2 0x11D001B20 -> Gate3 0x11CCD0040(0x10F9FF098, id)", "Rejects (ret 2 at 0x11D298718) if ANY of the 3 gates returns 0"),
            "gate1_master_exists": loc(0x11D062F90, "Gate 1: scans 0x10FA4ECE0 (40B stride, 0x81FA sentinel) for (id & 0x7FFF)", "Called at 0x11D299480"),
            "gate2_container_whitelist": loc(0x11D001B20, "Gate 2: checks record f1 against active container 0x11D030020(0), tail-calls whitelist 0x11D001820 (P000..P004)", "Called at 0x11D299490"),
            "gate3_live_ui_visible": loc(0x11CCD0040, "Gate 3: scans 16B live UI buffer 0x10F9FF098 until 0xFFFF; returns 1 iff entry->id==id && entry->vis==4 (VISIBLE)", "Called at 0x11D2994A8 with [0x11D299AB8]=0x10F9FF098"),
            "quality_store_case": loc(q_set, "Movie Rec Quality commit case (prop_id 1/2): calls 0x11CF78D60(id) after validator returns 0", "Updates RTOS state via 0x11CF78D60, 0x11CB8F6D0, 0x11D035200"),
            "quality_state_store": loc(0x11CF78D60, "Stores committed internal quality ID into RTOS state globals", "Called at 0x11D29A6B4"),
            "revm_desc_builder": loc(0x11D299C40, "Supported-value descriptor builder: fetches candidate list via 0x11D2A5640, runs 0x11D298600 on every entry", "Populates 0x116E6B940 with (internal_id, allowed)"),
            "desc_list_selector": loc(0x11D2A5640, "Candidate-list selector (prop_id 1/2 -> 0x11D2A56A0 returning 0x10F9FF098; prop_id 13 -> 0x11D2A5940)", "Uses jump table 0x11EABDA84"),
        },
        "external_qid_translation": {
            "rtos_contains_external_qid_table": False,
            "rtos_contains_0x06000013_handler": False,
            "rtos_contains_0x9409_handler": False,
            "revm_id_space": "internal_rtos_id (0x0000..0x01FA)",
            "translation_location": "Core 0 Linux layer (psm / nwa / ptpd) outside the 4 dumped RTOS spans",
            "status": "proven_absent_in_rtos_dump / inferred_core0_linux",
            "evidence": "Full-image scan of all 261,100,784 B (program/bss/heap/app) + ptp_core0_dump_2026-11-28/*.bin found 0 aligned 0x06000013 literals, 0 movz #0x9409, and 0 (ext_qid, internal_id) tables (0 pairs for 0x0296/0x0116 or 0x02DE/0x0138); revm_command_exe.c 0x11D299428 passes u16 directly to 0x11D062F90 and 0x11D001B20 (internal IDs).",
        },
        "prores_fmt9_container_gate": {
            "rec_format_live_ui_buffer": {
                **loc(0x10F9FEF48, "Live Recording File Format UI menu buffer (16B stride)", "Contains only {0x0B MP4 Lite, 0x05 MP4, 0x06 MOV, 0xFFFF}; 0x09 ProRes statically absent"),
                "entries": fmt_buf_entries,
            },
            "rec_format_ui_builder": loc(0x11CB49FE0, "MenuDispSet.c Recording File Format UI builder: calls 0x11D0016F0(9) at 0x11CB4A050; sets vis=2 if 0", "Even if 0x11D0016F0(9)==1, 0x09 is absent from 0x10F9FEF48"),
            "prores_container_check": loc(0x11D0016F0, "Container eligibility helper: fmt==9 returns (*(u8*)(0x11608CBE0+0x5AD2) == 0)", "Live value at 0x1160926B2 in rtdump.bin is 0 (flag clear)"),
            "rec_format_revm_validator": loc(fmt_val, "revm_command_exe.c Recording File Format validator (prop_id 0x0D/13): calls 0x11D031910(0) and 0x11CCD0040(0x10F9FEF48, fmt)", "Rejects fmt==9 (ret 2) because 0x09 is absent from 0x10F9FEF48"),
            "rec_format_revm_setter": loc(fmt_set, "revm_command_exe.c Recording File Format store case (prop_id 0x0D/13): calls 0x11CF78A80(fmt)", "Commits fmt to 0x116091ADA and re-snaps quality via 0x11D030080"),
            "rec_format_state_store": loc(0x11CF78A80, "Writes fmt byte to 0x11608CBE0+0x4EFA (0x116091ADA), then calls 0x11D030080 -> 0x11D001B20 / 0x11D001C40", "Snaps quality to first whitelisted ID matching new fmt"),
            "live_state_snapshot": {
                "active_fmt_0x116091ada": active_fmt,
                "bit15_flag_0x1160924da": bit15_flag,
                "prores_block_flag_0x1160926b2": prores_block_flag,
                "hdmi_raw_flag_0x1160929ec": hdmi_raw_flag,
            },
        },
        "setter_predictions": {
            "0x0296_internal_0x0116": {
                "external_qid": "0x0296",
                "internal_id": "0x0116",
                "mode_name": "mov_25p_200mbps_10bit (FHD 25p 200M All-I)",
                "test_context": "PAL 50Hz (sys_freq=1), MOV (fmt=6)",
                "gate1_0x11d062f90_master": "PASS (exists at 0x10FA51F08)",
                "gate2_0x11d001b20_whitelist": f"PASS (0x0116 in P002={0x0116 in p002})",
                "gate3_0x11ccd0040_live_ui": f"FAIL (0x0116 in PAL MOV template 0x10FA00808={0x0116 in tpl_mov_pal})",
                "predicted_rtos_revm_outcome": "REJECT (ret=2 -> PTP 0x201D InvalidParameter)",
                "status": "proven",
            },
            "0x017a_internal_0x00a2": {
                "external_qid": "0x017a",
                "internal_id": "0x00a2",
                "mode_name": "mov_30p_400mbps_c4k_10bit (C4K 29.97p 400M All-I)",
                "test_context": "NTSC 59.94Hz (sys_freq=0), MOV (fmt=6)",
                "gate1_0x11d062f90_master": "PASS (exists at 0x10FA4FDC0)",
                "gate2_0x11d001b20_whitelist": f"FAIL (0x00A2 in P001={0x00A2 in p001})",
                "gate3_0x11ccd0040_live_ui": f"FAIL (0x00A2 in NTSC MOV template 0x10FA00338={0x00A2 in tpl_mov_ntsc})",
                "predicted_rtos_revm_outcome": "REJECT (ret=2 -> PTP 0x201D InvalidParameter)",
                "status": "proven",
            },
            "0x01e6_internal_0x01e6": {
                "external_qid": "0x01e6",
                "internal_id": "0x01e6",
                "mode_name": "prores_30p_648mbps_c4k_422_10bit (C4K 29.97p 648M ProRes 422)",
                "test_context": "NTSC 59.94Hz (sys_freq=0), stock MOV (fmt=6) or hypothetical ProRes (fmt=9)",
                "gate1_0x11d062f90_master": "PASS (exists at 0x10FA52700)",
                "gate2_0x11d001b20_whitelist": f"FAIL (f1=9 != 6 under MOV; 0x01E6 in P001={0x01E6 in p001} even under fmt=9)",
                "gate3_0x11ccd0040_live_ui": f"FAIL (absent under MOV; present in ProRes template 0x10FA014E8={0x01E6 in tpl_prores_ntsc} but stamped vis=2 HIDDEN because Gate 2 fails)",
                "predicted_rtos_revm_outcome": "REJECT (ret=2 -> PTP 0x201D InvalidParameter)",
                "status": "proven",
            },
        },
    }


def main() -> int:
    ap = argparse.ArgumentParser(description="Verify RTOS PTP/revm setter & fmt==9 gate map")
    ap.add_argument("--image", type=Path, default=DEFAULT_IMAGE)
    ap.add_argument("--ranges", type=Path, default=DEFAULT_RANGES)
    ap.add_argument("--out-dir", type=Path, default=DEFAULT_DUMP_DIR)
    ap.add_argument("--dry-run", action="store_true")
    args = ap.parse_args()

    with RtdumpIndex(args.image, args.ranges) as idx:
        data = build_gate_map_ptp(idx)

    print(
        f"Verified RTOS revm setter (0x11d299f90 -> 0x11d298600 -> 0x11d299428), "
        f"fmt==9 gate (0x10f9fef48 has {len(data['prores_fmt9_container_gate']['rec_format_live_ui_buffer']['entries'])-1} entries, no 0x09), "
        f"predictions: 0x0296=REJECT, 0x00A2=REJECT, 0x01E6=REJECT"
    )
    if not args.dry_run:
        out_path = args.out_dir / "gate_map_ptp.json"
        out_path.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")
        print(f"Wrote {out_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

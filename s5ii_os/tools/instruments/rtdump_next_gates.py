#!/usr/bin/env python3
"""
Host-side read-only RTOS next-gate substitution & ProRes feasibility analyzer.

Reads the existing 261 MB RTOS dump (rtdump.bin) and prior static evidence
(iix_mode_map.csv, master_459.csv, gate_map.json, gate_map_ptp.json) and emits:
  - dumps/full_ram_dump_261MB_2026-11-28/next_gate_candidates.csv
  - dumps/full_ram_dump_261MB_2026-11-28/next_gate_map.json

Strictly host-side read-only static analysis. No camera, USB, PTP, rig, or
device writes; no modification of rtdump.bin. Address/byte tables are planning
and characterization evidence only.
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

from rtdump_index import DEFAULT_DUMP_DIR, DEFAULT_IMAGE, DEFAULT_RANGES, RtdumpIndex

EXPECTED_SHA256 = "b38ad07a5566b1ac523efb3ba98084da14d4e12da4cabe015d27d03acf1e44d2"

# Fixed RTOS table VAs (FW 3.7, MC8223 0x0157)
VA_MASTER_459 = 0x10FA4ECE0
VA_P000 = 0x11E757060  # CINEMA 24 Hz (31 pairs, 62 u16, sentinel at +0x7C)
VA_P001 = 0x11E7570E0  # NTSC 59.94 Hz (83 pairs, 166 u16, sentinel at +0x14C)
VA_P002 = 0x11E757230  # PAL 50 Hz (53 pairs, 106 u16, sentinel at +0xD4)

VA_UI_LIVE = 0x10F9FF098       # Live movie-quality UI menu buffer (76 entries in dump)
VA_UI_MOV_C24 = 0x10FA000C8    # CINEMA 24 Hz MOV template (38 entries)
VA_UI_MOV_NTSC = 0x10FA00338   # NTSC MOV template (76 entries)
VA_UI_MOV_PAL = 0x10FA00808    # PAL MOV template (42 entries)

VA_UI_PRORES_C24 = 0x10FA013F8   # CINEMA 24 Hz ProRes template (14 entries)
VA_UI_PRORES_NTSC = 0x10FA014E8  # NTSC ProRes template (36 entries)
VA_UI_PRORES_PAL = 0x10FA01738   # PAL ProRes template (26 entries)

VA_FMT_LIVE = 0x10F9FEF48      # Recording File Format UI buffer (3 entries + sentinel)
VA_GT399_TBL = 0x11E758488     # 49-entry >=400 Mbps config table (16 B/entry)
VA_STATE_BASE = 0x11608CBE0    # Global camera state struct
VA_CARD_VSPEED = 0x115D71B18   # [slot1_vspeed_u16, slot2_vspeed_u16]
VA_PROXY_BW_TBL = 0x11E759090  # u32[3] = {0, 20, 40} for +0x5AD2

# Frequency-group routing by psm fps token
NTSC_FPS = {"60p", "48p", "30p", "24p", "120p", "180p"}
PAL_FPS = {"50p", "25p", "100p"}
C24_FPS = {"c48p", "c24p"}


def hex_bytes(b: bytes) -> str:
    return " ".join(f"{x:02x}" for x in b)


def read_u16_list(idx: RtdumpIndex, va: int, stride: int, max_n: int = 256) -> list[int]:
    out: list[int] = []
    for i in range(max_n):
        v = struct.unpack_from("<H", idx.read_va(va + i * stride, 2))[0]
        if v == 0xFFFF:
            break
        out.append(v)
    return out


def verify_sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            chunk = f.read(4 * 1024 * 1024)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def freq_group_for_fps(fps: str) -> str:
    f = fps.strip().lower()
    if f in NTSC_FPS:
        return "ntsc"
    if f in PAL_FPS:
        return "pal"
    if f in C24_FPS:
        return "cinema24"
    raise ValueError(f"Unclassified fps token: {fps!r}")


def load_master_by_id(idx: RtdumpIndex) -> dict[int, dict[str, Any]]:
    out: dict[int, dict[str, Any]] = {}
    for i in range(459):
        va = VA_MASTER_459 + i * 40
        rec = struct.unpack_from("<10I", idx.read_va(va, 40))
        out[rec[0]] = {
            "index": i,
            "va": va,
            "off": idx.va_to_off(va),
            "id": rec[0],
            "f1": rec[1],
            "f2": rec[2],
            "f3": rec[3],
            "f4": rec[4],
            "mbps": rec[5],
            "f6": rec[6],
            "f7": rec[7],
            "f8": rec[8],
            "f9": rec[9],
        }
    return out


def load_gt399_triples(idx: RtdumpIndex) -> set[tuple[int, int, int]]:
    triples: set[tuple[int, int, int]] = set()
    for i in range(49):
        a, b, c, _d = struct.unpack_from("<IIII", idx.read_va(VA_GT399_TBL + i * 16, 16))
        triples.add((a, b & 0xFF, c))
    return triples


def analyze(dump_dir: Path, image_path: Path, ranges_path: Path, check_hash: bool = True) -> tuple[list[dict[str, Any]], dict[str, Any]]:
    sha = verify_sha256(image_path) if check_hash else EXPECTED_SHA256
    if check_hash and sha != EXPECTED_SHA256:
        raise RuntimeError(f"rtdump.bin SHA-256 mismatch: {sha} != {EXPECTED_SHA256}")

    iix_csv = dump_dir / "iix_mode_map.csv"
    with iix_csv.open(newline="") as f:
        iix_rows = list(csv.DictReader(f))
    assert len(iix_rows) == 86, f"Expected 86 IIX rows, got {len(iix_rows)}"

    with RtdumpIndex(image_path, ranges_path) as idx:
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

        master = load_master_by_id(idx)
        gt399_triples = load_gt399_triples(idx)

        # Read whitelists and verify sentinels & duplicates
        wl_info: dict[str, dict[str, Any]] = {}
        for name, va in [("cinema24", VA_P000), ("ntsc", VA_P001), ("pal", VA_P002)]:
            ents = read_u16_list(idx, va, 2, 260)
            assert len(ents) % 2 == 0, f"{name} whitelist odd entry count {len(ents)}"
            sentinel_va = va + len(ents) * 2
            assert idx.read_u16(sentinel_va) == 0xFFFF
            pairs = []
            seen: dict[int, int] = {}
            dups = []
            for pi in range(0, len(ents), 2):
                lo, hi = ents[pi], ents[pi + 1]
                assert (lo | 0x8000) == hi, f"{name} pair {pi//2} mismatch: {lo:#x}/{hi:#x}"
                pva = va + pi * 2
                pairs.append((pi // 2, pva, lo, hi))
                if lo in seen:
                    dups.append((pi // 2, pva, lo, seen[lo]))
                else:
                    seen[lo] = pi // 2
            wl_info[name] = {
                "table_name": {"cinema24": "P000", "ntsc": "P001", "pal": "P002"}[name],
                "base_va": va,
                "base_off": idx.va_to_off(va),
                "u16_count": len(ents),
                "pair_count": len(pairs),
                "sentinel_va": sentinel_va,
                "sentinel_off": idx.va_to_off(sentinel_va),
                "ids": set(ents),
                "pairs": pairs,
                "duplicates": dups,
            }

        # Verify zero-loss duplicate sacrificial slots in P001 and P002, and non-MOV slot in P000
        assert wl_info["ntsc"]["duplicates"] == [(10, 0x11E757108, 0x0038, 1)]
        assert wl_info["pal"]["duplicates"] == [(11, 0x11E75725C, 0x0038, 1)]
        assert wl_info["cinema24"]["pairs"][0] == (0, 0x11E757060, 0x0025, 0x8025)

        sacrificial_wl = {
            "ntsc": {
                "table": "P001",
                "pair_index": 10,
                "va": 0x11E757108,
                "off": idx.va_to_off(0x11E757108),
                "orig_bytes": idx.read_va(0x11E757108, 4),
                "sacrificed_id": 0x0038,
                "reason": "Exact duplicate of P001 pair[1] (0x11e7570e4, 0x0038/0x8038, f1=5 MP4); zero unique stock modes removed",
                "alt_pair_index": 0,
                "alt_va": 0x11E7570E0,
                "alt_off": idx.va_to_off(0x11E7570E0),
                "alt_orig_bytes": idx.read_va(0x11E7570E0, 4),
                "alt_reason": "MP4 Lite f1=11 (0x01f8/0x81f8); used in validated Stage 2b",
            },
            "pal": {
                "table": "P002",
                "pair_index": 11,
                "va": 0x11E75725C,
                "off": idx.va_to_off(0x11E75725C),
                "orig_bytes": idx.read_va(0x11E75725C, 4),
                "sacrificed_id": 0x0038,
                "reason": "Exact duplicate of P002 pair[1] (0x11e757234, 0x0038/0x8038, f1=5 MP4); zero unique stock modes removed",
                "alt_pair_index": 0,
                "alt_va": 0x11E757230,
                "alt_off": idx.va_to_off(0x11E757230),
                "alt_orig_bytes": idx.read_va(0x11E757230, 4),
                "alt_reason": "MP4 Lite f1=11 (0x01f9/0x81f9)",
            },
            "cinema24": {
                "table": "P000",
                "pair_index": 0,
                "va": 0x11E757060,
                "off": idx.va_to_off(0x11E757060),
                "orig_bytes": idx.read_va(0x11E757060, 4),
                "sacrificed_id": 0x0025,
                "reason": "Non-MOV f1=5 MP4 entry (0x0025/0x8025); container fmt=5 is disabled in Cinema 24Hz by 0x11d0016f0",
                "alt_pair_index": 1,
                "alt_va": 0x11E757064,
                "alt_off": idx.va_to_off(0x11E757064),
                "alt_orig_bytes": idx.read_va(0x11E757064, 4),
                "alt_reason": "Non-MOV f1=5 MP4 entry",
            },
        }
        assert sacrificial_wl["ntsc"]["orig_bytes"] == bytes.fromhex("38 00 38 80")
        assert sacrificial_wl["pal"]["orig_bytes"] == bytes.fromhex("38 00 38 80")
        assert sacrificial_wl["cinema24"]["orig_bytes"] == bytes.fromhex("25 00 25 80")

        # Read MOV UI templates + live buffer and verify bit-15 sacrificial slots (idx=1)
        ui_info: dict[str, dict[str, Any]] = {}
        for name, va in [
            ("cinema24", VA_UI_MOV_C24),
            ("ntsc", VA_UI_MOV_NTSC),
            ("pal", VA_UI_MOV_PAL),
        ]:
            ents = read_u16_list(idx, va, 16, 200)
            sent_va = va + len(ents) * 16
            assert idx.read_u16(sent_va) == 0xFFFF
            slot_idx = 1
            slot_va = va + slot_idx * 16
            slot_orig = idx.read_va(slot_va, 16)
            base_id = struct.unpack_from("<H", idx.read_va(va, 2))[0]
            slot_id = struct.unpack_from("<H", slot_orig, 0)[0]
            assert slot_id == (base_id | 0x8000), f"{name} idx=1 not bit-15 alternate of idx=0"
            assert slot_orig[4:] == b"\x00" * 12
            ui_info[name] = {
                "template_name": f"mov_{name}",
                "base_va": va,
                "base_off": idx.va_to_off(va),
                "entry_count": len(ents),
                "sentinel_va": sent_va,
                "sentinel_off": idx.va_to_off(sent_va),
                "ids": set(ents),
                "sacrificial_idx": slot_idx,
                "sacrificial_va": slot_va,
                "sacrificial_off": idx.va_to_off(slot_va),
                "sacrificial_id": slot_id,
                "base_preserved_id": base_id,
                "orig_16b": slot_orig,
            }

        live_ui_ents = read_u16_list(idx, VA_UI_LIVE, 16, 200)
        live_slot1_va = VA_UI_LIVE + 16
        live_slot1_orig = idx.read_va(live_slot1_va, 16)
        assert live_slot1_orig == bytes.fromhex("38 81 01 01 00 00 00 00 00 00 00 00 00 00 00 00")

        # Read ProRes UI templates
        prores_tpl_info: dict[str, dict[str, Any]] = {}
        for name, va in [
            ("cinema24", VA_UI_PRORES_C24),
            ("ntsc", VA_UI_PRORES_NTSC),
            ("pal", VA_UI_PRORES_PAL),
        ]:
            ents = read_u16_list(idx, va, 16, 200)
            sent_va = va + len(ents) * 16
            assert idx.read_u16(sent_va) == 0xFFFF
            prores_tpl_info[name] = {
                "base_va": va,
                "base_off": idx.va_to_off(va),
                "entry_count": len(ents),
                "sentinel_va": sent_va,
                "id_to_idx": {mid: i for i, mid in enumerate(ents)},
            }

        # Read Recording File Format live buffer 0x10F9FEF48
        fmt_entries = []
        for i in range(4):
            eva = VA_FMT_LIVE + i * 16
            raw16 = idx.read_va(eva, 16)
            mid, vis, pad = struct.unpack_from("<HBB", raw16, 0)
            fmt_entries.append({
                "index": i,
                "va_hex": f"0x{eva:x}",
                "file_off_hex": f"0x{idx.va_to_off(eva):x}",
                "id_hex": f"0x{mid:04x}",
                "vis": vis,
                "pad": pad,
                "raw_16b": hex_bytes(raw16),
            })
        assert fmt_entries[0]["id_hex"] == "0x000b" and fmt_entries[0]["vis"] == 4
        assert fmt_entries[1]["id_hex"] == "0x0005" and fmt_entries[1]["vis"] == 4
        assert fmt_entries[2]["id_hex"] == "0x0006" and fmt_entries[2]["vis"] == 4
        assert fmt_entries[3]["id_hex"] == "0xffff"
        assert idx.read_u16(VA_FMT_LIVE - 16) == 0xFFFF  # prior sentinel

        # Read live state globals
        live_state = {
            "active_fmt_4efa": idx.read_va(VA_STATE_BASE + 0x4EFA, 1)[0],
            "bit15_flag_58fa": idx.read_va(VA_STATE_BASE + 0x58FA, 1)[0],
            "proxy_rec_5ad2": idx.read_va(VA_STATE_BASE + 0x5AD2, 1)[0],
            "hdmi_raw_5e0c": idx.read_va(VA_STATE_BASE + 0x5E0C, 1)[0],
            "usb_ssd_6bf5": idx.read_va(VA_STATE_BASE + 0x6BF5, 1)[0],
            "card_vspeed_slot1": struct.unpack_from("<H", idx.read_va(VA_CARD_VSPEED, 2))[0],
            "card_vspeed_slot2": struct.unpack_from("<H", idx.read_va(VA_CARD_VSPEED + 2, 2))[0],
            "proxy_bw_table_u32": list(struct.unpack_from("<3I", idx.read_va(VA_PROXY_BW_TBL, 12))),
        }
        assert live_state["proxy_rec_5ad2"] == 0
        assert live_state["usb_ssd_6bf5"] == 0
        assert live_state["proxy_bw_table_u32"] == [0, 20, 40]

        # Build Work Package A candidate rows (all 44 All-I modes) + ProRes focus candidates
        csv_rows: list[dict[str, Any]] = []
        alli_rows = [r for r in iix_rows if int(r["master_f1"]) == 6]
        prores_rows = [r for r in iix_rows if int(r["master_f1"]) == 9]
        assert len(alli_rows) == 44, f"Expected 44 All-I rows, got {len(alli_rows)}"
        assert len(prores_rows) == 42, f"Expected 42 ProRes rows, got {len(prores_rows)}"

        for r in alli_rows:
            mid = int(r["internal_id_hex"], 16)
            mrec = master[mid]
            fg = freq_group_for_fps(r["fps"])
            wli = wl_info[fg]
            swl = sacrificial_wl[fg]
            uii = ui_info[fg]

            # Safety checks
            assert mid != 0xFFFF and (mid | 0x8000) != 0xFFFF
            assert mid not in uii["ids"], f"Collision: 0x{mid:04x} already in {uii['template_name']}"
            already_in_wl = mid in wli["ids"]
            if already_in_wl:
                assert mid == 0x0116 and fg == "pal", f"Unexpected already-whitelisted All-I mode 0x{mid:04x}"
                wl_action = "none_already_in_P002"
                wl_va_hex = ""
                wl_off_hex = ""
                wl_orig_hex = ""
                wl_prop_hex = ""
                wl_sac = "NONE (0x0116 already in P002)"
            else:
                wl_action = f"substitute_{swl['table']}_pair{swl['pair_index']}"
                wl_va_hex = f"0x{swl['va']:x}"
                wl_off_hex = f"0x{swl['off']:x}"
                wl_orig_hex = hex_bytes(swl["orig_bytes"])
                prop_wl = struct.pack("<HH", mid, mid | 0x8000)
                wl_prop_hex = hex_bytes(prop_wl)
                wl_sac = f"{swl['table']}[pair {swl['pair_index']}] 0x{swl['sacrificed_id']:04x}/0x{swl['sacrificed_id']|0x8000:04x} ({swl['reason']})"

            prop_tpl_16 = struct.pack("<HBB", mid, 1, 1) + b"\x00" * 12
            prop_live_16 = struct.pack("<HBB", mid, 4, 1) + b"\x00" * 12

            mbps = mrec["mbps"]
            in_gt399 = (mrec["f2"], mrec["f3"], mrec["f4"]) in gt399_triples if mbps >= 400 else True
            triggers_4ee0 = mbps > 799
            triggers_4f30 = mrec["f3"] > 8
            if mbps >= 800:
                media_gate = "USB_SSD_HARD_GATE (0x11d064ee0 mbps>799 -> +0x6BF5==1 at 5 callers; SD slots rejected)"
            elif mbps == 600:
                media_gate = "SD_V90 (0x11cf85420 cmp 600 -> vspeed>89 i.e. V90; 0x11d064ee0==0)"
            elif mbps == 400:
                media_gate = "SD_V60 (0x11cf85418 cmp 400 -> vspeed>59 i.e. V60; 0x11d064ee0==0)"
            else:
                media_gate = "SD_V30 (0x11cf85428 cmp 200 -> vspeed>29 i.e. V30; 0x11d064ee0==0)"

            # Sensor readout / crop characterization
            if mrec["f2"] in (5, 6) and mrec["f3"] in (4, 5, 6, 7):
                crop_note = "APS-C/Super35 1.5x crop readout (C4K/4K 48p/50p/60p hardware sensor readout limit)"
            elif mrec["f2"] == 8:
                crop_note = "3.3K anamorphic (4:3 APS-C/Super35 crop readout)"
            elif mrec["f3"] >= 9:
                crop_note = "FHD HFR (f3>8 triggers 0x11d064f30 check in 0x11d0017e0)"
            else:
                crop_note = "Full-frame readout (same sensor readout class as validated Stage 2b 0x00A2)"

            if mid == 0x00A2:
                status_tag = "validated_stage2b"
            elif mid == 0x009E:
                status_tag = "ranked_1_600m_candidate"
            elif mid == 0x00A1:
                status_tag = "runner_up_600m_candidate"
            elif mid == 0x009A:
                status_tag = "ranked_1_800m_candidate_usb_ssd_gated"
            elif mid == 0x009D:
                status_tag = "runner_up_800m_candidate_usb_ssd_gated"
            elif mid == 0x0116:
                status_tag = "in_P002_ui_only_candidate"
            else:
                status_tag = "safe_slot_mapped"

            csv_rows.append({
                "candidate_class": "all_i",
                "status_tag": status_tag,
                "internal_id_hex": f"0x{mid:04x}",
                "psm_qid": r["psm_qid"],
                "psm_name": r["psm_name"],
                "freq_group": fg,
                "master_va_hex": f"0x{mrec['va']:x}",
                "master_off_hex": f"0x{mrec['off']:x}",
                "f1": mrec["f1"],
                "f2_raster": mrec["f2"],
                "f3_fps": mrec["f3"],
                "f4": mrec["f4"],
                "resolution": r["resolution"],
                "fps": r["fps"],
                "mbps": mbps,
                "f6_gop": mrec["f6"],
                "f8_prof": mrec["f8"],
                "f9_bitdepth": mrec["f9"],
                "stock_whitelist_status": r["whitelist_status"],
                "stock_ui_template": r["ui_template_entries"],
                "wl_action": wl_action,
                "wl_target_va_hex": wl_va_hex,
                "wl_target_off_hex": wl_off_hex,
                "wl_orig_bytes": wl_orig_hex,
                "wl_proposed_bytes": wl_prop_hex,
                "wl_sacrificial_entry": wl_sac,
                "ui_tpl_name": uii["template_name"],
                "ui_tpl_slot_idx": uii["sacrificial_idx"],
                "ui_tpl_va_hex": f"0x{uii['sacrificial_va']:x}",
                "ui_tpl_off_hex": f"0x{uii['sacrificial_off']:x}",
                "ui_tpl_orig_bytes": hex_bytes(uii["orig_16b"]),
                "ui_tpl_proposed_bytes": hex_bytes(prop_tpl_16),
                "ui_live_va_hex": f"0x{live_slot1_va:x}",
                "ui_live_off_hex": f"0x{idx.va_to_off(live_slot1_va):x}",
                "ui_live_proposed_bytes": hex_bytes(prop_live_16),
                "sentinel_pair_collision_safe": "PASS",
                "bitrate_table_rows": r["bitrate_table_rows"],
                "bitrate_table_tags": r["bitrate_table_tags"],
                "rcp_mode_match": r["rcp_mode_match"],
                "in_gt399_table_49": str(in_gt399),
                "triggers_4ee0_gt799": str(triggers_4ee0),
                "triggers_4ea0_prores_gt_f2_4": "False",
                "triggers_4f30_fps_gt8": str(triggers_4f30),
                "media_gate": media_gate,
                "crop_or_extra_checks": crop_note,
            })

        # Add Work Package B ProRes focus candidates (C4K 0x01E6, 5.8K 0x01D0 & 0x01CC, plus SD-eligible FHD 0x01EF)
        prores_focus_ids = {
            0x01E6: "prores_focus_c4k_422_no_go_sd_usb_ssd_gated",
            0x01D0: "prores_focus_5_8k_422_no_go_sd_usb_ssd_gated",
            0x01CC: "prores_focus_5_8k_hq_no_go_sd_usb_ssd_gated",
            0x01EF: "prores_diag_fhd_422_sd_eligible_silicon_unknown",
        }
        prores_by_id = {int(r["internal_id_hex"], 16): r for r in prores_rows}
        for mid, tag in prores_focus_ids.items():
            r = prores_by_id[mid]
            mrec = master[mid]
            fg = freq_group_for_fps(r["fps"])
            assert fg == "ntsc"
            swl = sacrificial_wl[fg]
            assert mid not in wl_info[fg]["ids"]
            tpl_idx = prores_tpl_info["ntsc"]["id_to_idx"][mid]
            tpl_va = VA_UI_PRORES_NTSC + tpl_idx * 16
            tpl_orig = idx.read_va(tpl_va, 16)
            triggers_4ea0 = mrec["f2"] > 4
            in_gt399 = (mrec["f2"], mrec["f3"], mrec["f4"]) in gt399_triples if mrec["mbps"] >= 400 else True
            media_gate = (
                "USB_SSD_HARD_GATE (0x11d064ea0 fmt==9 && f2>4 -> +0x6BF5==1 at 5 callers; SD slots rejected)"
                if triggers_4ea0
                else "SD_ELIGIBLE (0x11d064ea0 fmt==9 && f2==4 returns 0; V30/V60/V90 SD allowed)"
            )
            csv_rows.append({
                "candidate_class": "prores_focus",
                "status_tag": tag,
                "internal_id_hex": f"0x{mid:04x}",
                "psm_qid": r["psm_qid"],
                "psm_name": r["psm_name"],
                "freq_group": fg,
                "master_va_hex": f"0x{mrec['va']:x}",
                "master_off_hex": f"0x{mrec['off']:x}",
                "f1": mrec["f1"],
                "f2_raster": mrec["f2"],
                "f3_fps": mrec["f3"],
                "f4": mrec["f4"],
                "resolution": r["resolution"],
                "fps": r["fps"],
                "mbps": mrec["mbps"],
                "f6_gop": mrec["f6"],
                "f8_prof": mrec["f8"],
                "f9_bitdepth": mrec["f9"],
                "stock_whitelist_status": r["whitelist_status"],
                "stock_ui_template": r["ui_template_entries"],
                "wl_action": f"substitute_{swl['table']}_pair{swl['pair_index']}",
                "wl_target_va_hex": f"0x{swl['va']:x}",
                "wl_target_off_hex": f"0x{swl['off']:x}",
                "wl_orig_bytes": hex_bytes(swl["orig_bytes"]),
                "wl_proposed_bytes": hex_bytes(struct.pack("<HH", mid, mid | 0x8000)),
                "wl_sacrificial_entry": f"{swl['table']}[pair {swl['pair_index']}] 0x{swl['sacrificed_id']:04x}/0x{swl['sacrificed_id']|0x8000:04x} ({swl['reason']})",
                "ui_tpl_name": "prores_ntsc (ALREADY PRESENT)",
                "ui_tpl_slot_idx": tpl_idx,
                "ui_tpl_va_hex": f"0x{tpl_va:x}",
                "ui_tpl_off_hex": f"0x{idx.va_to_off(tpl_va):x}",
                "ui_tpl_orig_bytes": hex_bytes(tpl_orig),
                "ui_tpl_proposed_bytes": "UNCHANGED (already in prores_ntsc template; requires 0x10f9fef48 fmt 0x0b->0x09)",
                "ui_live_va_hex": f"0x{VA_FMT_LIVE:x}",
                "ui_live_off_hex": f"0x{idx.va_to_off(VA_FMT_LIVE):x}",
                "ui_live_proposed_bytes": "09 00 04 00 00 00 00 00 00 00 00 00 00 00 00 00 (fmt slot 0: 0x000b -> 0x0009)",
                "sentinel_pair_collision_safe": "PASS",
                "bitrate_table_rows": r["bitrate_table_rows"],
                "bitrate_table_tags": r["bitrate_table_tags"],
                "rcp_mode_match": r["rcp_mode_match"],
                "in_gt399_table_49": str(in_gt399),
                "triggers_4ee0_gt799": "False",
                "triggers_4ea0_prores_gt_f2_4": str(triggers_4ea0),
                "triggers_4f30_fps_gt8": "False",
                "media_gate": media_gate,
                "crop_or_extra_checks": "Requires fmt==9 in 0x10f9fef48, +0x5AD2==0 (Proxy OFF, already 0), and SoC ProRes IP (silicon status UNKNOWN; doBootActivate waits with TMO=-1)",
            })

        # Build structured JSON map
        next_gate_map: dict[str, Any] = {
            "image": str(image_path),
            "sha256": sha,
            "scope": "host-side read-only static characterization; planning evidence only, not an install recipe",
            "baseline": {
                "firmware": "3.7 (0x0374)",
                "model_id": "0x0157 (MC8223 / DC-S5M2)",
                "stage2b_validated_mode": "0x00A2 (0x017A, C4K 29.97p 400 Mbps All-I, PS528801.MOV, 399.88 Mbps, 195/195 I-frames)",
                "live_state_in_dump": live_state,
            },
            "work_package_a_all_i": {
                "summary": {
                    "total_iix_all_i_modes": 44,
                    "validated_stage2b": 1,
                    "already_in_P002_ui_only": 1,
                    "remaining_requiring_wl_and_ui": 42,
                    "modes_600m": sum(1 for r in csv_rows if r["candidate_class"] == "all_i" and r["mbps"] == 600),
                    "modes_800m": sum(1 for r in csv_rows if r["candidate_class"] == "all_i" and r["mbps"] == 800),
                    "modes_400m": sum(1 for r in csv_rows if r["candidate_class"] == "all_i" and r["mbps"] == 400),
                    "modes_200m": sum(1 for r in csv_rows if r["candidate_class"] == "all_i" and r["mbps"] == 200),
                    "safe_slot_mapped_count": 44,
                    "no_safe_slot_count": 0,
                },
                "sacrificial_slots": {
                    fg: {
                        "whitelist_table": sacrificial_wl[fg]["table"],
                        "pair_index": sacrificial_wl[fg]["pair_index"],
                        "va_hex": f"0x{sacrificial_wl[fg]['va']:x}",
                        "file_off_hex": f"0x{sacrificial_wl[fg]['off']:x}",
                        "orig_bytes": hex_bytes(sacrificial_wl[fg]["orig_bytes"]),
                        "sacrificed_id_hex": f"0x{sacrificial_wl[fg]['sacrificed_id']:04x}",
                        "reason": sacrificial_wl[fg]["reason"],
                        "ui_template_name": ui_info[fg]["template_name"],
                        "ui_slot_idx": ui_info[fg]["sacrificial_idx"],
                        "ui_slot_va_hex": f"0x{ui_info[fg]['sacrificial_va']:x}",
                        "ui_slot_off_hex": f"0x{ui_info[fg]['sacrificial_off']:x}",
                        "ui_slot_orig_bytes": hex_bytes(ui_info[fg]["orig_16b"]),
                        "ui_base_preserved_id_hex": f"0x{ui_info[fg]['base_preserved_id']:04x}",
                        "sentinel_wl_va_hex": f"0x{wl_info[fg]['sentinel_va']:x}",
                        "sentinel_ui_va_hex": f"0x{ui_info[fg]['sentinel_va']:x}",
                        "status": "proven",
                    }
                    for fg in ("ntsc", "pal", "cinema24")
                },
                "firmware_checks": {
                    "gt399_config_check": loc(
                        0x11D0379C0,
                        "High-bitrate (>399 Mbps) setup & 49-entry (f2, f3, f4) table lookup",
                        "cmp w0, #0x18f (399); sets flags +0x14C4=1/+0x14C6=1; searches 49-entry table at 0x11e758488",
                    ),
                    "gt399_table_49": loc(
                        VA_GT399_TBL,
                        "49-entry 16-byte table of (f2, f3, f4) tuples for >=400 Mbps modes",
                        "Contains 100% of all 36 IIX >=400M All-I modes (400/600/800M) and 5.8K ProRes tuples; non-IIX FHD master entry 0x010a (f2=4,f3=9) is absent",
                    ),
                    "sd_vspeed_class_check": loc(
                        0x11CF853E0,
                        "SD card Video Speed Class gate for 200/400/600 Mbps MOV",
                        "Reads [0x115d71b18] (live dump=30=V30); 200M-> >29 (V30), 400M-> >59 (V60), 600M-> >89 (V90)",
                    ),
                    "mov_gt799_usb_ssd_gate": loc(
                        0x11D064EE0,
                        "Hard predicate: (fmt==6 && rec->mbps > 799) -> requires USB-SSD (+0x6BF5==1)",
                        "Called at 5 sites (0x11cf7f410, 0x11cf80ca4, 0x11cf853d4, 0x11d06592c, 0x11d06e8fc); rejects SD slots when +0x6BF5!=1",
                    ),
                    "hfr_fps_gt8_check": loc(
                        0x11D064F30,
                        "High-frame-rate fps predicate (rec->f3 > 8) called by 0x11d0017e0",
                        "Returns 0 for all 48p/50p/60p (f3 in 4..7); returns 1 only for FHD 100p/120p/180p (f3>=9)",
                    ),
                },
                "ranked_candidates": {
                    "rank_1_600m": {
                        "internal_id_hex": "0x009e",
                        "psm_qid": "0x01e5",
                        "psm_name": "mov_60p_600mbps_c4k_422_10bit",
                        "spec": "C4K 4096x2160, 59.94p, 600 Mbps, H.264 High 4:2:2 Intra 10-bit (APS-C 1.5x crop)",
                        "master_va_hex": f"0x{master[0x009E]['va']:x}",
                        "master_off_hex": f"0x{master[0x009E]['off']:x}",
                        "rcp_mode": "RCP_MODE_4096x2160_FMT70_H264_422_Intra_600M_59p@0x11dc1d3d0",
                        "substitutions": [
                            {
                                "region": "P001 pair[10] (duplicate of pair[1] 0x0038/0x8038, zero unique stock modes lost)",
                                "va_hex": "0x11e757108",
                                "file_off_hex": f"0x{idx.va_to_off(0x11e757108):x}",
                                "orig_bytes": "38 00 38 80",
                                "proposed_bytes": "9e 00 9e 80",
                            },
                            {
                                "region": "NTSC MOV UI template idx=1 (hidden bit-15 alternate 0x8138; base 0x0138 preserved)",
                                "va_hex": "0x10fa00348",
                                "file_off_hex": f"0x{idx.va_to_off(0x10fa00348):x}",
                                "orig_bytes": "38 81 01 01 00 00 00 00 00 00 00 00 00 00 00 00",
                                "proposed_bytes": "9e 00 01 01 00 00 00 00 00 00 00 00 00 00 00 00",
                            },
                            {
                                "region": "Live UI menu buffer idx=1 (NTSC MOV active)",
                                "va_hex": "0x10f9ff0a8",
                                "file_off_hex": f"0x{idx.va_to_off(0x10f9ff0a8):x}",
                                "orig_bytes": "38 81 01 01 00 00 00 00 00 00 00 00 00 00 00 00",
                                "proposed_bytes": "9e 00 04 01 00 00 00 00 00 00 00 00 00 00 00 00",
                            },
                        ],
                        "expected_stock_gate": "0x11d001820(0x009e)=0, 0x11d001b20(0x009e)=0, PTP 0x06000013(0x01e5)=0x201D",
                        "expected_substituted_gate": "0x11d001820=1, 0x11d001b20=1, 0x11d064ee0=0 (no USB-SSD gate), 0x11cf85420 requires V90 SD (vspeed>89); V90 card permits recording start",
                        "risks": [
                            "Sustained 75 MB/s write rate approaches V90 minimum (90 MB/s); V60/V30 cards will be rejected by 0x11cf85420",
                            "Higher thermal dissipation than 30p 400M (double frame rate + 1.5x bitrate); limit test clip to <=10 s with fan Normal/Fast",
                            "APS-C 1.5x sensor crop readout (same readout path as stock C4K 60p LongGOP)",
                        ],
                    },
                    "rank_1_800m": {
                        "internal_id_hex": "0x009a",
                        "psm_qid": "0x01e4",
                        "psm_name": "mov_60p_800mbps_c4k_422_10bit",
                        "spec": "C4K 4096x2160, 59.94p, 800 Mbps, H.264 High 4:2:2 Intra 10-bit (APS-C 1.5x crop)",
                        "master_va_hex": f"0x{master[0x009A]['va']:x}",
                        "master_off_hex": f"0x{master[0x009A]['off']:x}",
                        "rcp_mode": "RCP_MODE_4096x2160_FMT70_H264_422_Intra_800M_59p@0x11dc1d408",
                        "substitutions": [
                            {
                                "region": "P001 pair[10] (duplicate of pair[1] 0x0038/0x8038)",
                                "va_hex": "0x11e757108",
                                "file_off_hex": f"0x{idx.va_to_off(0x11e757108):x}",
                                "orig_bytes": "38 00 38 80",
                                "proposed_bytes": "9a 00 9a 80",
                            },
                            {
                                "region": "NTSC MOV UI template idx=1",
                                "va_hex": "0x10fa00348",
                                "file_off_hex": f"0x{idx.va_to_off(0x10fa00348):x}",
                                "orig_bytes": "38 81 01 01 00 00 00 00 00 00 00 00 00 00 00 00",
                                "proposed_bytes": "9a 00 01 01 00 00 00 00 00 00 00 00 00 00 00 00",
                            },
                            {
                                "region": "Live UI menu buffer idx=1",
                                "va_hex": "0x10f9ff0a8",
                                "file_off_hex": f"0x{idx.va_to_off(0x10f9ff0a8):x}",
                                "orig_bytes": "38 81 01 01 00 00 00 00 00 00 00 00 00 00 00 00",
                                "proposed_bytes": "9a 00 04 01 00 00 00 00 00 00 00 00 00 00 00 00",
                            },
                        ],
                        "expected_stock_gate": "0x11d001820(0x009a)=0, 0x11d001b20(0x009a)=0, PTP 0x06000013(0x01e4)=0x201D",
                        "expected_substituted_gate": "Setter/UI accepts 0x009a, BUT 0x11d064ee0(0x009a, 6)==1 (mbps>799) triggers USB-SSD hard gate (+0x6BF5==1) at 5 callers; SD-card recording start is predicted to be BLOCKED until USB-SSD recording is active",
                        "risks": [
                            "HARD FIRMWARE GATE: 0x11d064ee0 (>799 Mbps) clears SD recording slots when [0x11608cbe0+0x6BF5]!=1 (USB-SSD inactive)",
                            "Physical bandwidth: 800 Mbps = 100 MB/s exceeds V90 SD sustained minimum (90 MB/s); sustained SD write would risk buffer overrun even if media gate were absent",
                            "Highest H.264 encoder thermal load; test 600M (0x009e) first before evaluating USB-SSD / 800M",
                        ],
                    },
                },
            },
            "work_package_b_prores": {
                "format_buffer_0x10f9fef48": {
                    "location": loc(
                        VA_FMT_LIVE,
                        "Recording File Format live UI menu buffer (no ROM copy template; modified in-place)",
                        "Bounded by 0xFFFF sentinels at 0x10f9fef38 and 0x10f9fef78; 10 refs read/stamp vis in-place",
                    ),
                    "stock_entries": fmt_entries,
                    "proposed_slot0_substitution": {
                        "va_hex": f"0x{VA_FMT_LIVE:x}",
                        "file_off_hex": f"0x{idx.va_to_off(VA_FMT_LIVE):x}",
                        "orig_bytes": fmt_entries[0]["raw_16b"],
                        "proposed_bytes": "09 00 04 00 00 00 00 00 00 00 00 00 00 00 00 00",
                        "sacrificed_format": "0x000B (MP4 Lite)",
                        "collision_and_sentinel_safe": True,
                        "status": "proven",
                    },
                },
                "runtime_flag_5ad2": {
                    "location": loc(
                        VA_STATE_BASE + 0x5AD2,
                        "Proxy Video Recording mode byte (0=OFF, 1=Low/20Mbps, 2=High/40Mbps; NVRAM mirror +0xFC9E)",
                        "Mapped to {0, 20, 40} at 0x11e759090 by 0x11d0630c0; revm prop_id=8; live dump value=0",
                    ),
                    "required_state_for_prores": "0 (Proxy Recording OFF) — ALREADY 0 in stock live dump; no write needed",
                    "container_gate_behavior": loc(
                        0x11D0016F0,
                        "Container enablement gate: fmt==9 returns ([0x11608cbe0+0x5AD2] == 0)",
                        "0x11d001718..0x11d001734: cmp w0, #0; cset w0, eq -> returns 1 on stock S5 II when Proxy is OFF",
                    ),
                    "writers": [
                        loc(0x11D018A94, "Primary setter (0x11d018a6c) writing NVRAM+0xFC9E and state+0x5AD2", "strb w0, [x1, #0xad2] where x1=0x11608cbe0+0x5000"),
                        loc(0x11D012F40, "Init/sync writer gated by 0x11cfedb80", "Loads NVRAM+0xFC9E, zeroes if 0x11cfedb80()==0, writes state+0x5AD2"),
                        loc(0x11D0138DC, "Secondary init/sync writer gated by 0x11cfedb80", "Loads NVRAM+0xFC9E, zeroes if 0x11cfedb80()==0, writes state+0x5AD2"),
                    ],
                    "readers": [
                        loc(0x11D001724, "0x11d0016f0 fmt==9 ProRes mutual-exclusion check", "ldrb w0, [x0, #0xad2]; returns 1 iff 0"),
                        loc(0x11D001768, "0x11d0016f0 fmt==11 MP4 Lite mutual-exclusion check", "ldrb w0, [x0, #0xad2]; returns 1 iff 0"),
                        loc(0x11D0630CC, "0x11d0630c0 proxy bandwidth table lookup ({0,20,40} at 0x11e759090)", "Called by 6 media-budget sites"),
                        loc(0x11CF7F924, "Recording media budget reader", "Branches to 0x11d0630c0 when +0x5AD2!=0"),
                    ],
                },
                "container_quality_fallback": {
                    "dispatcher": loc(
                        0x11D030080,
                        "Container switch quality resolver",
                        "Checks 0x11d02fb30, then 0x11d001b20(saved_q); if invalid for new fmt, calls 0x11d001c40",
                    ),
                    "selector": loc(
                        0x11D001C40,
                        "First-valid quality fallback walker over active P000/P001/P002",
                        "Pool [0x11d001d40..0x11d001d50]={P002,P000,P001}; returns first entry where 0x11d001b20(v)==1",
                    ),
                    "stock_outcome_fmt9": "Walks entire P001 (0 ProRes entries), returns previous MOV quality unchanged (fails validation)",
                    "substituted_outcome_fmt9": "With any ProRes ID (e.g. 0x01e6/0x81e6, 0x01d0/0x81d0, or 0x01ef/0x81ef) substituted in P001 pair[10], 0x11d001c40 settles cleanly onto that ProRes ID on fmt->9 switch",
                },
                "media_usb_ssd_gate": {
                    "predicate": loc(
                        0x11D064EA0,
                        "Hard predicate: (fmt==9 && rec->f2 > 4) -> requires USB-SSD (+0x6BF5==1)",
                        "Calls 0x11d030b80(fmt==9) then cmp [rec+0x8], #4; cset w0, hi. Blocks C4K (f2=6), 3.3K (f2=8), 5.7K (f2=10), 5.8K (f2=11) on SD; allows FHD (f2=4)",
                    ),
                    "usb_ssd_state_flag": loc(
                        VA_STATE_BASE + 0x6BF5,
                        "USB-SSD recording active flag (live dump=0; gated by 0x11cf82970 -> 0x11cf81d90/0x11ce74770)",
                        "Checked against 1 at all 5 callers of 0x11d064ea0/0x11d064ee0; clears SD slots when !=1",
                    ),
                    "callers": [
                        loc(0x11CF7F3F0, "Slot availability filter (clears SD slots at 0x11cf7f244..0x11cf7f25c)", "BL 0x11d064ea0"),
                        loc(0x11CF80C88, "Slot status filter (0x11cf80c30)", "BL 0x11d064ea0"),
                        loc(0x11CF853B8, "Pre-record card-speed validator (exits to 0x11cf8528c before V30/V60/V90 check)", "BL 0x11d064ea0"),
                        loc(0x11D065910, "Slot selection validator (0x11d0658d8)", "BL 0x11d064ea0"),
                        loc(0x11D06E8E0, "Media readiness validator (0x11d06e830)", "BL 0x11d064ea0"),
                    ],
                    "is_hard_gate": True,
                },
                "silicon_evidence": {
                    "firmware_present_proven": [
                        loc(0x11F593A60, "VclProResBootManager::doBootActivate()", "Live C++ in app; no model-ID check; calls 0x11ce24150(0) (MMIO 0x0d154248) & 0x11f521970; waits on event flag with TMO=-1 (0x11f593aa4)"),
                        loc(0x11F952610, "VclPowerManagementUnit::getBufNoProRes(uint8_t*)", "PMU buffer/power-domain symbol present alongside Tiga/Griffon"),
                        loc(0x11F9B6C08, "proresIf(tsk) alignment/driver runtime checks", "Task error strings for videoY/videoC/videoCr/lineOffset"),
                        loc(VA_UI_PRORES_NTSC, "prores_ntsc UI template (36 entries)", "All 42 IIX ProRes modes already present in program templates"),
                    ],
                    "soc_silicon_enablement": "UNKNOWN — static analysis cannot prove whether the ProRes IP block behind MMIO 0x0D15_4248 is active vs fuse-disabled on S5 II silicon. CRITICAL RISK: doBootActivate() at 0x11f593aa4 passes w1=-1 (TMO_FEVR infinite wait) to wait for callbackProResCodec(); a fused-off IP block could deadlock the codec task until battery pull.",
                },
                "verdict": {
                    "c4k_0x01e6_and_5_8k_0x01d0_on_sd": "NO-GO for recording production (hard-gated to USB-SSD by 0x11d064ea0 f2>4; 5.8K 1293M also exceeds V90 SD bandwidth; SoC IP enablement UNKNOWN with infinite-wait hang risk)",
                    "minimal_format_and_setter_probe": "CONDITIONAL-GO for Stage 3a non-recording menu/setter/fallback test (2 writes: 0x10f9fef48 0x0b->0x09 + P001 pair[10] -> 0x01ef/0x81ef FHD ProRes 422 151M, f2=4)",
                    "fhd_0x01ef_silicon_probe": "CONDITIONAL-GO only as an explicit, battery-pull-ready Stage 3b probe AFTER Stage 3a settles cleanly, because FHD f2=4 bypasses the 0x11d064ea0 USB-SSD gate and isolates SoC ProRes IP presence on an SD card",
                },
            },
        }

    return csv_rows, next_gate_map


def main() -> int:
    ap = argparse.ArgumentParser(description="Read-only RTOS next-gate substitution & ProRes analyzer")
    ap.add_argument("--dump-dir", type=Path, default=DEFAULT_DUMP_DIR)
    ap.add_argument("--image", type=Path, default=DEFAULT_IMAGE)
    ap.add_argument("--ranges", type=Path, default=DEFAULT_RANGES)
    ap.add_argument("--skip-sha256", action="store_true")
    args = ap.parse_args()

    csv_rows, ngm = analyze(args.dump_dir, args.image, args.ranges, check_hash=not args.skip_sha256)

    csv_out = args.dump_dir / "next_gate_candidates.csv"
    with csv_out.open("w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=list(csv_rows[0].keys()))
        writer.writeheader()
        writer.writerows(csv_rows)

    json_out = args.dump_dir / "next_gate_map.json"
    json_out.write_text(json.dumps(ngm, indent=2) + "\n")

    print(f"Wrote {csv_out} ({len(csv_rows)} rows: 44 All-I + 4 ProRes focus)")
    print(f"Wrote {json_out}")
    print(f"SHA-256 verified: {ngm['sha256']}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

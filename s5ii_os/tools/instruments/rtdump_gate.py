#!/usr/bin/env python3
"""
Host-side read-only RTOS movie-quality gate, master-table, and IIX-mode mapper.

Decodes all 459 × 40-byte records at VA 0x1_0FA4_ECE0, maps all 86 S5 IIX-only
modes to internal RTOS IDs / whitelists / UI templates / encoder bitrate rows,
and emits:
  - dumps/full_ram_dump_261MB_2026-11-28/master_459.csv
  - dumps/full_ram_dump_261MB_2026-11-28/iix_mode_map.csv
  - dumps/full_ram_dump_261MB_2026-11-28/gate_map.json

Strictly read-only on host files. No camera/USB/PTP/rig access; no device writes;
no modification of rtdump.bin.
"""

from __future__ import annotations

import argparse
import csv
import json
import re
import struct
import sys
from collections import defaultdict
from pathlib import Path
from typing import Any

TOOLS_DIR = Path(__file__).resolve().parent.parent
LANTERN_ROOT = TOOLS_DIR.parent
REPO_ROOT = LANTERN_ROOT.parent
sys.path.insert(0, str(Path(__file__).resolve().parent))

from rtdump_index import DEFAULT_DUMP_DIR, DEFAULT_IMAGE, DEFAULT_RANGES, RtdumpIndex
from rtdump_tables import (
    DEFAULT_CSV86,
    DEFAULT_TSV,
    MASTER_F1_NAMES,
    MASTER_RECORD_BYTES,
    MASTER_TABLE_SENTINEL,
    MASTER_TABLE_VA,
    load_mode_reference,
)

BITRATE_TABLE_VA = 0x11E6C47FC
BITRATE_TABLE_ROWS = 650
BITRATE_RECORD_BYTES = 0x3C

LIVE_UI_BUFFER_VA = 0x10F9FF098
UI_TEMPLATES_START_VA = 0x10F9FFE18
UI_TEMPLATES_END_VA = 0x10FA01C00

# Proven from evm_recmovr.c + ProRes/MOV bitrates + P000..P004 cross-check
W2_RASTER_LABELS: dict[int, tuple[str, str]] = {
    0: ("sd_or_vga", "inferred"),
    1: ("sd_or_hvga", "inferred"),
    2: ("720p_hd_legacy", "inferred"),
    3: ("hd_1280x720", "inferred"),
    4: ("fhd_1920x1080", "proven"),
    5: ("4k_3840x2160", "proven"),
    6: ("c4k_4096x2160", "proven"),
    7: ("3.5k_or_legacy", "inferred"),
    8: ("3.3k_a4k_3328x2496", "proven"),
    9: ("4.9k_or_5.7k_legacy", "inferred"),
    10: ("6k_5.9k_open_gate", "proven"),
    11: ("5.8k_17_9_or_mp4lite", "proven"),
    15: ("invalid_sentinel", "proven"),
}

W3_FPS_LABELS: dict[int, tuple[str, str]] = {
    0: ("23.98p_24p", "proven"),
    1: ("24.00p_c24p", "proven"),
    2: ("25.00p_25p", "proven"),
    3: ("29.97p_30p", "proven"),
    4: ("47.95p_48p", "proven"),
    5: ("48.00p_c48p", "proven"),
    6: ("50.00p_50p", "proven"),
    7: ("59.94p_60p", "proven"),
    9: ("95.90p_or_96p", "inferred"),
    10: ("100.00p_100p", "proven"),
    11: ("119.88p_120p", "proven"),
    12: ("120.00p", "inferred"),
    14: ("180p_or_hfr", "inferred"),
    15: ("200p_or_hfr", "inferred"),
    16: ("240p_or_hfr", "inferred"),
    19: ("invalid_sentinel", "proven"),
}

W4_SCAN_LABELS: dict[int, tuple[str, str]] = {
    0: ("interlaced", "inferred"),
    1: ("progressive", "proven"),
    2: ("invalid_sentinel", "proven"),
}

W6_GOP_LABELS: dict[int, tuple[str, str]] = {
    0: ("all_i", "proven"),
    1: ("long_gop_or_prores_std", "proven"),
    2: ("long_gop_hevc_or_422_alt", "inferred"),
    3: ("invalid_sentinel", "proven"),
}

W7_CODEC_CLASS_LABELS: dict[int, tuple[str, str]] = {
    0: ("avchd", "proven"),
    1: ("mp4_h264_or_mp4lite", "inferred"),
    2: ("mov_h264_hevc_prores", "inferred"),
    3: ("invalid_sentinel", "proven"),
}

W8_CHROMA_PROFILE_LABELS: dict[int, tuple[str, str]] = {
    0: ("420", "proven"),
    1: ("422_or_prores422", "proven"),
    2: ("prores_422_hq", "proven"),
    3: ("prores_raw_hq_12bit", "proven"),
}

W9_BITDEPTH_LABELS: dict[int, tuple[str, str]] = {
    0: ("8bit", "proven"),
    1: ("10bit", "proven"),
    2: ("12bit_raw", "proven"),
}

# CSV resolution / fps -> (w2, w3) mapping
CSV_RES_TO_W2 = {
    "fhd": 4,
    "4k": 5,
    "c4k": 6,
    "a4k": 8,
    "3.3k": 8,
    "5.8k_17_9": 11,
    "5.9k": 10,
    "6k": 10,
}

CSV_FPS_TO_W3 = {
    "24p": 0,
    "c24p": 1,
    "25p": 2,
    "30p": 3,
    "48p": 4,
    "c48p": 5,
    "50p": 6,
    "60p": 7,
    "100p": 10,
    "120p": 11,
}

UI_TEMPLATE_NAMES: dict[int, str] = {
    0x10F9FFE18: "avchd_ntsc",
    0x10F9FFEA8: "avchd_pal",
    0x10F9FFF18: "avchd_legacy_a",
    0x10F9FFFE8: "avchd_legacy_b",
    0x10FA000C8: "mov_cinema24",
    0x10FA00338: "mov_ntsc",
    0x10FA00808: "mov_pal",
    0x10FA00AB8: "mp4lite_ntsc",
    0x10FA00AE8: "mp4lite_pal",
    0x10FA00B18: "mp4_cinema_alt",
    0x10FA00B48: "mp4_ntsc_fmt8",
    0x10FA00BB8: "mp4_pal_fmt8",
    0x10FA00C48: "mp4_cinema",
    0x10FA00D78: "mp4_ntsc",
    0x10FA01068: "mp4_pal",
    0x10FA01238: "mp4_ntsc_fmt5",
    0x10FA01348: "mp4_pal_fmt5",
    0x10FA013F8: "prores_cinema24",
    0x10FA014E8: "prores_ntsc",
    0x10FA01738: "prores_pal",
    0x10FA018E8: "hdmi_raw_ntsc",
    0x10FA019D8: "hdmi_raw_pal",
    0x10FA01A88: "mov_aux_a",
    0x10FA01B08: "mov_aux_b",
    0x10FA01B68: "avchd_aux_a",
    0x10FA01BC8: "avchd_aux_b",
}


def decode_master_459(idx: RtdumpIndex) -> list[dict[str, Any]]:
    recs: list[dict[str, Any]] = []
    va = MASTER_TABLE_VA
    for row_idx in range(1024):
        raw = idx.read_va(va, MASTER_RECORD_BYTES)
        w = struct.unpack_from("<10I", raw, 0)
        if w[0] == MASTER_TABLE_SENTINEL:
            break
        off = idx.va_to_off(va)
        assert off is not None
        f1 = w[1]
        w2_lbl, w2_st = W2_RASTER_LABELS.get(w[2], (f"w2_{w[2]}", "unknown"))
        w3_lbl, w3_st = W3_FPS_LABELS.get(w[3], (f"w3_{w[3]}", "unknown"))
        w4_lbl, w4_st = W4_SCAN_LABELS.get(w[4], (f"w4_{w[4]}", "unknown"))
        w6_lbl, w6_st = W6_GOP_LABELS.get(w[6], (f"w6_{w[6]}", "unknown"))
        w7_lbl, w7_st = W7_CODEC_CLASS_LABELS.get(w[7], (f"w7_{w[7]}", "unknown"))
        w8_lbl, w8_st = W8_CHROMA_PROFILE_LABELS.get(w[8], (f"w8_{w[8]}", "unknown"))
        w9_lbl, w9_st = W9_BITDEPTH_LABELS.get(w[9], (f"w9_{w[9]}", "unknown"))
        # Distinguish MOV/MP4 chroma vs ProRes sub-profile
        if f1 == 9:
            w8_lbl = {1: "prores_422", 2: "prores_422_hq", 3: "prores_raw_hq"}.get(w[8], w8_lbl)
        else:
            w8_lbl = {0: "420", 1: "422"}.get(w[8], w8_lbl)
        recs.append({
            "index": row_idx,
            "va_hex": f"0x{va:x}",
            "file_off_hex": f"0x{off:x}",
            "id": w[0],
            "id_hex": f"0x{w[0]:04x}",
            "f1": f1,
            "f1_name": MASTER_F1_NAMES.get(f1, f"f1_{f1}"),
            "w2_raster": w[2],
            "raster_label": w2_lbl,
            "raster_status": w2_st,
            "w3_fps": w[3],
            "fps_label": w3_lbl,
            "fps_status": w3_st,
            "w4_scan": w[4],
            "scan_label": w4_lbl,
            "w5_mbps": w[5],
            "w6_gop": w[6],
            "gop_label": w6_lbl,
            "w7_codec_cls": w[7],
            "codec_cls_label": w7_lbl,
            "w8_chroma_or_prof": w[8],
            "chroma_prof_label": w8_lbl,
            "w9_bitdepth": w[9],
            "bitdepth_label": w9_lbl,
        })
        va += MASTER_RECORD_BYTES
    return recs


def load_ui_templates(idx: RtdumpIndex) -> tuple[dict[int, list[str]], dict[int, int]]:
    """Return (id -> list of template labels, id -> live_ui_buffer vis byte)."""
    tpl_map: dict[int, list[str]] = defaultdict(list)
    cur = UI_TEMPLATES_START_VA
    while cur < UI_TEMPLATES_END_VA:
        t_start = cur
        t_name = UI_TEMPLATE_NAMES.get(t_start, f"tpl_0x{t_start:x}")
        cnt = 0
        while cur + cnt * 16 < UI_TEMPLATES_END_VA:
            mid, vis, pad = struct.unpack_from("<HBB", idx.read_va(cur + cnt * 16, 4))
            if mid == 0xFFFF:
                break
            if not (mid & 0x8000):
                tpl_map[mid].append(f"{t_name}@0x{t_start:x}[{cnt}]")
            cnt += 1
        cur = cur + (cnt + 1) * 16
        while cur < UI_TEMPLATES_END_VA and idx.read_va(cur, 16) == b"\x00" * 16:
            cur += 16

    live_vis: dict[int, int] = {}
    for i in range(256):
        mid, vis, pad = struct.unpack_from("<HBB", idx.read_va(LIVE_UI_BUFFER_VA + i * 16, 4))
        if mid == 0xFFFF:
            break
        if not (mid & 0x8000):
            live_vis[mid] = vis
    return tpl_map, live_vis


def load_bitrate_table_650(idx: RtdumpIndex) -> list[dict[str, Any]]:
    rows: list[dict[str, Any]] = []
    for i in range(BITRATE_TABLE_ROWS):
        va = BITRATE_TABLE_VA + i * BITRATE_RECORD_BYTES
        b = idx.read_va(va, BITRATE_RECORD_BYTES)
        w = struct.unpack_from("<15I", b, 0)
        tag = b[8:12].split(b"\x00")[0].decode("ascii", "replace")
        rows.append({
            "row": i,
            "va_hex": f"0x{va:x}",
            "file_off_hex": f"0x{idx.va_to_off(va):x}",
            "w0": w[0],
            "w1": w[1],
            "tag": tag,
            "w3": w[3],
            "w4": w[4],
            "w5_cls": w[5],
            "bps": w[10],
            "mbps": w[10] // 1_000_000,
        })
    return rows


def load_rcp_mode_strings(idx: RtdumpIndex) -> list[tuple[int, int, str]]:
    app = [s for s in idx.spans if s.name == "app"][0]
    data = idx.mm[app.file_off : app.file_off + app.length]
    return [
        (app.va_start + m.start(), app.file_off + m.start(), m.group(0).decode("ascii"))
        for m in re.finditer(rb"RCP_MODE_[A-Za-z0-9_]+", data)
    ]


def map_iix_86_modes(
    master_by_id: dict[int, dict[str, Any]],
    wl_groups: dict[int, list[str]],
    tpl_map: dict[int, list[str]],
    br_rows: list[dict[str, Any]],
    rcp_strings: list[tuple[int, int, str]],
    csv86_path: Path = DEFAULT_CSV86,
) -> tuple[list[dict[str, Any]], dict[int, list[str]]]:
    """Map every row in codec_parity_modes_2026-11-28.csv to internal RTOS IDs."""
    # Pre-index bitrate rows by (w5_cls, mbps)
    br_by_cls_mbps: dict[tuple[int, int], list[dict[str, Any]]] = defaultdict(list)
    for r in br_rows:
        br_by_cls_mbps[(r["w5_cls"], r["mbps"])].append(r)

    # Pre-index RCP_MODE strings
    rcp_intra = [x for x in rcp_strings if "Intra" in x[2]]
    rcp_prores = [x for x in rcp_strings if "PRORES" in x[2]]

    res_to_rcp_dim = {
        "fhd": "1920x1080",
        "4k": "3840x2160",
        "c4k": "4096x2160",
        "a4k": "3328x2496",
        "3.3k": "3328x2496",
        "5.8k_17_9": "5760x3040",  # also check 5728x3024
    }
    fps_to_rcp_tok = {
        "24p": "23p",
        "c24p": "24p",
        "25p": "25p",
        "30p": "29p",
        "48p": "47p",
        "c48p": "48p",
        "50p": "50p",
        "60p": "59p",
        "100p": "100p",
        "120p": "119p",
    }

    mapped_rows: list[dict[str, Any]] = []
    internal_to_iix_names: dict[int, list[str]] = defaultdict(list)

    with csv86_path.open(encoding="utf-8") as f:
        for row in csv.DictReader(f):
            fam = row["family"]
            f1 = 9 if fam == "prores" else 6
            w2 = CSV_RES_TO_W2.get(row["resolution"], -1)
            w3 = CSV_FPS_TO_W3.get(row["fps"], -1)
            mbps = int(row["bitrate"].replace("mbps", ""))
            is_hq = "_hq" in row["name"]

            cands: list[dict[str, Any]] = []
            typo_note = ""
            for mid, m in master_by_id.items():
                if m["f1"] != f1 or m["w2_raster"] != w2 or m["w3_fps"] != w3:
                    continue
                if fam == "prores":
                    want_w8 = 2 if is_hq else 1
                    if m["w8_chroma_or_prof"] != want_w8:
                        continue
                    if m["w5_mbps"] == mbps:
                        cands.append(m)
                    elif mid == 0x01D6 and mbps == 761 and m["w5_mbps"] == 7361:
                        cands.append(m)
                        typo_note = "master_w5_mbps=7361 (firmware table typo for 761M; bitrate table row RKB has 761000000 bps)"
                else:
                    if m["w6_gop"] == 0 and m["w5_mbps"] == mbps and m["w8_chroma_or_prof"] == 1 and m["w9_bitdepth"] == 1:
                        cands.append(m)

            if len(cands) == 1:
                m = cands[0]
                mid = m["id"]
                internal_to_iix_names[mid].append(f"{row['id_hex']}:{row['name']}")
                wl = wl_groups.get(mid, [])
                tpls = tpl_map.get(mid, [])
                br_cls = 9 if fam == "prores" else 5
                br_hits = br_by_cls_mbps.get((br_cls, mbps), [])
                # Find matching RCP_MODE string
                dim = res_to_rcp_dim.get(row["resolution"], "")
                ftok = fps_to_rcp_tok.get(row["fps"], "")
                rcp_hits = []
                if fam == "prores":
                    prof_tok = "PRORES_422_HQ_" if is_hq else "PRORES_422_"
                    for rva, roff, rstr in rcp_prores:
                        if prof_tok + ftok in rstr and (dim in rstr or (row["resolution"] == "5.8k_17_9" and "5728x3024" in rstr)):
                            rcp_hits.append(f"{rstr}@0x{rva:x}")
                else:
                    mbps_tok = f"Intra_{mbps}M_{ftok}"
                    for rva, roff, rstr in rcp_intra:
                        if dim in rstr and mbps_tok in rstr:
                            rcp_hits.append(f"{rstr}@0x{rva:x}")

                status = "proven" if not typo_note else "proven_with_table_typo"
                if row["fps"] in ("100p", "120p"):
                    # w3=10 in P002 (PAL) and w3=11 in P001 (NTSC) directly proven
                    status = "proven"

                mapped_rows.append({
                    "psm_qid": row["id_hex"],
                    "psm_name": row["name"],
                    "family": fam,
                    "format": row["format"],
                    "resolution": row["resolution"],
                    "fps": row["fps"],
                    "bitrate_mbps": mbps,
                    "internal_id_hex": m["id_hex"],
                    "master_va_hex": m["va_hex"],
                    "master_off_hex": m["file_off_hex"],
                    "master_f1": m["f1"],
                    "master_w2_raster": m["w2_raster"],
                    "master_w3_fps": m["w3_fps"],
                    "master_w5_mbps": m["w5_mbps"],
                    "master_w6_gop": m["w6_gop"],
                    "master_w8_prof": m["w8_chroma_or_prof"],
                    "master_w9_bitdepth": m["w9_bitdepth"],
                    "whitelist_groups": ";".join(wl) if wl else "NONE",
                    "whitelist_status": "whitelisted" if wl else "excluded",
                    "ui_template_entries": ";".join(tpls) if tpls else "NONE",
                    "bitrate_table_rows": len(br_hits),
                    "bitrate_table_tags": ";".join(sorted(set(x["tag"] for x in br_hits))[:6]),
                    "rcp_mode_match": ";".join(rcp_hits[:3]) if rcp_hits else "NONE",
                    "mapping_status": status,
                    "notes": typo_note,
                })
            else:
                mapped_rows.append({
                    "psm_qid": row["id_hex"],
                    "psm_name": row["name"],
                    "family": fam,
                    "format": row["format"],
                    "resolution": row["resolution"],
                    "fps": row["fps"],
                    "bitrate_mbps": mbps,
                    "internal_id_hex": "UNKNOWN",
                    "master_va_hex": "",
                    "master_off_hex": "",
                    "master_f1": "",
                    "master_w2_raster": "",
                    "master_w3_fps": "",
                    "master_w5_mbps": "",
                    "master_w6_gop": "",
                    "master_w8_prof": "",
                    "master_w9_bitdepth": "",
                    "whitelist_groups": "UNKNOWN",
                    "whitelist_status": "unknown",
                    "ui_template_entries": "UNKNOWN",
                    "bitrate_table_rows": 0,
                    "bitrate_table_tags": "",
                    "rcp_mode_match": "NONE",
                    "mapping_status": f"unknown_cands_{len(cands)}",
                    "notes": "",
                })
    return mapped_rows, internal_to_iix_names


def map_stock_psm_to_master(
    master_by_id: dict[int, dict[str, Any]],
    ref: dict[str, Any],
) -> dict[int, list[str]]:
    """Best-effort deterministic match of stock S5 II modes in psm_mode_table.tsv to master IDs."""
    out: dict[int, list[str]] = defaultdict(list)
    fmt_to_f1 = {"mov": 6, "mp4": 5, "prores": 9, "mp4_lite": 11}
    for qid, rec in ref["modes_by_qid"].items():
        if not rec["in_s5ii_xml"]:
            continue
        name = rec["name"]
        fmt = rec["format"]
        if fmt == "mp4" and "mp4_lite" in name:
            f1 = 11
        else:
            f1 = fmt_to_f1.get(fmt, -1)
        w2 = CSV_RES_TO_W2.get(rec["resolution"], -1)
        if rec["resolution"] in ("6k", "5.9k"):
            w2 = 10
        if rec["resolution"] == "3.8k":
            w2 = 11
        w3 = CSV_FPS_TO_W3.get(rec["fps"], -1)
        m_mbps = re.match(r"(\d+)mbps", rec["bitrate"])
        if not m_mbps or f1 < 0 or w2 < 0 or w3 < 0:
            continue
        mbps = int(m_mbps.group(1))
        want_422 = "422" in name
        want_10bit = "10bit" in name or "422" in name or f1 == 11
        want_all_i = "_all_i" in name or (f1 == 6 and mbps == 200 and w2 == 4)
        for mid, m in master_by_id.items():
            if m["f1"] != f1 or m["w2_raster"] != w2 or m["w3_fps"] != w3 or m["w5_mbps"] != mbps:
                continue
            if (m["w8_chroma_or_prof"] == 1) != want_422:
                continue
            if (m["w9_bitdepth"] == 1) != want_10bit:
                continue
            if want_all_i and m["w6_gop"] != 0:
                continue
            out[mid].append(f"{rec['id_hex']}:{name}")
    return out


def build_gate_map(idx: RtdumpIndex, master: list[dict[str, Any]], mapped86: list[dict[str, Any]]) -> dict[str, Any]:
    def entry(va: int, role: str, evidence: str, status: str = "proven") -> dict[str, Any]:
        off = idx.va_to_off(va)
        return {
            "va_hex": f"0x{va:x}",
            "file_off_hex": f"0x{off:x}" if off is not None else None,
            "range": idx.va_to_range(va),
            "role": role,
            "evidence": evidence,
            "status": status,
        }

    return {
        "image": str(idx.image_path),
        "bytes": idx.total_bytes,
        "summary": {
            "master_records": len(master),
            "iix_modes_total": len(mapped86),
            "iix_modes_mapped": sum(1 for r in mapped86 if r["internal_id_hex"] != "UNKNOWN"),
            "iix_modes_whitelisted": sum(1 for r in mapped86 if r["whitelist_status"] == "whitelisted"),
            "iix_modes_in_ui_templates": sum(1 for r in mapped86 if r["ui_template_entries"] != "NONE"),
        },
        "tables": {
            "master_movie_quality_table": entry(0x10FA4ECE0, "459x40B master RTOS movie-quality table, sentinel 0x81FA at 0x10FA53498", "evm_recmovr.c lookup 0x11D061880 (88 BL callers)"),
            "whitelist_P000_cinema24": entry(0x11E757060, "CINEMA 24.00 Hz whitelist (31 pairs, 0xFFFF sentinel)", "Selected by 0x11D001820 when sys_freq==2"),
            "whitelist_P001_ntsc": entry(0x11E7570E0, "NTSC 59.94 Hz whitelist (83 pairs / 82 unique, 0xFFFF sentinel)", "Selected by 0x11D001820 when sys_freq==0 && hdmi_raw!=1"),
            "whitelist_P002_pal": entry(0x11E757230, "PAL 50.00 Hz whitelist (53 pairs / 52 unique, 0xFFFF sentinel)", "Selected by 0x11D001820 when sys_freq==1 && hdmi_raw!=1"),
            "whitelist_P003_ntsc_hdmi_raw": entry(0x11E757310, "NTSC HDMI RAW whitelist (7 pairs, 0xFFFF sentinel)", "Selected by 0x11D001820 when sys_freq==0 && hdmi_raw==1"),
            "whitelist_P004_pal_hdmi_raw": entry(0x11E757330, "PAL HDMI RAW whitelist (5 pairs, 0xFFFF sentinel)", "Selected by 0x11D001820 when sys_freq==1 && hdmi_raw==1"),
            "live_ui_menu_buffer": entry(0x10F9FF098, "Live mutable 16B-stride UI menu buffer (76 entries captured: 30 vis=4, 8 vis=2, 38 vis=1)", "Target of 0x11CCD07C0 copy & 0x11CCD0540 visibility stamp"),
            "ui_tpl_mov_ntsc": entry(0x10FA00338, "MOV NTSC source UI template (76 entries, max 200M, 0 All-I >=400M)", "Loaded into x27 by MenuDispSet.c 0x11CB4A120"),
            "ui_tpl_mov_pal": entry(0x10FA00808, "MOV PAL source UI template (42 entries, max 200M, 0 All-I >=400M)", "Loaded into x27 by MenuDispSet.c 0x11CB4A120"),
            "ui_tpl_mov_cinema24": entry(0x10FA000C8, "MOV CINEMA 24Hz source UI template (38 entries, max 200M)", "Loaded into x27 by MenuDispSet.c 0x11CB4A120"),
            "ui_tpl_prores_cinema24": entry(0x10FA013F8, "ProRes CINEMA 24Hz source UI template (14 entries, f1=9)", "Loaded into x20 by MenuDispSet.c 0x11CB4A120"),
            "ui_tpl_prores_ntsc": entry(0x10FA014E8, "ProRes NTSC source UI template (36 entries, f1=9)", "Loaded into x20 by MenuDispSet.c 0x11CB4A120"),
            "ui_tpl_prores_pal": entry(0x10FA01738, "ProRes PAL source UI template (26 entries, f1=9)", "Loaded into x20 by MenuDispSet.c 0x11CB4A120"),
            "avs_bitrate_table_650": entry(0x11E6C47FC, "650x60B encoder bitrate descriptor table (avs_mov_util.c, 0x28A bound at 0x11CE58D68)", "Contains 29x400M/11x600M/13x800M w5=5 All-I, 95 w5=9 ProRes 422/HQ, 52 w5=10 ProRes RAW"),
            "rcp_mode_strings": entry(0x11DC0E378, "1,358 RCP_MODE_* encoder profile strings (76 Intra, 148 PRORES)", "Referenced via pointer table at 0x11CB84F20"),
        },
        "functions": {
            "master_table_lookup": entry(0x11D061880, "Lookup internal ID (id & 0x7FFF) in 0x10FA4ECE0 (40B stride, 0x81FA sentinel)", "88 BL callers in app; asserts on miss via 0x11D3B3A40"),
            "whitelist_validator": entry(0x11D001820, "Checks pre-filters + selects P000..P004 by sys_freq & hdmi_raw + scans u16 up to 0xFFFF or +0x1FE", "3 BL callers; literal pool 0x11D001AF0..0x11D001B18"),
            "container_whitelist_validator": entry(0x11D001B20, "Checks record f1 against active container 0x11D030020(0) (incl. 0x9 ProRes & 0xB MP4 Lite), tail-calls 0x11D001820", "21 BL callers in app"),
            "first_valid_fallback_selector": entry(0x11D001C40, "Scans P000/P001/P002, applies 0x8000 bit if *(u8*)(0x11608CBE0+0x58FA)&0xFD, returns first ID passing 0x11D001B20", "9 BL callers; literal pool 0x11D001D40..0x11D001D58"),
            "ui_menu_builder": entry(0x11CB4A120, "MenuDispSet.c: selects 16B template per (sys_freq, hdmi_raw, fmt), copies to 0x10F9FF098, stamps vis=4/2 via 0x11CCD0540", "Literal pool 0x11CB4A9E8..0x11CB4AA98"),
            "ui_template_copy": entry(0x11CCD07C0, "Copies 16B menu entries from source template to live buffer 0x10F9FF098 until 0xFFFF", "Called by 0x11CB4A120 at 0x11CB4A224"),
            "ui_visibility_setter": entry(0x11CCD0540, "Finds mode ID in 16B UI buffer and writes vis byte (4=visible, 2=hidden) to +0x02 if non-zero", "Called by 0x11CB4A120 at 0x11CB4A298/0x11CB4A304"),
            "ui_visibility_fill": entry(0x11CCD05D0, "Sets vis byte to arg0 across all non-zero entries of 16B UI buffer until 0xFFFF", "Called by 0x11CB4A120 at 0x11CB4A144/0x11CB4A230"),
            "prores_raw_id_filter": entry(0x11D063FB0, "Rejects internal IDs {0x0157, 0x0158, 0x015D, 0x0160} (12-bit ProRes RAW HQ) via bitmask 0x243", "Called by 0x11D001820 at 0x11D0019AC"),
            "vcl_prores_boot_activate": entry(0x11F593A60, "VclProResBootManager::doBootActivate() — enables clock/reset via 0x11CE24150(0) (MMIO 0x0D154248) & calls 0x11F521970", "Live C++ code in app; VclProResBootManager.c at 0x11F9BDE70"),
            "vcl_prores_encode_cb": entry(0x11F523F70, "ProRes encode callback/error handler logging Y/C/Cr/Y2/C2/Cr2 AXI DMA addresses", "Live code in app referencing 'ProRes Encode Error(0x%x)' at 0x11F9B68D8"),
            "avs_bitrate_lookup": entry(0x11CE58D20, "avs_mov_util.c tag lookup scanning 650 (0x28A) 60-byte rows from 0x11E6C4804", "Literal pool 0x11CE58DF0..0x11CE58E00"),
        },
        "state_globals": {
            "sys_freq": entry(0x116D2DBB4, "u32 system frequency: 0=NTSC 59.94Hz, 1=PAL 50Hz, 2=CINEMA 24Hz", "Read by 0x11D1ECCB0"),
            "active_container": entry(0x116091ADA, "u8 current recording container at 0x11608CBE0+0x4EFA (5,6,7,8,9=ProRes,0xB=MP4Lite)", "Read by 0x11D030020"),
            "bit15_partner_flag": entry(0x1160924DA, "u8 flag at 0x11608CBE0+0x58FA toggling 0x8000 partner bit", "Read by 0x11CB4A120 and 0x11D001C40", "inferred"),
            "hdmi_raw_flag": entry(0x1160929EC, "u8 HDMI RAW output active flag at 0x11608CBE0+0x5E0C (==1 selects P003/P004)", "Read by 0x11D001820 and 0x11CB4A120"),
        },
    }


def main() -> int:
    ap = argparse.ArgumentParser(description="Decode 459 master records and map 86 S5 IIX modes")
    ap.add_argument("--image", type=Path, default=DEFAULT_IMAGE)
    ap.add_argument("--ranges", type=Path, default=DEFAULT_RANGES)
    ap.add_argument("--out-dir", type=Path, default=DEFAULT_DUMP_DIR)
    ap.add_argument("--dry-run", action="store_true")
    args = ap.parse_args()

    ref = load_mode_reference(DEFAULT_TSV, DEFAULT_CSV86)
    tables_json = args.out_dir / "tables.json"
    td = json.loads(tables_json.read_text(encoding="utf-8"))
    wl_groups: dict[int, list[str]] = defaultdict(list)
    for g in td["packed_groups"]:
        for vh in g["values_hex"]:
            mid = int(vh, 16)
            if g["group_id"] not in wl_groups[mid]:
                wl_groups[mid].append(g["group_id"])

    with RtdumpIndex(args.image, args.ranges) as idx:
        master = decode_master_459(idx)
        master_by_id = {m["id"]: m for m in master}
        tpl_map, live_vis = load_ui_templates(idx)
        br_rows = load_bitrate_table_650(idx)
        rcp_strings = load_rcp_mode_strings(idx)
        mapped86, id_to_iix = map_iix_86_modes(master_by_id, wl_groups, tpl_map, br_rows, rcp_strings)
        id_to_stock = map_stock_psm_to_master(master_by_id, ref)
        gate_map = build_gate_map(idx, master, mapped86)

    # Enrich master records
    for m in master:
        mid = m["id"]
        wl = wl_groups.get(mid, [])
        m["whitelist_groups"] = ";".join(wl) if wl else "NONE"
        m["whitelist_status"] = "whitelisted" if wl else "excluded"
        m["ui_templates"] = ";".join(tpl_map.get(mid, [])) if mid in tpl_map else "NONE"
        m["live_ui_vis"] = str(live_vis[mid]) if mid in live_vis else ""
        iix_list = id_to_iix.get(mid, [])
        stock_list = id_to_stock.get(mid, [])
        if iix_list:
            m["psm_mapping_kind"] = "iix_86_exact"
            m["psm_mapped_modes"] = ";".join(iix_list)
        elif stock_list:
            m["psm_mapping_kind"] = "s5ii_stock_inferred"
            m["psm_mapped_modes"] = ";".join(stock_list)
        else:
            m["psm_mapping_kind"] = "unmapped"
            m["psm_mapped_modes"] = ""

    n_mapped = sum(1 for r in mapped86 if r["internal_id_hex"] != "UNKNOWN")
    n_wl = sum(1 for r in mapped86 if r["whitelist_status"] == "whitelisted")
    n_ui = sum(1 for r in mapped86 if r["ui_template_entries"] != "NONE")
    n_br = sum(1 for r in mapped86 if r["bitrate_table_rows"] > 0)
    n_rcp = sum(1 for r in mapped86 if r["rcp_mode_match"] != "NONE")
    print(
        f"Decoded master={len(master)} records; mapped IIX-86={n_mapped}/86 "
        f"(whitelisted={n_wl}/86, in_ui_templates={n_ui}/86, bitrate_rows_matched={n_br}/86, rcp_matched={n_rcp}/86)"
    )

    if not args.dry_run:
        m_path = args.out_dir / "master_459.csv"
        m_cols = [
            "index", "va_hex", "file_off_hex", "id_hex", "f1", "f1_name",
            "w2_raster", "raster_label", "raster_status",
            "w3_fps", "fps_label", "fps_status",
            "w4_scan", "scan_label", "w5_mbps",
            "w6_gop", "gop_label", "w7_codec_cls", "codec_cls_label",
            "w8_chroma_or_prof", "chroma_prof_label", "w9_bitdepth", "bitdepth_label",
            "whitelist_groups", "whitelist_status", "ui_templates", "live_ui_vis",
            "psm_mapping_kind", "psm_mapped_modes",
        ]
        with m_path.open("w", newline="", encoding="utf-8") as f:
            w = csv.DictWriter(f, fieldnames=m_cols, extrasaction="ignore")
            w.writeheader()
            w.writerows(master)

        iix_path = args.out_dir / "iix_mode_map.csv"
        iix_cols = [
            "psm_qid", "psm_name", "family", "format", "resolution", "fps", "bitrate_mbps",
            "internal_id_hex", "master_va_hex", "master_off_hex",
            "master_f1", "master_w2_raster", "master_w3_fps", "master_w5_mbps",
            "master_w6_gop", "master_w8_prof", "master_w9_bitdepth",
            "whitelist_groups", "whitelist_status", "ui_template_entries",
            "bitrate_table_rows", "bitrate_table_tags", "rcp_mode_match",
            "mapping_status", "notes",
        ]
        with iix_path.open("w", newline="", encoding="utf-8") as f:
            w = csv.DictWriter(f, fieldnames=iix_cols)
            w.writeheader()
            w.writerows(mapped86)

        gm_path = args.out_dir / "gate_map.json"
        gm_path.write_text(json.dumps(gate_map, indent=2) + "\n", encoding="utf-8")
        print(f"Wrote {m_path}, {iix_path}, and {gm_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

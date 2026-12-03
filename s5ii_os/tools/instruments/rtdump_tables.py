#!/usr/bin/env python3
"""
Full-image read-only table discovery & mode mapper for S5 II RTOS dumps.

Scans every span of ``rtdump.bin`` for:
  1. Contiguous aligned ``(u16 v, u16 (v | 0x8000))`` pair groups (stride 4 B),
     checking both 4-byte alignments (va % 4 == 0 and va % 4 == 2).
  2. Contiguous 8-byte-strided pair groups (``u16 v`` at +0, ``u16 (v|0x8000)``
     at +8, 16 B per pair — the S5 Mark I menu-template layout).

Cross-references every group against:
  - ``psm_mode_table.tsv`` (179 modes: both ``id_hex`` QID and ``net_value`` per ``net_type``)
  - ``codec_parity_modes_2026-11-28.csv`` (86 S5 IIX-only modes)
  - ``ptp_quality_mov_any_2026-11-28.bin`` (38 MOV PTP IDs) and
    ``ptp_quality_mp4_2026-11-28.bin`` (8 MP4 PTP IDs)
  - ``MC8223_allmenu.xml`` / ``MC8223X_allmenu.xml`` (93 stock vs 86 IIX-only)

Strictly host-side static analysis only. No camera/USB/PTP/rig access; no writes
to rtdump.bin.
"""

from __future__ import annotations

import argparse
import csv
import json
import re
import struct
import sys
import xml.etree.ElementTree as ET
from pathlib import Path
from typing import Any

TOOLS_DIR = Path(__file__).resolve().parent.parent
LANTERN_ROOT = TOOLS_DIR.parent
REPO_ROOT = LANTERN_ROOT.parent
sys.path.insert(0, str(Path(__file__).resolve().parent))

from rtdump_index import DEFAULT_DUMP_DIR, DEFAULT_IMAGE, DEFAULT_RANGES, RtdumpIndex

try:
    import numpy as _np  # type: ignore[import-not-found]
except Exception:
    _np = None

DEFAULT_TSV = REPO_ROOT / "research" / "tables" / "psm_mode_table.tsv"
DEFAULT_CSV86 = REPO_ROOT / "research" / "evidence" / "codec_parity_modes_2026-11-28.csv"
DEFAULT_XML_II = REPO_ROOT / "reference" / "MC8223_allmenu.xml"
DEFAULT_XML_IIX = REPO_ROOT / "reference" / "MC8223X_allmenu.xml"
DEFAULT_PTP_MOV38 = REPO_ROOT / "research" / "evidence" / "ptp_quality_mov_any_2026-11-28.bin"
DEFAULT_PTP_MOV30 = REPO_ROOT / "research" / "evidence" / "ptp_quality_mov_2026-11-28.bin"
DEFAULT_PTP_MP4 = REPO_ROOT / "research" / "evidence" / "ptp_quality_mp4_2026-11-28.bin"

MASTER_TABLE_VA = 0x10FA4ECE0
MASTER_TABLE_SENTINEL = 0x81FA
MASTER_RECORD_BYTES = 40
MASTER_F1_NAMES = {
    0: "avchd",
    1: "special",
    5: "mp4_or_h264",
    6: "mov",
    9: "prores",
    11: "mp4_lite",
}


def load_master_rtos_table(idx: RtdumpIndex) -> dict[int, dict[str, Any]]:
    """Decode the S5 II master RTOS movie-quality table at 0x1_0FA4_ECE0 (40 B/entry)."""
    if idx.va_to_off(MASTER_TABLE_VA) is None:
        return {}
    out: dict[int, dict[str, Any]] = {}
    va = MASTER_TABLE_VA
    for _ in range(1024):
        raw = idx.read_va(va, MASTER_RECORD_BYTES)
        if len(raw) < MASTER_RECORD_BYTES:
            break
        w = struct.unpack_from("<10I", raw, 0)
        if w[0] == MASTER_TABLE_SENTINEL:
            break
        out[w[0]] = {
            "id": w[0],
            "id_hex": f"0x{w[0]:04x}",
            "va_hex": f"0x{va:x}",
            "file_off_hex": f"0x{idx.va_to_off(va):x}",
            "f1_container": w[1],
            "f1_name": MASTER_F1_NAMES.get(w[1], f"f1_{w[1]}"),
            "f2_raster": w[2],
            "f3_fps_code": w[3],
            "f4": w[4],
            "f5_mbps": w[5],
            "f6": w[6],
            "f7": w[7],
            "f8": w[8],
            "f9": w[9],
        }
        va += MASTER_RECORD_BYTES
    return out


def load_ptp_enum_ids(bin_path: Path) -> set[int]:
    if not bin_path.is_file():
        return set()
    raw = bin_path.read_bytes()
    if len(raw) < 0x5E:
        return set()
    cnt = struct.unpack_from("<I", raw, 0x5A)[0]
    ids = set()
    for i in range(cnt):
        off = 0x5E + i * 2
        if off + 2 <= len(raw):
            ids.add(struct.unpack_from("<H", raw, off)[0])
    return ids


def load_xml_vquality(xml_path: Path) -> set[str]:
    if not xml_path.is_file():
        return set()
    out: set[str] = set()
    root = ET.parse(xml_path).getroot()
    prefix = "menu_item_id_v_quality_"
    for el in root.iter():
        mid = el.attrib.get("id", "")
        if mid.startswith(prefix):
            out.add(mid[len(prefix) :])
    return out


def load_mode_reference(
    tsv_path: Path = DEFAULT_TSV,
    csv86_path: Path = DEFAULT_CSV86,
    xml_ii_path: Path = DEFAULT_XML_II,
    xml_iix_path: Path = DEFAULT_XML_IIX,
) -> dict[str, Any]:
    xml_ii = load_xml_vquality(xml_ii_path)
    xml_iix = load_xml_vquality(xml_iix_path)

    modes_by_qid: dict[int, dict[str, Any]] = {}
    modes_by_nt_nv: dict[tuple[int, int], list[dict[str, Any]]] = {}
    nv_by_nt: dict[int, set[int]] = {}

    with tsv_path.open(encoding="utf-8") as f:
        for row in csv.DictReader(f, delimiter="\t"):
            qid = int(row["id_hex"], 16)
            flags = row.get("flags", "")
            m_nt = re.search(r"net_type=(0x[0-9a-fA-F]+)", flags)
            m_nv = re.search(r"net_value=(0x[0-9a-fA-F]+)", flags)
            nt = int(m_nt.group(1), 16) if m_nt else -1
            nv = int(m_nv.group(1), 16) if m_nv else -1
            rec = {
                "id_hex": f"0x{qid:04x}",
                "qid": qid,
                "name": row["name"],
                "format": row["format"],
                "resolution": row["resolution"],
                "fps": row["fps"],
                "bitrate": row["bitrate"],
                "net_type": nt,
                "net_value": nv,
                "in_s5ii_xml": row["name"] in xml_ii,
                "in_s5iix_xml": row["name"] in xml_iix,
            }
            modes_by_qid[qid] = rec
            if nt >= 0 and nv >= 0:
                modes_by_nt_nv.setdefault((nt, nv), []).append(rec)
                nv_by_nt.setdefault(nt, set()).add(nv)

    iix86_qids: set[int] = set()
    iix86_nv_by_nt: dict[int, set[int]] = {}
    iix86_all_nv: set[int] = set()
    iix86_by_qid: dict[int, dict[str, Any]] = {}
    with csv86_path.open(encoding="utf-8") as f:
        for row in csv.DictReader(f):
            qid = int(row["id_hex"], 16)
            nt = int(row["net_type"], 16)
            nv = int(row["net_value"], 16)
            iix86_qids.add(qid)
            iix86_nv_by_nt.setdefault(nt, set()).add(nv)
            iix86_all_nv.add(nv)
            iix86_by_qid[qid] = {
                "id_hex": f"0x{qid:04x}",
                "name": row["name"],
                "family": row["family"],
                "format": row["format"],
                "net_type": nt,
                "net_value": nv,
            }

    ptp_mov38 = load_ptp_enum_ids(DEFAULT_PTP_MOV38)
    ptp_mov30 = load_ptp_enum_ids(DEFAULT_PTP_MOV30)
    ptp_mp4 = load_ptp_enum_ids(DEFAULT_PTP_MP4)
    ptp_mov38_nv = {
        modes_by_qid[q]["net_value"]
        for q in ptp_mov38
        if q in modes_by_qid and modes_by_qid[q]["net_value"] >= 0
    }

    return {
        "modes_by_qid": modes_by_qid,
        "modes_by_nt_nv": modes_by_nt_nv,
        "nv_by_nt": nv_by_nt,
        "iix86_qids": iix86_qids,
        "iix86_nv_by_nt": iix86_nv_by_nt,
        "iix86_all_nv": iix86_all_nv,
        "iix86_by_qid": iix86_by_qid,
        "ptp_mov38_qids": ptp_mov38,
        "ptp_mov30_qids": ptp_mov30,
        "ptp_mp4_qids": ptp_mp4,
        "ptp_mov38_nv": ptp_mov38_nv,
    }


def _scan_packed_runs_in_span(
    mm: Any,
    file_off: int,
    va_start: int,
    length: int,
    range_name: str,
    min_pairs: int,
) -> list[dict[str, Any]]:
    """Scan one span for contiguous (u16 v, u16 v|0x8000) pairs at phase 0 and 2."""
    found: list[dict[str, Any]] = []
    for phase in (0, 2):
        # Ensure phase aligns to VA % 4 == phase
        adj = (phase - (va_start & 3)) & 3
        start_off = file_off + adj
        n_pairs = (length - adj) // 4
        if n_pairs < min_pairs:
            continue

        if _np is not None:
            u16 = _np.frombuffer(mm, dtype="<u2", count=n_pairs * 2, offset=start_off)
            lo = u16[0::2]
            hi = u16[1::2]
            mask = (lo > 0) & (lo < 0x8000) & (hi == (lo | 0x8000))
            if not _np.any(mask):
                continue
            padded = _np.empty(n_pairs + 2, dtype=_np.uint8)
            padded[0] = 0
            padded[-1] = 0
            padded[1:-1] = mask
            diff = _np.diff(padded.astype(_np.int8))
            starts = _np.nonzero(diff == 1)[0]
            ends = _np.nonzero(diff == -1)[0]
            for s_i, e_i in zip(starts.tolist(), ends.tolist()):
                cnt = e_i - s_i
                if cnt < min_pairs:
                    continue
                vals = lo[s_i:e_i].tolist()
                g_off = start_off + s_i * 4
                g_va = va_start + (g_off - file_off)
                prev_u16 = (
                    struct.unpack_from("<H", mm, g_off - 2)[0]
                    if g_off >= file_off + 2
                    else None
                )
                end_off = g_off + cnt * 4
                next_u16 = (
                    struct.unpack_from("<H", mm, end_off)[0]
                    if end_off + 2 <= file_off + length
                    else None
                )
                found.append({
                    "layout": "packed_4b",
                    "range": range_name,
                    "file_off": g_off,
                    "va": g_va,
                    "end_va": g_va + cnt * 4,
                    "pair_count": cnt,
                    "align_phase": phase,
                    "prev_u16": prev_u16,
                    "next_u16": next_u16,
                    "values": vals,
                })
        else:
            # Pure stdlib fallback
            run_start = -1
            vals: list[int] = []
            for i in range(n_pairs):
                v0, v1 = struct.unpack_from("<HH", mm, start_off + i * 4)
                if 0 < v0 < 0x8000 and v1 == (v0 | 0x8000):
                    if run_start < 0:
                        run_start = i
                        vals = [v0]
                    else:
                        vals.append(v0)
                else:
                    if run_start >= 0 and len(vals) >= min_pairs:
                        g_off = start_off + run_start * 4
                        g_va = va_start + (g_off - file_off)
                        prev_u16 = (
                            struct.unpack_from("<H", mm, g_off - 2)[0]
                            if g_off >= file_off + 2
                            else None
                        )
                        end_off = g_off + len(vals) * 4
                        next_u16 = (
                            struct.unpack_from("<H", mm, end_off)[0]
                            if end_off + 2 <= file_off + length
                            else None
                        )
                        found.append({
                            "layout": "packed_4b",
                            "range": range_name,
                            "file_off": g_off,
                            "va": g_va,
                            "end_va": g_va + len(vals) * 4,
                            "pair_count": len(vals),
                            "align_phase": phase,
                            "prev_u16": prev_u16,
                            "next_u16": next_u16,
                            "values": vals,
                        })
                    run_start = -1
                    vals = []
    return found


def _scan_strided_runs_in_span(
    mm: Any,
    file_off: int,
    va_start: int,
    length: int,
    range_name: str,
    stride: int = 8,
    min_pairs: int = 4,
) -> list[dict[str, Any]]:
    """Scan for strided menu-template pairs: u16 v at +0, u16 (v|0x8000) at +stride.

    A pair occupies ``2 * stride`` bytes (16 B when stride == 8, matching S5 I's
    0x87089524 / 0x08A68B6C / 0x08A6836C templates).
    """
    if _np is None:
        return []
    found: list[dict[str, Any]] = []
    pair_bytes = stride * 2
    for phase in range(0, pair_bytes, 4):
        adj = (phase - (va_start % pair_bytes)) % pair_bytes
        start_off = file_off + adj
        n_pairs = (length - adj) // pair_bytes
        if n_pairs < min_pairs:
            continue
        # View as uint16 array with stride pair_bytes//2
        step_u16 = pair_bytes // 2
        half_u16 = stride // 2
        u16 = _np.frombuffer(mm, dtype="<u2", count=n_pairs * step_u16, offset=start_off)
        lo = u16[0::step_u16]
        hi = u16[half_u16::step_u16]
        flags0 = u16[1::step_u16]
        flags1 = u16[(half_u16 + 1)::step_u16]
        mask = (lo > 0) & (lo < 0x8000) & (hi == (lo | 0x8000))
        if not _np.any(mask):
            continue
        padded = _np.empty(n_pairs + 2, dtype=_np.uint8)
        padded[0] = 0
        padded[-1] = 0
        padded[1:-1] = mask
        diff = _np.diff(padded.astype(_np.int8))
        starts = _np.nonzero(diff == 1)[0]
        ends = _np.nonzero(diff == -1)[0]
        for s_i, e_i in zip(starts.tolist(), ends.tolist()):
            cnt = e_i - s_i
            if cnt < min_pairs:
                continue
            vals = lo[s_i:e_i].tolist()
            # Filter degenerate constant-value runs (e.g. repeated identical patterns)
            if len(set(vals)) < 2:
                continue
            g_off = start_off + s_i * pair_bytes
            g_va = va_start + (g_off - file_off)
            end_off = g_off + cnt * pair_bytes
            next_u16 = (
                struct.unpack_from("<H", mm, end_off)[0]
                if end_off + 2 <= file_off + length
                else None
            )
            found.append({
                "layout": f"strided_{stride}b",
                "range": range_name,
                "file_off": g_off,
                "va": g_va,
                "end_va": g_va + cnt * pair_bytes,
                "pair_count": cnt,
                "align_phase": phase,
                "prev_u16": (
                    struct.unpack_from("<H", mm, g_off - 2)[0]
                    if g_off >= file_off + 2
                    else None
                ),
                "next_u16": next_u16,
                "values": vals,
                "sample_flags0": [f"0x{int(x):04x}" for x in flags0[s_i : min(e_i, s_i + 8)]],
                "sample_flags1": [f"0x{int(x):04x}" for x in flags1[s_i : min(e_i, s_i + 8)]],
            })
    return found


def classify_group(
    group: dict[str, Any],
    ref: dict[str, Any],
    master: dict[int, dict[str, Any]] | None = None,
) -> dict[str, Any]:
    vals: list[int] = group["values"]
    uniq = sorted(set(vals))
    n_total = len(vals)
    n_uniq = len(uniq)
    modes_by_qid = ref["modes_by_qid"]
    nv_by_nt = ref["nv_by_nt"]
    iix86_qids = ref["iix86_qids"]
    iix86_nv_by_nt = ref["iix86_nv_by_nt"]
    ptp_mov38_qids = ref["ptp_mov38_qids"]
    ptp_mov30_qids = ref["ptp_mov30_qids"]
    ptp_mp4_qids = ref["ptp_mp4_qids"]
    ptp_mov38_nv = ref["ptp_mov38_nv"]

    # Match against the decoded master RTOS table at 0x1_0FA4_ECE0 (internal IDs)
    master = master or {}
    master_matched = [v for v in uniq if v in master]
    master_unmatched = [v for v in uniq if v not in master]
    master_by_f1: dict[str, int] = {}
    master_prores = 0
    master_f1_6_400plus = 0
    master_max_mbps = 0
    for v in master_matched:
        m = master[v]
        fn = m["f1_name"]
        master_by_f1[fn] = master_by_f1.get(fn, 0) + 1
        if m["f1_container"] == 9:
            master_prores += 1
        if m["f1_container"] == 6 and m["f5_mbps"] >= 400:
            master_f1_6_400plus += 1
        if m["f5_mbps"] > master_max_mbps:
            master_max_mbps = m["f5_mbps"]
    master_ratio = len(master_matched) / n_uniq if n_uniq else 0.0

    # Match as QID (id_hex in psm_mode_table.tsv)
    qid_matched = [v for v in uniq if v in modes_by_qid]
    qid_unmatched = [v for v in uniq if v not in modes_by_qid]
    qid_by_fmt: dict[str, int] = {}
    qid_s5ii_stock = 0
    qid_s5iix_only = 0
    for v in qid_matched:
        rec = modes_by_qid[v]
        fmt = rec["format"]
        qid_by_fmt[fmt] = qid_by_fmt.get(fmt, 0) + 1
        if rec["in_s5ii_xml"]:
            qid_s5ii_stock += 1
        if v in iix86_qids:
            qid_s5iix_only += 1
    qid_ptp_mov38 = sum(1 for v in uniq if v in ptp_mov38_qids)
    qid_ptp_mov30 = sum(1 for v in uniq if v in ptp_mov30_qids)
    qid_ptp_mp4 = sum(1 for v in uniq if v in ptp_mp4_qids)

    # Match as NetValue by NetType
    nt_names = {0x0A1: "mov", 0x0EE: "prores", 0x05F: "mp4", 0x101: "mp4lite"}
    nv_matches: dict[str, int] = {}
    nv_iix86_matches: dict[str, int] = {}
    for nt, label in nt_names.items():
        nv_set = nv_by_nt.get(nt, set())
        nv_matches[label] = sum(1 for v in uniq if v in nv_set)
        nv_iix86_matches[label] = sum(1 for v in uniq if v in iix86_nv_by_nt.get(nt, set()))
    nv_ptp_mov38 = sum(1 for v in uniq if v in ptp_mov38_nv)

    # Determine whether values are QID-space vs NetValue-space vs noise
    max_val = max(uniq) if uniq else 0
    qid_ratio = len(qid_matched) / n_uniq if n_uniq else 0.0
    best_nv_nt = max(nv_matches, key=lambda k: nv_matches[k]) if nv_matches else "unknown"
    best_nv_cnt = nv_matches.get(best_nv_nt, 0)
    nv_ratio = best_nv_cnt / n_uniq if n_uniq else 0.0

    # Key distinction: P000..P004 and UI templates use internal RTOS movie-quality IDs
    # keying 100% into the 459-entry master table at 0x1_0FA4_ECE0 (distinct from
    # psm_mode_table.tsv external QIDs 0x0012..0x0348 and NetValues 0x00..0xFD).
    has_ffff_term = group.get("next_u16") == 0xFFFF

    if master and master_ratio >= 0.90 and (has_ffff_term or n_uniq >= 4):
        id_space = "internal_rtos_id"
        dom_f1 = max(master_by_f1, key=lambda k: master_by_f1[k]) if master_by_f1 else "unknown"
        if len(master_by_f1) > 1 and master_by_f1[dom_f1] < 0.75 * len(master_matched):
            classification = "mixed"
        else:
            classification = dom_f1
        confidence = "high" if (master_ratio == 1.0 and has_ffff_term) else "medium"
        matched_names = [
            f"0x{v:04x}:{master[v]['f1_name']}:r{master[v]['f2_raster']}:fps{master[v]['f3_fps_code']}:{master[v]['f5_mbps']}M"
            for v in master_matched
        ]
        unmatched_vals = [f"0x{v:04x}" for v in master_unmatched]
    elif qid_ratio >= 0.5 and (max_val > 0x00FD or len(qid_matched) > best_nv_cnt):
        id_space = "qid"
        dom_fmt = max(qid_by_fmt, key=lambda k: qid_by_fmt[k]) if qid_by_fmt else "unknown"
        if len(qid_by_fmt) > 1 and qid_by_fmt[dom_fmt] < 0.75 * len(qid_matched):
            classification = "mixed"
        else:
            classification = dom_fmt
        confidence = "high" if (qid_ratio >= 0.75 and (n_uniq >= 4 or has_ffff_term)) else "medium"
        matched_names = [
            f"0x{v:04x}:{modes_by_qid[v]['name']}" for v in qid_matched
        ]
        unmatched_vals = [f"0x{v:04x}" for v in qid_unmatched]
    elif nv_ratio >= 0.5 and max_val <= 0x0100:
        id_space = "net_value"
        classification = best_nv_nt
        confidence = "medium" if (nv_ratio >= 0.75 and has_ffff_term) else "low"
        nt_code = {"mov": 0x0A1, "prores": 0x0EE, "mp4": 0x05F, "mp4lite": 0x101}[best_nv_nt]
        matched_names = [
            f"0x{v:04x}:{ref['modes_by_nt_nv'][(nt_code, v)][0]['name']}"
            for v in uniq
            if (nt_code, v) in ref["modes_by_nt_nv"]
        ]
        unmatched_vals = [
            f"0x{v:04x}" for v in uniq if (nt_code, v) not in ref["modes_by_nt_nv"]
        ]
    else:
        id_space = "unknown"
        classification = "unknown"
        confidence = "low"
        matched_names = [
            f"0x{v:04x}:{modes_by_qid[v]['name']}" for v in qid_matched
        ]
        unmatched_vals = [f"0x{v:04x}" for v in qid_unmatched]

    out = dict(group)
    out.update({
        "file_off_hex": f"0x{group['file_off']:x}",
        "va_hex": f"0x{group['va']:x}",
        "end_va_hex": f"0x{group['end_va']:x}",
        "prev_u16_hex": f"0x{group['prev_u16']:04x}" if group["prev_u16"] is not None else None,
        "next_u16_hex": f"0x{group['next_u16']:04x}" if group["next_u16"] is not None else None,
        "has_ffff_sentinel": has_ffff_term,
        "unique_count": n_uniq,
        "min_val_hex": f"0x{min(uniq):04x}" if uniq else None,
        "max_val_hex": f"0x{max_val:04x}" if uniq else None,
        "values_hex": [f"0x{v:04x}" for v in vals],
        "id_space": id_space,
        "classification": classification,
        "confidence": confidence,
        "master_matches_total": len(master_matched),
        "master_by_f1": master_by_f1,
        "master_prores_count": master_prores,
        "master_f1_6_400plus_count": master_f1_6_400plus,
        "master_max_mbps": master_max_mbps,
        "qid_matches_total": len(qid_matched),
        "qid_by_format": qid_by_fmt,
        "qid_s5ii_stock": qid_s5ii_stock,
        "qid_s5iix_86": qid_s5iix_only,
        "qid_ptp_mov38": qid_ptp_mov38,
        "qid_ptp_mov30": qid_ptp_mov30,
        "qid_ptp_mp4": qid_ptp_mp4,
        "nv_matches_by_nt": nv_matches,
        "nv_iix86_by_nt": nv_iix86_matches,
        "nv_ptp_mov38": nv_ptp_mov38,
        "matched_modes": matched_names,
        "unmatched_values": unmatched_vals,
    })
    return out


def scan_all_tables(
    idx: RtdumpIndex,
    ref: dict[str, Any],
    min_pairs: int = 4,
    include_strided: bool = True,
) -> dict[str, Any]:
    master = load_master_rtos_table(idx)
    packed_raw: list[dict[str, Any]] = []
    strided_raw: list[dict[str, Any]] = []
    for s in idx.spans:
        packed_raw.extend(
            _scan_packed_runs_in_span(idx.mm, s.file_off, s.va_start, s.length, s.name, min_pairs)
        )
        if include_strided:
            for stride in (8, 16):
                strided_raw.extend(
                    _scan_strided_runs_in_span(
                        idx.mm, s.file_off, s.va_start, s.length, s.name, stride=stride, min_pairs=min_pairs
                    )
                )

    packed_raw.sort(key=lambda g: g["va"])
    strided_raw.sort(key=lambda g: (g["va"], g["layout"]))

    packed: list[dict[str, Any]] = []
    for i, g in enumerate(packed_raw):
        c = classify_group(g, ref, master)
        c["group_id"] = f"P{i:03d}"
        packed.append(c)

    strided: list[dict[str, Any]] = []
    for i, g in enumerate(strided_raw):
        c = classify_group(g, ref, master)
        c["group_id"] = f"S{i:03d}"
        strided.append(c)

    # Summarize master table coverage by the packed whitelists (P000..P004)
    whitelisted_ids: set[int] = set()
    for g in packed:
        whitelisted_ids.update(g["values"])
    master_summary: dict[str, Any] = {}
    if master:
        in_wl = [m for mid, m in master.items() if mid in whitelisted_ids]
        not_in_wl = [m for mid, m in master.items() if mid not in whitelisted_ids]
        by_f1_all: dict[str, int] = {}
        by_f1_in: dict[str, int] = {}
        by_f1_out: dict[str, int] = {}
        for m in master.values():
            by_f1_all[m["f1_name"]] = by_f1_all.get(m["f1_name"], 0) + 1
        for m in in_wl:
            by_f1_in[m["f1_name"]] = by_f1_in.get(m["f1_name"], 0) + 1
        for m in not_in_wl:
            by_f1_out[m["f1_name"]] = by_f1_out.get(m["f1_name"], 0) + 1
        f1_6_out_mbps: dict[str, int] = {}
        for m in not_in_wl:
            if m["f1_container"] == 6 and m["f5_mbps"] >= 300:
                k = f"{m['f5_mbps']}M"
                f1_6_out_mbps[k] = f1_6_out_mbps.get(k, 0) + 1
        master_summary = {
            "va_hex": f"0x{MASTER_TABLE_VA:x}",
            "file_off_hex": f"0x{idx.va_to_off(MASTER_TABLE_VA):x}",
            "record_bytes": MASTER_RECORD_BYTES,
            "sentinel_hex": f"0x{MASTER_TABLE_SENTINEL:04x}",
            "total_entries": len(master),
            "whitelisted_unique_ids": len(in_wl),
            "excluded_unique_ids": len(not_in_wl),
            "by_f1_all": by_f1_all,
            "by_f1_whitelisted": by_f1_in,
            "by_f1_excluded": by_f1_out,
            "excluded_mov_300m_plus_by_mbps": f1_6_out_mbps,
        }

    return {
        "image": str(idx.image_path),
        "bytes": idx.total_bytes,
        "min_pairs": min_pairs,
        "master_table_summary": master_summary,
        "packed_group_count": len(packed),
        "strided_group_count": len(strided),
        "packed_groups": packed,
        "strided_groups": strided,
    }


def write_outputs(result: dict[str, Any], out_dir: Path) -> tuple[Path, Path]:
    out_dir.mkdir(parents=True, exist_ok=True)
    json_path = out_dir / "tables.json"
    csv_path = out_dir / "tables.csv"

    # Strip raw int list from JSON to keep file readable (values_hex preserved)
    clean_res = dict(result)
    for key in ("packed_groups", "strided_groups"):
        cleaned = []
        for g in result[key]:
            g2 = {k: v for k, v in g.items() if k != "values"}
            cleaned.append(g2)
        clean_res[key] = cleaned
    json_path.write_text(json.dumps(clean_res, indent=2) + "\n", encoding="utf-8")

    cols = [
        "group_id", "layout", "range", "file_off_hex", "va_hex", "end_va_hex",
        "pair_count", "unique_count", "prev_u16_hex", "next_u16_hex", "has_ffff_sentinel",
        "id_space", "classification", "confidence",
        "master_matches_total", "master_prores_count", "master_f1_6_400plus_count", "master_max_mbps",
        "qid_matches_total", "qid_s5ii_stock", "qid_s5iix_86", "qid_ptp_mov38", "qid_ptp_mp4",
        "nv_mov", "nv_prores", "nv_mp4", "nv_mp4lite", "nv_ptp_mov38",
        "values_hex", "matched_modes", "unmatched_values",
    ]
    with csv_path.open("w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=cols)
        w.writeheader()
        for g in result["packed_groups"] + result["strided_groups"]:
            nv = g["nv_matches_by_nt"]
            w.writerow({
                "group_id": g["group_id"],
                "layout": g["layout"],
                "range": g["range"],
                "file_off_hex": g["file_off_hex"],
                "va_hex": g["va_hex"],
                "end_va_hex": g["end_va_hex"],
                "pair_count": g["pair_count"],
                "unique_count": g["unique_count"],
                "prev_u16_hex": g["prev_u16_hex"] or "",
                "next_u16_hex": g["next_u16_hex"] or "",
                "has_ffff_sentinel": g["has_ffff_sentinel"],
                "id_space": g["id_space"],
                "classification": g["classification"],
                "confidence": g["confidence"],
                "master_matches_total": g["master_matches_total"],
                "master_prores_count": g["master_prores_count"],
                "master_f1_6_400plus_count": g["master_f1_6_400plus_count"],
                "master_max_mbps": g["master_max_mbps"],
                "qid_matches_total": g["qid_matches_total"],
                "qid_s5ii_stock": g["qid_s5ii_stock"],
                "qid_s5iix_86": g["qid_s5iix_86"],
                "qid_ptp_mov38": g["qid_ptp_mov38"],
                "qid_ptp_mp4": g["qid_ptp_mp4"],
                "nv_mov": nv.get("mov", 0),
                "nv_prores": nv.get("prores", 0),
                "nv_mp4": nv.get("mp4", 0),
                "nv_mp4lite": nv.get("mp4lite", 0),
                "nv_ptp_mov38": g["nv_ptp_mov38"],
                "values_hex": " ".join(g["values_hex"]),
                "matched_modes": "; ".join(g["matched_modes"]),
                "unmatched_values": " ".join(g["unmatched_values"]),
            })
    return json_path, csv_path


def main() -> int:
    ap = argparse.ArgumentParser(description="Full-image NetValue/QID/RTOS-ID pair table discovery")
    ap.add_argument("--image", type=Path, default=DEFAULT_IMAGE)
    ap.add_argument("--ranges", type=Path, default=DEFAULT_RANGES)
    ap.add_argument("--out-dir", type=Path, default=DEFAULT_DUMP_DIR)
    ap.add_argument("--min-pairs", type=int, default=4)
    ap.add_argument("--no-strided", action="store_true")
    ap.add_argument("--dry-run", action="store_true", help="Print summary without writing files")
    args = ap.parse_args()

    ref = load_mode_reference()
    with RtdumpIndex(args.image, args.ranges) as idx:
        res = scan_all_tables(idx, ref, min_pairs=args.min_pairs, include_strided=not args.no_strided)

    ms = res.get("master_table_summary") or {}
    print(
        f"Scanned {res['bytes']:,} B: packed_groups={res['packed_group_count']} "
        f"strided_groups={res['strided_group_count']} "
        f"master={ms.get('total_entries', 0)} (whitelisted={ms.get('whitelisted_unique_ids', 0)}, "
        f"excluded={ms.get('excluded_unique_ids', 0)})"
    )
    for g in res["packed_groups"]:
        print(
            f"  {g['group_id']} [{g['range']:7s}] va={g['va_hex']} off={g['file_off_hex']} "
            f"n={g['pair_count']:3d} next={g['next_u16_hex']} space={g['id_space']:16s} "
            f"cls={g['classification']:11s} conf={g['confidence']:6s} "
            f"master={g['master_matches_total']:3d}/{g['unique_count']:3d}(prores={g['master_prores_count']},max={g['master_max_mbps']}M) "
            f"qid_coinc={g['qid_matches_total']:2d} nv_coinc={g['nv_matches_by_nt']['mov']:2d}"
        )
    for g in res["strided_groups"]:
        if g["confidence"] in ("high", "medium") or g["has_ffff_sentinel"]:
            print(
                f"  {g['group_id']} [{g['range']:7s}] {g['layout']:11s} va={g['va_hex']} off={g['file_off_hex']} "
                f"n={g['pair_count']:3d} next={g['next_u16_hex']} space={g['id_space']:16s} "
                f"cls={g['classification']:11s} conf={g['confidence']:6s} "
                f"master={g['master_matches_total']:3d}/{g['unique_count']:3d}(prores={g['master_prores_count']},max={g['master_max_mbps']}M)"
            )

    if not args.dry_run:
        jp, cp = write_outputs(res, args.out_dir)
        print(f"Wrote {jp} and {cp}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

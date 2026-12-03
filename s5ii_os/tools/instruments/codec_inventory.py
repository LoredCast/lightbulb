#!/usr/bin/env python3
"""
Lumix Lightbulb OS v0.4 — Evidence-Backed Codec Inventory Instrument (C1.1 & C1.2)

Strictly read-only / host-side (write_class=1). Zero camera writes.
Separates declared vs accepted vs produced evidence for every mode:
  - Declared:  MC8223_allmenu.xml (S5 II), MC8223X_allmenu.xml (S5 IIX), psm_mode_table.tsv
  - Accepted:  explicit stock control path (PTP / cam.cgi / stock control run)
  - Produced:  validated clip from stream_validator.py matching explicit mode_id or
               mode_label (NO fuzzy guessing) AND proven from DC-S5M2 (MC8223) / MC8223-FW3.7.
               Clips from other bodies/firmwares are tagged `reference`, never S5 II `produced`.

Evidence-backed classification taxonomy (only these 8 labels):
  - available-stock       : accepted=True AND produced=True on stock S5 II
  - accepted-not-produced : accepted=True by stock control path, no matching S5 II clip yet
  - declared-stock        : present in S5 II XML/table only (XML-only is NEVER available-stock!)
  - declared-gated        : present only in S5 IIX XML/table
  - backend-candidate     : explicit backend evidence exists, acceptance/production unproven
  - backend-absent        : explicit evidence shows no backend
  - hardware-limited      : explicit measured/authoritative hardware-limit evidence
  - indeterminate         : missing declaration/sources, clip property mismatch, or contradictory evidence
"""

from __future__ import annotations

import csv
import io
import re
from pathlib import Path
from typing import Any

from .stream_validator import TARGET_BODY, TARGET_FW_ID, VALIDATOR_VERSION
from .write_ladder import enforce_write_class

REPO_ROOT = Path(__file__).resolve().parent.parent.parent.parent
PSM_TSV = REPO_ROOT / "research" / "tables" / "psm_mode_table.tsv"
XML_S5II = REPO_ROOT / "research" / "tables" / "MC8223_menu_tokens.txt"
XML_S5IIX = REPO_ROOT / "research" / "tables" / "MC8223X_menu_tokens.txt"

VALID_CLASSIFICATIONS = frozenset({
    "available-stock",
    "accepted-not-produced",
    "declared-stock",
    "declared-gated",
    "backend-candidate",
    "backend-absent",
    "hardware-limited",
    "indeterminate",
})

# Historical verified stock PTP observations (available as explicit opt-in evidence,
# NEVER promoted to `produced` without a matching validated clip).
VERIFIED_LIVE_PTP_ACCEPTED: dict[str, dict[str, Any]] = {
    "0x01e6": {
        "accepted": True,
        "accepted_source": "PTP 0x9409/0x06000013 (0x2001 OK, s5ii_allintra_test_plan.md)",
        "mode_tag": "stock",
    },
    "0x01e4": {
        "accepted": False,
        "accepted_source": "PTP 0x9409/0x06000013 (0x201D InvalidParameter, s5ii_allintra_test_plan.md)",
        "mode_tag": "stock",
    },
    "0x00e5": {
        "accepted": False,
        "accepted_source": "PTP 0x9409/0x06000013 (0x201D InvalidParameter, s5ii_allintra_test_plan.md)",
        "mode_tag": "stock",
    },
    "0x017a": {
        "accepted": False,
        "accepted_source": "PTP 0x9409/0x06000013 (0x201D InvalidParameter, s5ii_allintra_test_plan.md)",
        "mode_tag": "stock",
    },
}

EXPECTED_RASTERS: dict[str, set[tuple[int, int]]] = {
    "c4k": {(4096, 2160)},
    "4k": {(3840, 2160)},
    "fhd": {(1920, 1080)},
    "6k": {(5952, 3968), (6000, 4000), (5952, 3136)},
    "6k_17_9": {(5952, 3136)},
    "5.9k": {(5888, 3312)},
    "a4k": {(3328, 2496)},
    "3.8k": {(3840, 2160), (3840, 2560)},
}

CSV_COLUMNS = (
    "id_hex",
    "name",
    "format",
    "resolution",
    "fps",
    "bitrate",
    "declared_s5ii",
    "declared_s5iix",
    "psm_present",
    "accepted",
    "accepted_source",
    "produced",
    "produced_source",
    "control_run_id",
    "mode_tag",
    "evidence_state",
    "classification",
    "reason",
)


def _extract_menu_tokens(xml_path: Path | None) -> set[str] | None:
    if xml_path is None or not xml_path.exists():
        return None
    raw = xml_path.read_text(encoding="utf-8", errors="ignore")
    return set(re.findall(r"\b(?:mov|mp4|mp4lite|prores|avchd)_[a-z0-9_]+\b", raw))


def _check_clip_matches_mode(row: dict[str, str], clip: dict[str, Any]) -> list[str]:
    """Compare actual stream_validator.py output against declared mode expectations."""
    mismatches: list[str] = []
    if not clip.get("valid", False):
        mismatches.append("clip invalid or incomplete stop")
        return mismatches

    name = row.get("name", "").lower()
    fmt = row.get("format", "").lower()
    res = row.get("resolution", "").lower()
    flags = row.get("flags", "").lower()
    br_m = re.search(r"(\d+)mbps", row.get("bitrate", "").lower())
    mbps = int(br_m.group(1)) if br_m else 0

    clip_codec = str(clip.get("codec", "unknown")).lower()
    clip_w = int(clip.get("width", 0) or 0)
    clip_h = int(clip.get("height", 0) or 0)
    clip_bd = clip.get("bit_depth")
    clip_chroma = str(clip.get("chroma", "unknown")).lower()
    clip_ft = str(clip.get("frame_type", "unknown"))

    # 1. Raster check
    if res in EXPECTED_RASTERS:
        if (clip_w, clip_h) not in EXPECTED_RASTERS[res]:
            exp_s = "/".join(f"{w}x{h}" for w, h in sorted(EXPECTED_RASTERS[res]))
            mismatches.append(f"raster mismatch: got {clip_w}x{clip_h}, expected {exp_s}")

    # 2. Codec family check
    is_prores = "prores" in name or "prores" in fmt
    if is_prores:
        if not clip_codec.startswith("prores"):
            mismatches.append(f"codec mismatch: got {clip_codec}, expected prores_*")
    else:
        if clip_codec not in ("hevc", "h264", "avc", "h265"):
            mismatches.append(f"codec mismatch: got {clip_codec}, expected hevc/h264")

    # 3. Bit depth check
    expects_10bit = ("10bit" in name) or ("10bit" in flags) or is_prores
    if expects_10bit and clip_bd is not None and int(clip_bd) != 10:
        mismatches.append(f"bit_depth mismatch: got {clip_bd}, expected 10")

    # 4. Chroma check (when declared and known in clip)
    if ("422" in name or "422" in flags) and clip_chroma not in ("unknown", ""):
        if clip_chroma != "4:2:2":
            mismatches.append(f"chroma mismatch: got {clip_chroma}, expected 4:2:2")
    elif ("420" in name or "420" in flags) and clip_chroma not in ("unknown", ""):
        if clip_chroma != "4:2:0":
            mismatches.append(f"chroma mismatch: got {clip_chroma}, expected 4:2:0")

    # 5. Frame type check (All-I vs Long-GOP)
    expects_alli = ("all" in name) or (fmt == "mov" and mbps >= 400 and not is_prores)
    if not is_prores and clip_ft != "unknown":
        if expects_alli and clip_ft != "All-I":
            mismatches.append(f"frame_type mismatch: got {clip_ft}, expected All-I")
        elif (not expects_alli) and clip_ft == "All-I":
            mismatches.append(f"frame_type mismatch: got All-I, expected Long-GOP")

    return mismatches


def evaluate_mode_evidence(
    row: dict[str, str],
    *,
    declared_s5ii: bool | None,
    declared_s5iix: bool | None,
    psm_present: bool,
    accepted_entry: dict[str, Any] | None = None,
    clip_entry: dict[str, Any] | None = None,
    extra_evidence: dict[str, Any] | None = None,
    default_mode_tag: str = "service",
) -> dict[str, Any]:
    """Classify a single mode strictly from explicit declared/accepted/produced evidence."""
    mode_id = row.get("id_hex", "").strip()
    name = row.get("name", "").strip()

    accepted: bool | None = None
    accepted_source: str | None = None
    accepted_conflict = False
    control_run_id: str | None = None
    mode_tag = default_mode_tag

    if accepted_entry is not None:
        if accepted_entry.get("contradictory"):
            accepted_conflict = True
        else:
            accepted = accepted_entry.get("accepted")
        accepted_source = accepted_entry.get("accepted_source")
        control_run_id = accepted_entry.get("control_run_id") or control_run_id
        if accepted_entry.get("mode_tag") in ("stock", "service"):
            mode_tag = accepted_entry["mode_tag"]

    produced: bool | None = None
    produced_source: str | None = None
    produced_clip: dict[str, Any] | None = None
    clip_mismatches: list[str] = []
    clip_is_reference = False

    if clip_entry is not None:
        src_body = clip_entry.get("source_body")
        src_fw = clip_entry.get("source_fw_id")
        sha_short = str(clip_entry.get("clip_sha256") or "unknown")[:16]
        vver = clip_entry.get("validator_version", VALIDATOR_VERSION)
        cfile = clip_entry.get("file", "unknown")
        control_run_id = clip_entry.get("control_run_id") or control_run_id

        is_s5ii_target = (src_body == TARGET_BODY and src_fw == TARGET_FW_ID)
        clip_mismatches = _check_clip_matches_mode(row, clip_entry)

        produced_clip = {
            "file": cfile,
            "clip_sha256": clip_entry.get("clip_sha256"),
            "validator_version": vver,
            "source_body": src_body,
            "source_fw_id": src_fw,
            "codec": clip_entry.get("codec"),
            "profile": clip_entry.get("profile"),
            "raster": clip_entry.get("raster"),
            "bit_depth": clip_entry.get("bit_depth"),
            "chroma": clip_entry.get("chroma"),
            "frame_type": clip_entry.get("frame_type"),
            "bitrate_bps": clip_entry.get("bitrate_bps"),
            "mismatches": clip_mismatches,
        }

        if not is_s5ii_target:
            # C1.2: Clip from a different body/firmware (or unverified provenance) is
            # `reference`, NEVER S5 II `produced`!
            clip_is_reference = True
            produced = None
            produced_clip["evidence_role"] = "reference"
            produced_source = f"reference({src_body or 'unknown'}/{src_fw or 'unknown'}):{cfile} sha256:{sha_short} {vver}"
        elif clip_mismatches:
            produced = False
            produced_clip["evidence_role"] = "mismatch"
            produced_source = f"mismatch:{cfile} sha256:{sha_short} {vver} ({'; '.join(clip_mismatches)})"
        else:
            produced = True
            produced_clip["evidence_role"] = "produced"
            produced_source = f"clip:{cfile} sha256:{sha_short} {vver}"

    # Determine evidence_state & classification strictly from evidence rules
    dec_s5ii_known = declared_s5ii is not None
    dec_s5iix_known = declared_s5iix is not None
    extra = extra_evidence or {}

    if (not dec_s5ii_known or not dec_s5iix_known) or (not declared_s5ii and not declared_s5iix and not psm_present):
        evidence_state = "missing-declaration"
        cls = "indeterminate"
        reason = "Missing XML or psm_mode_table declaration source; unknown state preserved as indeterminate"
    elif accepted_conflict:
        evidence_state = "contradictory"
        cls = "indeterminate"
        reason = f"Contradictory accepted evidence ({accepted_source or 'multiple sources'})"
    elif clip_mismatches and not clip_is_reference:
        evidence_state = "contradictory"
        cls = "indeterminate"
        reason = f"Validated clip contradicts declared mode: {'; '.join(clip_mismatches)}"
    elif accepted is False and produced is True:
        evidence_state = "contradictory"
        cls = "indeterminate"
        reason = "Contradictory evidence: control path rejected mode (accepted=false) yet clip claimed produced=true"
    elif accepted is None and produced is True:
        evidence_state = "contradictory"
        cls = "indeterminate"
        reason = "Contradictory/incomplete provenance: produced clip attached without stock acceptance record"
    elif accepted is True and produced is True:
        evidence_state = "accepted+produced"
        cls = "available-stock"
        reason = f"Accepted ({accepted_source}) and produced verified S5 II clip ({produced_source})"
    elif accepted is True and produced is None:
        evidence_state = "accepted-only"
        cls = "accepted-not-produced"
        reason = f"Accepted by stock control path ({accepted_source}); no validated S5 II clip yet"
    elif extra.get("hardware_limited"):
        evidence_state = "hardware-measured"
        cls = "hardware-limited"
        reason = str(extra.get("reason") or "Authoritative hardware limit evidence")
    elif extra.get("backend_absent"):
        evidence_state = "backend-absent-proven"
        cls = "backend-absent"
        reason = str(extra.get("reason") or "Evidence confirms backend absent")
    elif extra.get("backend_evidence"):
        evidence_state = "backend-only"
        cls = "backend-candidate"
        reason = str(extra.get("reason") or "Backend evidence present; acceptance/production unproven")
    elif declared_s5ii:
        evidence_state = "reference-clip-only" if clip_is_reference else ("rejected" if accepted is False else "declared-only")
        if accepted is False:
            cls = "indeterminate"
            reason = f"Declared in MC8223_allmenu.xml yet rejected by control path ({accepted_source})"
        else:
            cls = "declared-stock"
            reason = "Declared in MC8223_allmenu.xml only (not accepted/produced yet)"
    elif declared_s5iix:
        evidence_state = "rejected" if accepted is False else ("reference-clip-only" if clip_is_reference else "declared-only")
        cls = "declared-gated"
        if accepted is False:
            reason = f"Declared in MC8223X_allmenu.xml only; stock control rejected ({accepted_source})"
        else:
            reason = "Declared in MC8223X_allmenu.xml / psm table only (S5 IIX gated; no backend proof)"
    else:
        # Present in psm_mode_table.tsv only, absent from both XMLs
        evidence_state = "psm-only"
        cls = "declared-gated"
        reason = "Present in psm_mode_table.tsv only; absent from MC8223 and MC8223X XML"

    return {
        "id_hex": mode_id,
        "name": name,
        "format": row.get("format", ""),
        "resolution": row.get("resolution", ""),
        "fps": row.get("fps", ""),
        "bitrate": row.get("bitrate", ""),
        "flags": row.get("flags", ""),
        "declared_s5ii": bool(declared_s5ii) if dec_s5ii_known else None,
        "declared_s5iix": bool(declared_s5iix) if dec_s5iix_known else None,
        "psm_present": bool(psm_present),
        "accepted": accepted,
        "accepted_source": accepted_source,
        "produced": produced,
        "produced_source": produced_source,
        "control_run_id": control_run_id,
        "mode_tag": mode_tag,
        "evidence_state": evidence_state,
        "classification": cls,
        "reason": reason,
        "produced_clip": produced_clip,
    }


def _index_clips_explicit(
    clip_validations: list[dict[str, Any]] | None,
) -> tuple[dict[str, dict[str, Any]], dict[str, dict[str, Any]], list[dict[str, Any]]]:
    """Index clips strictly by explicit mode_id or mode_label — ZERO fuzzy guessing."""
    by_id: dict[str, dict[str, Any]] = {}
    by_label: dict[str, dict[str, Any]] = {}
    unmatched: list[dict[str, Any]] = []
    for clip in clip_validations or []:
        mid = clip.get("mode_id")
        mlab = clip.get("mode_label")
        if mid:
            by_id[str(mid).strip().lower()] = clip
        elif mlab:
            by_label[str(mlab).strip()] = clip
        else:
            unmatched.append(clip)
    return by_id, by_label, unmatched


def run_codec_inventory(
    clip_validations: list[dict[str, Any]] | None = None,
    *,
    accepted_evidence: dict[str, dict[str, Any]] | None = None,
    extra_mode_evidence: dict[str, dict[str, Any]] | None = None,
    psm_tsv: Path | None = PSM_TSV,
    xml_s5ii: Path | None = XML_S5II,
    xml_s5iix: Path | None = XML_S5IIX,
    mode_tag: str = "service",
) -> dict[str, Any]:
    wclass = enforce_write_class(1, persistent_camera_write=False)

    s5ii_tokens = _extract_menu_tokens(xml_s5ii)
    s5iix_tokens = _extract_menu_tokens(xml_s5iix)

    # Normalize accepted_evidence keys (accept mode_id hex lowercase or mode name)
    acc_map: dict[str, dict[str, Any]] = {}
    for k, v in (accepted_evidence or {}).items():
        acc_map[str(k).strip().lower()] = v

    extra_map: dict[str, dict[str, Any]] = {}
    for k, v in (extra_mode_evidence or {}).items():
        extra_map[str(k).strip().lower()] = v

    clips_by_id, clips_by_label, unmatched_clips = _index_clips_explicit(clip_validations)

    modes: list[dict[str, Any]] = []
    counts: dict[str, int] = {}
    psm_exists = (psm_tsv is not None and psm_tsv.exists())

    if psm_exists:
        with psm_tsv.open("r", encoding="utf-8", newline="") as f:
            reader = csv.DictReader(f, delimiter="\t")
            for row in reader:
                name = row.get("name", "").strip()
                if not name:
                    continue
                mode_id_l = row.get("id_hex", "").strip().lower()
                dec_ii = (name in s5ii_tokens) if s5ii_tokens is not None else None
                dec_iix = (name in s5iix_tokens) if s5iix_tokens is not None else None

                acc_ev = acc_map.get(mode_id_l) or acc_map.get(name.lower())
                clip_ev = clips_by_id.get(mode_id_l) or clips_by_label.get(name)
                ex_ev = extra_map.get(mode_id_l) or extra_map.get(name.lower())

                rec = evaluate_mode_evidence(
                    row,
                    declared_s5ii=dec_ii,
                    declared_s5iix=dec_iix,
                    psm_present=True,
                    accepted_entry=acc_ev,
                    clip_entry=clip_ev,
                    extra_evidence=ex_ev,
                    default_mode_tag=mode_tag,
                )
                counts[rec["classification"]] = counts.get(rec["classification"], 0) + 1
                modes.append(rec)

    sources_missing = (not psm_exists) or (s5ii_tokens is None) or (s5iix_tokens is None)
    return {
        "instrument": "codec-inventory",
        "schema": "lightbulb-codec-inventory-v0.4",
        "read_only": True,
        "write_class": wclass.write_class,
        "mode_tag": mode_tag,
        "body": TARGET_BODY,
        "fw_id": TARGET_FW_ID,
        "sources": {
            "psm_mode_table": str(psm_tsv) if psm_exists else None,
            "mc8223_xml": str(xml_s5ii) if s5ii_tokens is not None else None,
            "mc8223x_xml": str(xml_s5iix) if s5iix_tokens is not None else None,
        },
        "sources_complete": not sources_missing,
        "inventory_status": "indeterminate" if sources_missing else "OK",
        "total_modes": len(modes) if psm_exists else None,
        "classification_counts": counts if psm_exists else None,
        "s5ii_xml_mode_count": len(s5ii_tokens) if s5ii_tokens is not None else None,
        "s5iix_xml_mode_count": len(s5iix_tokens) if s5iix_tokens is not None else None,
        "clip_validations": clip_validations or [],
        "unmatched_clips": unmatched_clips,
        "modes": modes,
    }


def _csv_val(v: Any) -> str:
    if v is None:
        return "unknown"
    if isinstance(v, bool):
        return "true" if v else "false"
    return str(v)


def format_codecs_csv(report: dict[str, Any]) -> str:
    buf = io.StringIO()
    w = csv.DictWriter(buf, fieldnames=list(CSV_COLUMNS), extrasaction="ignore")
    w.writeheader()
    for m in report.get("modes", []):
        w.writerow({col: _csv_val(m.get(col)) for col in CSV_COLUMNS})
    return buf.getvalue()

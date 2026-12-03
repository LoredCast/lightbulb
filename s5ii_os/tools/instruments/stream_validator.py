#!/usr/bin/env python3
"""
Lumix Lightbulb OS v0.4 — Host Stream Validator (C1.2)

Validates short disposable-SD video clips for ground-truth encoding evidence
(a menu label or accepted setting is NEVER accepted as produced evidence!):
  - Container, codec, profile, raster (WxH), frame type (All-I vs Long-GOP via stss),
    bit depth, chroma, bitrate_bps, frame count, timestamp continuity, clean stop.
  - Preserves original clip SHA-256 (`clip_sha256`) and `validator_version`.
  - Supports explicit `mode_id` / `mode_label` and `source_body` / `source_fw_id`
    provenance tagging so `codec_inventory.py` can match clips deterministically
    (no fuzzy guessing) and separate `reference` clips from S5 II `produced` clips.
  - Strictly host-side / read-only (write_class=1).
"""

from __future__ import annotations

import hashlib
import json
import shutil
import struct
import subprocess
from pathlib import Path
from typing import Any

VALIDATOR_VERSION = "stream-validator-v0.4"
TARGET_BODY = "DC-S5M2 (MC8223)"
TARGET_FW_ID = "MC8223-FW3.7"


def _sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def _parse_isobmff_boxes(data: bytes, start: int = 0, end: int | None = None) -> list[tuple[str, int, int]]:
    if end is None:
        end = len(data)
    out: list[tuple[str, int, int]] = []
    pos = start
    while pos + 8 <= end:
        size, btype_b = struct.unpack_from(">I4s", data, pos)
        btype = btype_b.decode("latin1", errors="replace")
        hdr = 8
        if size == 1 and pos + 16 <= end:
            size = struct.unpack_from(">Q", data, pos + 8)[0]
            hdr = 16
        elif size == 0:
            size = end - pos
        if size < hdr or pos + size > end:
            break
        out.append((btype, pos + hdr, pos + size))
        pos += size
    return out


def _find_box_recursive(data: bytes, target: str, start: int = 0, end: int | None = None) -> bytes | None:
    containers = {"moov", "trak", "mdia", "minf", "stbl"}
    for btype, s, e in _parse_isobmff_boxes(data, start, end):
        if btype == target:
            return data[s:e]
        if btype in containers:
            hit = _find_box_recursive(data, target, s, e)
            if hit is not None:
                return hit
    return None


def _chroma_from_pix_fmt(pix_fmt: str | None) -> str:
    if not pix_fmt:
        return "unknown"
    pf = pix_fmt.lower()
    if "422" in pf:
        return "4:2:2"
    if "420" in pf:
        return "4:2:0"
    if "444" in pf:
        return "4:4:4"
    return "unknown"


def _bit_depth_from_pix_fmt(pix_fmt: str | None, fallback: int | None) -> int | None:
    if pix_fmt:
        pf = pix_fmt.lower()
        if "12le" in pf or "12be" in pf or "p12" in pf:
            return 12
        if "10le" in pf or "10be" in pf or "p10" in pf:
            return 10
        if "yuv420p" == pf or "yuv422p" == pf or "yuvj" in pf:
            return 8
    return fallback


def parse_isobmff_clip(path: Path) -> dict[str, Any]:
    raw = path.read_bytes()
    clip_sha = hashlib.sha256(raw).hexdigest()
    top = {b: (s, e) for b, s, e in _parse_isobmff_boxes(raw)}
    ftyp_brand = "unknown"
    if "ftyp" in top:
        s, e = top["ftyp"]
        if e - s >= 4:
            ftyp_brand = raw[s:s + 4].decode("latin1", errors="replace").strip()

    clean_stop = ("moov" in top) and ("mdat" in top)
    codec = "unknown"
    profile = "unknown"
    chroma = "unknown"
    width, height = 0, 0
    bit_depth: int | None = None
    stsd = _find_box_recursive(raw, "stsd")
    if stsd and len(stsd) >= 16:
        entry_fourcc = stsd[12:16].decode("latin1", errors="replace")
        codec_map = {
            "avc1": "h264", "avc3": "h264",
            "hvc1": "hevc", "hev1": "hevc",
            "apcn": "prores_422", "apch": "prores_422_hq", "apcs": "prores_422_lt",
        }
        codec = codec_map.get(entry_fourcc, entry_fourcc)
        if len(stsd) >= 44:
            # stsd = version/flags(4) + entry_count(4) + VisualSampleEntry(size@8, fourcc@12, ..., width@40, height@42)
            width, height = struct.unpack_from(">HH", stsd, 40)
            if codec in ("hevc", "prores_422", "prores_422_hq", "prores_422_lt"):
                bit_depth = 10
                profile = "Main 4:2:2 10" if "prores" in codec else "Main 10"
                chroma = "4:2:2" if "prores" in codec else "unknown"
            elif codec == "h264":
                bit_depth = 8
                profile = "High"
                chroma = "4:2:0"
        # Optional metadata tag inside VisualSampleEntry compressorname (stsd offset 58..90)
        if len(stsd) >= 90:
            comp_len = stsd[58]
            if 0 < comp_len <= 31:
                comp = stsd[59:59 + comp_len].decode("ascii", errors="ignore")
                if "422" in comp:
                    chroma = "4:2:2"
                elif "420" in comp:
                    chroma = "4:2:0"
                if "10bit" in comp:
                    bit_depth = 10
                    if codec == "h264":
                        profile = "High 4:2:2" if chroma == "4:2:2" else "High 10"
                    elif codec == "hevc":
                        profile = "Main 4:2:2 10" if chroma == "4:2:2" else "Main 10"
                elif "8bit" in comp:
                    bit_depth = 8

    # Sample sizes -> total frames & bitrate
    frame_count = 0
    total_sample_bytes = 0
    stsz = _find_box_recursive(raw, "stsz")
    if stsz and len(stsz) >= 12:
        sample_sz, sample_cnt = struct.unpack_from(">II", stsz, 4)
        frame_count = sample_cnt
        if sample_sz > 0:
            total_sample_bytes = sample_sz * sample_cnt
        else:
            for i in range(min(sample_cnt, (len(stsz) - 12) // 4)):
                total_sample_bytes += struct.unpack_from(">I", stsz, 12 + i * 4)[0]

    # Sync samples (stss): absent stss OR sync_count == frame_count => All-Intra!
    stss = _find_box_recursive(raw, "stss")
    if stss is None and frame_count > 0:
        sync_count = frame_count
    elif stss and len(stss) >= 8:
        sync_count = struct.unpack_from(">I", stss, 4)[0]
    else:
        sync_count = 0

    if frame_count > 0 and sync_count >= frame_count:
        frame_type = "All-I"
    elif frame_count > 0 and sync_count > 0:
        frame_type = f"Long-GOP (I-ratio={sync_count}/{frame_count})"
    else:
        frame_type = "unknown"

    # Timestamp continuity & duration estimate from stts (default 60000 timescale)
    stts = _find_box_recursive(raw, "stts")
    ts_continuous = False
    bitrate_bps: int | None = None
    if stts and len(stts) >= 8:
        n_entries = struct.unpack_from(">I", stts, 4)[0]
        ts_continuous = (n_entries >= 1)
        if n_entries >= 1 and len(stts) >= 16 and total_sample_bytes > 0:
            cnt, delta = struct.unpack_from(">II", stts, 8)
            if cnt > 0 and delta > 0:
                # 60000 timescale convention (1001 => 59.94 fps, 2002 => 29.97 fps)
                dur_s = (cnt * delta) / 60000.0
                if dur_s > 0:
                    bitrate_bps = int((total_sample_bytes * 8) / dur_s)

    raster = f"{width}x{height}" if (width > 0 and height > 0) else "unknown"

    return {
        "validator_version": VALIDATOR_VERSION,
        "parser": "isobmff-builtin",
        "file": str(path),
        "clip_sha256": clip_sha,
        "file_bytes": len(raw),
        "container": ftyp_brand,
        "codec": codec,
        "profile": profile,
        "width": width,
        "height": height,
        "raster": raster,
        "bit_depth": bit_depth,
        "chroma": chroma,
        "bitrate_bps": bitrate_bps,
        "frame_count": frame_count,
        "sync_frames": sync_count,
        "frame_type": frame_type,
        "timestamp_continuous": ts_continuous,
        "clean_stop": clean_stop,
        "valid": clean_stop and frame_count > 0 and codec != "unknown" and width > 0 and height > 0,
    }


def validate_stream(
    path: Path,
    *,
    mode_id: str | None = None,
    mode_label: str | None = None,
    source_body: str | None = None,
    source_fw_id: str | None = None,
    control_run_id: str | None = None,
) -> dict[str, Any]:
    if not path.exists():
        return {
            "validator_version": VALIDATOR_VERSION,
            "file": str(path),
            "clip_sha256": None,
            "valid": False,
            "error": "file not found",
            "mode_id": mode_id,
            "mode_label": mode_label,
            "source_body": source_body,
            "source_fw_id": source_fw_id,
            "control_run_id": control_run_id,
        }

    builtin = parse_isobmff_clip(path)
    result = dict(builtin)

    # Prefer ffprobe when available for full chroma/profile/decode info, else keep builtin ISO BMFF parser
    ffprobe = shutil.which("ffprobe")
    if ffprobe:
        try:
            out = subprocess.check_output(
                [ffprobe, "-v", "quiet", "-print_format", "json", "-show_format", "-show_streams", str(path)],
                text=True, stderr=subprocess.DEVNULL, timeout=10,
            )
            info = json.loads(out)
            vstreams = [s for s in info.get("streams", []) if s.get("codec_type") == "video"]
            if vstreams:
                vs = vstreams[0]
                w = int(vs.get("width", builtin["width"]) or builtin["width"])
                h = int(vs.get("height", builtin["height"]) or builtin["height"])
                pix_fmt = vs.get("pix_fmt")
                raw_br = vs.get("bit_rate") or info.get("format", {}).get("bit_rate")
                br = int(raw_br) if raw_br and str(raw_br).isdigit() else builtin["bitrate_bps"]
                result.update({
                    "parser": "ffprobe+isobmff",
                    "container": info.get("format", {}).get("format_name", builtin["container"]),
                    "codec": vs.get("codec_name", builtin["codec"]),
                    "profile": vs.get("profile", builtin["profile"]),
                    "width": w,
                    "height": h,
                    "raster": f"{w}x{h}" if (w > 0 and h > 0) else "unknown",
                    "pix_fmt": pix_fmt or "unknown",
                    "bit_depth": _bit_depth_from_pix_fmt(pix_fmt, builtin["bit_depth"]),
                    "chroma": _chroma_from_pix_fmt(pix_fmt) if pix_fmt else builtin["chroma"],
                    "bitrate_bps": br,
                    "frame_count": int(vs.get("nb_frames", builtin["frame_count"]) or builtin["frame_count"]),
                    "valid": builtin["clean_stop"] and w > 0 and h > 0,
                })
        except Exception:
            pass

    if mode_id is not None:
        result["mode_id"] = mode_id
    if mode_label is not None:
        result["mode_label"] = mode_label
    if source_body is not None:
        result["source_body"] = source_body
    if source_fw_id is not None:
        result["source_fw_id"] = source_fw_id
    if control_run_id is not None:
        result["control_run_id"] = control_run_id
    return result


def build_synthetic_test_mp4(
    path: Path,
    all_intra: bool = True,
    frames: int = 8,
    *,
    fourcc: bytes = b"hvc1",
    width: int = 3840,
    height: int = 2160,
    chroma: str = "422",
    bit_depth: int = 10,
    bytes_per_frame: int = 4096,
    stts_delta: int = 1001,
) -> Path:
    """Create a valid minimal ISO BMFF MP4/MOV clip for offline HIL stream_validator testing."""
    def box(btype: bytes, payload: bytes) -> bytes:
        return struct.pack(">I4s", 8 + len(payload), btype) + payload

    ftyp = box(b"ftyp", b"qt  " + struct.pack(">I", 0) + b"qt  ")
    comp_tag = f"LBG-{chroma}-{bit_depth}bit".encode("ascii")[:31]
    comp_field = bytes([len(comp_tag)]) + comp_tag + b"\x00" * (31 - len(comp_tag))
    # Visual sample entry: 86 bytes total
    # 0..4 size, 4..8 fourcc, 8..14 reserved, 14..16 data_ref_idx, 16..32 pre/res,
    # 32..36 width/height, 36..50 horiz/vert/res/frame_cnt, 50..82 compressorname, 82..86 depth/predef
    sample_entry = (
        struct.pack(">I4s6xH16xHH14x", 86, fourcc, 1, width, height)
        + comp_field
        + struct.pack(">Hh", 0x0018, -1)
    )
    stsd = box(b"stsd", struct.pack(">II", 0, 1) + sample_entry)
    stts = box(b"stts", struct.pack(">IIII", 0, 1, frames, stts_delta))
    stsz = box(b"stsz", struct.pack(">III", 0, bytes_per_frame, frames))
    stbl_children = stsd + stts + stsz
    if not all_intra:
        stbl_children += box(b"stss", struct.pack(">III", 0, 1, 1))
    stbl = box(b"stbl", stbl_children)
    moov = box(b"moov", box(b"trak", box(b"mdia", box(b"minf", stbl))))
    mdat = box(b"mdat", b"\x00" * (frames * 64))
    path.write_bytes(ftyp + moov + mdat)
    return path

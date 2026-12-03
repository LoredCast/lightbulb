#!/usr/bin/env python3
"""
Lumix Lightbulb OS v0.3 — Passive Frame Probe & Offline RAW Decoder (#11)

Strictly passive on camera (never starts PWCH or writes P2M).
Offline analyzer inspects dimensions, stride, inferred bit depth & packing,
Bayer pattern, histogram stats, and optionally writes a preview PGM.
"""

from __future__ import annotations

import hashlib
from pathlib import Path
from typing import Any


def infer_raw_format(width: int, height: int, stride: int) -> dict[str, Any]:
    if width <= 0 or stride <= 0:
        return {"bits_per_pixel": 0, "packing": "unknown", "bayer_pattern": "unknown"}
    bpp = (stride * 8.0) / float(width)
    if abs(bpp - 12.0) < 0.5:
        bits, packing = 12, "packed-12bit-2px3B"
    elif abs(bpp - 14.0) < 0.5:
        bits, packing = 14, "packed-14bit"
    elif abs(bpp - 16.0) < 0.5:
        bits, packing = 16, "unpacked-16bit-le"
    elif abs(bpp - 10.0) < 0.5:
        bits, packing = 10, "packed-10bit"
    else:
        bits, packing = round(bpp), f"custom-{bpp:.2f}bpp"
    return {
        "bits_per_pixel": bits,
        "packing": packing,
        "bayer_pattern": "RGGB (Sony IMX410 24MP default)" if width >= 1920 else "RGGB (subsampled)",
        "expected_frame_bytes": stride * height,
    }


def analyze_raw_bytes(raw: bytes, width: int, height: int, stride: int) -> dict[str, Any]:
    fmt = infer_raw_format(width, height, stride)
    n = len(raw)
    if n == 0:
        return {**fmt, "bytes_analyzed": 0, "min_byte": 0, "max_byte": 0, "mean_byte": 0.0, "sha256": ""}
    mn = min(raw)
    mx = max(raw)
    mean = sum(raw) / float(n)
    return {
        **fmt,
        "bytes_analyzed": n,
        "min_byte": mn,
        "max_byte": mx,
        "mean_byte": round(mean, 2),
        "sha256": hashlib.sha256(raw).hexdigest(),
    }


def write_preview_pgm(raw: bytes, width: int, height: int, stride: int, out_pgm: Path) -> Path | None:
    if not raw or width <= 0 or height <= 0 or stride <= 0:
        return None
    vis_w = min(width, stride, 256)
    vis_h = min(height, len(raw) // max(stride, 1), 128)
    if vis_w <= 0 or vis_h <= 0:
        return None
    hdr = f"P5\n{vis_w} {vis_h}\n255\n".encode("ascii")
    body = bytearray()
    for y in range(vis_h):
        row_off = y * stride
        body.extend(raw[row_off:row_off + vis_w])
    out_pgm.parent.mkdir(parents=True, exist_ok=True)
    out_pgm.write_bytes(hdr + bytes(body))
    return out_pgm

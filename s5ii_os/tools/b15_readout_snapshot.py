#!/usr/bin/env python3
"""Read-only PWCH/P2M/PRCH register snapshot for the B15 readout survey.

Uses only Service Mode op 0x48 32-bit reads. No op 0x76 writes and no op 0x66
trigger. The resulting JSON is compatible with ``b15_video_nr_diff.py diff``.

Example:
  python3 b15_readout_snapshot.py --mode-name stock-fhd-422 \
      --out /tmp/readout-fhd.json

MMIO addresses are register addresses, not RTOS DRAM pointers. Do not pass them
to the op 0x75 NR/sharpness tool. Channel strides beyond PWCH are survey
assumptions and must be checked against the captured values.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import sys
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parents[2]
MODEL_VA = 0x1_0F93_601C
FW_VA = 0x1_0F93_6008
SNAPSHOT_SCHEMA = "s5ii-b15-video-nr-snapshot-v1"


def region(name: str, va: int, data: bytes) -> dict[str, Any]:
    return {
        "name": name,
        "va": va,
        "va_hex": f"0x{va:x}",
        "length": len(data),
        "sha256": hashlib.sha256(data).hexdigest(),
        "bytes": data.hex(),
    }


def survey_regions() -> list[tuple[str, int, int]]:
    regions = [
        ("sentop", 0x1600_0000, 0x400),
        ("combo_phy", 0x1600_0400, 0x400),
        ("p2m_ch0", 0x1600_6800, 0x100),
        ("p2m_ch1", 0x1600_6900, 0x100),  # channel-1 stride is a survey hypothesis
    ]
    regions.extend((f"pwch_ch{ch}", 0x1600_7000 + ch * 0x100, 0x100) for ch in range(8))
    regions.append(("prch", 0x1600_F500, 0x100))
    return regions


def make_mock_snapshot(mode_name: str) -> dict[str, Any]:
    regions = {}
    for name, va, length in survey_regions():
        regions[name] = region(name, va, bytes(length))
    return {
        "schema": SNAPSHOT_SCHEMA,
        "mock": True,
        "label": f"mock-readout-{mode_name}",
        "setting": {"name": "stock_mode", "value": mode_name},
        "model": "0x157",
        "fw_low16": "0x374",
        "regions": regions,
        "errors": [],
        "note": "HOST-ONLY MOCK. Not a camera register measurement.",
    }


def capture_snapshot(args: argparse.Namespace) -> dict[str, Any]:
    if args.mock:
        return make_mock_snapshot(args.mode_name)

    sys.path.insert(0, str(REPO_ROOT))
    from s5ii_usb_check import S5IIReadOnly  # noqa: E402
    import s5ii_m5_fbscan as fb  # noqa: E402

    cam = S5IIReadOnly(timeout=args.timeout)
    regions: dict[str, dict[str, Any]] = {}
    errors: list[str] = []
    try:
        model = int.from_bytes(fb.read_bytes75(cam, MODEL_VA, 2), "little")
        fw = int.from_bytes(fb.read_bytes75(cam, FW_VA, 4), "little") & 0xFFFF
        if model != 0x0157 or fw != 0x0374:
            raise RuntimeError(f"unexpected body/FW: model=0x{model:04x}, fw_low16=0x{fw:04x}")

        for name, va, length in survey_regions():
            try:
                data = bytearray()
                for off in range(0, length, 4):
                    data += fb.read32(cam, va + off).to_bytes(4, "little")
                regions[name] = region(name, va, bytes(data))
            except Exception as exc:  # noqa: BLE001 - retain partial survey
                errors.append(f"{name} @ 0x{va:x}: {type(exc).__name__}: {exc}")
    finally:
        cam.close()

    return {
        "schema": SNAPSHOT_SCHEMA,
        "mock": False,
        "label": args.mode_name,
        "setting": {"name": "stock_mode", "value": args.mode_name},
        "model": "0x157",
        "fw_low16": "0x374",
        "regions": regions,
        "errors": errors,
        "note": "Read-only op 0x48 MMIO snapshot. No ownership or raster is inferred.",
    }


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--mode-name", required=True, help="stock recording mode label")
    ap.add_argument("--timeout", type=int, default=8000)
    ap.add_argument("--mock", action="store_true", help="explicit host-only synthetic snapshot")
    ap.add_argument("--out", type=Path, required=True)
    args = ap.parse_args()
    result = capture_snapshot(args)
    text = json.dumps(result, indent=2) + "\n"
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(text)
    print(text, end="")
    return 1 if result["errors"] else 0


if __name__ == "__main__":
    raise SystemExit(main())

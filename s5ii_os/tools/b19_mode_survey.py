#!/usr/bin/env python3
"""Read-only stock video-mode survey for B19.

Captures the active pq_r2y bucket, SENTOP/ComboPHY/P2M/PWCH/PRCH, and two
named IMX410-state addresses. No writes, no op 0x76, no op 0x66.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import struct
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from s5ii_usb_check import S5IIReadOnly  # noqa: E402
import s5ii_m5_fbscan as fb  # noqa: E402

MODEL_VA = 0x1_0F93_601C
FW_VA = 0x1_0F93_6008
PQ_R2Y_CTX = 0x1_10C8_9898
PQ_R2Y_LEN = 0x100
SENSOR_STATE = 0x1_15D2_8F1C
EEPROM_TEMP = 0x1_15D5_A1B0


def region(name: str, va: int, data: bytes) -> dict:
    return {"name": name, "va_hex": f"0x{va:x}", "length": len(data),
            "sha256": hashlib.sha256(data).hexdigest(), "bytes": data.hex()}


def dram(cam: S5IIReadOnly, va: int, length: int) -> bytes:
    out = bytearray()
    pos = 0
    while pos < length:
        n = min(64, length - pos)
        out += fb.read_bytes75(cam, va + pos, n)
        pos += n
        time.sleep(0.003)
    return bytes(out)


def mmio(cam: S5IIReadOnly, va: int, length: int) -> bytes:
    out = bytearray()
    for off in range(0, length, 4):
        out += fb.read32(cam, va + off).to_bytes(4, "little")
    return bytes(out)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--mode-name", required=True)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--timeout", type=int, default=1000)
    args = ap.parse_args()

    cam = S5IIReadOnly(timeout=args.timeout)
    try:
        model = int.from_bytes(fb.read_bytes75(cam, MODEL_VA, 2), "little")
        fw = int.from_bytes(fb.read_bytes75(cam, FW_VA, 4), "little") & 0xFFFF
        if model != 0x0157 or fw != 0x0374:
            raise RuntimeError(f"unexpected body/FW 0x{model:04x}/0x{fw:04x}")

        out = {
            "schema": "s5ii-b19-mode-survey-v1", "mock": False,
            "mode_name": args.mode_name, "model": f"0x{model:x}",
            "fw_low16": f"0x{fw:x}", "regions": {}, "errors": [],
        }
        args.out.parent.mkdir(parents=True, exist_ok=True)

        def save() -> None:
            args.out.write_text(json.dumps(out, indent=2) + "\n")

        current = "identity"
        def capture(name: str, va: int, length: int, reader) -> None:
            nonlocal current
            current = name
            print(f"read {name}", flush=True)
            out["regions"][name] = region(name, va, reader(cam, va, length))
            save()

        try:
            capture("pq_r2y_main_ctx", PQ_R2Y_CTX, PQ_R2Y_LEN, dram)
            capture("sensor_state_15d2", SENSOR_STATE, 0x80, dram)
            capture("eeprom_temp_15d5", EEPROM_TEMP, 0x80, dram)
            capture("sentop", 0x1600_0000, 0x100, mmio)
            capture("combo_phy", 0x1600_0400, 0x80, mmio)
            for ch in range(2):
                va = 0x1600_6800 + ch * 0x100
                capture(f"p2m_ch{ch}", va, 0x80, mmio)
            for ch in range(8):
                va = 0x1600_7000 + ch * 0x100
                capture(f"pwch_ch{ch}", va, 0x100, mmio)
            capture("prch", 0x1600_F500, 0x100, mmio)
        except Exception as exc:  # noqa: BLE001 - preserve partial handoff
            out["errors"].append(f"{current}: {type(exc).__name__}: {exc}")
            save()
            print(f"FAILED at {current}: {type(exc).__name__}")

        bucket = None
        if "pq_r2y_main_ctx" in out["regions"]:
            ctx = bytes.fromhex(out["regions"]["pq_r2y_main_ctx"]["bytes"])
            bucket = int.from_bytes(ctx[0xD8:0xDC], "little")
        print(f"{args.mode_name}: pq_drv_bucket={bucket} regions={len(out['regions'])} errors={len(out['errors'])}")
        return 0 if not out["errors"] else 1
    finally:
        cam.close()


if __name__ == "__main__":
    raise SystemExit(main())

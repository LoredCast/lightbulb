#!/usr/bin/env python3
"""Guarded volatile TDNR movie scale test.

Writes only the 16-bit low-DRAM entry 0x1_0F88_3E7E (stock 0x8080) and reads
TDNR0 IM_3DNR_Set_Wght. Default is read-only; --apply is required. Restores
0x8080 on exit unless --keep is given.
"""
from __future__ import annotations

import argparse
import struct
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from s5ii_usb_check import S5IIReadOnly  # noqa: E402
import s5ii_m5_fbscan as fb  # noqa: E402

SCALE_VA = 0x1_0F88_3E7E
STOCK = 0x8080
ALLOWED = (0x4080, 0x0080)
TDNR_WGHT_VA = 0x162C_04B0
TDNR_WGHT_LEN = 0x54
MODEL_VA = 0x1_0F93_601C
FW_VA = 0x1_0F93_6008


def read_u16(cam: S5IIReadOnly, va: int) -> int:
    return int.from_bytes(fb.read_bytes75(cam, va, 2), "little")


def read_wght(cam: S5IIReadOnly) -> list[int]:
    data = bytearray()
    for off in range(0, TDNR_WGHT_LEN, 4):
        data += fb.read32(cam, TDNR_WGHT_VA + off).to_bytes(4, "little")
    return list(struct.unpack_from("<21H", data, 0))


def show(label: str, vals: list[int]) -> None:
    print(f"{label}: ch0={vals[0:5]} ch1={vals[8:13]} ch2={vals[16:21]}")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--apply", action="store_true", help="perform the volatile 16-bit write")
    ap.add_argument("--value", type=lambda s: int(s, 0), choices=ALLOWED,
                    help="0x4080 (0.50x) or 0x0080 (0.00x)")
    ap.add_argument("--keep", action="store_true", help="leave the written value in place")
    ap.add_argument("--timeout", type=int, default=1000)
    args = ap.parse_args()
    if args.apply and args.value is None:
        raise SystemExit("--apply requires --value 0x4080 or 0x0080")

    cam = S5IIReadOnly(timeout=args.timeout)
    original = None
    try:
        model = int.from_bytes(fb.read_bytes75(cam, MODEL_VA, 2), "little")
        fw = int.from_bytes(fb.read_bytes75(cam, FW_VA, 4), "little") & 0xFFFF
        if model != 0x0157 or fw != 0x0374:
            raise RuntimeError(f"unexpected body/FW 0x{model:04x}/0x{fw:04x}")
        original = read_u16(cam, SCALE_VA)
        print(f"scale[0x1_0F88_3E7E] = 0x{original:04x}")
        if original != STOCK:
            raise RuntimeError(f"refusing: expected stock 0x{STOCK:04x}, got 0x{original:04x}")
        show("TDNR0 stock", read_wght(cam))

        if not args.apply:
            print("dry run: no write")
            return 0
        if args.value is None:
            raise RuntimeError("no value")

        fb.write_block(cam, SCALE_VA, struct.pack("<H", args.value))
        time.sleep(0.05)
        got = read_u16(cam, SCALE_VA)
        print(f"wrote 0x{args.value:04x}; readback 0x{got:04x}")
        if got != args.value:
            raise RuntimeError("readback mismatch")
        show(f"TDNR0 after 0x{args.value:04x}", read_wght(cam))
        return 0
    finally:
        if original == STOCK and args.apply and not args.keep:
            try:
                fb.write_block(cam, SCALE_VA, struct.pack("<H", STOCK))
                time.sleep(0.05)
                got = read_u16(cam, SCALE_VA)
                print(f"restored 0x{STOCK:04x}; readback 0x{got:04x}")
                if got != STOCK:
                    print("WARNING: restore readback mismatch", file=sys.stderr)
            except Exception as exc:  # noqa: BLE001
                print(f"WARNING: restore failed: {exc}", file=sys.stderr)
        cam.close()


if __name__ == "__main__":
    raise SystemExit(main())

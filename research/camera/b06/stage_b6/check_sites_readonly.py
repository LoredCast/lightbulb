#!/usr/bin/env python3
"""Read-only preflight for the B6 R2 hook sites and cave.

Checks:
  - op 0x66 handler is stock 0xAA0003E4
  - 0x1_1D2ED850 is stock 0xAA0103E0
  - 0x1_1D773FD0 is stock 0xD2806002
  - cave 0x1_1FCF0000..0x1_1FCF02D0 is zero

No writes. Run from the repository root with the camera on 04DA:2370.
"""
import json
import struct
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[4]))
from s5ii_usb_check import S5IIReadOnly  # noqa: E402

HANDLER = 0x1_1FCF02D0
HANDLER_STOCK = 0xAA0003E4
SITE_A = 0x1_1D2ED850
SITE_A_STOCK = 0xAA0103E0
SITE_B = 0x1_1D773FD0
SITE_B_STOCK = 0xD2806002
CAVE = 0x1_1FCF0000
CAVE_LEN = 0x2D0


def read32(cam, va):
    ops = bytes((0x00, 0x03)) + struct.pack("<Q", va)
    last = None
    for attempt in range(8):
        try:
            rcls, rbuf, ok = cam.xfer(0x08, 0x48, ops)
            if not ok or len(rbuf) < 9 or rbuf[3] != 0x49 or rbuf[4] != 0x03:
                raise RuntimeError(f"bad 0x48 reply at 0x{va:x}: {rbuf.hex()}")
            time.sleep(0.003)
            return int.from_bytes(rbuf[5:9], "little")
        except Exception as exc:  # noqa: BLE001
            last = exc
            try:
                cam.ep_in.read(cam.mps, timeout=20)
            except Exception:
                pass
            time.sleep(0.05 * (attempt + 1))
    raise last


def main():
    cam = S5IIReadOnly()
    try:
        handler = read32(cam, HANDLER)
        site_a = read32(cam, SITE_A)
        site_b = read32(cam, SITE_B)
        nonzero = 0
        for off in range(0, CAVE_LEN, 4):
            if read32(cam, CAVE + off) != 0:
                nonzero += 1
    finally:
        cam.close()
    ok = (handler == HANDLER_STOCK and site_a == SITE_A_STOCK
          and site_b == SITE_B_STOCK and nonzero == 0)
    print(json.dumps({
        "ok": ok,
        "handler": f"0x{handler:08x}",
        "site_a": f"0x{site_a:08x}",
        "site_b": f"0x{site_b:08x}",
        "cave_nonzero_words": nonzero,
        "expect": {
            "handler": f"0x{HANDLER_STOCK:08x}",
            "site_a": f"0x{SITE_A_STOCK:08x}",
            "site_b": f"0x{SITE_B_STOCK:08x}",
            "cave_nonzero_words": 0,
        },
    }, indent=2))
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())

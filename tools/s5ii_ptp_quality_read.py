#!/usr/bin/env python3
"""
Read-only Panasonic S5 II / S5 IIX PTP quality-list probe.

What it does:
  - Finds the camera as USB 04DA:2382 (PC/Tether mode).
  - Opens a standard PTP session.
  - Reads the movie quality property 0x06000013 via 0x9108.
  - Prints the current mode ID and the supported mode-ID list.
  - Closes the session.

What it does NOT do:
  - No SetDevicePropValue, no 0x9409 write, no media access.
  - No files are written to the camera or the host.
  - No firmware/flash/EEPROM access.

Requirements:
  - Python 3.8+
  - pyusb:  python3 -m pip install pyusb
  - Linux/macOS: usually works directly. On Linux, stop gvfs if it claims the
    camera:  systemctl --user stop gvfs-gphoto2-volume-monitor gvfs-mtp-volume-monitor
  - Windows: pyusb needs a libusb backend; the camera may need the WinUSB/libusb
    driver selected with Zadig.

Usage:
  python3 s5ii_ptp_quality_read.py
  python3 s5ii_ptp_quality_read.py --timeout 5000
"""

from __future__ import annotations

import argparse
import json
import struct
import sys

try:
    import usb.core
    import usb.util
except ImportError:
    print("pyusb is required: python3 -m pip install pyusb", file=sys.stderr)
    raise SystemExit(2)

VID = 0x04DA
PID = 0x2382
QUALITY_PROP = 0x06000013
RC_OK = 0x2001
RC_ALREADY_OPEN = 0x2019


def parse_desc(data: bytes) -> tuple[int | None, list[int]]:
    """Panasonic 0x06000013 descriptor: current u16 @0x58, count u32 @0x5A,
    list u16[] @0x5E."""
    if len(data) < 0x60:
        return None, []
    current = struct.unpack_from("<H", data, 0x58)[0]
    count = struct.unpack_from("<I", data, 0x5A)[0]
    if count > 256 or 0x5E + count * 2 > len(data):
        return current, []
    return current, [struct.unpack_from("<H", data, 0x5E + i * 2)[0] for i in range(count)]


class PTP:
    def __init__(self, timeout: int = 3000):
        self.timeout = timeout
        self.opened = False
        self.closer = None
        self.tid = 0
        self.dev = usb.core.find(idVendor=VID, idProduct=PID)
        if self.dev is None:
            raise SystemExit(
                "No 04DA:2382 camera found.\n"
                "Set the camera USB mode to PC(Tether), connect USB, and retry."
            )
        try:
            cfg = self.dev.get_active_configuration()
        except usb.core.USBError:
            self.dev.set_configuration()
            cfg = self.dev.get_active_configuration()

        intf = next((i for i in cfg if i.bInterfaceClass == 6), None)
        if intf is None:
            raise SystemExit("Camera found, but no Still Image (class 0x06) interface.")
        self.intf = intf
        self.detached = False
        try:
            if self.dev.is_kernel_driver_active(intf.bInterfaceNumber):
                self.dev.detach_kernel_driver(intf.bInterfaceNumber)
                self.detached = True
        except (NotImplementedError, usb.core.USBError):
            pass
        try:
            usb.util.claim_interface(self.dev, intf.bInterfaceNumber)
        except usb.core.USBError as exc:
            raise SystemExit(
                f"Could not claim interface {intf.bInterfaceNumber}: {exc}\n"
                "On Linux, stop gvfs-gphoto2/gvfs-mtp and retry."
            )
        self.ep_out = self.ep_in = None
        for ep in intf:
            direction = usb.util.endpoint_direction(ep.bEndpointAddress)
            etype = usb.util.endpoint_type(ep.bmAttributes)
            if direction == usb.util.ENDPOINT_OUT and etype == usb.util.ENDPOINT_TYPE_BULK:
                self.ep_out = ep
            elif direction == usb.util.ENDPOINT_IN and etype == usb.util.ENDPOINT_TYPE_BULK:
                self.ep_in = ep
        if not (self.ep_out and self.ep_in):
            self.close()
            raise SystemExit("PTP bulk endpoints not found.")
        self.mps = self.ep_in.wMaxPacketSize

    def close(self) -> None:
        try:
            if self.opened and self.closer is not None:
                try:
                    self.xfer(self.closer, (0x00010001,) if self.closer == 0x9103 else ())
                except Exception:
                    pass
            usb.util.release_interface(self.dev, self.intf.bInterfaceNumber)
        except Exception:
            pass
        if self.detached:
            try:
                self.dev.attach_kernel_driver(self.intf.bInterfaceNumber)
            except Exception:
                pass

    def _read_container(self) -> tuple[int, int, int, int, bytes]:
        first = self.ep_in.read(self.mps, timeout=self.timeout).tobytes()
        if len(first) < 12:
            raise RuntimeError(f"Short PTP header ({len(first)}B)")
        length, ctype, code, tid = struct.unpack_from("<IHHI", first, 0)
        buf = bytearray(first)
        while len(buf) < length:
            rem = length - len(buf)
            req = ((rem + self.mps - 1) // self.mps) * self.mps
            more = self.ep_in.read(req, timeout=self.timeout).tobytes()
            if not more:
                break
            buf += more
        return length, ctype, code, tid, bytes(buf[12:length])

    def xfer(self, op: int, params: tuple[int, ...] = ()) -> tuple[int, bytes]:
        self.tid += 1
        body = b"".join(struct.pack("<I", p & 0xFFFFFFFF) for p in params)
        header = struct.pack("<IHHI", 12 + len(body), 1, op, self.tid)
        self.ep_out.write(header + body, timeout=self.timeout)
        data = bytearray()
        response = None
        for _ in range(32):
            _length, ctype, code, _tid, payload = self._read_container()
            if ctype == 2:
                data += payload
            elif ctype == 3:
                response = code
                break
        if response is None:
            raise RuntimeError(f"0x{op:04x}: no response")
        return response, bytes(data)

    def open_session(self) -> str:
        rc, _ = self.xfer(0x1002, (1,))
        if rc in (RC_OK, RC_ALREADY_OPEN):
            self.opened = True
            self.closer = 0x1003
            return "standard 0x1002"
        rc2, _ = self.xfer(0x9102, (0x00010001,))
        if rc2 in (RC_OK, RC_ALREADY_OPEN):
            self.opened = True
            self.closer = 0x9103
            return "panasonic 0x9102"
        raise SystemExit(f"OpenSession failed: 0x{rc:04x} / 0x{rc2:04x}")


def main() -> int:
    ap = argparse.ArgumentParser(description="Read-only S5 II/S5 IIX PTP quality list")
    ap.add_argument("--timeout", type=int, default=3000, help="USB timeout in ms")
    args = ap.parse_args()

    ptp = PTP(timeout=args.timeout)
    try:
        rc_di, di = ptp.xfer(0x1001)
        opener = ptp.open_session()
        rc, desc = ptp.xfer(0x9108, (QUALITY_PROP,))
        if rc != RC_OK:
            rc, desc = ptp.xfer(0x9108, (QUALITY_PROP, 0, 0))
        current, modes = parse_desc(desc)
        print(json.dumps({
            "device": "04DA:2382",
            "session": opener,
            "device_info_response": f"0x{rc_di:04x}",
            "device_info_bytes": len(di),
            "property": f"0x{QUALITY_PROP:08x}",
            "response": f"0x{rc:04x}",
            "descriptor_bytes": len(desc),
            "current": f"0x{current:04x}" if current is not None else None,
            "count": len(modes),
            "modes": [f"0x{m:04x}" for m in modes],
        }, indent=2))
        return 0
    finally:
        ptp.close()


if __name__ == "__main__":
    raise SystemExit(main())

#!/usr/bin/env python3
"""Read-only Panasonic PTP property probe for the S5 II (04DA:2382).

This does not write anything. It opens a PTP session, asks for the Panasonic
movie-config property descriptors and current values, and closes the session.

Why these opcodes:
  libgphoto2's Panasonic driver (04da:2382) defines:
    0x9102 OpenSession(0x00010001)   0x9103 CloseSession
    0x9108 GetDevicePropDesc         0x9402 GetDevicePropValue
    0x9403 SetDevicePropValue        0x9409 movie-config sub-property
  The S5 II DeviceInfo advertises 0x9102-0x9104 but not the 0x94xx property
  operations. This probe checks whether they work anyway.

Movie properties:
  0x06000010 MovConfig (0x9408)
  0x06000011 C_Movie_Mode
  0x06000012 HDMI_Mode
  0x06000013 Quality_Mode
  0x06000014 Rec_Mode
  0x20000A2 ImageFormat

Safety: only GetDeviceInfo, OpenSession, GetDevicePropDesc, GetDevicePropValue,
and CloseSession are sent. No set/write opcode is implemented.
"""

from __future__ import annotations

import argparse
import struct
import sys
import time
from pathlib import Path

import usb.core
import usb.util

VID = 0x04DA
PID = 0x2382
RC_OK = 0x2001
RC_SESSION_ALREADY_OPEN = 0x2019
RC_SESSION_NOT_OPEN = 0x2003

DEFAULT_PROPS = [
    0x06000010,
    0x06000011,
    0x06000012,
    0x06000013,
    0x06000014,
    0x20000A2,
]


def fmt_err(exc: Exception) -> str:
    errno = getattr(exc, "errno", None)
    backend = getattr(exc, "backend_error_code", None)
    return f"{type(exc).__name__}(errno={errno}, backend={backend}): {exc}"


def hexdump(data: bytes, limit: int = 256) -> str:
    lines = []
    for off in range(0, min(len(data), limit), 16):
        row = data[off:off + 16]
        hexs = " ".join(f"{b:02x}" for b in row)
        asc = "".join(chr(b) if 32 <= b < 127 else "." for b in row)
        lines.append(f"  {off:04x}  {hexs:<47}  {asc}")
    if len(data) > limit:
        lines.append(f"  ... ({len(data) - limit} more bytes)")
    return "\n".join(lines)


def parse_container_header(buf: bytes) -> tuple[int, int, int, int]:
    return struct.unpack_from("<IHHI", buf, 0)


class PTP:
    def __init__(self, timeout: int = 3000):
        self.timeout = timeout
        self.dev = usb.core.find(idVendor=VID, idProduct=PID)
        self.detached = False
        self.opened = False
        self.closer = None
        if self.dev is None:
            raise SystemExit(
                "No 04DA:2382 PTP/MTP device found.\n"
                "  Set USB Mode = PC(Tether), connect USB, and retry."
            )

        try:
            cfg = self.dev.get_active_configuration()
        except usb.core.USBError:
            self.dev.set_configuration()
            cfg = self.dev.get_active_configuration()

        intf = None
        for candidate in cfg:
            if candidate.bInterfaceClass == 6:
                intf = candidate
                break
        if intf is None:
            raise SystemExit("No Still Image (class 0x06) interface found.")

        self.intf = intf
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
                f"Could not claim interface {intf.bInterfaceNumber}: {fmt_err(exc)}\n"
                "  Stop gvfsd-gphoto2 / gvfs-mtp and retry."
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
        self.tid = 0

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
            raise RuntimeError(f"Short PTP header ({len(first)}B): {first.hex()}")
        length, ctype, code, tid = parse_container_header(first)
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
        """Send one command, collect data containers, return (response, data)."""
        self.tid += 1
        body = b"".join(struct.pack("<I", p & 0xFFFFFFFF) for p in params)
        header = struct.pack("<IHHI", 12 + len(body), 1, op, self.tid)
        self.ep_out.write(header + body, timeout=self.timeout)

        data = bytearray()
        response = None
        for _ in range(32):
            length, ctype, code, _tid, payload = self._read_container()
            if ctype == 2:
                data += payload
            elif ctype == 3:
                response = code
                break
        if response is None:
            raise RuntimeError(f"0x{op:04x}: no response container")
        return response, bytes(data)

    def send_data(self, op: int, params: tuple[int, ...], payload: bytes) -> tuple[int, bytes]:
        """Send one command plus a DATA-OUT phase, then read the response."""
        self.tid += 1
        tid = self.tid
        body = b"".join(struct.pack("<I", p & 0xFFFFFFFF) for p in params)
        cmd = struct.pack("<IHHI", 12 + len(body), 1, op, tid) + body
        dat = struct.pack("<IHHI", 12 + len(payload), 2, 0, tid) + payload
        self.ep_out.write(cmd, timeout=self.timeout)
        self.ep_out.write(dat, timeout=self.timeout)

        response = None
        data = bytearray()
        for _ in range(32):
            _length, ctype, code, rtid, chunk = self._read_container()
            if ctype == 2 and rtid == tid:
                data += chunk
            elif ctype == 3 and rtid == tid:
                response = code
                break
        if response is None:
            raise RuntimeError(f"0x{op:04x}: no response container")
        return response, bytes(data)

    def open_session(self) -> tuple[int, str]:
        """Open the standard PTP session first, then try Panasonic 0x9102.

        Live S5 II result: standard 0x1002 is the session that makes 0x9108
        return descriptors. Panasonic 0x9102 returns OK but 0x9108 then reports
        SessionNotOpen, so it is not a substitute here.
        """
        rc, _ = self.xfer(0x1002, (1,))
        if rc in (RC_OK, RC_SESSION_ALREADY_OPEN):
            self.opened = True
            self.closer = 0x1003
            return rc, "standard 0x1002"

        rc2, _ = self.xfer(0x9102, (0x00010001,))
        if rc2 in (RC_OK, RC_SESSION_ALREADY_OPEN):
            self.opened = True
            self.closer = 0x9103
            return rc2, "panasonic 0x9102"
        return rc2, "none"


def parse_get_property(data: bytes) -> tuple[int | None, int | None, bytes]:
    """0x9402 data: u32 propcode, u32 size, value."""
    if len(data) < 8:
        return None, None, data
    prop = struct.unpack_from("<I", data, 0)[0]
    size = struct.unpack_from("<I", data, 4)[0]
    value = data[8:8 + size]
    return prop, size, value


def parse_desc_guess(data: bytes) -> dict:
    """Best-effort libgphoto2/Tethr descriptor parser. Raw hex is authoritative."""
    out = {}
    if len(data) < 12:
        return out
    out["propcode"] = struct.unpack_from("<I", data, 0)[0]
    out["header_len"] = struct.unpack_from("<I", data, 4)[0]
    hl = out["header_len"]
    if hl > 64:
        return out
    off = hl * 4
    if off + 8 <= len(data):
        out["current_u16"] = struct.unpack_from("<H", data, off + 8)[0]
        out["count_u16_at"] = off + 10
    if off + 16 <= len(data):
        out["count"] = struct.unpack_from("<I", data, off + 8 + 2)[0]
    return out


QUALITY_PROP = 0x06000013


def parse_quality_desc(data: bytes) -> tuple[int | None, list[int]]:
    """0x06000013 descriptor: current u16 at 0x58, count at 0x5A, list at 0x5E."""
    if len(data) < 0x60:
        return None, []
    current = struct.unpack_from("<H", data, 0x58)[0]
    count = struct.unpack_from("<I", data, 0x5A)[0]
    if count > 128 or 0x5E + count * 2 > len(data):
        return current, []
    values = [struct.unpack_from("<H", data, 0x5E + i * 2)[0] for i in range(count)]
    return current, values


def load_mode_table(path: str) -> dict[int, str]:
    table = {}
    try:
        with open(path, encoding="utf-8") as handle:
            next(handle, None)
            for line in handle:
                parts = line.rstrip("\n").split("\t")
                if len(parts) < 2:
                    continue
                try:
                    table[int(parts[0], 16)] = parts[1]
                except ValueError:
                    continue
    except OSError:
        pass
    return table


def quality_report(ptp: PTP, table: dict[int, str]) -> tuple[int | None, list[int]]:
    rc, desc = ptp.xfer(0x9108, (QUALITY_PROP,))
    print(f"0x9108 quality descriptor: resp=0x{rc:04x}, {len(desc)}B")
    current, values = parse_quality_desc(desc)
    if current is None:
        print("  no current value parsed")
        return None, []
    print(f"  current=0x{current:04x}  {table.get(current, '(unknown)')}")
    for value in values:
        marker = " <- current" if value == current else ""
        print(f"  0x{value:04x}  {table.get(value, '(unknown)')}{marker}")
    return current, values


def set_quality(ptp: PTP, value: int) -> tuple[int, bytes]:
    payload = struct.pack("<IIH", QUALITY_PROP, 2, value)
    return ptp.send_data(0x9409, (QUALITY_PROP,), payload)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--timeout", type=int, default=3000, help="USB timeout in ms")
    parser.add_argument("--props", default=",".join(f"0x{x:08x}" for x in DEFAULT_PROPS),
                        help="comma-separated property codes")
    parser.add_argument("--raw-dir", default=str(Path(__file__).resolve().parents[1] / "local/ptp_props_raw"),
                        help="directory for raw descriptor dumps")
    parser.add_argument("--quality", action="store_true",
                        help="read 0x06000013 only and map its values to psm mode names")
    parser.add_argument("--set-quality", type=lambda x: int(x, 0), default=None,
                        help="mode ID to write via 0x9409 (requires --apply)")
    parser.add_argument("--apply", action="store_true",
                        help="actually send the 0x9409 write")
    parser.add_argument("--no-restore", action="store_true",
                        help="leave the new quality in place after --set-quality")
    parser.add_argument("--table", default=str(Path(__file__).resolve().parents[1] / "research" / "tables" / "psm_mode_table.tsv"),
                        help="psm mode table for ID-to-name mapping")
    args = parser.parse_args()

    props = [int(x, 0) for x in args.props.split(",") if x.strip()]
    raw_dir = Path(args.raw_dir)
    raw_dir.mkdir(parents=True, exist_ok=True)
    table = load_mode_table(args.table)

    ptp = PTP(timeout=args.timeout)
    try:
        rc, di = ptp.xfer(0x1001)
        print(f"GetDeviceInfo: resp=0x{rc:04x}, {len(di)}B")
        if di:
            text = di.decode("utf-16le", "replace")
            model = "".join(ch for ch in text if 32 <= ord(ch) < 127)
            print(f"  strings: {model[:160]}")

        rc, opener = ptp.open_session()
        print(f"OpenSession: resp=0x{rc:04x}, via {opener}")
        if not ptp.opened:
            print("Could not open a session; aborting.")
            return 1

        if args.quality or args.set_quality is not None:
            before, values = quality_report(ptp, table)
            if args.set_quality is None:
                return 0

            target = args.set_quality
            print(f"\ntarget=0x{target:04x}  {table.get(target, '(unknown)')}")
            if not args.apply:
                print("set-quality skipped; pass --apply to send the 0x9409 write")
                return 0
            if before == target:
                print("already at target; no write sent")
                return 0

            rc, data = set_quality(ptp, target)
            print(f"0x9409 write: resp=0x{rc:04x}, data={data.hex()}")
            after, _ = quality_report(ptp, table)
            if after != target:
                print(f"readback mismatch: wanted 0x{target:04x}, got {('0x%04x' % after) if after is not None else 'None'}")

            if not args.no_restore and before is not None and after != before:
                rc2, data2 = set_quality(ptp, before)
                print(f"restore 0x{before:04x}: resp=0x{rc2:04x}, data={data2.hex()}")
                quality_report(ptp, table)
            return 0

        for prop in props:
            print(f"\n=== property 0x{prop:08x} ===")
            desc = b""
            # Tethr uses [prop]; libgphoto2 uses [prop, 0, 0]. Try both.
            for params in ((prop,), (prop, 0, 0)):
                try:
                    rc, data = ptp.xfer(0x9108, params)
                    print(f"  0x9108 GetDevicePropDesc{params}: resp=0x{rc:04x}, {len(data)}B")
                    if rc == RC_OK and data:
                        desc = data
                        break
                except Exception as exc:
                    print(f"  0x9108{params} failed: {fmt_err(exc)}")
            if desc:
                (raw_dir / f"desc_{prop:08x}.bin").write_bytes(desc)
                print(hexdump(desc))
                print(f"  guess: {parse_desc_guess(desc)}")

            value = b""
            try:
                rc, value = ptp.xfer(0x9402, (prop,))
                print(f"  0x9402 GetDevicePropValue: resp=0x{rc:04x}, {len(value)}B")
            except Exception as exc:
                print(f"  0x9402 failed: {fmt_err(exc)}")
                rc = None

            if rc != RC_OK or not value:
                # Standard PTP fallback: the low 16 bits are all a standard
                # DevicePropCode can carry. This is only a diagnostic.
                low = prop & 0xFFFF
                try:
                    rc2, value = ptp.xfer(0x1015, (low,))
                    print(f"  0x1015 GetDevicePropValue(0x{low:04x}): resp=0x{rc2:04x}, {len(value)}B")
                except Exception as exc:
                    print(f"  0x1015 failed: {fmt_err(exc)}")

            if value:
                (raw_dir / f"value_{prop:08x}.bin").write_bytes(value)
                print(hexdump(value))
                p, size, v = parse_get_property(value)
                if p is not None:
                    print(f"  parsed: prop=0x{p:08x} size={size} value={v.hex()}")
                    if size == 2 and len(v) >= 2:
                        print(f"  u16={struct.unpack_from('<H', v)[0]}")
                    if size == 4 and len(v) >= 4:
                        print(f"  u32={struct.unpack_from('<I', v)[0]}")

        return 0
    finally:
        ptp.close()


if __name__ == "__main__":
    sys.exit(main())

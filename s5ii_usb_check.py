#!/usr/bin/env python3
"""
s5ii_usb_check.py - Minimal, strictly READ-ONLY USB protocol diagnostic for
Panasonic DC-S5M2 (04DA:2370, ff/a0/b0).

Confirmed working on DC-S5M2 FW 3.7 (OUT 0x01, BULK-IN 0x81, INT-IN 0x82):
  ctrl(0x40,0,0,0) -> BULK-OUT -> ctrl(0x40,0,0,1) -> 1B type -> ctrl(0x40,0,0,1) -> frame

Explicitly refuses write opcodes (e.g. 0x9C) and known Lumix freeze triggers
(op 0x70, addr 0x40000000).
"""
import argparse
import struct
import sys
import time
import usb.core
import usb.util

VID = 0x04DA
PID = 0x2370
ALLOWED_READ_OPS = {0x35, 0x38, 0x75, 0x9B}
CLASS_LEN = {
    0x08: 16,
    0x01: 1030,
    0x02: 32774,
    0x03: 8198,
    0x04: 4102,
    0x05: 106,
    0x10: 262,
}


def fmt_err(e):
    errno = getattr(e, "errno", None)
    bcode = getattr(e, "backend_error_code", None)
    return f"{type(e).__name__}(errno={errno}, backend={bcode}): {e}"


def build_frame(cls, op, operands=b""):
    L = CLASS_LEN[cls]
    f = bytearray(L)
    f[0] = cls
    f[1] = 0x00
    f[2] = 0xFF
    f[3] = op
    f[4:4 + len(operands)] = operands
    f[L - 2] = sum(f[1:L - 2]) & 0xFF
    f[L - 1] = 0x00
    return bytes(f)


def hexdump(buf, base=0, limit=256):
    shown = buf[:limit]
    for i in range(0, len(shown), 16):
        row = shown[i:i + 16]
        hexs = " ".join(f"{b:02x}" for b in row)
        asc = "".join(chr(b) if 32 <= b < 127 else "." for b in row)
        print(f"  {base + i:08x}  {hexs:<47}  {asc}")
    if len(buf) > limit:
        print(f"  ... ({len(buf) - limit} more bytes)")


class S5IIReadOnly:
    def __init__(self, cfg_val=0, reqtype=0x40, timeout=1500):
        self.reqtype = reqtype
        self.timeout = timeout
        self.dev = usb.core.find(idVendor=VID, idProduct=PID)
        if self.dev is None:
            raise SystemExit("04DA:2370 not found.")
        if cfg_val:
            self.dev.set_configuration(cfg_val)
        try:
            self.cfg = self.dev.get_active_configuration()
        except usb.core.USBError:
            self.dev.set_configuration()
            self.cfg = self.dev.get_active_configuration()
        self.intf = self.cfg[(0, 0)]
        usb.util.claim_interface(self.dev, self.intf.bInterfaceNumber)

        self.ep_out = self.ep_in = self.ep_int = None
        for ep in self.intf:
            d = usb.util.endpoint_direction(ep.bEndpointAddress)
            t = usb.util.endpoint_type(ep.bmAttributes)
            if d == usb.util.ENDPOINT_OUT and t == usb.util.ENDPOINT_TYPE_BULK:
                self.ep_out = ep
            elif d == usb.util.ENDPOINT_IN and t == usb.util.ENDPOINT_TYPE_BULK:
                self.ep_in = ep
            elif d == usb.util.ENDPOINT_IN and t == usb.util.ENDPOINT_TYPE_INTR:
                self.ep_int = ep
        if not (self.ep_out and self.ep_in):
            raise SystemExit("Bulk endpoints not found.")
        self.mps = self.ep_in.wMaxPacketSize

    def close(self):
        try:
            usb.util.release_interface(self.dev, self.intf.bInterfaceNumber)
        except Exception:
            pass

    def setup(self, windex):
        self.dev.ctrl_transfer(self.reqtype, 0, 0, windex, None, timeout=self.timeout)

    def read_bulk_exact(self, expected_len):
        buf = bytearray()
        dl = time.monotonic() + max(3.0, self.timeout / 1000.0 + expected_len / 50000.0)
        while len(buf) < expected_len and time.monotonic() < dl:
            rem = expected_len - len(buf)
            # Always request a multiple of wMaxPacketSize to avoid Linux xHCI EOVERFLOW
            req = ((rem + self.mps - 1) // self.mps) * self.mps
            chunk = self.ep_in.read(req, timeout=self.timeout).tobytes()
            if not chunk:
                break
            buf += chunk
            if len(chunk) < self.mps:
                break
        return bytes(buf)

    def xfer(self, cls, op, operands=b"", verbose=False):
        frame = build_frame(cls, op, operands)
        if verbose:
            print(f"TX cls=0x{cls:02x} op=0x{op:02x} ({len(frame)}B): {frame[:32].hex()}")
        self.setup(0)
        self.ep_out.write(frame, timeout=self.timeout)

        self.setup(1)
        tbuf = self.ep_in.read(self.mps, timeout=self.timeout).tobytes()
        if len(tbuf) != 1:
            raise RuntimeError(f"Expected 1-byte type header, got {len(tbuf)}B: {tbuf[:32].hex()}")
        rcls = tbuf[0]
        rlen = CLASS_LEN.get(rcls, 16)

        self.setup(1)
        rbuf = self.read_bulk_exact(rlen)
        csum_ok = (len(rbuf) >= 6 and rbuf[-1] == 0 and rbuf[-2] == (sum(rbuf[1:-2]) & 0xFF))
        if verbose:
            print(f"RX cls=0x{rcls:02x} len={len(rbuf)}/{rlen} csum_ok={csum_ok} op=0x{rbuf[3] if len(rbuf)>3 else 0:02x}")
        return rcls, rbuf, csum_ok


def _parse_ptp_deviceinfo(data):
    off = 0

    def u16():
        nonlocal off
        v = struct.unpack_from("<H", data, off)[0]
        off += 2
        return v

    def u32():
        nonlocal off
        v = struct.unpack_from("<I", data, off)[0]
        off += 4
        return v

    def ptp_str():
        nonlocal off
        n = data[off]
        off += 1
        if n == 0:
            return ""
        raw = data[off:off + n * 2]
        off += n * 2
        return raw.decode("utf-16le", errors="replace").rstrip("\x00")

    def u16_arr():
        nonlocal off
        cnt = u32()
        vals = list(struct.unpack_from(f"<{cnt}H", data, off))
        off += cnt * 2
        return vals

    return {
        "standard_version": u16(),
        "vendor_ext_id": u32(),
        "vendor_ext_ver": u16(),
        "vendor_ext_desc": ptp_str(),
        "functional_mode": u16(),
        "operations": u16_arr(),
        "events": u16_arr(),
        "properties": u16_arr(),
        "capture_formats": u16_arr(),
        "image_formats": u16_arr(),
        "manufacturer": ptp_str(),
        "model": ptp_str(),
        "device_version": ptp_str(),
        "serial_len": len(ptp_str()) if off < len(data) else 0,
    }


def run_ptp_list(timeout=3000):
    """Strictly read-only PTP/MTP DeviceInfo & SupportedOperations check (04DA:2382 etc.)."""
    dev = usb.core.find(idVendor=VID, idProduct=0x2382)
    if dev is None:
        dev = usb.core.find(
            idVendor=VID,
            custom_match=lambda d: any(i.bInterfaceClass == 6 for c in d for i in c),
        )
    if dev is None:
        raise SystemExit(
            "No Panasonic PTP/MTP device (04DA:2382 / class 0x06) found.\n"
            "  Switch camera to normal mode with USB Mode = PC(Tether), connect USB, and retry."
        )

    # Preserve active configuration (avoids USB reset / Errno 19 on S5M2)
    try:
        cfg = dev.get_active_configuration()
    except usb.core.USBError:
        dev.set_configuration()
        cfg = dev.get_active_configuration()

    intf = None
    for i in cfg:
        if i.bInterfaceClass == 6:
            intf = i
            break
    if intf is None:
        raise SystemExit(f"Found {dev.idVendor:04x}:{dev.idProduct:04x} but no Still Image (class 0x06) interface.")

    detached = False
    try:
        if dev.is_kernel_driver_active(intf.bInterfaceNumber):
            dev.detach_kernel_driver(intf.bInterfaceNumber)
            detached = True
    except (NotImplementedError, usb.core.USBError):
        pass

    try:
        usb.util.claim_interface(dev, intf.bInterfaceNumber)
    except usb.core.USBError as e:
        raise SystemExit(
            f"Could not claim PTP interface {intf.bInterfaceNumber} on {dev.idVendor:04x}:{dev.idProduct:04x}: {fmt_err(e)}\n"
            "  Hint (Linux): stop gvfsd-gphoto2 / gvfs-mtp first:\n"
            "    systemctl --user stop gvfs-gphoto2-volume-monitor gvfs-mtp-volume-monitor 2>/dev/null; pkill -f gvfsd-gphoto2"
        )

    ep_out = ep_in = ep_int = None
    for ep in intf:
        d = usb.util.endpoint_direction(ep.bEndpointAddress)
        t = usb.util.endpoint_type(ep.bmAttributes)
        if d == usb.util.ENDPOINT_OUT and t == usb.util.ENDPOINT_TYPE_BULK:
            ep_out = ep
        elif d == usb.util.ENDPOINT_IN and t == usb.util.ENDPOINT_TYPE_BULK:
            ep_in = ep
        elif d == usb.util.ENDPOINT_IN and t == usb.util.ENDPOINT_TYPE_INTR:
            ep_int = ep
    if not (ep_out and ep_in):
        usb.util.release_interface(dev, intf.bInterfaceNumber)
        raise SystemExit("PTP bulk endpoints not found.")

    mps = ep_in.wMaxPacketSize
    read_sz = max(16384, ((16384 + mps - 1) // mps) * mps)
    print(
        f"Connected PTP {dev.idVendor:04x}:{dev.idProduct:04x} ({dev.product or '?'}) "
        f"bcdUSB={dev.bcdUSB >> 8}.{dev.bcdUSB & 0xFF:02x} cfg={cfg.bConfigurationValue} "
        f"intf={intf.bInterfaceNumber} OUT=0x{ep_out.bEndpointAddress:02x} "
        f"IN=0x{ep_in.bEndpointAddress:02x}(mps={mps}) "
        f"INT={'0x%02x' % ep_int.bEndpointAddress if ep_int else 'none'}"
    )

    tid = 0

    def ptp_xfer(op, params=()):
        nonlocal tid
        tid += 1
        body = b"".join(struct.pack("<I", p & 0xFFFFFFFF) for p in params)
        hdr = struct.pack("<IHHI", 12 + len(body), 1, op, tid)
        ep_out.write(hdr + body, timeout=timeout)

        data_payload = bytearray()
        resp_code = None
        for _ in range(16):
            chunk = ep_in.read(read_sz, timeout=timeout).tobytes()
            if len(chunk) < 12:
                raise RuntimeError(f"Short PTP container ({len(chunk)}B): {chunk.hex()}")
            clen, ctype, ccode, ctid = struct.unpack_from("<IHHI", chunk, 0)
            buf = bytearray(chunk)
            while len(buf) < clen:
                rem = clen - len(buf)
                req = ((rem + mps - 1) // mps) * mps
                more = ep_in.read(max(read_sz, req), timeout=timeout).tobytes()
                if not more:
                    break
                buf += more
            if ctype == 2:  # DATA
                data_payload += buf[12:clen]
            elif ctype == 3:  # RESP
                resp_code = ccode
                break
        return resp_code, bytes(data_payload)

    opened_session = False
    try:
        # 1) Stateless GetDeviceInfo (ISO 15740 allows calling outside a session)
        di_pre = b""
        try:
            rc, di_pre = ptp_xfer(0x1001)
            print(f"GetDeviceInfo (no session): resp=0x{rc or 0:04x}, len={len(di_pre)}B")
        except Exception as e:
            print(f"GetDeviceInfo (no session) skipped: {fmt_err(e)}")

        # 2) OpenSession(1) -> GetDeviceInfo (some bodies expose extra ops in-session)
        rc_open, _ = ptp_xfer(0x1002, (1,))
        print(f"OpenSession(1): resp=0x{rc_open or 0:04x}")
        if rc_open == 0x2001:
            opened_session = True

        di_raw = di_pre
        if rc_open in (0x2001, 0x201E):
            rc2, di_in = ptp_xfer(0x1001)
            print(f"GetDeviceInfo (in session): resp=0x{rc2 or 0:04x}, len={len(di_in)}B")
            if rc2 == 0x2001 and len(di_in) >= len(di_raw):
                di_raw = di_in

        if not di_raw:
            print("No DeviceInfo payload returned.")
            return

        info = _parse_ptp_deviceinfo(di_raw)
        print("\n=== PTP / MTP DeviceInfo ===")
        print(f"  Manufacturer   : {info['manufacturer']}")
        print(f"  Model          : {info['model']}")
        print(f"  DeviceVersion  : {info['device_version']}")
        print(f"  SerialNumber   : <redacted, {info['serial_len']} chars>")
        print(f"  StandardVer    : {info['standard_version']}  FunctionalMode: 0x{info['functional_mode']:04x}")
        print(f"  VendorExt      : id=0x{info['vendor_ext_id']:08x} ver={info['vendor_ext_ver']} desc='{info['vendor_ext_desc']}'")

        def show_list(label, vals, vendor_min):
            v = [x for x in vals if x >= vendor_min]
            s = [x for x in vals if x < vendor_min]
            print(f"\n  {label} ({len(vals)} total, {len(v)} vendor >= 0x{vendor_min:04x}):")
            if v:
                print("    VENDOR   : " + " ".join(f"0x{x:04x}" for x in v))
            if s:
                print("    STANDARD : " + " ".join(f"0x{x:04x}" for x in s))

        show_list("OperationsSupported", info["operations"], 0x9000)
        show_list("EventsSupported", info["events"], 0xC000)
        show_list("DevicePropertiesSupported", info["properties"], 0xD000)
    finally:
        if opened_session:
            try:
                rc_close, _ = ptp_xfer(0x1003)
                print(f"\nCloseSession: resp=0x{rc_close or 0:04x}")
            except Exception as e:
                print(f"\nCloseSession warning: {fmt_err(e)}")
        try:
            usb.util.release_interface(dev, intf.bInterfaceNumber)
        except Exception:
            pass
        if detached:
            try:
                dev.attach_kernel_driver(intf.bInterfaceNumber)
            except Exception:
                pass


def main():
    ap = argparse.ArgumentParser(description="Read-only DC-S5M2 04DA:2370 / 04DA:2382 diagnostic")
    ap.add_argument("--ptp-list", action="store_true",
                    help="read-only PTP/MTP DeviceInfo & SupportedOperations check on 04DA:2382 (PC(Tether))")
    ap.add_argument("--op", type=lambda x: int(x, 0), default=0x35,
                    help="read-only class-8 op (allowed: 0x35, 0x38, 0x75, 0x9b)")
    ap.add_argument("--addr", type=lambda x: int(x, 0), default=0,
                    help="address for 0x9b (32-bit, or 64-bit with --addr64), or index for 0x35/0x38/0x75")
    ap.add_argument("--addr64", action="store_true",
                    help="pack --addr as 8-byte little-endian uint64 in op 0x9b (tx[4:12])")
    ap.add_argument("--sel", type=lambda x: int(x, 0), default=0x10,
                    help="selector byte for op 0x35 (default 0x10) or area for 0x38 (default 0x20)")
    ap.add_argument("--operands", help="explicit hex operands (overrides --addr/--sel)")
    ap.add_argument("--stress", type=int, default=0,
                    help="run N consecutive read-only commands to measure dispatcher longevity")
    ap.add_argument("--step", type=lambda x: int(x, 0), default=1,
                    help="increment for --addr during --stress (hex ok, e.g. 1, 2, 0x400)")
    ap.add_argument("--delay", type=float, default=None,
                    help="sleep (seconds) between commands (default: 0.001 for --dump75/--dump48, 0.0 otherwise)")
    ap.add_argument("--pace-every", type=int, default=None,
                    help="in --dump75/--dump48, sleep --pace-ms once every N transfers (0=off)")
    ap.add_argument("--pace-ms", type=float, default=5.0,
                    help="sleep duration in ms for --pace-every (default 5.0)")
    ap.add_argument("--retries", type=int, default=8,
                    help="max retry attempts per transfer in --dump75/--dump48/--peek75/--peek48 (default 8)")
    ap.add_argument("--scan-sel", action="store_true",
                    help="sweep selector/area byte 0x00..0xFF for op 0x35 or 0x38 at --addr")
    ap.add_argument("--block5c", nargs="+", metavar=("ADDR", "SIZE"),
                    help="single read-only 0x5c block read: ADDR [SIZE=1024]")
    ap.add_argument("--dump", nargs=3, metavar=("START", "LEN", "OUT"),
                    help="read-only 1 KiB 0x5c dump to OUT (START/LEN accept hex; resumable with --start)")
    ap.add_argument("--peek75", nargs="+", metavar=("VA", "LEN"),
                    help="read-only op 0x75 peek at EL1 DRAM VA (0x100000000+): VA [LEN=64]")
    ap.add_argument("--dump75", nargs=3, metavar=("VA_START", "LEN", "OUT"),
                    help="read-only op 0x75 dump from EL1 DRAM VA (0x100000000+) to OUT (resumable with --start)")
    ap.add_argument("--peek48", nargs="+", metavar=("VA", "LEN"),
                    help="read-only op 0x48 (mode=3, 64-bit VA, 4B/cmd) peek: VA [LEN=64]")
    ap.add_argument("--dump48", nargs=3, metavar=("VA_START", "LEN", "OUT"),
                    help="read-only op 0x48 (mode=3, 64-bit VA, 4B/cmd — 2x faster than 0x75) dump to OUT")
    ap.add_argument("--start", type=lambda x: int(x, 0), default=0,
                    help="byte offset into OUT to resume --dump / --dump75 / --dump48")
    ap.add_argument("--cfg", type=int, default=0, help="USB configuration value (0=keep active)")
    ap.add_argument("--timeout", type=int, default=0,
                    help="per-transfer timeout ms (default: 150 for --dump48/--peek48, 250 for --dump75/--peek75, 1500 otherwise)")
    a = ap.parse_args()

    if a.ptp_list:
        run_ptp_list(timeout=a.timeout if a.timeout > 0 else 3000)
        return

    if a.op not in ALLOWED_READ_OPS:
        raise SystemExit(f"Refusing op 0x{a.op:02x}: only read-only ops {[hex(x) for x in sorted(ALLOWED_READ_OPS)]} are allowed.")
    if a.op == 0x9B and a.addr == 0x40000000:
        raise SystemExit("Refusing 0x40000000 (known Lumix freeze address).")

    if a.timeout <= 0:
        if a.dump48 or a.peek48:
            a.timeout = 80
        elif a.dump75 or a.peek75:
            a.timeout = 150
        else:
            a.timeout = 1500
    if a.delay is None:
        a.delay = 0.001 if (a.dump75 or a.dump48) else 0.0
    if a.pace_every is None:
        a.pace_every = 0

    cam = S5IIReadOnly(cfg_val=a.cfg, timeout=a.timeout)
    print(f"Connected 04DA:2370 cfg={cam.cfg.bConfigurationValue} timeout={a.timeout}ms "
          f"OUT=0x{cam.ep_out.bEndpointAddress:02x} BULK-IN=0x{cam.ep_in.bEndpointAddress:02x} "
          f"INT-IN={'0x%02x' % cam.ep_int.bEndpointAddress if cam.ep_int else 'none'}")

    try:
        if a.block5c:
            addr = int(a.block5c[0], 0)
            size = int(a.block5c[1], 0) if len(a.block5c) > 1 else 1024
            if addr == 0x40000000 or (addr <= 0x40000000 < addr + size):
                raise SystemExit("Refusing 0x40000000 range.")
            ops = struct.pack("<QQ", addr, addr + size) if (a.addr64 or addr > 0xFFFFFFFF) else struct.pack("<II", addr, addr + size)
            t0 = time.monotonic()
            rcls, rbuf, ok = cam.xfer(0x01, 0x5C, ops, verbose=True)
            dt = (time.monotonic() - t0) * 1000
            payload = rbuf[4:-2] if len(rbuf) >= 6 else b""
            print(f"0x5c @0x{addr:x} req={size}B -> cls=0x{rcls:02x} reply={len(rbuf)}B payload={len(payload)}B csum_ok={ok} ({dt:.1f}ms)")
            hexdump(payload, base=addr, limit=256)
            return

        if a.dump:
            start = int(a.dump[0], 0)
            length = int(a.dump[1], 0)
            outfile = a.dump[2]
            if start <= 0x40000000 < start + length:
                raise SystemExit("Refusing dump range crossing 0x40000000.")
            use64 = a.addr64 or (start + length > 0xFFFFFFFF)
            mode = "r+b" if a.start > 0 else "wb"
            n = a.start
            blocks = 0
            t0 = time.monotonic()
            with open(outfile, mode) as fo:
                fo.seek(n)
                while n < length:
                    addr = start + n
                    ops = struct.pack("<QQ", addr, addr + 1024) if use64 else struct.pack("<II", addr, addr + 1024)
                    try:
                        rcls, rbuf, ok = cam.xfer(0x01, 0x5C, ops, verbose=False)
                        if not ok or len(rbuf) < 1030 or rbuf[3] != 0x05:
                            raise RuntimeError(f"bad 0x5c reply at 0x{addr:x}: cls=0x{rcls:02x} len={len(rbuf)} op=0x{rbuf[3] if len(rbuf)>3 else 0:02x} ok={ok}")
                        blk = rbuf[4:1028]
                    except Exception as e:
                        dt = time.monotonic() - t0
                        print(f"\nSTOPPED at offset 0x{n:x} (addr 0x{addr:x}) after {blocks} blocks ({dt:.2f}s): {fmt_err(e)}")
                        print(f"Resume with: sudo python3 s5ii_usb_check.py --dump 0x{start:x} 0x{length:x} {outfile} --start 0x{n:x}" + (" --addr64" if use64 else ""))
                        return
                    fo.write(blk)
                    fo.flush()
                    n += len(blk)
                    blocks += 1
                    if a.delay:
                        time.sleep(a.delay)
                    if blocks % 32 == 0 or n >= length:
                        dt = max(0.001, time.monotonic() - t0)
                        kbps = (blocks * 1024) / dt / 1024.0
                        sys.stderr.write(f"\r  dumped {n // 1024:,} / {length // 1024:,} KiB ({blocks} blks, {kbps:.1f} KiB/s)  ")
                        sys.stderr.flush()
            dt = max(0.001, time.monotonic() - t0)
            kbps = (blocks * 1024) / dt / 1024.0
            print(f"\nDONE: wrote {n:,} bytes to {outfile} ({blocks} blocks in {dt:.2f}s, {kbps:.1f} KiB/s)")
            return

        if a.peek75:
            va = int(a.peek75[0], 0)
            size = int(a.peek75[1], 0) if len(a.peek75) > 1 else 64
            if va < 0x100000000 or (va & 1):
                raise SystemExit("VA must be even and >= 0x100000000 (EL1 cached LPDDR4 base).")
            size = (size + 1) & ~1
            base_idx = (va - 0x100000000) // 2
            buf = bytearray()
            t0 = time.monotonic()
            for i in range(size // 2):
                w = None
                last_err = None
                for attempt in range(max(1, a.retries)):
                    try:
                        rcls, rbuf, ok = cam.xfer(0x08, 0x75, struct.pack("<I", base_idx + i), verbose=False)
                        if not ok or len(rbuf) < 6 or rbuf[3] != 0x36:
                            raise RuntimeError(f"bad 0x75 reply at VA 0x{va + i*2:x}: {rbuf.hex()}")
                        w = rbuf[4:6]
                        break
                    except Exception as e:
                        last_err = e
                        if getattr(e, "errno", None) == 19:
                            raise
                        try:
                            cam.ep_in.read(cam.mps, timeout=15)
                        except Exception:
                            pass
                        time.sleep(0.02 * (attempt + 1))
                if w is None:
                    raise last_err
                buf += w
            dt = (time.monotonic() - t0) * 1000
            print(f"0x75 peek @0x{va:09x} ({len(buf)}B in {dt:.1f}ms, idx=0x{base_idx:08x}):")
            hexdump(bytes(buf), base=va, limit=len(buf))
            return

        if a.dump75:
            va_start = int(a.dump75[0], 0)
            length = int(a.dump75[1], 0)
            outfile = a.dump75[2]
            if va_start < 0x100000000 or (va_start & 1) or (length & 1) or (a.start & 1):
                raise SystemExit("VA_START, LEN, and --start must be even, and VA_START >= 0x100000000.")
            mode = "r+b" if a.start > 0 else "wb"
            n = a.start
            words = 0
            retries_used = 0
            t0 = time.monotonic()
            # Pre-built reusable 16-byte class-8 frame for op 0x75
            tx = bytearray(16)
            tx[0] = 0x08
            tx[2] = 0xFF
            tx[3] = 0x75
            backoffs = (0.02, 0.05, 0.12, 0.25, 0.5, 1.0, 1.5, 2.0)
            ctrl = cam.dev.ctrl_transfer
            reqt = cam.reqtype
            ep_out_w = cam.ep_out.write
            ep_in_r = cam.ep_in.read
            mps = cam.mps
            tmo = cam.timeout
            chunk_buf = bytearray()

            with open(outfile, mode) as fo:
                fo.seek(n)
                while n < length:
                    va = va_start + n
                    idx = (va - 0x100000000) // 2
                    b0 = idx & 0xFF
                    b1 = (idx >> 8) & 0xFF
                    b2 = (idx >> 16) & 0xFF
                    b3 = (idx >> 24) & 0xFF
                    tx[4] = b0
                    tx[5] = b1
                    tx[6] = b2
                    tx[7] = b3
                    tx[14] = (0x74 + b0 + b1 + b2 + b3) & 0xFF

                    w = None
                    last_err = None
                    for attempt in range(max(1, a.retries)):
                        try:
                            ctrl(reqt, 0, 0, 0, None, timeout=tmo)
                            ep_out_w(tx, timeout=tmo)
                            ctrl(reqt, 0, 0, 1, None, timeout=tmo)
                            tbuf = ep_in_r(mps, timeout=tmo)
                            if len(tbuf) != 1 or tbuf[0] != 0x08:
                                raise RuntimeError(f"bad type byte len={len(tbuf)} v={bytes(tbuf[:8]).hex()}")
                            ctrl(reqt, 0, 0, 1, None, timeout=tmo)
                            rbuf = ep_in_r(mps, timeout=tmo)
                            if len(rbuf) != 16 or rbuf[3] != 0x36 or rbuf[15] != 0:
                                raise RuntimeError(f"bad 0x75 reply len={len(rbuf)} head={bytes(rbuf[:8]).hex()}")
                            if rbuf[14] != (sum(rbuf[1:14]) & 0xFF):
                                raise RuntimeError(f"bad checksum at VA 0x{va:x}")
                            w = bytes((rbuf[4], rbuf[5]))
                            if attempt > 0:
                                retries_used += 1
                            break
                        except Exception as e:
                            last_err = e
                            if getattr(e, "errno", None) == 19:
                                break
                            # Drain any stale pending reply packet before backing off
                            try:
                                ep_in_r(mps, timeout=15)
                            except Exception:
                                pass
                            time.sleep(backoffs[min(attempt, len(backoffs) - 1)])
                    if w is None:
                        if chunk_buf:
                            fo.write(chunk_buf)
                            fo.flush()
                            chunk_buf.clear()
                        dt = time.monotonic() - t0
                        print(f"\nSTOPPED at offset 0x{n:x} (VA 0x{va:x}) after {words} words ({dt:.2f}s, retries={retries_used}): {fmt_err(last_err)}")
                        print(f"Resume with: sudo python3 s5ii_usb_check.py --dump75 0x{va_start:x} 0x{length:x} {outfile} --start 0x{n:x}")
                        return
                    chunk_buf += w
                    n += 2
                    words += 1
                    if a.delay:
                        time.sleep(a.delay)
                    elif a.pace_every > 0 and (words % a.pace_every == 0):
                        time.sleep(a.pace_ms / 1000.0)
                    if words % 256 == 0 or n >= length:
                        fo.write(chunk_buf)
                        fo.flush()
                        chunk_buf.clear()
                        dt = max(0.001, time.monotonic() - t0)
                        bps = (words * 2) / dt
                        eta = (length - n) / max(1.0, bps)
                        sys.stderr.write(f"\r  dumped {n:,} / {length:,} B ({words} words, {bps:.0f} B/s, retries={retries_used}, ETA {eta:.0f}s)  ")
                        sys.stderr.flush()
            dt = max(0.001, time.monotonic() - t0)
            print(f"\nDONE: wrote {n:,} bytes to {outfile} ({words} words in {dt:.2f}s, {(words*2)/dt:.0f} B/s, retries={retries_used})")
            return

        if a.peek48:
            va = int(a.peek48[0], 0)
            size = int(a.peek48[1], 0) if len(a.peek48) > 1 else 64
            if (va & 3) != 0:
                raise SystemExit("VA must be 4-byte aligned for --peek48.")
            size = (size + 3) & ~3
            for cur in range(va, va + size, 4):
                if (cur >> 31) & 1:
                    raise SystemExit(f"Refusing VA 0x{cur:x}: op 0x48 sign-extends bit 31 (use --peek75 for bit-31-set addresses).")
            buf = bytearray()
            t0 = time.monotonic()
            for off in range(0, size, 4):
                cur = va + off
                # Strictly READ-ONLY: tx[4]=0x00 (read), tx[5]=0x03 (64-bit VA, 32-bit ldr)
                ops = bytes((0x00, 0x03)) + struct.pack("<Q", cur)
                dw = None
                last_err = None
                for attempt in range(max(1, a.retries)):
                    try:
                        rcls, rbuf, ok = cam.xfer(0x08, 0x48, ops, verbose=False)
                        if not ok or len(rbuf) < 9 or rbuf[3] != 0x49 or rbuf[4] != 0x03:
                            raise RuntimeError(f"bad 0x48 reply at VA 0x{cur:x}: {rbuf.hex()}")
                        dw = rbuf[5:9]
                        break
                    except Exception as e:
                        last_err = e
                        if getattr(e, "errno", None) == 19:
                            raise
                        try:
                            cam.ep_in.read(cam.mps, timeout=15)
                        except Exception:
                            pass
                        time.sleep(0.02 * (attempt + 1))
                if dw is None:
                    raise last_err
                buf += dw
            dt = (time.monotonic() - t0) * 1000
            print(f"0x48 peek @0x{va:09x} ({len(buf)}B in {dt:.1f}ms):")
            hexdump(bytes(buf), base=va, limit=len(buf))
            return

        if a.dump48:
            va_start = int(a.dump48[0], 0)
            length = int(a.dump48[1], 0)
            outfile = a.dump48[2]
            if (va_start & 3) or (length & 3) or (a.start & 3):
                raise SystemExit("VA_START, LEN, and --start must be 4-byte aligned for --dump48.")
            if ((va_start >> 31) & 1) or (((va_start + max(0, length - 4)) >> 31) & 1):
                raise SystemExit("Refusing range with bit 31 set: op 0x48 sign-extends bit 31 (use --dump75 instead).")
            mode = "r+b" if a.start > 0 else "wb"
            n = a.start
            dwords = 0
            retries_used = 0
            t0 = time.monotonic()
            # Pre-built reusable 16-byte class-8 frame for strictly READ-ONLY op 0x48 (rw=0, mode=3)
            tx = bytearray(16)
            tx[0] = 0x08
            tx[2] = 0xFF
            tx[3] = 0x48
            tx[4] = 0x00  # HARDCODED READ-ONLY
            tx[5] = 0x03  # 64-bit VA, 32-bit ldr (4 bytes/cmd)
            backoffs = (0.015, 0.04, 0.1, 0.25, 0.5, 1.0, 1.5, 2.0)
            ctrl = cam.dev.ctrl_transfer
            reqt = cam.reqtype
            ep_out_w = cam.ep_out.write
            ep_in_r = cam.ep_in.read
            mps = cam.mps
            tmo = cam.timeout
            chunk_buf = bytearray()

            with open(outfile, mode) as fo:
                fo.seek(n)
                while n < length:
                    va = va_start + n
                    if (va >> 31) & 1:
                        raise SystemExit(f"Stopped before bit-31-set VA 0x{va:x}.")
                    struct.pack_into("<Q", tx, 6, va)
                    tx[14] = (0x4A + tx[6] + tx[7] + tx[8] + tx[9] + tx[10] + tx[11] + tx[12] + tx[13]) & 0xFF

                    dw = None
                    last_err = None
                    for attempt in range(max(1, a.retries)):
                        try:
                            ctrl(reqt, 0, 0, 0, None, timeout=tmo)
                            ep_out_w(tx, timeout=tmo)
                            ctrl(reqt, 0, 0, 1, None, timeout=tmo)
                            tbuf = ep_in_r(mps, timeout=tmo)
                            if len(tbuf) != 1 or tbuf[0] != 0x08:
                                raise RuntimeError(f"bad type byte len={len(tbuf)} v={bytes(tbuf[:8]).hex()}")
                            ctrl(reqt, 0, 0, 1, None, timeout=tmo)
                            rbuf = ep_in_r(mps, timeout=tmo)
                            if len(rbuf) != 16 or rbuf[3] != 0x49 or rbuf[4] != 0x03 or rbuf[15] != 0:
                                raise RuntimeError(f"bad 0x48 reply len={len(rbuf)} head={bytes(rbuf[:9]).hex()}")
                            if rbuf[14] != (sum(rbuf[1:14]) & 0xFF):
                                raise RuntimeError(f"bad checksum at VA 0x{va:x}")
                            dw = bytes(rbuf[5:9])
                            if attempt > 0:
                                retries_used += 1
                            break
                        except Exception as e:
                            last_err = e
                            if getattr(e, "errno", None) == 19:
                                break
                            try:
                                ep_in_r(mps, timeout=15)
                            except Exception:
                                pass
                            time.sleep(backoffs[min(attempt, len(backoffs) - 1)])
                    if dw is None:
                        if chunk_buf:
                            fo.write(chunk_buf)
                            fo.flush()
                            chunk_buf.clear()
                        dt = time.monotonic() - t0
                        print(f"\nSTOPPED at offset 0x{n:x} (VA 0x{va:x}) after {dwords} dwords ({dt:.2f}s, retries={retries_used}): {fmt_err(last_err)}")
                        print(f"Resume with: sudo python3 s5ii_usb_check.py --dump48 0x{va_start:x} 0x{length:x} {outfile} --start 0x{n:x}")
                        return
                    chunk_buf += dw
                    n += 4
                    dwords += 1
                    if a.delay:
                        time.sleep(a.delay)
                    elif a.pace_every > 0 and (dwords % a.pace_every == 0):
                        time.sleep(a.pace_ms / 1000.0)
                    if dwords % 128 == 0 or n >= length:
                        fo.write(chunk_buf)
                        fo.flush()
                        chunk_buf.clear()
                        dt = max(0.001, time.monotonic() - t0)
                        bps = (dwords * 4) / dt
                        eta = (length - n) / max(1.0, bps)
                        sys.stderr.write(f"\r  dumped {n:,} / {length:,} B ({dwords} dwords, {bps:.0f} B/s, retries={retries_used}, ETA {eta:.0f}s)  ")
                        sys.stderr.flush()
            dt = max(0.001, time.monotonic() - t0)
            print(f"\nDONE: wrote {n:,} bytes to {outfile} ({dwords} dwords in {dt:.2f}s, {(dwords*4)/dt:.0f} B/s, retries={retries_used})")
            return

        def make_ops(cur_addr, cur_sel=None):
            s = a.sel if cur_sel is None else cur_sel
            if a.operands is not None:
                return bytes.fromhex(a.operands)
            if a.op == 0x9B:
                if a.addr64 or cur_addr > 0xFFFFFFFF:
                    return struct.pack("<Q", cur_addr & 0xFFFFFFFFFFFFFFFF)
                return struct.pack("<I", cur_addr & 0xFFFFFFFF)
            if a.op == 0x75:
                return struct.pack("<I", cur_addr & 0xFFFFFFFF)
            if a.op == 0x35:
                return struct.pack("<H", cur_addr & 0xFFFF) + bytes([s & 0xFF])
            if a.op == 0x38:
                area = (s if s != 0x10 else 0x20) if cur_sel is None else s
                return bytes([area & 0xFF]) + struct.pack("<H", cur_addr & 0xFFFF)
            return b""

        if a.scan_sel:
            if a.op not in (0x35, 0x38):
                raise SystemExit("--scan-sel is only for --op 0x35 or --op 0x38")
            hits = []
            t0 = time.monotonic()
            for s in range(256):
                try:
                    rcls, rbuf, csum_ok = cam.xfer(0x08, a.op, make_ops(a.addr, cur_sel=s), verbose=False)
                    val = int.from_bytes(rbuf[4:6], "little") if len(rbuf) >= 6 else 0
                    rop = rbuf[3] if len(rbuf) > 3 else 0
                    if val != 0 or rop != 0x36 or not csum_ok:
                        hits.append((s, rop, val, csum_ok, rbuf[4:14].hex()))
                except Exception as e:
                    print(f"STOPPED at sel=0x{s:02x}: {fmt_err(e)}")
                    break
            dt = time.monotonic() - t0
            print(f"Scanned 256 selectors for op 0x{a.op:02x} addr=0x{a.addr:x} in {dt:.2f}s -> {len(hits)} interesting:")
            for s, rop, val, ok, rest in hits[:64]:
                print(f"  sel=0x{s:02x}  rop=0x{rop:02x}  val=0x{val:04x}  csum={ok}  data={rest}")
            if len(hits) > 64:
                print(f"  ... ({len(hits) - 64} more)")
            return

        if a.stress > 0:
            ok_cnt = 0
            interesting = []
            t0 = time.monotonic()
            for i in range(a.stress):
                cur = a.addr + i * a.step
                if a.op == 0x9B and cur == 0x40000000:
                    print("Stopping before 0x40000000.")
                    break
                try:
                    rcls, rbuf, csum_ok = cam.xfer(0x08, a.op, make_ops(cur), verbose=False)
                    if not csum_ok:
                        raise RuntimeError(f"bad checksum: {rbuf.hex()}")
                    val = int.from_bytes(rbuf[4:6], "little") if len(rbuf) >= 6 else 0
                    if val not in (0x0000, 0xFFFF) and len(interesting) < 32:
                        interesting.append((cur, val, rbuf[3]))
                    ok_cnt += 1
                    if ok_cnt % 50 == 0 or ok_cnt == a.stress:
                        rate = ok_cnt / max(0.001, time.monotonic() - t0)
                        print(f"  progress: {ok_cnt}/{a.stress} ok ({rate:.1f} cmd/s) last=[0x{cur:08x}]->0x{val:04x} (rop=0x{rbuf[3]:02x})")
                    if a.delay:
                        time.sleep(a.delay)
                except Exception as e:
                    dt = time.monotonic() - t0
                    print(f"FAILED after {ok_cnt} good reads ({dt:.2f}s) at 0x{cur:08x}: {fmt_err(e)}")
                    break
            dt = time.monotonic() - t0
            print(f"SUMMARY: {ok_cnt}/{a.stress} reads OK in {dt:.2f}s ({ok_cnt/max(0.001,dt):.1f} cmd/s)")
            if interesting:
                print("Sample values (excluding 0x0000 / 0xFFFF):")
                raw_bytes = bytearray()
                for cur, val, rop in interesting:
                    b0, b1 = val & 0xFF, (val >> 8) & 0xFF
                    c0 = chr(b0) if 32 <= b0 < 127 else "."
                    c1 = chr(b1) if 32 <= b1 < 127 else "."
                    raw_bytes += bytes([b0, b1])
                    print(f"  [0x{cur:08x}] -> 0x{val:04x}  bytes={b0:02x} {b1:02x}  ascii='{c0}{c1}' (rop=0x{rop:02x})")
            else:
                print("All returned values were 0x0000 or 0xFFFF.")
            return

        # Single command
        t0 = time.monotonic()
        rcls, rbuf, csum_ok = cam.xfer(0x08, a.op, make_ops(a.addr), verbose=True)
        dt = (time.monotonic() - t0) * 1000
        print(f"Frame ({len(rbuf)}B, {dt:.1f}ms): {rbuf.hex()}")
        if len(rbuf) >= 6:
            print(f"  reply op=0x{rbuf[3]:02x}  data[4:6]={rbuf[4:6].hex()} (LE 0x{int.from_bytes(rbuf[4:6], 'little'):04x})  csum_ok={csum_ok}")
    finally:
        cam.close()


if __name__ == "__main__":
    main()

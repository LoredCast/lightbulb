#!/usr/bin/env python3
"""
s5ii_poke76.py - gated 16-bit write probe for the S5 II service dispatcher.

Static analysis of FW 3.7 shows that opcode 0x76 writes a request-supplied
16-bit value to:

    PA = 0x4_0000_0000 + 2 * index

using the uncached LPDDR4 alias.  The same index convention is used by the
read-only opcode 0x75.

This tool intentionally does not implement flash, EEPROM, firmware update, or
instruction-cache maintenance.  Every write requires --execute, and arbitrary
writes additionally require --confirm-index.

Start with --same-value-va, which writes the value already present and verifies
it through the independent opcode 0x75 read path.
"""
import argparse
import struct
import sys

from s5ii_usb_check import S5IIReadOnly, fmt_err

OP_READ16 = 0x75
OP_WRITE16 = 0x76
CACHE_BASE = 0x1_0000_0000
UNCACHED_BASE = 0x4_0000_0000


def index_from_va(va):
    if va < CACHE_BASE or (va & 1):
        raise ValueError("VA must be even and >= 0x1_0000_0000")
    return (va - CACHE_BASE) // 2


def va_from_index(index):
    return CACHE_BASE + index * 2


def physical_from_index(index):
    return UNCACHED_BASE + index * 2


def read16(cam, index):
    rcls, rbuf, ok = cam.xfer(0x08, OP_READ16, struct.pack("<I", index))
    if not ok or len(rbuf) < 6 or rbuf[3] != 0x36:
        raise RuntimeError(f"bad 0x75 reply: {rbuf.hex()}")
    return int.from_bytes(rbuf[4:6], "little"), rbuf


def write16(cam, index, value):
    value &= 0xFFFF
    rcls, rbuf, ok = cam.xfer(0x08, OP_WRITE16, struct.pack("<IH", index, value))
    if not ok or len(rbuf) < 6:
        raise RuntimeError(f"bad 0x76 reply: {rbuf.hex()}")
    # Static analysis shows the write handler builds an op-0x01 acknowledgement.
    if rbuf[3] != 0x01:
        raise RuntimeError(
            f"unexpected 0x76 reply op=0x{rbuf[3]:02x}: {rbuf.hex()}"
        )
    return rbuf


def read32_cached(cam, va):
    """Read 4 bytes through the cached VA path using opcode 0x48 mode 3."""
    if va & 3:
        raise ValueError("op 0x48 probe VA must be 4-byte aligned")
    if (va >> 31) & 1:
        raise ValueError("op 0x48 probe VA has bit 31 set")
    ops = bytes((0x00, 0x03)) + struct.pack("<Q", va)
    rcls, rbuf, ok = cam.xfer(0x08, 0x48, ops)
    if not ok or len(rbuf) < 9 or rbuf[3] != 0x49 or rbuf[4] != 0x03:
        raise RuntimeError(f"bad 0x48 reply at VA 0x{va:x}: {rbuf.hex()}")
    return int.from_bytes(rbuf[5:9], "little")


def main():
    ap = argparse.ArgumentParser(
        description="Gated op 0x76 16-bit service-mode write probe"
    )
    mode = ap.add_mutually_exclusive_group(required=True)
    mode.add_argument(
        "--same-value-va",
        type=lambda x: int(x, 0),
        metavar="VA",
        help="read the existing 16-bit value, write it back unchanged, and verify",
    )
    mode.add_argument(
        "--read-index",
        type=lambda x: int(x, 0),
        metavar="INDEX",
        help="read a 16-bit value through op 0x75",
    )
    mode.add_argument(
        "--write-index",
        nargs=2,
        metavar=("INDEX", "VALUE"),
        help="write VALUE to INDEX through op 0x76 (requires --execute and --confirm-index)",
    )
    mode.add_argument(
        "--cache-probe-index",
        type=lambda x: int(x, 0),
        metavar="INDEX",
        help="test physical-write visibility through the cached 0x48 path",
    )
    ap.add_argument(
        "--confirm-index",
        type=lambda x: int(x, 0),
        help="must exactly match the normalized write index",
    )
    ap.add_argument(
        "--warm-reads",
        type=int,
        default=256,
        help="cached reads before a cache probe (default 256)",
    )
    ap.add_argument(
        "--execute",
        action="store_true",
        help="actually issue op 0x76; without this flag, writes are dry-run only",
    )
    ap.add_argument("--cfg", type=int, default=0)
    ap.add_argument("--timeout", type=int, default=1500)

    a = ap.parse_args()

    try:
        if a.same_value_va is not None:
            index = index_from_va(a.same_value_va)
        elif a.read_index is not None:
            index = a.read_index
        elif a.cache_probe_index is not None:
            index = a.cache_probe_index
        else:
            index = int(a.write_index[0], 0)
        if index < 0 or index > 0xFFFFFFFF:
            raise ValueError("index must fit in uint32")
    except ValueError as e:
        raise SystemExit(str(e))

    va = va_from_index(index)
    pa = physical_from_index(index)
    print(
        f"idx=0x{index:08x} VA=0x{va:09x} PA=0x{pa:011x}",
        file=sys.stderr,
    )

    cam = S5IIReadOnly(cfg_val=a.cfg, timeout=a.timeout)
    print(
        f"Connected 04DA:2370 cfg={cam.cfg.bConfigurationValue} "
        f"OUT=0x{cam.ep_out.bEndpointAddress:02x} "
        f"BULK-IN=0x{cam.ep_in.bEndpointAddress:02x}",
        file=sys.stderr,
    )

    try:
        if a.read_index is not None:
            value, _ = read16(cam, index)
            print(f"[0x{va:09x}] = 0x{value:04x} (PA 0x{pa:011x})")
            return

        if a.cache_probe_index is not None:
            if index & 1:
                raise SystemExit("cache probe index must be even")
            if a.confirm_index != index:
                raise SystemExit(
                    f"Refusing: --confirm-index 0x{a.confirm_index or 0:x} "
                    f"does not equal probe index 0x{index:x}"
                )
            old, _ = read16(cam, index)
            print(f"physical before: 0x{old:04x}")
            if not a.execute:
                print(
                    "DRY RUN: add --execute to warm the cached path, toggle "
                    "the scratch value, and restore it"
                )
                return
            cached = read32_cached(cam, va) & 0xFFFF
            for _ in range(max(1, a.warm_reads)):
                cached = read32_cached(cam, va) & 0xFFFF
            print(f"cached after warm-up: 0x{cached:04x}")
            new = old ^ 0x5A5A
            print(f"test value: 0x{new:04x}")
            wrote = False
            try:
                # Mark the intent first: if the write reaches the camera but
                # reply handling fails, the finally block must still attempt
                # restoration.
                wrote = True
                ack = write16(cam, index, new)
                print(f"0x76 ack: {ack.hex()}")
                observed = [
                    read32_cached(cam, va) & 0xFFFF for _ in range(8)
                ]
                print(
                    "cached after write: "
                    + " ".join(f"0x{x:04x}" for x in observed)
                )
                stale = sum(x == old for x in observed)
                fresh = sum(x == new for x in observed)
                print(f"matches old={stale}, new={fresh}")
            finally:
                if wrote:
                    ack = write16(cam, index, old)
                    print(f"restore ack: {ack.hex()}")
                    restored, _ = read16(cam, index)
                    print(f"physical after restore: 0x{restored:04x}")
                    if restored != old:
                        print(
                            f"ERROR: restoration failed: expected 0x{old:04x}",
                            file=sys.stderr,
                        )
            return

        if a.same_value_va is not None:
            before, _ = read16(cam, index)
            print(f"before: 0x{before:04x}")
            if not a.execute:
                print("DRY RUN: add --execute to write the same value back")
                return
            ack = write16(cam, index, before)
            print(f"0x76 ack: {ack.hex()}")
            after, _ = read16(cam, index)
            print(f"after:  0x{after:04x}")
            if after != before:
                raise SystemExit(
                    f"FAIL: value changed from 0x{before:04x} to 0x{after:04x}"
                )
            print("PASS: same-value write and independent read-back match")
            return

        raw_index, raw_value = a.write_index
        index = int(raw_index, 0)
        value = int(raw_value, 0)
        if not 0 <= value <= 0xFFFF:
            raise SystemExit("VALUE must fit in uint16")
        if a.confirm_index != index:
            raise SystemExit(
                f"Refusing: --confirm-index 0x{a.confirm_index or 0:x} "
                f"does not equal write index 0x{index:x}"
            )
        before, _ = read16(cam, index)
        print(f"before: 0x{before:04x}")
        if not a.execute:
            print(
                f"DRY RUN: add --execute to write 0x{value:04x} "
                f"to idx 0x{index:08x}"
            )
            return
        ack = write16(cam, index, value)
        print(f"0x76 ack: {ack.hex()}")
        after, _ = read16(cam, index)
        print(f"after:  0x{after:04x}")
        if after != value:
            raise SystemExit(
                f"FAIL: requested 0x{value:04x}, read back 0x{after:04x}"
            )
        print("PASS: write and independent read-back match")
    except Exception as e:
        raise SystemExit(f"FAILED: {fmt_err(e)}")
    finally:
        cam.close()


if __name__ == "__main__":
    main()

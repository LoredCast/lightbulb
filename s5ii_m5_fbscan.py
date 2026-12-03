#!/usr/bin/env python3
"""Cave-only framebuffer-change scanner for the S5 II M5 runtime.

The payload hashes up to 48 blocks twice with a ~50 ms gap and reports which
blocks changed. It is intended to locate the active LCD live-view framebuffer
without writing to the framebuffer itself.

Cave layout (uncached alias 0x4_1FCF0000):
  0x0000..0x01AF  payload (must fit below 0x01B0)
  0x01B0          u64 scan start VA
  0x01B8          u64 block size (multiple of 16)
  0x01C0          u32 block count (1..48)
  0x01C4          u32 flags (bit 0 = restore-only)
  0x01D0          saved handler x0
  0x01D8          saved handler x30
  0x0200..0x02BF  48 x u32 pass-1 hashes
  0x02C0          u64 changed-block bitmap
  0x02C8          u32 changed-block count
  0x02CC          u32 success marker 0xC0DE5A5A

Safety:
  * Only the existing cave is written.
  * The handler branch is left in place between scans for cache coherence.
  * Run --restore at the end to put 0xAA0003E4 back and flush the I-cache.
  * No flash, EEPROM, calibration, or framebuffer writes.

Typical use:
  python3 s5ii_m5_fbscan.py --execute --start 0x4_17D34800 --block 0x400000 --count 17
  python3 s5ii_m5_fbscan.py --restore
"""

from __future__ import annotations

import argparse
import json
import struct
import sys
import time
from pathlib import Path

from s5ii_poke76 import index_from_va, write16
from s5ii_usb_check import CLASS_LEN, S5IIReadOnly, build_frame, fmt_err

PAYLOAD_VA = 0x1_1FCF0000
PAYLOAD_LIMIT = 0x1B0
PARAM_VA = 0x1_1FCF01B0
FLAGS_VA = 0x1_1FCF01C4
SAVE_VA = 0x1_1FCF01D0
TABLE_VA = 0x1_1FCF0200
TABLE_UNCACHED = 0x4_1FCF0200
RESULT_BITMAP_VA = 0x4_1FCF02C0
RESULT_COUNT_VA = 0x4_1FCF02C8
RESULT_MARKER_VA = 0x4_1FCF02CC
HANDLER_VA = 0x1_1FCF02D0
HANDLER_UNCACHED = 0x4_1FCF02D0
HANDLER_ORIG = 0xAA0003E4
BRANCH_WORD = 0x17FFFF4C
TRIGGER_OP = 0x66
TRIGGER_OPERAND = b"\x01"
SUCCESS = 0xC0DE5A5A
CAVE_CLEAR_LEN = 0x2D0
# movz w12,#0xFF4C ; movk w12,#0x17FF,lsl#16 -> 0x17FFFF4C
BRANCH_PATCH_SEQ = bytes.fromhex("8ce99f52ecffa272")


def read_bytes75(cam: S5IIReadOnly, va: int, length: int) -> bytes:
    """Stable physical read via op 0x75 (2 bytes/request), cached 0x1_ alias only."""
    if 0x4_00000000 <= va < 0x5_00000000:
        va -= 0x3_00000000
    if not (0x1_00000000 <= va < 0x2_00000000):
        raise ValueError(f"0x75 read needs the 0x1_/0x4_ DRAM alias, got 0x{va:x}")
    base_idx = (va - 0x1_00000000) // 2
    out = bytearray()
    for i in range((length + 1) // 2):
        last: Exception | None = None
        for attempt in range(5):
            try:
                rcls, rbuf, ok = cam.xfer(0x08, 0x75, struct.pack("<I", base_idx + i), verbose=False)
                if not ok or len(rbuf) < 6 or rbuf[3] != 0x36:
                    raise RuntimeError(f"bad 0x75 reply at 0x{va + i * 2:x}: {rbuf.hex()}")
                out += rbuf[4:6]
                last = None
                break
            except Exception as exc:  # noqa: BLE001 - transient USB timeout
                last = exc
                try:
                    cam.ep_in.read(cam.mps, timeout=15)
                except Exception:
                    pass
                time.sleep(0.02 * (attempt + 1))
        if last is not None:
            raise last
    return bytes(out[:length])


def read32_75(cam: S5IIReadOnly, va: int) -> int:
    return int.from_bytes(read_bytes75(cam, va, 4), "little")


def read32(cam: S5IIReadOnly, va: int) -> int:
    ops = bytes((0x00, 0x03)) + struct.pack("<Q", va)
    last: Exception | None = None
    for attempt in range(5):
        try:
            rcls, rbuf, ok = cam.xfer(0x08, 0x48, ops)
            if not ok or len(rbuf) < 9 or rbuf[3] != 0x49 or rbuf[4] != 0x03:
                raise RuntimeError(f"bad 0x48 reply at 0x{va:x}: {rbuf.hex()}")
            return int.from_bytes(rbuf[5:9], "little")
        except Exception as exc:  # noqa: BLE001 - transient USB timeout
            last = exc
            try:
                cam.ep_in.read(cam.mps, timeout=15)
            except Exception:
                pass
            time.sleep(0.02 * (attempt + 1))
    assert last is not None
    raise last


def read_block(cam: S5IIReadOnly, va: int, length: int) -> bytes:
    out = bytearray()
    for off in range(0, length, 4):
        out += read32(cam, va + off).to_bytes(4, "little")
        time.sleep(0.002)
    return bytes(out)


def read64(cam: S5IIReadOnly, va: int) -> int:
    return int.from_bytes(read_block(cam, va, 8), "little")


def write_block(cam: S5IIReadOnly, va: int, data: bytes) -> None:
    if len(data) & 1:
        raise ValueError("data length must be even")
    base = index_from_va(va)
    for off in range(0, len(data), 2):
        value = int.from_bytes(data[off:off + 2], "little")
        index = base + off // 2
        last: Exception | None = None
        for attempt in range(4):
            try:
                write16(cam, index, value)
                last = None
                break
            except Exception as exc:  # noqa: BLE001 - transient USB timeout
                last = exc
                try:
                    cam.ep_in.read(cam.mps, timeout=15)
                except Exception:
                    pass
                time.sleep(0.05 * (attempt + 1))
        if last is not None:
            raise last
        time.sleep(0.002)


def read_one_frame(cam: S5IIReadOnly, timeout: int) -> tuple[int, bytes]:
    cam.setup(1)
    tbuf = cam.ep_in.read(cam.mps, timeout=timeout).tobytes()
    if len(tbuf) != 1:
        raise RuntimeError(f"expected 1-byte class header, got {tbuf.hex()}")
    rcls = tbuf[0]
    rlen = CLASS_LEN.get(rcls, 16)
    cam.setup(1)
    body = cam.read_bulk_exact(rlen)
    return rcls, body


def trigger(cam: S5IIReadOnly) -> tuple[int | None, bytes]:
    frame = build_frame(0x08, TRIGGER_OP, TRIGGER_OPERAND)
    print(f"trigger TX    : {frame.hex()}")
    cam.setup(0)
    cam.ep_out.write(frame, timeout=cam.timeout)
    try:
        rcls, body = read_one_frame(cam, cam.timeout)
        print(f"trigger RX    : cls=0x{rcls:02x} len={len(body)} op=0x{body[3]:02x} head={body[:32].hex()}")
    except Exception as exc:  # noqa: BLE001 - expected if the handler is slow
        print(f"trigger RX failed: {fmt_err(exc)}")
        return None, b""
    return rcls, body


def write_params(cam: S5IIReadOnly, start: int, block: int, count: int, flags: int) -> None:
    if start & 0xF:
        raise SystemExit("start must be 16-byte aligned")
    if block < 16 or block & 0xF:
        raise SystemExit("block size must be a multiple of 16 and >= 16")
    if not 1 <= count <= 48:
        raise SystemExit("count must be 1..48")
    data = struct.pack("<QQII", start, block, count, flags)
    write_block(cam, PARAM_VA, data)
    back = read_block(cam, PARAM_VA, len(data))
    if back != data:
        raise SystemExit(f"param readback mismatch: {back.hex()}")


def install_payload(cam: S5IIReadOnly, payload: bytes) -> None:
    if len(payload) > PAYLOAD_LIMIT:
        raise SystemExit(f"payload too large: {len(payload)} (max {PAYLOAD_LIMIT})")
    if len(payload) & 1:
        raise SystemExit("payload length must be even")
    if BRANCH_PATCH_SEQ not in payload:
        raise SystemExit("payload is missing the verified 0x17FFFF4C branch patch")
    current_payload = read_block(cam, PAYLOAD_VA, len(payload))
    current_handler = read32(cam, HANDLER_VA)
    current_handler_unc = read32(cam, HANDLER_UNCACHED)
    print(f"cave          : 0x{PAYLOAD_VA:x} ({len(payload)}B)")
    print(f"handler       : 0x{current_handler:08x} (uncached 0x{current_handler_unc:08x})")
    if current_payload == payload:
        print("payload       : already installed")
        return
    if any(current_payload):
        raise SystemExit("refusing: cave is not zero-filled and does not match this payload")
    if current_handler != HANDLER_ORIG or current_handler_unc != HANDLER_ORIG:
        raise SystemExit(
            f"refusing: handler is not original 0x{HANDLER_ORIG:08x}"
        )
    print("writing payload...")
    write_block(cam, PAYLOAD_VA, payload)
    back = read_block(cam, PAYLOAD_VA, len(payload))
    if back != payload:
        raise SystemExit("payload readback mismatch")
    print("payload       : installed and verified")


def arm_branch(cam: S5IIReadOnly) -> None:
    handler = read32_75(cam, HANDLER_VA)
    if handler == BRANCH_WORD:
        print("handler branch: already armed")
        return
    if handler != HANDLER_ORIG:
        raise SystemExit(f"refusing to arm: handler is 0x{handler:08x}")
    print("arming handler branch...")
    write_block(cam, HANDLER_VA, BRANCH_WORD.to_bytes(4, "little"))
    back = read32_75(cam, HANDLER_VA)
    if back != BRANCH_WORD:
        raise SystemExit("branch readback mismatch")
    print("handler branch: armed")


def decode_bitmap(bitmap: int, start: int, block: int, count: int) -> list[int]:
    return [i for i in range(count) if (bitmap >> i) & 1]


def do_scan(cam: S5IIReadOnly, start: int, block: int, count: int) -> dict:
    write_params(cam, start, block, count, 0)
    arm_branch(cam)
    trigger(cam)
    # The marker is written at the end of the payload. Give the payload a
    # moment to finish even if the trigger reply was delayed or lost.
    deadline = time.time() + 8.0
    marker = 0
    while time.time() < deadline:
        marker = read32(cam, RESULT_MARKER_VA)
        if marker == SUCCESS:
            break
        time.sleep(0.05)
    bitmap = read64(cam, RESULT_BITMAP_VA)
    changed_count = read32(cam, RESULT_COUNT_VA)
    handler = read32(cam, HANDLER_UNCACHED)
    hash_bytes = read_block(cam, TABLE_UNCACHED, 48 * 4)
    hashes = list(struct.unpack("<48I", hash_bytes))
    changed = decode_bitmap(bitmap, start, block, count)
    result = {
        "start": start,
        "block": block,
        "count": count,
        "marker": marker,
        "bitmap": bitmap,
        "changed_count": changed_count,
        "changed_indices": changed,
        "changed_addresses": [start + i * block for i in changed],
        "handler": handler,
        "hashes": hashes,
    }
    return result


def print_result(result: dict) -> None:
    print(f"scan          : start=0x{result['start']:x} block=0x{result['block']:x} count={result['count']}")
    print(f"marker        : 0x{result['marker']:08x} (expected 0x{SUCCESS:08x})")
    print(f"bitmap        : 0x{result['bitmap']:016x}")
    print(f"changed blocks: {result['changed_count']} / {result['count']}")
    for i, addr in zip(result["changed_indices"], result["changed_addresses"]):
        print(f"  block {i:2d}  VA 0x{addr:09x}  (+0x{i * result['block']:x})")
    print(f"handler after : 0x{result['handler']:08x} (branch 0x{BRANCH_WORD:08x})")


def do_restore(cam: S5IIReadOnly) -> None:
    handler = read32(cam, HANDLER_VA)
    if handler == HANDLER_ORIG:
        print("handler       : already original")
        return
    if handler != BRANCH_WORD:
        raise SystemExit(f"refusing to restore: handler is 0x{handler:08x}")
    write_params(cam, 0, 16, 1, 1)
    trigger(cam)
    deadline = time.time() + 5.0
    while time.time() < deadline:
        if read32(cam, HANDLER_UNCACHED) == HANDLER_ORIG:
            break
        time.sleep(0.05)
    final = read32(cam, HANDLER_UNCACHED)
    print(f"handler       : 0x{final:08x} (expected 0x{HANDLER_ORIG:08x})")
    if final != HANDLER_ORIG:
        raise SystemExit("restore failed; handler is not original")


def do_clear(cam: S5IIReadOnly) -> None:
    handler = read32(cam, HANDLER_VA)
    if handler != HANDLER_ORIG:
        raise SystemExit(f"refusing to clear: handler is 0x{handler:08x}, run --restore first")
    print("clearing cave...")
    write_block(cam, PAYLOAD_VA, b"\x00" * CAVE_CLEAR_LEN)
    back = read_block(cam, PAYLOAD_VA, CAVE_CLEAR_LEN)
    if any(back):
        raise SystemExit("clear readback is not zero")
    print("cave          : cleared and verified")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--payload", default="s5ii_m5_fbscan_payload.bin")
    ap.add_argument("--execute", action="store_true", help="send op 0x76/0x66 writes")
    ap.add_argument("--start", type=lambda s: int(s, 0), default=0x4_17D34800)
    ap.add_argument("--block", type=lambda s: int(s, 0), default=0x400000)
    ap.add_argument("--count", type=int, default=16)
    ap.add_argument("--repeat", type=int, default=1,
                    help="number of consecutive windows to scan")
    ap.add_argument("--step", type=lambda s: int(s, 0), default=None,
                    help="offset between windows (default block*count)")
    ap.add_argument("--snapshot", default=None,
                    help="JSON prefix for per-window hash snapshots")
    ap.add_argument("--restore", action="store_true", help="restore handler and flush I-cache")
    ap.add_argument("--clear", action="store_true", help="clear the cave after restore")
    ap.add_argument("--timeout", type=int, default=10000)
    args = ap.parse_args()

    payload = Path(args.payload).read_bytes()
    if len(payload) > PAYLOAD_LIMIT:
        raise SystemExit(f"payload too large: {len(payload)} (max {PAYLOAD_LIMIT})")
    if len(payload) & 1:
        raise SystemExit("payload length must be even")

    cam = S5IIReadOnly(timeout=args.timeout)
    try:
        if args.restore or args.clear:
            if args.restore:
                do_restore(cam)
            if args.clear:
                do_clear(cam)
            return 0

        step = args.step if args.step is not None else args.block * args.count
        if args.repeat < 1:
            raise SystemExit("repeat must be >= 1")
        if step < 1:
            raise SystemExit("step must be >= 1")
        print(f"payload       : {len(payload)} bytes, limit {PAYLOAD_LIMIT}")
        if not args.execute:
            print("DRY RUN: no op 0x76 writes sent; add --execute")
            for i in range(args.repeat):
                start = args.start + i * step
                print(f"planned scan {i:2d}: start=0x{start:x} block=0x{args.block:x} count={args.count}")
            return 0

        install_payload(cam, payload)
        for i in range(args.repeat):
            start = args.start + i * step
            print(f"\n=== window {i + 1}/{args.repeat} ===")
            result = do_scan(cam, start, args.block, args.count)
            print_result(result)
            if args.snapshot:
                rec = {
                    "start": f"0x{start:x}",
                    "block": f"0x{args.block:x}",
                    "count": args.count,
                    "marker": f"0x{result['marker']:08x}",
                    "bitmap": f"0x{result['bitmap']:016x}",
                    "hashes": result["hashes"],
                }
                path = Path(f"{args.snapshot}.window{i}.json")
                path.write_text(json.dumps(rec, indent=2) + "\n")
                print(f"snapshot      : {path}")
            if result["marker"] != SUCCESS:
                print("WARNING: payload did not publish the success marker", file=sys.stderr)
                return 2
        print("\nhandler branch stays armed for the next scan; run --restore when done.")
        return 0
    finally:
        # Keep a small machine-readable record of the last run.
        try:
            rec = {
                "payload_va": f"0x{PAYLOAD_VA:x}",
                "handler_va": f"0x{HANDLER_VA:x}",
                "handler_orig": f"0x{HANDLER_ORIG:08x}",
                "branch_word": f"0x{BRANCH_WORD:08x}",
                "last_args": {
                    "start": f"0x{args.start:x}",
                    "block": f"0x{args.block:x}",
                    "count": args.count,
                },
            }
            Path("s5ii_m5_fbscan_last.json").write_text(json.dumps(rec, indent=2) + "\n")
        except Exception:
            pass


if __name__ == "__main__":
    raise SystemExit(main())

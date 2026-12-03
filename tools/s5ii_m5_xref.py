#!/usr/bin/env python3
"""Cave-only xref scanner for a target VA in RTOS code/data.

Finds exact 8-byte literals and ADRP+ADD immediate pairs that compute the
target. It records only hit addresses in the existing cave and never writes
outside it.

Typical use:
  python3 s5ii_m5_xref.py --execute --start 0x1_1CA39000 --end 0x1_1DB19000 \
      --target 0x1_1E743BE8 --max-hits 32 --dump-hits
  python3 s5ii_m5_xref.py --restore --clear
"""

from __future__ import annotations

import argparse
import struct
import sys
import time
from pathlib import Path

import sys as _sys
from pathlib import Path as _Path
_sys.path.insert(0, str(_Path(__file__).resolve().parents[1]))  # core transport modules
import s5ii_m5_fbscan as fb
from s5ii_usb_check import S5IIReadOnly, fmt_err

PAYLOAD_VA = fb.PAYLOAD_VA
PAYLOAD_LIMIT = fb.PAYLOAD_LIMIT
PARAM_VA = 0x1_1FCF01B0
FLAGS_VA = 0x1_1FCF01C8
MAX_HITS_VA = 0x1_1FCF01CC
SAVE_VA = 0x1_1FCF01D0
HITS_VA = 0x4_1FCF0200
HIT_COUNT_VA = 0x4_1FCF02C0
MARKER_VA = 0x4_1FCF02CC
HANDLER_VA = fb.HANDLER_VA
HANDLER_UNCACHED = fb.HANDLER_UNCACHED
HANDLER_ORIG = fb.HANDLER_ORIG
BRANCH_WORD = fb.BRANCH_WORD
SUCCESS = fb.SUCCESS
TRIGGER_OP = fb.TRIGGER_OP
TRIGGER_OPERAND = fb.TRIGGER_OPERAND
CAVE_CLEAR_LEN = fb.CAVE_CLEAR_LEN


def write_params(cam: S5IIReadOnly, start: int, end: int, target: int,
                 flags: int, max_hits: int) -> None:
    if start & 7 or end & 7:
        raise SystemExit("start/end must be 8-byte aligned")
    if end <= start:
        raise SystemExit("end must be greater than start")
    if not 1 <= max_hits <= 32:
        raise SystemExit("max-hits must be 1..32")
    data = struct.pack("<QQQII", start, end, target, flags, max_hits)
    fb.write_block(cam, PARAM_VA, data)
    back = fb.read_block(cam, PARAM_VA, len(data))
    if back != data:
        raise SystemExit(f"param readback mismatch: {back.hex()}")


def install(cam: S5IIReadOnly, payload: bytes) -> None:
    if len(payload) > PAYLOAD_LIMIT:
        raise SystemExit(f"payload too large: {len(payload)} (max {PAYLOAD_LIMIT})")
    if len(payload) & 1:
        raise SystemExit("payload length must be even")
    if fb.BRANCH_PATCH_SEQ not in payload:
        raise SystemExit("payload is missing the verified branch patch")
    current = fb.read_block(cam, PAYLOAD_VA, len(payload))
    handler = fb.read32(cam, HANDLER_VA)
    print(f"cave          : 0x{PAYLOAD_VA:x} ({len(payload)}B)")
    print(f"handler       : 0x{handler:08x}")
    if current == payload:
        print("payload       : already installed")
        return
    if any(current):
        raise SystemExit("refusing: cave is not zero-filled and does not match this payload")
    if handler != HANDLER_ORIG:
        raise SystemExit(f"refusing: handler is not original 0x{HANDLER_ORIG:08x}")
    print("writing payload...")
    fb.write_block(cam, PAYLOAD_VA, payload)
    back = fb.read_block(cam, PAYLOAD_VA, len(payload))
    if back != payload:
        raise SystemExit("payload readback mismatch")
    print("payload       : installed and verified")


def do_scan(cam: S5IIReadOnly, start: int, end: int, target: int,
            max_hits: int, dump_hits: bool) -> dict:
    write_params(cam, start, end, target, 0, max_hits)
    fb.arm_branch(cam)
    fb.trigger(cam)
    deadline = time.time() + 10.0
    marker = 0
    while time.time() < deadline:
        marker = fb.read32(cam, MARKER_VA)
        if marker == SUCCESS:
            break
        time.sleep(0.05)
    count = min(fb.read32(cam, HIT_COUNT_VA), max_hits)
    hits = []
    for i in range(count):
        low = fb.read32(cam, HITS_VA + i * 4)
        hits.append(0x1_00000000 + low)
    result = {
        "start": start,
        "end": end,
        "target": target,
        "marker": marker,
        "count": count,
        "hits": hits,
    }
    if dump_hits:
        for va in hits:
            try:
                d = fb.read_block(cam, va - 16, 64)
                print(f"--- hit 0x{va:x} (window 0x{va-16:x})")
                for off in range(0, 64, 16):
                    chunk = d[off:off + 16]
                    print(f"  +{off-16:+#05x}  {chunk.hex(' ')}  "
                          f"{''.join(chr(b) if 32 <= b < 127 else '.' for b in chunk)}")
            except Exception as exc:  # noqa: BLE001
                print(f"--- hit 0x{va:x} dump failed: {fmt_err(exc)}")
    return result


def do_restore(cam: S5IIReadOnly) -> None:
    handler = fb.read32(cam, HANDLER_VA)
    if handler == HANDLER_ORIG:
        print("handler       : already original")
        return
    if handler != BRANCH_WORD:
        raise SystemExit(f"refusing to restore: handler is 0x{handler:08x}")
    write_params(cam, 0, 8, 0, 1, 1)
    fb.trigger(cam)
    deadline = time.time() + 5.0
    while time.time() < deadline:
        if fb.read32(cam, HANDLER_UNCACHED) == HANDLER_ORIG:
            break
        time.sleep(0.05)
    final = fb.read32(cam, HANDLER_UNCACHED)
    print(f"handler       : 0x{final:08x} (expected 0x{HANDLER_ORIG:08x})")
    if final != HANDLER_ORIG:
        raise SystemExit("restore failed")


def do_clear(cam: S5IIReadOnly) -> None:
    handler = fb.read32(cam, HANDLER_VA)
    if handler != HANDLER_ORIG:
        raise SystemExit(f"refusing to clear: handler is 0x{handler:08x}, run --restore first")
    print("clearing cave...")
    fb.write_block(cam, PAYLOAD_VA, b"\x00" * CAVE_CLEAR_LEN)
    back = fb.read_block(cam, PAYLOAD_VA, CAVE_CLEAR_LEN)
    if any(back):
        raise SystemExit("clear readback is not zero")
    print("cave          : cleared and verified")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--payload", default="s5ii_m5_xref_payload.bin")
    ap.add_argument("--execute", action="store_true")
    ap.add_argument("--start", type=lambda s: int(s, 0), default=0x1_1CA39000)
    ap.add_argument("--end", type=lambda s: int(s, 0), default=0x1_1DB19000)
    ap.add_argument("--target", type=lambda s: int(s, 0), default=0x1_1E743BE8)
    ap.add_argument("--max-hits", type=int, default=32)
    ap.add_argument("--repeat", type=int, default=1)
    ap.add_argument("--step", type=lambda s: int(s, 0), default=None)
    ap.add_argument("--dump-hits", action="store_true")
    ap.add_argument("--restore", action="store_true")
    ap.add_argument("--clear", action="store_true")
    ap.add_argument("--timeout", type=int, default=10000)
    args = ap.parse_args()

    payload = Path(args.payload).read_bytes()
    cam = S5IIReadOnly(timeout=args.timeout)
    try:
        if args.restore or args.clear:
            if args.restore:
                do_restore(cam)
            if args.clear:
                do_clear(cam)
            return 0

        if not args.execute:
            print(f"DRY RUN: no writes; target=0x{args.target:x}")
            print(f"range         : 0x{args.start:x}..0x{args.end:x}")
            return 0

        install(cam, payload)
        step = args.step if args.step is not None else (args.end - args.start)
        for i in range(args.repeat):
            start = args.start + i * step
            end = start + (args.end - args.start)
            print(f"\n=== xref window {i + 1}/{args.repeat}: 0x{start:x}..0x{end:x} ===")
            res = do_scan(cam, start, end, args.target, args.max_hits, args.dump_hits)
            print(f"marker        : 0x{res['marker']:08x} (expected 0x{SUCCESS:08x})")
            print(f"hits          : {res['count']}")
            for va in res["hits"]:
                print(f"  0x{va:x}")
            if res["marker"] != SUCCESS:
                print("WARNING: payload did not publish the success marker", file=sys.stderr)
                return 2
        print("\nhandler branch stays armed; run --restore --clear when done.")
        return 0
    finally:
        pass


if __name__ == "__main__":
    raise SystemExit(main())

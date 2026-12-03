#!/usr/bin/env python3
"""Gated M4 one-shot execution test for the S5 II service dispatcher.

Target:
  payload cave : 0x1_1FCF0000 (720 bytes of zeros before the op 0x66 handler)
  handler      : 0x1_1FCF02D0 (original word 0xAA0003E4, `mov x4, x0`)
  branch       : 0x17FFFF4C at the handler -> payload
  trigger      : service opcode 0x66, operand 0x01
  marker       : 0xC0DE5A5A at uncached alias 0x4_1FCF02C0

The payload restores the handler through the writable uncached alias, executes
`dsb sy; ic iallu; dsb sy; isb`, writes the marker, then continues the handler
at +4. The host restores the cave and handler after the test.

Default is dry-run. `--execute` is required for any op 0x76 write.
"""

from __future__ import annotations

import argparse
import json
import struct
import sys
from pathlib import Path

import sys as _sys
from pathlib import Path as _Path
_sys.path.insert(0, str(_Path(__file__).resolve().parents[1]))  # core transport modules
from s5ii_poke76 import index_from_va, write16
from s5ii_usb_check import S5IIReadOnly, fmt_err

PAYLOAD_VA = 0x1_1FCF0000
HANDLER_VA = 0x1_1FCF02D0
MARKER_ALIAS = 0x4_1FCF02C0
HANDLER_ORIG = 0xAA0003E4
BRANCH_WORD = 0x17FFFF4C
TRIGGER_OP = 0x66
TRIGGER_OPERAND = b"\x01"
PAYLOAD_HEX = (
    "0b5a80d2ebf9a3f28b00c0f28c7c80520c40b5726c0100b9"
    "9f3f03d51f7508d59f3f03d5df3f03d5095880d2e9f9a3f2"
    "8900c0f24a4b8b52ca1bb8722a0100b99f3f03d5e40300aa"
    "8b5a80d2ebf9a3f2 2b00c0f260011fd6".replace(" ", "")
)


def read32(cam: S5IIReadOnly, va: int) -> int:
    ops = bytes((0x00, 0x03)) + struct.pack("<Q", va)
    rcls, rbuf, ok = cam.xfer(0x08, 0x48, ops)
    if not ok or len(rbuf) < 9 or rbuf[3] != 0x49 or rbuf[4] != 0x03:
        raise RuntimeError(f"bad 0x48 reply at 0x{va:x}: {rbuf.hex()}")
    return int.from_bytes(rbuf[5:9], "little")


def write_word(cam: S5IIReadOnly, va: int, value: int) -> None:
    if va & 1:
        raise ValueError("VA must be even")
    write16(cam, index_from_va(va), value & 0xFFFF)


def read_block(cam: S5IIReadOnly, va: int, length: int) -> bytes:
    out = bytearray()
    for off in range(0, length, 4):
        out += read32(cam, va + off).to_bytes(4, "little")
    return bytes(out)


def write_block(cam: S5IIReadOnly, va: int, data: bytes) -> None:
    if len(data) & 1:
        raise ValueError("data length must be even")
    for off in range(0, len(data), 2):
        value = int.from_bytes(data[off:off + 2], "little")
        write_word(cam, va + off, value)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--execute", action="store_true",
                    help="actually send the op 0x76 writes and trigger op 0x66")
    ap.add_argument("--keep", action="store_true",
                    help="leave the payload in the cave instead of zeroing it")
    ap.add_argument("--timeout", type=int, default=2000, help="USB timeout ms")
    ap.add_argument("--backup", default="s5ii_m4_backup.json")
    args = ap.parse_args()

    payload = bytes.fromhex(PAYLOAD_HEX)
    if len(payload) != 88:
        raise SystemExit(f"payload length is {len(payload)}, expected 88")

    cam = S5IIReadOnly(timeout=args.timeout)
    backup = {
        "payload_va": f"0x{PAYLOAD_VA:x}",
        "handler_va": f"0x{HANDLER_VA:x}",
        "payload_hex": payload.hex(),
        "handler_orig": f"0x{HANDLER_ORIG:08x}",
        "branch_word": f"0x{BRANCH_WORD:08x}",
    }
    try:
        current_payload = read_block(cam, PAYLOAD_VA, len(payload))
        current_handler = read32(cam, HANDLER_VA)
        backup["payload_before_hex"] = current_payload.hex()
        backup["handler_before"] = f"0x{current_handler:08x}"

        print(f"payload cave : 0x{PAYLOAD_VA:x} ({len(payload)}B)")
        print(f"  before     : {current_payload.hex()}")
        print(f"handler      : 0x{HANDLER_VA:x} = 0x{current_handler:08x}")
        print(f"branch word  : 0x{BRANCH_WORD:08x}")
        print(f"trigger      : op 0x{TRIGGER_OP:02x}, operand {TRIGGER_OPERAND.hex()}")

        if any(current_payload):
            raise SystemExit("refusing: payload cave is not zero-filled")
        if current_handler != HANDLER_ORIG:
            raise SystemExit(
                f"refusing: handler is 0x{current_handler:08x}, expected 0x{HANDLER_ORIG:08x}"
            )

        Path(args.backup).write_text(json.dumps(backup, indent=2) + "\n", encoding="utf-8")
        print(f"backup       : {args.backup}")

        if not args.execute:
            print("DRY RUN: no op 0x76 write sent; add --execute")
            return 0

        print("\nwriting payload...")
        write_block(cam, PAYLOAD_VA, payload)
        print("writing branch...")
        write_block(cam, HANDLER_VA, BRANCH_WORD.to_bytes(4, "little"))

        readback_payload = read_block(cam, PAYLOAD_VA, len(payload))
        readback_branch = read32(cam, HANDLER_VA)
        print(f"readback branch: 0x{readback_branch:08x}")
        if readback_payload != payload:
            raise SystemExit("readback: payload mismatch")
        if readback_branch != BRANCH_WORD:
            raise SystemExit("readback: branch mismatch")

        print("triggering op 0x66...")
        try:
            rcls, rbuf, ok = cam.xfer(0x08, TRIGGER_OP, TRIGGER_OPERAND)
            print(f"trigger reply: cls=0x{rcls:02x} ok={ok} {rbuf[:64].hex()}")
        except Exception as exc:  # noqa: BLE001 - expected if the handler hangs
            print(f"trigger reply failed: {fmt_err(exc)}")

        marker = read32(cam, MARKER_ALIAS)
        handler_after = read32(cam, HANDLER_VA)
        print(f"marker       : 0x{marker:08x}")
        print(f"handler after: 0x{handler_after:08x}")

        success = marker == 0xC0DE5A5A and handler_after == HANDLER_ORIG
        print("RESULT       :", "PASS" if success else "FAIL")
        if not success:
            print("The payload did not complete as expected; restoring now.")
            return 1
        return 0
    finally:
        if args.execute:
            print("\nrestoring handler and payload cave...")
            try:
                write_block(cam, HANDLER_VA, HANDLER_ORIG.to_bytes(4, "little"))
                if not args.keep:
                    write_block(cam, PAYLOAD_VA, b"\x00" * len(payload))
                restored_handler = read32(cam, HANDLER_VA)
                restored_payload = read_block(cam, PAYLOAD_VA, len(payload))
                print(f"handler restored: 0x{restored_handler:08x}")
                print(f"cave restored   : {restored_payload.hex()}")
            except Exception as exc:  # noqa: BLE001 - recovery diagnostic
                print(f"restore failed: {fmt_err(exc)}", file=sys.stderr)
        cam.close()


if __name__ == "__main__":
    sys.exit(main())

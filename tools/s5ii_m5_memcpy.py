#!/usr/bin/env python3
"""Gated M5 memcpy ABI test: call the RTOS memcpy path with no stack and no callee-saved clobbers.

Target:
  payload cave : 0x1_1FCF0000
  scratch/dest : 0x1_1FCF0200 (4-byte memcpy destination)
  saved x0/x30 : 0x1_1FCF0210
  stage marks  : 0x1_1FCF02C0 (entered), 0x1_1FCF02C4 (memcpy result),
                 0x1_1FCF02C8 (about to resume handler)
  handler      : 0x1_1FCF02D0 (original 0xAA0003E4, `mov x4, x0`)
  branch       : 0x17FFFF4C at the handler -> payload
  memcpy veneer: 0x1_1CA37044 -> 0x1_0F98F780
  trigger      : service opcode 0x66, operand 0x01

The payload restores the handler via the uncached alias, flushes the icache,
writes stage 1, saves x0/x30 in the cave scratch, calls memcpy with
x0=0x4_1FCF0200, x1=0x12345678, x2=4, checks the copy, writes
0xC0DE5A5A (pass) or 0xDEAD0001 (fail), writes stage 3, restores x0/x30,
reproduces `mov x4, x0`, and resumes the handler at +4.

No stack and no x19-x28 are used. Default is dry-run. `--execute` is required
for any op 0x76 write.
"""

from __future__ import annotations

import argparse
import json
import struct
import sys
import time
from pathlib import Path

import sys as _sys
from pathlib import Path as _Path
_sys.path.insert(0, str(_Path(__file__).resolve().parents[1]))  # core transport modules
from s5ii_poke76 import index_from_va, write16
from s5ii_usb_check import CLASS_LEN, S5IIReadOnly, build_frame, fmt_err

PAYLOAD_VA = 0x1_1FCF0000
DEST_VA = 0x4_1FCF0200
SAVE_VA = 0x4_1FCF0210
STAGE1_VA = 0x4_1FCF02C0
RESULT_VA = 0x4_1FCF02C4
STAGE3_VA = 0x4_1FCF02C8
HANDLER_VA = 0x1_1FCF02D0
HANDLER_UNCACHED = 0x4_1FCF02D0
HANDLER_ORIG = 0xAA0003E4
BRANCH_WORD = 0x17FFFF4C
VENEER_VA = 0x1_1CA37044
VENEER_WORD = 0x90F97AD0
MEMCPY_VA = 0x1_0F98F780
MEMCPY_WORD = 0xF9800020
TRIGGER_OP = 0x66
TRIGGER_OPERAND = b"\x01"

STAGE1 = 0x11111111
STAGE3 = 0x33333333
TEST_VALUE = 0x12345678
SUCCESS = 0xC0DE5A5A
FAILURE = 0xDEAD0001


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
    except Exception as exc:  # noqa: BLE001 - expected if the handler hangs
        print(f"trigger RX failed: {fmt_err(exc)}")
        return None, b""

    if rcls == 0x08:
        try:
            rcls2, body2 = read_one_frame(cam, 1000)
            print(f"trigger RX2   : cls=0x{rcls2:02x} len={len(body2)} op=0x{body2[3]:02x} head={body2[:32].hex()}")
            return rcls2, body2
        except Exception as exc:  # noqa: BLE001 - no second frame is normal on a crash
            print(f"trigger RX2   : none ({fmt_err(exc)})")
    return rcls, body


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--payload", default="s5ii_m5_memcpy_payload.bin")
    ap.add_argument("--execute", action="store_true",
                    help="actually send the op 0x76 writes and trigger op 0x66")
    ap.add_argument("--keep", action="store_true",
                    help="leave the payload and stage markers in the cave")
    ap.add_argument("--timeout", type=int, default=10000, help="USB timeout ms")
    ap.add_argument("--backup", default="s5ii_m5_memcpy_backup.json")
    args = ap.parse_args()

    payload = Path(args.payload).read_bytes()
    if len(payload) > 0x200:
        raise SystemExit(f"payload too large: {len(payload)} bytes (max 0x200)")
    if len(payload) & 1:
        raise SystemExit("payload length must be even")

    cam = S5IIReadOnly(timeout=args.timeout)
    wrote_any = False
    backup = {
        "payload_va": f"0x{PAYLOAD_VA:x}",
        "dest_va": f"0x{DEST_VA:x}",
        "save_va": f"0x{SAVE_VA:x}",
        "stage1_va": f"0x{STAGE1_VA:x}",
        "result_va": f"0x{RESULT_VA:x}",
        "stage3_va": f"0x{STAGE3_VA:x}",
        "handler_va": f"0x{HANDLER_VA:x}",
        "payload_hex": payload.hex(),
        "handler_orig": f"0x{HANDLER_ORIG:08x}",
        "branch_word": f"0x{BRANCH_WORD:08x}",
        "veneer_va": f"0x{VENEER_VA:x}",
        "memcpy_va": f"0x{MEMCPY_VA:x}",
    }
    try:
        current_payload = read_block(cam, PAYLOAD_VA, len(payload))
        current_handler = read32(cam, HANDLER_VA)
        current_handler_unc = read32(cam, HANDLER_UNCACHED)
        current_scratch = read_block(cam, 0x1_1FCF0200, 32)
        current_stage = read_block(cam, 0x1_1FCF02C0, 12)
        current_veneer = read32(cam, VENEER_VA)
        current_memcpy = read32(cam, MEMCPY_VA)
        backup["payload_before_hex"] = current_payload.hex()
        backup["handler_before"] = f"0x{current_handler:08x}"
        backup["handler_uncached_before"] = f"0x{current_handler_unc:08x}"
        backup["scratch_before_hex"] = current_scratch.hex()
        backup["stage_before_hex"] = current_stage.hex()

        print(f"payload cave : 0x{PAYLOAD_VA:x} ({len(payload)}B, {len(payload)//2} words)")
        print(f"handler      : 0x{HANDLER_VA:x} = 0x{current_handler:08x} (uncached 0x{current_handler_unc:08x})")
        print(f"scratch      : 0x1_1FCF0200 = {current_scratch.hex()}")
        print(f"stage marks  : 0x1_1FCF02C0 = {current_stage.hex()}")
        print(f"veneer       : 0x{VENEER_VA:x} = 0x{current_veneer:08x}")
        print(f"memcpy       : 0x{MEMCPY_VA:x} = 0x{current_memcpy:08x}")
        print(f"branch word  : 0x{BRANCH_WORD:08x}")
        print(f"trigger      : op 0x{TRIGGER_OP:02x}, operand {TRIGGER_OPERAND.hex()}")

        if any(current_payload):
            raise SystemExit("refusing: payload cave is not zero-filled")
        if current_handler != HANDLER_ORIG or current_handler_unc != HANDLER_ORIG:
            raise SystemExit(
                f"refusing: handler is 0x{current_handler:08x}/0x{current_handler_unc:08x}, "
                f"expected 0x{HANDLER_ORIG:08x}"
            )
        if any(current_scratch):
            raise SystemExit("refusing: scratch/dest area is not zero-filled")
        if any(current_stage):
            raise SystemExit("refusing: stage markers are not zero-filled")
        if current_veneer != VENEER_WORD:
            raise SystemExit(f"refusing: veneer is 0x{current_veneer:08x}, expected 0x{VENEER_WORD:08x}")
        if current_memcpy != MEMCPY_WORD:
            raise SystemExit(f"refusing: memcpy target is 0x{current_memcpy:08x}, expected 0x{MEMCPY_WORD:08x}")

        Path(args.backup).write_text(json.dumps(backup, indent=2) + "\n", encoding="utf-8")
        print(f"backup       : {args.backup}")

        if not args.execute:
            print("DRY RUN: no op 0x76 write sent; add --execute")
            return 0

        print("\nwriting payload...")
        wrote_any = True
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

        rcls, _ = trigger(cam)

        stage1 = read32(cam, STAGE1_VA)
        dest = read32(cam, DEST_VA)
        result_marker = read32(cam, RESULT_VA)
        stage3 = read32(cam, STAGE3_VA)
        saved = read_block(cam, SAVE_VA, 16)
        handler_after = read32(cam, HANDLER_UNCACHED)
        print(f"stage1       : 0x{stage1:08x} (expected 0x{STAGE1:08x})")
        print(f"dest         : 0x{dest:08x} (expected 0x{TEST_VALUE:08x})")
        print(f"result       : 0x{result_marker:08x} (expected 0x{SUCCESS:08x} or 0x{FAILURE:08x})")
        print(f"stage3       : 0x{stage3:08x} (expected 0x{STAGE3:08x})")
        print(f"saved x0/x30 : {saved.hex()}")
        print(f"handler after: 0x{handler_after:08x}")

        if rcls != 0x01:
            result = f"FAIL (trigger class 0x{rcls:02x}, handler did not complete)"
        elif stage1 != STAGE1:
            result = "FAIL (payload did not enter)"
        elif dest != TEST_VALUE:
            result = "FAIL (dest does not contain 0x12345678)"
        elif result_marker == FAILURE:
            result = "FAIL (memcpy returned wrong data)"
        elif result_marker != SUCCESS:
            result = "FAIL (no expected result marker)"
        elif stage3 != STAGE3:
            result = "FAIL (about-to-resume stage missing)"
        elif handler_after != HANDLER_ORIG:
            result = "FAIL (handler not self-restored)"
        else:
            result = "PASS (memcpy ABI and handler resume path)"
        print("RESULT       :", result)
        return 0 if result.startswith("PASS") else 1
    finally:
        if args.execute and wrote_any:
            print("\nrestoring handler and cave...")
            try:
                write_block(cam, HANDLER_VA, HANDLER_ORIG.to_bytes(4, "little"))
                if not args.keep:
                    write_block(cam, PAYLOAD_VA, b"\x00" * len(payload))
                    write_block(cam, 0x1_1FCF0200, b"\x00" * 32)
                    write_block(cam, 0x1_1FCF02C0, b"\x00" * 12)
                restored_handler = read32(cam, HANDLER_UNCACHED)
                restored_payload = read_block(cam, PAYLOAD_VA, len(payload))
                restored_scratch = read_block(cam, 0x1_1FCF0200, 32)
                restored_stage = read_block(cam, 0x1_1FCF02C0, 12)
                print(f"handler restored: 0x{restored_handler:08x}")
                print(f"cave restored   : {restored_payload.hex()}")
                print(f"scratch restored: {restored_scratch.hex()}")
                print(f"stage restored  : {restored_stage.hex()}")
            except Exception as exc:  # noqa: BLE001 - recovery diagnostic
                print(f"restore failed: {fmt_err(exc)}", file=sys.stderr)
        cam.close()


if __name__ == "__main__":
    sys.exit(main())

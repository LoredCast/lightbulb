#!/usr/bin/env python3
"""Gated M5 key-table test: call the key scanner and dump its 64-entry table.

Target:
  payload cave : 0x1_1FCF0000
  table buffer : 0x4_1464_0000 (uncached alias of PA 0x4_1464_0000, 0x500 bytes)
  saved x0/x30 : 0x1_1FCF0220
  stage marks  : 0x1_1FCF02C0 (entered), +0x04 (scanner returned),
                 +0x08 (success), +0x0C (about to resume)
  handler      : 0x1_1FCF02D0 (original 0xAA0003E4, `mov x4, x0`)
  branch       : 0x17FFFF4C at the handler -> payload
  scanner      : 0x1_1D3C75D0, called with x1=0x4_1464_0000
  trigger      : service opcode 0x66, operand 0x01

The scanner fills a 64-entry x 20-byte table at the buffer.  The payload
restores the handler, saves x0/x30, calls the scanner, writes stage markers,
restores x0/x30, and resumes the handler at +4.

Typical flow:
  python3 s5ii_m5_keytable.py --prepare
  python3 s5ii_m5_keytable.py --retrigger
  python3 s5ii_m5_keytable.py --dump baseline.bin
  # hold a key, then:
  python3 s5ii_m5_keytable.py --retrigger
  python3 s5ii_m5_keytable.py --dump pressed.bin
  diff baseline.bin pressed.bin
  python3 s5ii_m5_keytable.py --cleanup
  python3 s5ii_m5_keytable.py --restore-buffer

Default is dry-run.  --prepare/--cleanup/--restore-buffer require explicit flags.
"""

from __future__ import annotations

import argparse
import hashlib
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
TABLE_VA = 0x4_1464_0000
TABLE_CACHED_VA = 0x1_1464_0000
TABLE_LEN = 0x500
SAVE_VA = 0x1_1FCF0220
STAGE1_VA = 0x4_1FCF02C0
STAGE2_VA = 0x4_1FCF02C4
SUCCESS_VA = 0x4_1FCF02C8
STAGE3_VA = 0x4_1FCF02CC
HANDLER_VA = 0x1_1FCF02D0
HANDLER_UNCACHED = 0x4_1FCF02D0
HANDLER_ORIG = 0xAA0003E4
BRANCH_WORD = 0x17FFFF4C
TRIGGER_OP = 0x66
TRIGGER_OPERAND = b"\x01"

STAGE1 = 0x11111111
STAGE2 = 0x22222222
STAGE3 = 0x33333333
SUCCESS = 0xC0DE5A5A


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


def run_trigger(cam: S5IIReadOnly) -> int:
    rcls, _ = trigger(cam)
    stage1 = read32(cam, STAGE1_VA)
    stage2 = read32(cam, STAGE2_VA)
    success = read32(cam, SUCCESS_VA)
    stage3 = read32(cam, STAGE3_VA)
    handler_after = read32(cam, HANDLER_UNCACHED)
    print(f"stage1       : 0x{stage1:08x} (expected 0x{STAGE1:08x})")
    print(f"stage2       : 0x{stage2:08x} (expected 0x{STAGE2:08x})")
    print(f"success      : 0x{success:08x} (expected 0x{SUCCESS:08x})")
    print(f"stage3       : 0x{stage3:08x} (expected 0x{STAGE3:08x})")
    print(f"handler after: 0x{handler_after:08x}")

    if rcls is None:
        result = "FAIL (trigger response missing; table may still be valid)"
    elif rcls != 0x01:
        result = f"FAIL (trigger class 0x{rcls:02x}, handler did not complete)"
    elif stage1 != STAGE1:
        result = "FAIL (payload did not enter)"
    elif stage2 != STAGE2:
        result = "FAIL (scanner did not return)"
    elif success != SUCCESS:
        result = "FAIL (success marker missing)"
    elif stage3 != STAGE3:
        result = "FAIL (about-to-resume stage missing)"
    elif handler_after != HANDLER_ORIG:
        result = "FAIL (handler not self-restored)"
    else:
        result = "PASS (scanner returned and handler resumed)"
    print("RESULT       :", result)
    return 0 if result.startswith("PASS") else 1


def prepare(cam: S5IIReadOnly, payload: bytes, backup_path: str) -> None:
    current_payload = read_block(cam, PAYLOAD_VA, len(payload))
    current_handler = read32(cam, HANDLER_VA)
    current_handler_unc = read32(cam, HANDLER_UNCACHED)
    current_scratch = read_block(cam, 0x1_1FCF0200, 48)
    current_stage = read_block(cam, 0x1_1FCF02C0, 16)
    backup = {
        "payload_va": f"0x{PAYLOAD_VA:x}",
        "table_va": f"0x{TABLE_VA:x}",
        "table_len": f"0x{TABLE_LEN:x}",
        "save_va": f"0x{SAVE_VA:x}",
        "handler_va": f"0x{HANDLER_VA:x}",
        "payload_hex": payload.hex(),
        "handler_orig": f"0x{HANDLER_ORIG:08x}",
        "branch_word": f"0x{BRANCH_WORD:08x}",
        "payload_before_hex": current_payload.hex(),
        "handler_before": f"0x{current_handler:08x}",
        "handler_uncached_before": f"0x{current_handler_unc:08x}",
        "scratch_before_hex": current_scratch.hex(),
        "stage_before_hex": current_stage.hex(),
    }
    print(f"payload cave : 0x{PAYLOAD_VA:x} ({len(payload)}B, {len(payload)//2} words)")
    if any(current_payload):
        raise SystemExit("refusing: payload cave is not zero-filled")
    if current_handler != HANDLER_ORIG or current_handler_unc != HANDLER_ORIG:
        raise SystemExit(
            f"refusing: handler is 0x{current_handler:08x}/0x{current_handler_unc:08x}, "
            f"expected 0x{HANDLER_ORIG:08x}"
        )
    if any(current_scratch):
        raise SystemExit("refusing: scratch area is not zero-filled")
    if any(current_stage):
        raise SystemExit("refusing: stage markers are not zero-filled")

    Path(backup_path).write_text(json.dumps(backup, indent=2) + "\n", encoding="utf-8")
    print(f"backup       : {backup_path}")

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
    print("PREPARED: scanner payload and branch are in place.")


def retrigger(cam: S5IIReadOnly, payload: bytes) -> int:
    current_handler = read32(cam, HANDLER_VA)
    current_handler_unc = read32(cam, HANDLER_UNCACHED)
    print(f"retrigger handler: 0x{current_handler:08x} (uncached 0x{current_handler_unc:08x})")
    if current_handler != HANDLER_ORIG or current_handler_unc != HANDLER_ORIG:
        print("handler is not original; restoring it before retrigger")
        write_block(cam, HANDLER_VA, HANDLER_ORIG.to_bytes(4, "little"))

    prefix = read_block(cam, PAYLOAD_VA, 16)
    suffix = read_block(cam, PAYLOAD_VA + len(payload) - 16, 16)
    if prefix != payload[:16] or suffix != payload[-16:]:
        raise SystemExit("refusing: payload is not intact; run --prepare first")

    print("writing branch only...")
    write_block(cam, HANDLER_VA, BRANCH_WORD.to_bytes(4, "little"))
    readback = read32(cam, HANDLER_VA)
    print(f"readback branch: 0x{readback:08x}")
    if readback != BRANCH_WORD:
        raise SystemExit("retrigger: branch write failed")

    rc = run_trigger(cam)
    write_block(cam, HANDLER_VA, HANDLER_ORIG.to_bytes(4, "little"))
    return rc


def dump_table(cam: S5IIReadOnly, out_path: str) -> int:
    data = read_block(cam, TABLE_VA, TABLE_LEN)
    Path(out_path).write_bytes(data)
    digest = hashlib.sha256(data).hexdigest()
    nonzero = sum(1 for b in data if b != 0xFF)
    print(f"table        : 0x{TABLE_VA:x} len=0x{TABLE_LEN:x} -> {out_path}")
    print(f"sha256       : {digest}")
    print(f"non-0xFF     : {nonzero} / {TABLE_LEN}")
    print(f"head         : {data[:64].hex()}")
    return 0


def restore(cam: S5IIReadOnly, payload: bytes) -> None:
    print("\nrestoring handler and cave...")
    try:
        write_block(cam, HANDLER_VA, HANDLER_ORIG.to_bytes(4, "little"))
        write_block(cam, PAYLOAD_VA, b"\x00" * len(payload))
        write_block(cam, 0x1_1FCF0200, b"\x00" * 48)
        write_block(cam, 0x1_1FCF02C0, b"\x00" * 16)
        restored_handler = read32(cam, HANDLER_UNCACHED)
        restored_payload = read_block(cam, PAYLOAD_VA, len(payload))
        restored_scratch = read_block(cam, 0x1_1FCF0200, 48)
        restored_stage = read_block(cam, 0x1_1FCF02C0, 16)
        print(f"handler restored: 0x{restored_handler:08x}")
        print(f"cave restored   : {restored_payload.hex()}")
        print(f"scratch restored: {restored_scratch.hex()}")
        print(f"stage restored  : {restored_stage.hex()}")
    except Exception as exc:  # noqa: BLE001 - recovery diagnostic
        print(f"restore failed: {fmt_err(exc)}", file=sys.stderr)


def restore_buffer(cam: S5IIReadOnly) -> int:
    print(f"\nrestoring table buffer 0x{TABLE_CACHED_VA:x} to 0xFF...")
    write_block(cam, TABLE_CACHED_VA, b"\xFF" * TABLE_LEN)
    data = read_block(cam, TABLE_VA, TABLE_LEN)
    nonzero = sum(1 for b in data if b != 0xFF)
    print(f"non-0xFF after restore: {nonzero} / {TABLE_LEN}")
    print(f"head: {data[:64].hex()}")
    return 0 if nonzero == 0 else 1


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--payload", default="s5ii_m5_keytable_payload.bin")
    ap.add_argument("--prepare", action="store_true",
                    help="write the scanner payload and branch")
    ap.add_argument("--retrigger", action="store_true",
                    help="rewrite only the branch, trigger, and leave the payload in place")
    ap.add_argument("--dump", metavar="OUT",
                    help="read the 0x500-byte table from 0x4_1464_0000 to OUT")
    ap.add_argument("--cleanup", action="store_true",
                    help="restore the handler and zero the payload, scratch, and markers")
    ap.add_argument("--restore-buffer", action="store_true",
                    help="write 0xFF back over the 0x500-byte table buffer")
    ap.add_argument("--timeout", type=int, default=10000, help="USB timeout ms")
    ap.add_argument("--backup", default="s5ii_m5_keytable_backup.json")
    args = ap.parse_args()

    payload = Path(args.payload).read_bytes()
    if len(payload) > 0x200:
        raise SystemExit(f"payload too large: {len(payload)} bytes (max 0x200)")
    if len(payload) & 1:
        raise SystemExit("payload length must be even")

    cam = S5IIReadOnly(timeout=args.timeout)
    try:
        if args.prepare:
            prepare(cam, payload, args.backup)
        if args.retrigger:
            return retrigger(cam, payload)
        if args.dump:
            return dump_table(cam, args.dump)
        if args.cleanup:
            restore(cam, payload)
            return 0
        if args.restore_buffer:
            return restore_buffer(cam)
        if not args.prepare:
            current_handler = read32(cam, HANDLER_VA)
            current_payload = read_block(cam, PAYLOAD_VA, 16)
            print(f"handler      : 0x{HANDLER_VA:x} = 0x{current_handler:08x}")
            print(f"payload head : {current_payload.hex()}")
            print("DRY RUN: no write sent; use --prepare, --retrigger, --dump, --cleanup, or --restore-buffer")
        return 0
    finally:
        cam.close()


if __name__ == "__main__":
    sys.exit(main())

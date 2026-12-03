#!/usr/bin/env python3
"""Read-only RTOS scan of Linux DRAM for the picm client socket string.

Target:
  payload cave : 0x1_1FCF0000
  scan range   : 0x1_0370_0000 .. 0x1_0D6F_FFC0 (Linux RAM, 160 MiB)
  needle       : /tmp/unix_socket_picm_client_sockt
  hit array    : 0x4_1FCF0200 (up to 8 x u64)
  hit count    : 0x4_1FCF0240
  saved x0/x30 : 0x1_1FCF0250
  stage marks  : 0x4_1FCF02C0 (entered), +0x04 (scan done),
                 +0x08 (success), +0x0C (about to resume)
  handler      : 0x1_1FCF02D0 (original 0xAA0003E4, `mov x4, x0`)
  branch       : 0x17FFFF4C at the handler -> payload
  trigger      : service opcode 0x66, operand 0x01

The payload restores the handler, scans Linux DRAM for the 34-byte socket
string, stores up to eight hit VAs, restores x0/x30, and resumes the handler.
It only writes the cave markers; Linux memory is not modified.

Default is dry-run.  --prepare/--retrigger/--cleanup require explicit flags.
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
HITS_VA = 0x4_1FCF0200
COUNT_VA = 0x4_1FCF0240
SAVE_VA = 0x1_1FCF0250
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
SCAN_START = 0x1_0370_0000
SCAN_END = 0x1_0D6F_FFC0
NEEDLE = b"/tmp/unix_socket_picm_client_sockt"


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
    except Exception as exc:  # noqa: BLE001 - expected if the scan exceeds the timeout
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
    count = read32(cam, COUNT_VA)
    hits = [read64(cam, HITS_VA + 8 * i) for i in range(min(max(count, 0), 8))]
    stage1 = read32(cam, STAGE1_VA)
    stage2 = read32(cam, STAGE2_VA)
    success = read32(cam, SUCCESS_VA)
    stage3 = read32(cam, STAGE3_VA)
    handler_after = read32(cam, HANDLER_UNCACHED)

    print(f"hit count    : {count}")
    for i, h in enumerate(hits):
        print(f"hit {i}        : 0x{h:016x}")
    print(f"stage1       : 0x{stage1:08x} (expected 0x{STAGE1:08x})")
    print(f"stage2       : 0x{stage2:08x} (expected 0x{STAGE2:08x})")
    print(f"success      : 0x{success:08x} (expected 0x{SUCCESS:08x})")
    print(f"stage3       : 0x{stage3:08x} (expected 0x{STAGE3:08x})")
    print(f"handler after: 0x{handler_after:08x}")

    if rcls is None:
        result = "FAIL (trigger response missing; scan markers may still be valid)"
    elif rcls != 0x01:
        result = f"FAIL (trigger class 0x{rcls:02x}, handler did not complete)"
    elif stage1 != STAGE1:
        result = "FAIL (payload did not enter)"
    elif stage2 != STAGE2:
        result = "FAIL (scan did not finish)"
    elif success != SUCCESS:
        result = "FAIL (success marker missing)"
    elif stage3 != STAGE3:
        result = "FAIL (about-to-resume stage missing)"
    elif handler_after != HANDLER_ORIG:
        result = "FAIL (handler not self-restored)"
    else:
        result = f"PASS (scan complete, {count} hit(s))"
    print("RESULT       :", result)
    return 0 if result.startswith("PASS") else 1


def inspect(cam: S5IIReadOnly) -> int:
    count = read32(cam, COUNT_VA)
    print(f"hit count: {count}")
    for i in range(min(max(count, 0), 8)):
        hit = read64(cam, HITS_VA + 8 * i)
        lo = max(SCAN_START, hit - 0x20)
        data = read_block(cam, lo, 0x60)
        print(f"\n--- hit {i} 0x{hit:016x} (dump 0x{lo:x})")
        for off in range(0, len(data), 16):
            row = data[off:off + 16]
            hexs = " ".join(f"{b:02x}" for b in row)
            asc = "".join(chr(b) if 32 <= b < 127 else "." for b in row)
            print(f"  {lo + off:016x}  {hexs:<47}  {asc}")
    return 0


def prepare(cam: S5IIReadOnly, payload: bytes, backup_path: str) -> None:
    current_payload = read_block(cam, PAYLOAD_VA, len(payload))
    current_handler = read32(cam, HANDLER_VA)
    current_handler_unc = read32(cam, HANDLER_UNCACHED)
    current_scratch = read_block(cam, 0x1_1FCF0200, 96)
    current_stage = read_block(cam, 0x1_1FCF02C0, 16)
    backup = {
        "payload_va": f"0x{PAYLOAD_VA:x}",
        "hits_va": f"0x{HITS_VA:x}",
        "count_va": f"0x{COUNT_VA:x}",
        "scan": f"0x{SCAN_START:x}..0x{SCAN_END:x}",
        "needle": NEEDLE.decode(),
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
    print(f"scan range   : 0x{SCAN_START:x}..0x{SCAN_END:x}")
    print(f"needle       : {NEEDLE.decode()}")
    if any(current_payload):
        raise SystemExit("refusing: payload cave is not zero-filled")
    if current_handler != HANDLER_ORIG or current_handler_unc != HANDLER_ORIG:
        raise SystemExit(
            f"refusing: handler is 0x{current_handler:08x}/0x{current_handler_unc:08x}, "
            f"expected 0x{HANDLER_ORIG:08x}"
        )
    if any(current_scratch):
        raise SystemExit("refusing: scratch/hit area is not zero-filled")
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
    print("PREPARED: RAM scan payload and branch are in place.")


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


def restore(cam: S5IIReadOnly, payload: bytes) -> None:
    print("\nrestoring handler and cave...")
    try:
        write_block(cam, HANDLER_VA, HANDLER_ORIG.to_bytes(4, "little"))
        write_block(cam, PAYLOAD_VA, b"\x00" * len(payload))
        write_block(cam, 0x1_1FCF0200, b"\x00" * 96)
        write_block(cam, 0x1_1FCF02C0, b"\x00" * 16)
        restored_handler = read32(cam, HANDLER_UNCACHED)
        restored_payload = read_block(cam, PAYLOAD_VA, len(payload))
        restored_scratch = read_block(cam, 0x1_1FCF0200, 96)
        restored_stage = read_block(cam, 0x1_1FCF02C0, 16)
        print(f"handler restored: 0x{restored_handler:08x}")
        print(f"cave restored   : {restored_payload.hex()}")
        print(f"scratch restored: {restored_scratch.hex()}")
        print(f"stage restored  : {restored_stage.hex()}")
    except Exception as exc:  # noqa: BLE001 - recovery diagnostic
        print(f"restore failed: {fmt_err(exc)}", file=sys.stderr)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--payload", default="s5ii_m5_picm_scan_payload.bin")
    ap.add_argument("--prepare", action="store_true",
                    help="write the RAM scan payload and branch")
    ap.add_argument("--retrigger", action="store_true",
                    help="rewrite only the branch, trigger the scan, and leave the payload")
    ap.add_argument("--inspect", action="store_true",
                    help="dump 0x60 bytes around each recorded hit")
    ap.add_argument("--cleanup", action="store_true",
                    help="restore the handler and zero the payload, hit array, and markers")
    ap.add_argument("--timeout", type=int, default=30000, help="USB timeout ms")
    ap.add_argument("--backup", default="s5ii_m5_picm_scan_backup.json")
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
        if args.inspect:
            return inspect(cam)
        if args.cleanup:
            restore(cam, payload)
            return 0
        if not args.prepare:
            current_handler = read32(cam, HANDLER_VA)
            current_payload = read_block(cam, PAYLOAD_VA, 16)
            print(f"handler      : 0x{HANDLER_VA:x} = 0x{current_handler:08x}")
            print(f"payload head : {current_payload.hex()}")
            print("DRY RUN: no write sent; use --prepare, --retrigger, --inspect, or --cleanup")
        return 0
    finally:
        cam.close()


if __name__ == "__main__":
    sys.exit(main())

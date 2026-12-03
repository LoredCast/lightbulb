#!/usr/bin/env python3
"""Stage B5: event hook at ce_imgpipe_sen_pwch_process entry.

Records event count and the incoming w0/w1/w2 plus x3/x30 in a seqlock
snapshot. The handler itself is patched with a BL to a code-cave trampoline;
the trampoline executes the original prologue instruction and returns.

  python3 stage_b5_event_probe.py --execute
  python3 stage_b5_event_probe.py --check
  python3 stage_b5_event_probe.py --reset

No hardware register is written; no external RAM page is used.
"""
from __future__ import annotations
import argparse
import hashlib
import json
import struct
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from s5ii_poke76 import index_from_va, write16
from s5ii_usb_check import S5IIReadOnly, fmt_err

PAYLOAD_VA = 0x1_1FCF0000
HANDLER_VA = 0x1_1FCF02D0
HANDLER_ORIG = 0xAA0003E4
BRANCH_WORD = 0x17FFFF4C
SITE_VA = 0x1_1D4BA270
SITE_STOCK = 0xA9B553F3
SITE_HOOK = 0x14A0D7AC
SNAP_VA = 0x4_1FCF0240
SNAP_CACHED_VA = 0x1_1FCF0240
SNAP_WORDS = 16
FREEZE_VA = 0x1_1FCF0218
MARKER_VA = 0x4_1FCF021C
TRAMP_VA = 0x1_1FCF0120
SUCCESS = 0xC0DE5A5A
FREEZE_MAGIC = 0x5A5A
TRIGGER_OP = 0x66
TRIGGER_OPERAND = b"\x01"
PAYLOAD_BIN = Path(__file__).with_name("stage_b5_event_probe.bin")


class SnapshotInconsistent(RuntimeError):
    pass


def read32(cam: S5IIReadOnly, va: int) -> int:
    ops = bytes((0x00, 0x03)) + struct.pack("<Q", va)
    last = None
    for attempt in range(10):
        try:
            rcls, rbuf, ok = cam.xfer(0x08, 0x48, ops)
            if not ok or len(rbuf) < 9 or rbuf[3] != 0x49 or rbuf[4] != 0x03:
                raise RuntimeError(f"bad 0x48 reply at 0x{va:x}: {rbuf.hex()}")
            time.sleep(0.003)
            return int.from_bytes(rbuf[5:9], "little")
        except Exception as exc:  # noqa: BLE001
            last = exc
            try:
                cam.ep_in.read(cam.mps, timeout=20)
            except Exception:
                pass
            time.sleep(0.05 * (attempt + 1))
    assert last is not None
    raise last


def read_block(cam: S5IIReadOnly, va: int, length: int) -> bytes:
    return b"".join(read32(cam, va + off).to_bytes(4, "little")
                    for off in range(0, length, 4))


def write_block(cam: S5IIReadOnly, va: int, data: bytes) -> None:
    if len(data) & 1:
        raise ValueError("payload must be even length")
    base = index_from_va(va)
    for off in range(0, len(data), 2):
        value = int.from_bytes(data[off:off + 2], "little")
        last = None
        for attempt in range(6):
            try:
                write16(cam, base + off // 2, value)
                last = None
                break
            except Exception as exc:  # noqa: BLE001
                last = exc
                try:
                    cam.ep_in.read(cam.mps, timeout=20)
                except Exception:
                    pass
                time.sleep(0.05 * (attempt + 1))
        if last is not None:
            raise last
        time.sleep(0.002)


def decode_snap(w: list[int]) -> dict:
    raw = b"".join(x.to_bytes(4, "little") for x in w)
    return {
        "seq": w[0],
        "events": w[1],
        "last_w0": int.from_bytes(raw[8:10], "little"),
        "last_w1": int.from_bytes(raw[10:12], "little"),
        "last_w2": w[3],
        "last_x30": int.from_bytes(raw[16:24], "little"),
        "last_x3": int.from_bytes(raw[24:32], "little"),
        "reserved": raw[32:].hex(),
    }


def read_snapshot(read32_fn, attempts: int = 10) -> dict:
    for attempt in range(1, attempts + 1):
        seq1 = read32_fn(SNAP_VA)
        if seq1 & 1:
            continue
        words = [seq1]
        words.extend(read32_fn(SNAP_VA + i * 4) for i in range(1, SNAP_WORDS))
        seq2 = read32_fn(SNAP_VA)
        if seq1 == seq2 and not (seq2 & 1):
            d = decode_snap(words)
            d["read_attempts"] = attempt
            return d
    raise SnapshotInconsistent(
        f"snapshot remained inconsistent after {attempts} attempts")


def freeze(cam: S5IIReadOnly) -> None:
    write16(cam, index_from_va(FREEZE_VA), FREEZE_MAGIC)
    prev = read32(cam, SNAP_VA)
    for _ in range(20):
        time.sleep(0.01)
        cur = read32(cam, SNAP_VA)
        if cur == prev and not (cur & 1):
            return
        prev = cur
    raise SnapshotInconsistent("freeze did not quiesce the snapshot")


def resume(cam: S5IIReadOnly) -> None:
    write16(cam, index_from_va(FREEZE_VA), 0)
    time.sleep(0.01)


def snap(cam: S5IIReadOnly, attempts: int = 10) -> dict:
    return read_snapshot(lambda va: read32(cam, va), attempts)


def snap_frozen(cam: S5IIReadOnly, attempts: int = 10) -> dict:
    freeze(cam)
    try:
        return snap(cam, attempts)
    finally:
        resume(cam)


def report(cam: S5IIReadOnly, attempts: int = 10) -> dict:
    d = {
        "handler": read32(cam, HANDLER_VA),
        "site": read32(cam, SITE_VA),
        "tramp0": read32(cam, TRAMP_VA),
        "tramp1": read32(cam, TRAMP_VA + 4),
        "marker": read32(cam, MARKER_VA),
    }
    installed = d["site"] == SITE_HOOK
    if installed:
        d["snapshot"] = snap_frozen(cam, attempts)
    else:
        d["snapshot"] = snap(cam, attempts)
    return d


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--execute", action="store_true")
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--reset", action="store_true")
    ap.add_argument("--timeout", type=int, default=4000)
    ap.add_argument("--backup", default="stage_b5_event_backup.json")
    ap.add_argument("--attempts", type=int, default=10)
    a = ap.parse_args()

    payload = PAYLOAD_BIN.read_bytes()
    if len(payload) > 0x2D0 or len(payload) & 1:
        raise SystemExit(f"bad payload size {len(payload)}")

    cam = S5IIReadOnly(timeout=a.timeout)
    try:
        before = report(cam, a.attempts)
        print(json.dumps(before, indent=2))
        if a.check:
            ok = before["site"] == SITE_HOOK
            print("HOOK:", "INSTALLED" if ok else "NOT_INSTALLED")
            return 0 if ok else 2

        if a.reset:
            if before["site"] != SITE_HOOK:
                raise SystemExit("REFUSING: hook not installed")
            freeze(cam)
            try:
                for off in range(0, 64, 2):
                    write16(cam, index_from_va(SNAP_CACHED_VA + off), 0)
            finally:
                resume(cam)
            print(json.dumps(report(cam, a.attempts), indent=2))
            return 0

        if before["handler"] != HANDLER_ORIG:
            raise SystemExit("REFUSING: op handler not stock")
        if before["site"] != SITE_STOCK:
            raise SystemExit("REFUSING: PWCH site not stock")
        if before["tramp0"] or before["tramp1"]:
            raise SystemExit("REFUSING: trampoline not zero")
        cave = read_block(cam, PAYLOAD_VA, 0x40)
        if any(cave):
            raise SystemExit("REFUSING: code cave head not zero")
        print("payload sha256", hashlib.sha256(payload).hexdigest())
        if not a.execute:
            print("DRY RUN: no writes sent; add --execute")
            return 0

        Path(a.backup).write_text(json.dumps({
            "payload_va": hex(PAYLOAD_VA), "handler_va": hex(HANDLER_VA),
            "handler_orig": hex(HANDLER_ORIG), "site_va": hex(SITE_VA),
            "site_stock": hex(SITE_STOCK), "snap_va": hex(SNAP_VA),
            "payload_sha256": hashlib.sha256(payload).hexdigest(),
            "payload_hex": payload.hex()}, indent=2) + "\n")
        print("writing payload...")
        write_block(cam, PAYLOAD_VA, payload)
        print("writing branch...")
        write_block(cam, HANDLER_VA, BRANCH_WORD.to_bytes(4, "little"))
        if read_block(cam, PAYLOAD_VA, 0x40) != payload[:0x40]:
            raise SystemExit("payload head readback mismatch")
        checks = [(0x120, payload[0x120:0x124]),
                  (0x1A4, payload[0x1A4:0x1A8]),
                  (0x218, payload[0x218:0x21C]),
                  (0x21C, payload[0x21C:0x220])]
        for off, want in checks:
            got = read32(cam, PAYLOAD_VA + off).to_bytes(4, "little")
            if got != want:
                raise SystemExit(f"payload readback mismatch at +0x{off:x}")
        print("triggering...")
        try:
            rcls, rbuf, ok = cam.xfer(0x08, TRIGGER_OP, TRIGGER_OPERAND)
            print(f"trigger cls=0x{rcls:02x} ok={ok} {rbuf[:32].hex()}")
        except Exception as exc:  # noqa: BLE001
            print(f"trigger: {fmt_err(exc)}")
        after = report(cam, a.attempts)
        print(json.dumps(after, indent=2))
        ok = (after["marker"] == SUCCESS and after["handler"] == HANDLER_ORIG
              and after["site"] == SITE_HOOK)
        print("RESULT:", "PASS" if ok else "FAIL")
        if not ok:
            print("site modified; power-cycle")
            return 1
        print("B5 hook installed. Run idle/still/video tests, then --check.")
        return 0
    finally:
        cam.close()


if __name__ == "__main__":
    sys.exit(main())

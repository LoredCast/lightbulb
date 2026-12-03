#!/usr/bin/env python3
"""Stage B3f: cumulative PWCH sampler with freeze, reset, and strict read.

Every 8th TSK4302 call the hook reads only PWCH0..7 TRG/PWLSIZE and updates a
60-byte cumulative snapshot. It deliberately does not read PWINTFLG,
PWBANKMONI, PWSAA0, P2M, or CNTVCT.

  python3 stage_b3f_probe.py --execute
  python3 stage_b3f_probe.py --check
  python3 stage_b3f_probe.py --reset
  python3 stage_b3f_probe.py --self-test

The host writes 0x5A5A to snapshot +40 to freeze updates, reads the static
snapshot, then writes 0 to resume.

No hardware register is written. No external RAM page is used.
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
SITE_VA = 0x1_1D0ABA10
SITE_STOCK = 0x97FFFCAC
SITE_HOOK = 0x94B11228
COUNTER_VA = 0x4_1FCF02A0
MARKER_VA = 0x4_1FCF02C0
SNAP_VA = 0x4_1FCF0264
SNAP_WORDS = 15
# Host writes use the cached alias; the hook reads the uncached alias.
FREEZE_VA = 0x1_1FCF028C
FREEZE_MAGIC = 0x5A5A
SNAP_CACHED_VA = 0x1_1FCF0264
TRAMP_VA = 0x1_1FCF02B0
SUCCESS = 0xC0DE5A5A
TRIGGER_OP = 0x66
TRIGGER_OPERAND = b"\x01"
PAYLOAD_BIN = Path(__file__).with_name("stage_b3e_probe.bin")
PWCH_BASE = 0x16007000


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


class SnapshotInconsistent(RuntimeError):
    """The seqlock snapshot could not be read consistently."""


def decode_snap(w: list[int]) -> dict:
    if len(w) != SNAP_WORDS:
        raise ValueError(f"expected {SNAP_WORDS} words, got {len(w)}")
    return {
        "seq": w[0], "samples": w[1], "active_mask": w[2],
        "active_hits": w[3], "last_ch": w[4], "last_trg": w[5],
        "last_lsize": w[6], "max_lsize": w[7],
        "first_ch": w[8], "first_lsize": w[9],
        "unused_10": w[10], "unused_11": w[11],
        "unused_12": w[12], "unused_13": w[13], "unused_14": w[14],
    }


def read_snapshot(read32_fn, attempts: int = 10) -> dict:
    """Read the snapshot with a full seqlock check.

    Sequence is read first, then all 15 words, then sequence is read again.
    A read is accepted only when the first and final sequence numbers match
    and are even. If every attempt fails, raise SnapshotInconsistent; never
    silently return a torn snapshot.
    """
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


def snap(cam: S5IIReadOnly, attempts: int = 10) -> dict:
    return read_snapshot(lambda va: read32(cam, va), attempts)


def freeze(cam: S5IIReadOnly) -> None:
    write16(cam, index_from_va(FREEZE_VA), FREEZE_MAGIC)
    time.sleep(0.2)


def resume(cam: S5IIReadOnly) -> None:
    write16(cam, index_from_va(FREEZE_VA), 0)
    time.sleep(0.01)


def snap_frozen(cam: S5IIReadOnly, attempts: int = 10) -> dict:
    freeze(cam)
    try:
        return read_snapshot(lambda va: read32(cam, va), attempts)
    finally:
        resume(cam)


def reset_snapshot(cam: S5IIReadOnly) -> None:
    """Freeze the hook, clear the 60-byte snapshot, then resume."""
    freeze(cam)
    try:
        # Clear all 32-bit words except the freeze control at +40.
        for off in range(0, 0x3C, 2):
            if off in (40, 42):
                continue
            write16(cam, index_from_va(SNAP_CACHED_VA + off), 0)
        # The hook expects 0xFF for "no active channel yet".
        write16(cam, index_from_va(SNAP_CACHED_VA + 16), 0x00FF)
        write16(cam, index_from_va(SNAP_CACHED_VA + 32), 0x00FF)
    finally:
        # Clearing +40 resumes the hook.
        write16(cam, index_from_va(SNAP_CACHED_VA + 40), 0)
    time.sleep(0.05)


def self_test() -> int:
    """Offline tests for the strict seqlock reader."""
    good = [10, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14]
    mem = {SNAP_VA + i * 4: good[i] for i in range(SNAP_WORDS)}

    def fake_read(va: int) -> int:
        return mem[va]

    d = read_snapshot(fake_read, 3)
    assert d["seq"] == 10 and d["samples"] == 1

    # Writer increments seq after the first data word: must be rejected.
    state = {"calls": 0, "seq": 10, "data": list(good)}
    def torn_read(va: int) -> int:
        if va == SNAP_VA:
            state["calls"] += 1
            if state["calls"] == 2:
                state["seq"] += 1
                state["data"][2] += 1
            return state["seq"]
        return state["data"][(va - SNAP_VA) // 4]

    try:
        read_snapshot(torn_read, 3)
    except SnapshotInconsistent:
        pass
    else:
        raise AssertionError("torn snapshot was accepted")

    # One inconsistent attempt followed by a stable one: must recover.
    state = {"calls": 0, "seq": 10, "data": list(good)}
    def retry_read(va: int) -> int:
        if va == SNAP_VA:
            state["calls"] += 1
            if state["calls"] == 2:
                state["seq"] = 11       # writer starts
            elif state["calls"] == 3:
                state["seq"] = 12       # writer finishes
            return state["seq"]
        return state["data"][(va - SNAP_VA) // 4]

    d = read_snapshot(retry_read, 3)
    assert d["read_attempts"] == 2
    print("self-test: PASS")
    return 0


def live_pwch(cam: S5IIReadOnly) -> list[dict]:
    out = []
    for ch in range(8):
        base = PWCH_BASE + ch * 0x100
        out.append({"ch": ch, "trg": read32(cam, base),
                    "pwlsize": read32(cam, base + 0x80)})
    return out


def report(cam: S5IIReadOnly, with_live: bool = False,
           attempts: int = 10) -> dict:
    d = {
        "counter": read32(cam, COUNTER_VA),
        "marker": read32(cam, MARKER_VA),
        "handler": read32(cam, HANDLER_VA),
        "site": read32(cam, SITE_VA),
        "tramp0": read32(cam, TRAMP_VA),
        "tramp1": read32(cam, TRAMP_VA + 4),
    }
    installed = (d["site"] == SITE_HOOK
                 and d["tramp0"] == 0x58000050
                 and d["tramp1"] == 0xD61F0200)
    if installed:
        d["snapshot"] = snap_frozen(cam, attempts)
        d["snapshot_frozen"] = True
    else:
        d["snapshot"] = snap(cam, attempts)
        d["snapshot_frozen"] = False
    if with_live:
        d["live_idle_pwch"] = live_pwch(cam)
    return d


def verdict(s: dict) -> str:
    if s.get("active_mask") or s.get("active_hits") or s.get("max_lsize"):
        return "ACTIVE"
    return "NO_ACTIVE"


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--execute", action="store_true")
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--timeout", type=int, default=4000)
    ap.add_argument("--backup", default="stage_b3f_backup.json")
    ap.add_argument("--attempts", type=int, default=10)
    ap.add_argument("--self-test", action="store_true")
    ap.add_argument("--reset", action="store_true")
    a = ap.parse_args()

    if a.self_test:
        return self_test()

    payload = PAYLOAD_BIN.read_bytes()
    if len(payload) > 0x2D0 or len(payload) & 1:
        raise SystemExit(f"bad payload size {len(payload)}")

    cam = S5IIReadOnly(timeout=a.timeout)
    try:
        try:
            before = report(cam, with_live=True, attempts=a.attempts)
        except SnapshotInconsistent as exc:
            print(json.dumps({"error": "snapshot_inconsistent",
                              "detail": str(exc)}, indent=2))
            return 3
        print(json.dumps(before, indent=2))
        if a.check:
            s = before["snapshot"]
            print("VERDICT:", verdict(s))
            ok = (before["site"] == SITE_HOOK
                  and before["tramp0"] == 0x58000050
                  and before["tramp1"] == 0xD61F0200)
            print("HOOK:", "INSTALLED" if ok else "NOT_INSTALLED")
            return 0 if ok else 2

        if a.reset:
            if before["site"] != SITE_HOOK:
                raise SystemExit("REFUSING: hook not installed")
            reset_snapshot(cam)
            after = report(cam, with_live=True, attempts=a.attempts)
            print(json.dumps(after, indent=2))
            return 0

        if before["handler"] != HANDLER_ORIG:
            raise SystemExit("REFUSING: handler not stock")
        if before["site"] != SITE_STOCK:
            raise SystemExit("REFUSING: site not stock")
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
        # Verify only the head and the critical patched words; a full payload
        # readback stresses the service endpoint.
        if read_block(cam, PAYLOAD_VA, 0x40) != payload[:0x40]:
            raise SystemExit("payload head readback mismatch")
        checks = [(0x180, payload[0x180:0x184]),
                  (0x2A0, payload[0x2A0:0x2A4]),
                  (0x2B0, payload[0x2B0:0x2B4]),
                  (0x2B4, payload[0x2B4:0x2B8]),
                  (0x2B8, payload[0x2B8:0x2BC]),
                  (0x2BC, payload[0x2BC:0x2C0]),
                  (0x2C0, payload[0x2C0:0x2C4])]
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
        try:
            after = report(cam, with_live=True, attempts=a.attempts)
        except SnapshotInconsistent as exc:
            print(json.dumps({"error": "snapshot_inconsistent",
                              "detail": str(exc)}, indent=2))
            return 3
        print(json.dumps(after, indent=2))
        ok = (after["marker"] == SUCCESS and after["handler"] == HANDLER_ORIG
              and after["site"] == SITE_HOOK
              and after["tramp0"] == 0x58000050
              and after["tramp1"] == 0xD61F0200)
        print("RESULT:", "PASS" if ok else "FAIL")
        if not ok:
            if after["site"] == SITE_STOCK:
                try:
                    write_block(cam, HANDLER_VA, HANDLER_ORIG.to_bytes(4, "little"))
                    write_block(cam, PAYLOAD_VA, b"\x00" * len(payload))
                except Exception as exc:  # noqa: BLE001
                    print(f"restore failed: {fmt_err(exc)}", file=sys.stderr)
            else:
                print("site modified; power-cycle")
            return 1
        print("Hook installed. Record a short clip, press DISP once, stop, then --check.")
        print("Power-cycle after the test.")
        return 0
    finally:
        cam.close()


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Stage B3a: cumulative, seqlock PWCH/PWF snapshot in the code cave.

Every 8th TSK4302 call:
  - samples PWCH0..7 TRG/PWLSIZE/PWINTFLG, and active SA/bank,
  - accumulates active_seen and pwf_seen,
  - keeps max_lsize and the last active channel,
  - stores a 60-byte seqlock snapshot at 0x4_1FCF0264.

No hardware register is written. No external RAM page is used.

  python3 stage_b3_probe.py --execute
  python3 stage_b3_probe.py --check
"""
from __future__ import annotations
import argparse, json, struct, sys, time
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
TRAMP_VA = 0x1_1FCF02B0
SUCCESS = 0xC0DE5A5A
TRIGGER_OP = 0x66
TRIGGER_OPERAND = b"\x01"
PAYLOAD_BIN = Path(__file__).with_name("stage_b3a_probe.bin")


def read32(cam: S5IIReadOnly, va: int) -> int:
    ops = bytes((0x00, 0x03)) + struct.pack("<Q", va)
    last = None
    for attempt in range(8):
        try:
            rcls, rbuf, ok = cam.xfer(0x08, 0x48, ops)
            if not ok or len(rbuf) < 9 or rbuf[3] != 0x49 or rbuf[4] != 0x03:
                raise RuntimeError(f"bad 0x48 reply at 0x{va:x}: {rbuf.hex()}")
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
        for attempt in range(5):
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


def raw_snap(cam: S5IIReadOnly) -> tuple[int, dict]:
    w = [read32(cam, SNAP_VA + i * 4) for i in range(SNAP_WORDS)]
    return w[0], {"seq": w[0], "samples": w[1], "active_seen": w[2],
                  "pwf_seen": w[3], "last_ch": w[4], "last_trg": w[5],
                  "last_lsize": w[6], "last_sa_lo": w[7],
                  "last_sa_hi": w[8], "last_flags": w[9],
                  "max_lsize": w[10], "p2m_vw": w[11],
                  "p2m_hw": w[12], "cntvct_lo": w[13]}


def snap(cam: S5IIReadOnly) -> dict:
    last = None
    for _ in range(8):
        s1, d1 = raw_snap(cam)
        s2, d2 = raw_snap(cam)
        if s1 == s2 and not (s1 & 1):
            return d2
        last = d2
    return last if last is not None else {}


def report(cam: S5IIReadOnly) -> dict:
    return {"counter": read32(cam, COUNTER_VA), "marker": read32(cam, MARKER_VA),
            "handler": read32(cam, HANDLER_VA), "site": read32(cam, SITE_VA),
            "tramp0": read32(cam, TRAMP_VA), "tramp1": read32(cam, TRAMP_VA + 4),
            "snapshot": snap(cam)}


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--execute", action="store_true")
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--timeout", type=int, default=4000)
    ap.add_argument("--backup", default="stage_b3_backup.json")
    a = ap.parse_args()

    payload = PAYLOAD_BIN.read_bytes()
    if len(payload) > 0x2D0 or len(payload) & 1:
        raise SystemExit(f"bad payload size {len(payload)}")

    cam = S5IIReadOnly(timeout=a.timeout)
    try:
        before = report(cam)
        print(json.dumps(before, indent=2))
        if a.check:
            s = before["snapshot"]
            activity = bool(s.get("active_seen") or s.get("pwf_seen") or s.get("max_lsize"))
            return 0 if activity else 1

        if before["handler"] != HANDLER_ORIG:
            raise SystemExit("REFUSING: handler not stock")
        if before["site"] != SITE_STOCK:
            raise SystemExit("REFUSING: site not stock")
        if before["tramp0"] or before["tramp1"]:
            raise SystemExit("REFUSING: trampoline not zero")
        cave = read_block(cam, PAYLOAD_VA, 0x40)
        if any(cave):
            raise SystemExit("REFUSING: cave head not zero")
        print("payload sha256", __import__("hashlib").sha256(payload).hexdigest())
        if not a.execute:
            print("DRY RUN: no writes sent; add --execute")
            return 0

        Path(a.backup).write_text(json.dumps({
            "payload_va": hex(PAYLOAD_VA), "handler_va": hex(HANDLER_VA),
            "handler_orig": hex(HANDLER_ORIG), "site_va": hex(SITE_VA),
            "site_stock": hex(SITE_STOCK), "snap_va": hex(SNAP_VA),
            "payload_hex": payload.hex()}, indent=2) + "\n")
        print("writing payload...")
        write_block(cam, PAYLOAD_VA, payload)
        print("writing branch...")
        write_block(cam, HANDLER_VA, BRANCH_WORD.to_bytes(4, "little"))
        if read_block(cam, PAYLOAD_VA, len(payload)) != payload:
            raise SystemExit("payload readback mismatch")
        print("triggering...")
        try:
            rcls, rbuf, ok = cam.xfer(0x08, TRIGGER_OP, TRIGGER_OPERAND)
            print(f"trigger cls=0x{rcls:02x} ok={ok} {rbuf[:32].hex()}")
        except Exception as exc:  # noqa: BLE001
            print(f"trigger: {fmt_err(exc)}")
        after = report(cam)
        print(json.dumps(after, indent=2))
        ok = (after["marker"] == SUCCESS and after["handler"] == HANDLER_ORIG
              and after["site"] == SITE_HOOK and after["snapshot"].get("samples") == 0
              and after["snapshot"].get("last_ch") == 0xFF)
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
        print("Hook installed. Record with a DISP press, stop, then --check.")
        print("Power-cycle after the test.")
        return 0
    finally:
        cam.close()


if __name__ == "__main__":
    sys.exit(main())

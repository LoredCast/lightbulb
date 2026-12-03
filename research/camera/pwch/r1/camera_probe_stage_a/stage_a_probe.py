#!/usr/bin/env python3
"""Stage A: read-only TSK4302 heartbeat probe.

Installs a tiny hook at the TSK4302 input call site that increments a RAM
counter and tail-calls the stock handler. It writes no hardware register.
The op-0x66 handler is restored by the payload before it returns.

Usage:
  python3 stage_a_probe.py --execute     # install (requires camera in service mode)
  python3 stage_a_probe.py --check       # read counter/site after a recording
  python3 stage_a_probe.py               # dry-run/read-only report

AFTER THE TEST: power-cycle the camera. There is no in-place uninstall.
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
SITE_HOOK = 0x94B11218
COUNTER_VA = 0x4_1FCF0200
MARKER_VA = 0x4_1FCF02C0
TRAMP_VA = 0x1_1FCF0270
SUCCESS = 0xC0DE5A5A
FAILURE = 0xDEADBEEF
TRIGGER_OP = 0x66
TRIGGER_OPERAND = b"\x01"
PAYLOAD_BIN = Path(__file__).with_name("stage_a_probe.bin")


def read32(cam: S5IIReadOnly, va: int) -> int:
    ops = bytes((0x00, 0x03)) + struct.pack("<Q", va)
    last = None
    for attempt in range(8):
        try:
            rcls, rbuf, ok = cam.xfer(0x08, 0x48, ops)
            if not ok or len(rbuf) < 9 or rbuf[3] != 0x49 or rbuf[4] != 0x03:
                raise RuntimeError(f"bad 0x48 reply at 0x{va:x}: {rbuf.hex()}")
            return int.from_bytes(rbuf[5:9], "little")
        except Exception as exc:  # noqa: BLE001 - transient service timeout
            last = exc
            try:
                cam.ep_in.read(cam.mps, timeout=20)
            except Exception:
                pass
            time.sleep(0.05 * (attempt + 1))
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


def report(cam: S5IIReadOnly) -> dict:
    return {
        "counter": read32(cam, COUNTER_VA),
        "marker": read32(cam, MARKER_VA),
        "handler": read32(cam, HANDLER_VA),
        "site": read32(cam, SITE_VA),
        "tramp0": read32(cam, TRAMP_VA),
        "tramp1": read32(cam, TRAMP_VA + 4),
    }


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--execute", action="store_true", help="install the heartbeat hook")
    ap.add_argument("--check", action="store_true", help="read the counter and hook state")
    ap.add_argument("--timeout", type=int, default=3000)
    ap.add_argument("--backup", default="stage_a_backup.json")
    args = ap.parse_args()

    payload = PAYLOAD_BIN.read_bytes()
    if len(payload) > 0x2D0 or len(payload) & 1:
        raise SystemExit(f"bad payload size {len(payload)} (max 0x2D0, even)")

    cam = S5IIReadOnly(timeout=args.timeout)
    try:
        before = report(cam)
        print(json.dumps(before, indent=2))

        if args.check:
            print("COUNTER", before["counter"], "SITE", hex(before["site"]))
            return 0 if before["counter"] else 1

        if before["handler"] != HANDLER_ORIG:
            raise SystemExit("REFUSING: op 0x66 handler is not stock")
        if before["site"] != SITE_STOCK:
            raise SystemExit("REFUSING: TSK4302 site is not stock")
        if before["tramp0"] or before["tramp1"]:
            raise SystemExit("REFUSING: trampoline is not zero-filled")

        cave = read_block(cam, PAYLOAD_VA, 0x2D0)
        if any(cave):
            raise SystemExit("REFUSING: op 0x66 cave is not zero-filled")
        print(f"payload={len(payload)}B sha256_pending={__import__('hashlib').sha256(payload).hexdigest()}")

        if not args.execute:
            print("DRY RUN: no writes sent; add --execute")
            return 0

        backup = {"payload_va": hex(PAYLOAD_VA), "handler_va": hex(HANDLER_VA),
                  "handler_orig": hex(HANDLER_ORIG), "site_va": hex(SITE_VA),
                  "site_stock": hex(SITE_STOCK), "payload_hex": payload.hex()}
        Path(args.backup).write_text(json.dumps(backup, indent=2) + "\n")

        print("writing payload...")
        write_block(cam, PAYLOAD_VA, payload)
        print("writing op 0x66 branch...")
        write_block(cam, HANDLER_VA, BRANCH_WORD.to_bytes(4, "little"))
        if read_block(cam, PAYLOAD_VA, len(payload)) != payload:
            raise SystemExit("readback payload mismatch")

        print("triggering op 0x66...")
        try:
            rcls, rbuf, ok = cam.xfer(0x08, TRIGGER_OP, TRIGGER_OPERAND)
            print(f"trigger reply cls=0x{rcls:02x} ok={ok} {rbuf[:32].hex()}")
        except Exception as exc:  # noqa: BLE001 - expected while the handler runs
            print(f"trigger reply: {fmt_err(exc)}")

        after = report(cam)
        print(json.dumps(after, indent=2))
        ok = (after["marker"] == SUCCESS and after["handler"] == HANDLER_ORIG
              and after["site"] == SITE_HOOK and after["counter"] == 0)
        print("RESULT:", "PASS" if ok else "FAIL")
        if not ok:
            if after["site"] == SITE_STOCK:
                print("restoring op 0x66 handler/cave because the hook did not install")
                try:
                    write_block(cam, HANDLER_VA, HANDLER_ORIG.to_bytes(4, "little"))
                    write_block(cam, PAYLOAD_VA, b"\x00" * len(payload))
                except Exception as exc:  # noqa: BLE001
                    print(f"restore failed: {fmt_err(exc)}", file=sys.stderr)
            else:
                print("hook site is modified; power-cycle to restore")
            return 1
        print("Hook installed. Start/stop a short stock recording, then run --check.")
        print("Power-cycle the camera after the test; there is no in-place uninstall.")
        return 0
    finally:
        cam.close()


if __name__ == "__main__":
    sys.exit(main())

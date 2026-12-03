#!/usr/bin/env python3
"""Stage B: read-only PWCH ring sampler.

Installs the same volatile TSK4302 hook as Stage A, but every 64th call it
reads PWCH0..7/P2M0 and writes a 128-byte record into a reserved idle-ring page.
No hardware register is written.

Usage:
  python3 stage_b_probe.py --execute     # install
  python3 stage_b_probe.py --check       # read header/counter after recording
  python3 stage_b_probe.py --dump FILE   # read and decode the ring

After the test, power-cycle the camera. There is no in-place uninstall.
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
COUNTER_CACHED = 0x1_1FCF02A0
MARKER_VA = 0x4_1FCF02C0
TRAMP_VA = 0x1_1FCF02B0
SUCCESS = 0xC0DE5A5A
FAILURE = 0xDEADBEEF
RING_VA = 0x1_C6400000
RING_ALIAS = 0x4_C6400000
RING_MAGIC = 0x53544742
HEADER = 0x20
RECORD = 128
RECORDS = 64
RING_BYTES = HEADER + RECORD * RECORDS
TRIGGER_OP = 0x66
TRIGGER_OPERAND = b"\x01"
PAYLOAD_BIN = Path(__file__).with_name("stage_b_probe.bin")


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


def read16_75(cam: S5IIReadOnly, va: int) -> int:
    if va < 0x100000000 or va & 1:
        raise ValueError("0x75 VA must be even and >= 0x100000000")
    idx = (va - 0x100000000) // 2
    last = None
    for attempt in range(8):
        try:
            rcls, rbuf, ok = cam.xfer(0x08, 0x75, struct.pack("<I", idx))
            if not ok or len(rbuf) < 6 or rbuf[3] != 0x36:
                raise RuntimeError(f"bad 0x75 reply at 0x{va:x}: {rbuf.hex()}")
            return int.from_bytes(rbuf[4:6], "little")
        except Exception as exc:  # noqa: BLE001
            last = exc
            try:
                cam.ep_in.read(cam.mps, timeout=20)
            except Exception:
                pass
            time.sleep(0.04 * (attempt + 1))
    assert last is not None
    raise last


def read_bytes_75(cam: S5IIReadOnly, va: int, length: int) -> bytes:
    out = bytearray()
    for off in range(0, length, 2):
        out += read16_75(cam, va + off).to_bytes(2, "little")
    return bytes(out)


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


def header(cam: S5IIReadOnly) -> dict:
    b = read_bytes_75(cam, RING_VA, HEADER)
    magic, rsv, samples, index, vw, hw = struct.unpack_from("<6I", b, 0)
    return {"magic": magic, "reserved": rsv, "samples": samples, "index": index,
            "p2m_vw": vw, "p2m_hw": hw}


def report(cam: S5IIReadOnly) -> dict:
    return {"counter": read32(cam, COUNTER_VA), "marker": read32(cam, MARKER_VA),
            "handler": read32(cam, HANDLER_VA), "site": read32(cam, SITE_VA),
            "tramp0": read32(cam, TRAMP_VA), "tramp1": read32(cam, TRAMP_VA + 4),
            "header": header(cam)}


def dump(cam: S5IIReadOnly, out: Path) -> dict:
    h = header(cam)
    data = read_bytes_75(cam, RING_VA, RING_BYTES)
    out.write_bytes(data)
    recs = []
    for i in range(RECORDS):
        base = HEADER + i * RECORD
        chans = []
        for ch in range(8):
            o = base + ch * 16
            trg = data[o]
            flags = data[o + 1]
            lsize = struct.unpack_from("<H", data, o + 2)[0]
            sa_lo = struct.unpack_from("<I", data, o + 4)[0]
            sa_hi = struct.unpack_from("<I", data, o + 8)[0]
            chans.append({"trg": trg, "flg": flags & 0xF, "bank": flags >> 4,
                          "lsize": lsize, "sa": (sa_hi << 32) | sa_lo})
        recs.append({"slot": i, "ch": chans})
    return {"header": h, "records": recs}


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--execute", action="store_true")
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--dump", type=Path)
    ap.add_argument("--reset", action="store_true", help="reset ring header and decimation counter")
    ap.add_argument("--timeout", type=int, default=4000)
    ap.add_argument("--backup", default="stage_b_backup.json")
    a = ap.parse_args()

    payload = PAYLOAD_BIN.read_bytes()
    if len(payload) > 0x2D0 or len(payload) & 1:
        raise SystemExit(f"bad payload size {len(payload)}")

    cam = S5IIReadOnly(timeout=a.timeout)
    try:
        if a.dump:
            print(json.dumps(dump(cam, a.dump)["header"], indent=2))
            print(f"wrote {a.dump}")
            return 0

        if a.reset:
            write_block(cam, RING_VA + 8, b"\x00" * 8)
            write_block(cam, COUNTER_CACHED, b"\x00" * 4)
            print(json.dumps(header(cam), indent=2))
            return 0

        before = report(cam)
        print(json.dumps(before, indent=2))
        if a.check:
            return 0 if before["header"]["samples"] else 1

        if before["handler"] != HANDLER_ORIG:
            raise SystemExit("REFUSING: op 0x66 handler not stock")
        if before["site"] != SITE_STOCK:
            raise SystemExit("REFUSING: TSK4302 site not stock")
        if before["tramp0"] or before["tramp1"]:
            raise SystemExit("REFUSING: trampoline not zero")
        cave = read_block(cam, PAYLOAD_VA, 0x2D0)
        if any(cave):
            raise SystemExit("REFUSING: cave not zero")
        ring_head = read_bytes_75(cam, RING_VA, 0x20)
        if any(b not in (0x00, 0xFF) for b in ring_head):
            raise SystemExit("REFUSING: sample ring is not zero/FF-uninitialized")
        print("payload sha256", __import__("hashlib").sha256(payload).hexdigest())

        if not a.execute:
            print("DRY RUN: no writes sent; add --execute")
            return 0

        Path(a.backup).write_text(json.dumps({
            "payload_va": hex(PAYLOAD_VA), "handler_va": hex(HANDLER_VA),
            "handler_orig": hex(HANDLER_ORIG), "site_va": hex(SITE_VA),
            "site_stock": hex(SITE_STOCK), "ring_va": hex(RING_VA),
            "payload_hex": payload.hex()}, indent=2) + "\n")

        print("writing payload...")
        write_block(cam, PAYLOAD_VA, payload)
        print("writing op 0x66 branch...")
        write_block(cam, HANDLER_VA, BRANCH_WORD.to_bytes(4, "little"))
        if read_block(cam, PAYLOAD_VA, len(payload)) != payload:
            raise SystemExit("payload readback mismatch")

        print("triggering op 0x66...")
        try:
            rcls, rbuf, ok = cam.xfer(0x08, TRIGGER_OP, TRIGGER_OPERAND)
            print(f"trigger cls=0x{rcls:02x} ok={ok} {rbuf[:32].hex()}")
        except Exception as exc:  # noqa: BLE001
            print(f"trigger: {fmt_err(exc)}")

        after = report(cam)
        print(json.dumps(after, indent=2))
        ok = (after["marker"] == SUCCESS and after["handler"] == HANDLER_ORIG
              and after["site"] == SITE_HOOK and after["header"]["magic"] == RING_MAGIC
              and after["header"]["samples"] == 0)
        print("RESULT:", "PASS" if ok else "FAIL")
        if not ok:
            if after["site"] == SITE_STOCK:
                try:
                    write_block(cam, HANDLER_VA, HANDLER_ORIG.to_bytes(4, "little"))
                    write_block(cam, PAYLOAD_VA, b"\x00" * len(payload))
                except Exception as exc:  # noqa: BLE001
                    print(f"restore failed: {fmt_err(exc)}", file=sys.stderr)
            else:
                print("hook site modified; power-cycle to restore")
            return 1
        print("Hook installed. Record with a DISP press, stop, then --check.")
        print("Power-cycle the camera after the test.")
        return 0
    finally:
        cam.close()


if __name__ == "__main__":
    sys.exit(main())

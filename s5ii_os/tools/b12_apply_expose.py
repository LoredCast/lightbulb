#!/usr/bin/env python3
"""B12 T1a apply: upload the 296-byte exposure-only payload to the op-0x66
cave, arm the handler branch, trigger once, verify the four words and the
handler, then clear the cave.

Read-only preflight is mandatory.  This changes only volatile DRAM:
  gate 0x1D063FCC, P001 0x1E75722C, UI 0x1FA016D8, format buffer 0x1F9FEF48.
No flash, EEPROM, NAND, sensor, or persistent write.
"""
from __future__ import annotations
import argparse, json, struct, sys, time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from s5ii_usb_check import S5IIReadOnly  # noqa: E402
import s5ii_m5_fbscan as fb  # noqa: E402

PAYLOAD = ROOT / "s5ii_os" / "build" / "prores_raw_expose.bin"
MARKER_VA = 0x1_1FCF02C0
MARKER = 0x50524150
STOCK = {
    0x1_1D063FCC: 0xD2804861,
    0x1_1E75722C: 0x0000FFFF,
    0x1_0FA016D8: 0x010181EF,
    0x1_0F9FEF48: 0x0004000B,
}
PATCH = {
    0x1_1D063FCC: 0xD2804821,
    0x1_1E75722C: 0xFFFF0158,
    0x1_0FA016D8: 0x01010158,
    0x1_0F9FEF48: 0x00040009,
}
HANDLER_VA = 0x1_1FCF02D0
HANDLER = 0xAA0003E4
CAVE = 0x1_1FCF0000
CAVE_LEN = 0x2D0


def r32(cam, va: int) -> int:
    time.sleep(0.02)
    return fb.read32_75(cam, va)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--execute", action="store_true")
    ap.add_argument("--confirm", default="")
    args = ap.parse_args()
    if not args.execute:
        print("DRY RUN: add --execute --confirm APPLY-T1A")
        return 0
    if args.confirm != "APPLY-T1A":
        raise SystemExit("confirmation token must be APPLY-T1A")

    data = PAYLOAD.read_bytes()
    if len(data) != 296:
        raise SystemExit(f"payload size {len(data)} != 296")
    if len(data) > fb.PAYLOAD_LIMIT:
        raise SystemExit("payload exceeds cave limit")

    cam = S5IIReadOnly(timeout=8000)
    out: dict = {"steps": [], "ok": False}
    try:
        # 1. Stock preflight.
        pre = {}
        for va, want in STOCK.items():
            got = r32(cam, va)
            pre[f"0x{va:x}"] = {"want": f"0x{want:08x}", "got": f"0x{got:08x}",
                               "ok": got == want}
        handler = r32(cam, HANDLER_VA)
        cave0 = r32(cam, CAVE)
        pre["handler"] = {"want": f"0x{HANDLER:08x}", "got": f"0x{handler:08x}",
                          "ok": handler == HANDLER}
        pre["cave_first4"] = {"want": "0x0", "got": f"0x{cave0:08x}", "ok": cave0 == 0}
        out["preflight"] = pre
        if not all(v["ok"] for v in pre.values()):
            out["stage"] = "preflight-failed"
            print(json.dumps(out, indent=2))
            return 1

        # 2. Upload payload and verify.
        fb.write_block(cam, CAVE, data)
        back = fb.read_block(cam, CAVE, len(data))
        if back != data:
            out["stage"] = "upload-mismatch"
            print(json.dumps(out, indent=2))
            return 1
        out["steps"].append("upload-ok")

        # 3. Arm and trigger once.
        fb.arm_branch(cam)
        out["steps"].append("armed")
        trig = fb.trigger(cam)
        out["trigger"] = repr(trig)
        out["steps"].append("triggered")

        # 4. Wait for the marker.
        marker = 0
        deadline = time.time() + 5.0
        while time.time() < deadline:
            marker = r32(cam, MARKER_VA)
            if marker == MARKER:
                break
            time.sleep(0.05)
        out["marker"] = f"0x{marker:08x}"
        handler_after = r32(cam, HANDLER_VA)
        out["handler_after"] = f"0x{handler_after:08x}"
        words = {}
        for va, want in PATCH.items():
            got = r32(cam, va)
            words[f"0x{va:x}"] = {"want": f"0x{want:08x}", "got": f"0x{got:08x}",
                                  "ok": got == want}
        out["words"] = words
        ok = (marker == MARKER and handler_after == HANDLER
              and all(v["ok"] for v in words.values()))
        out["ok"] = ok
        out["stage"] = "applied" if ok else "verify-failed"

        # 5. Clear the cave only after the handler is stock.
        if handler_after == HANDLER:
            fb.write_block(cam, CAVE, b"\x00" * CAVE_LEN)
            out["cave_cleared"] = not any(fb.read_block(cam, CAVE, CAVE_LEN))
        print(json.dumps(out, indent=2))
        return 0 if ok else 1
    finally:
        try:
            cam.close()
        except Exception:
            pass


if __name__ == "__main__":
    raise SystemExit(main())

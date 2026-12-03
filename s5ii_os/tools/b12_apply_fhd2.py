#!/usr/bin/env python3
"""B12 T1e apply: FHD RAW with master f2=4 + mode row 1920x1080.

The payload re-applies the seven T1b words and redirects the 600 Mbps SD
speed-class branch at 0x1CF8546C to the 'gate passed' continuation.  All
writes are volatile DRAM.
"""
from __future__ import annotations
import argparse, json, time
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from s5ii_usb_check import S5IIReadOnly  # noqa: E402
import s5ii_m5_fbscan as fb  # noqa: E402

PAYLOAD = ROOT / "s5ii_os" / "build" / "prores_raw_fhd2.bin"
MARKER_VA = 0x1_1FCF02C0
MARKER = 0x50524150
HANDLER_VA = 0x1_1FCF02D0
HANDLER = 0xAA0003E4
CAVE = 0x1_1FCF0000
CAVE_LEN = 0x2D0
TARGET = {
    0x1_1D063FCC: 0xD2804821,
    0x1_1E75722C: 0xFFFF0158,
    0x1_0FA016D8: 0x01010158,
    0x1_0F9FEF48: 0x00040009,
    0x1_0FA52140: 0x00000004,
    0x1_0FA5214C: 0x00000258,
    0x1_1E6CA8F0: 0x23C34600,
    0x1_1DC3D1CC: 0x00000780,
    0x1_1DC3D1D0: 0x00000438,
    0x1_1DC3D1F4: 0x23C34600,
    0x1_1CF8546C: 0x17FFFFB0,
    0x1_15D71B18: 0x005A005A,
}
ALLOWED = {
    0x1_1D063FCC: (0xD2804861, 0xD2804821),
    0x1_1E75722C: (0x0000FFFF, 0xFFFF0158),
    0x1_0FA016D8: (0x010181EF, 0x01010158),
    0x1_0F9FEF48: (0x0004000B, 0x00040009),
    0x1_0FA52140: (0x0000000A, 0x00000004),
    0x1_0FA5214C: (0x000008A7, 0x00000258),
    0x1_1E6CA8F0: (0x840637C0, 0x23C34600),
    0x1_1DC3D1CC: (0x00001660, 0x00000780),
    0x1_1DC3D1D0: (0x00000BD0, 0x00000438),
    0x1_1DC3D1F4: (0x840533EB, 0x23C34600),
    0x1_1CF8546C: (0x90000000, 0x17FFFFB0),
    0x1_15D71B18: (0x0000001E, 0x005A005A),
}


def r32(cam, va: int) -> int:
    time.sleep(0.02)
    return fb.read32_75(cam, va)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--execute", action="store_true")
    ap.add_argument("--confirm", default="")
    args = ap.parse_args()
    if not args.execute:
        print("DRY RUN: add --execute --confirm APPLY-T1E-FHD2")
        return 0
    if args.confirm != "APPLY-T1E-FHD2":
        raise SystemExit("confirmation token must be APPLY-T1E-FHD2")

    data = PAYLOAD.read_bytes()
    if len(data) > 0x2C0:
        raise SystemExit(f"payload {len(data)} overlaps the cave save area")

    cam = S5IIReadOnly(timeout=8000)
    out: dict = {"steps": [], "ok": False}
    try:
        pre = {}
        for va, allowed in ALLOWED.items():
            got = r32(cam, va)
            pre[f"0x{va:x}"] = {"got": f"0x{got:08x}",
                                "allowed": [f"0x{x:08x}" for x in allowed],
                                "ok": got in allowed}
        handler = r32(cam, HANDLER_VA)
        cave0 = r32(cam, CAVE)
        pre["handler"] = {"got": f"0x{handler:08x}", "ok": handler == HANDLER}
        pre["cave_first4"] = {"got": f"0x{cave0:08x}", "ok": cave0 == 0}
        out["preflight"] = pre
        if not all(v["ok"] for v in pre.values()):
            out["stage"] = "preflight-failed"
            print(json.dumps(out, indent=2))
            return 1

        fb.write_block(cam, CAVE, data)
        back = fb.read_block(cam, CAVE, len(data))
        if back != data:
            out["stage"] = "upload-mismatch"
            print(json.dumps(out, indent=2))
            return 1
        out["steps"].append("upload-ok")

        fb.arm_branch(cam)
        out["steps"].append("armed")
        out["trigger"] = repr(fb.trigger(cam))
        out["steps"].append("triggered")

        marker = 0
        deadline = time.time() + 5.0
        while time.time() < deadline:
            marker = r32(cam, MARKER_VA)
            if marker == MARKER:
                break
            time.sleep(0.05)
        handler_after = r32(cam, HANDLER_VA)
        words = {}
        for va, want in TARGET.items():
            got = r32(cam, va)
            words[f"0x{va:x}"] = {"want": f"0x{want:08x}", "got": f"0x{got:08x}",
                                  "ok": got == want}
        ok = (marker == MARKER and handler_after == HANDLER
              and all(v["ok"] for v in words.values()))
        out.update({"marker": f"0x{marker:08x}",
                    "handler_after": f"0x{handler_after:08x}",
                    "words": words, "ok": ok,
                    "stage": "applied" if ok else "verify-failed"})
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

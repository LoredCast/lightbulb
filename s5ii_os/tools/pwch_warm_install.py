#!/usr/bin/env python3
"""Install the warm-switch PWCH sampler hook in Service Mode.

Read-only preflight, then op-0x76 upload + op-0x66 trigger.  Leaves the hook
resident at 0x1FCF0130 and the TSK4302 sites patched.  The log ring is at
0x1C8C0F800.
"""
from __future__ import annotations
import argparse, json, time
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from s5ii_usb_check import S5IIReadOnly  # noqa: E402
import s5ii_m5_fbscan as fb  # noqa: E402

PAYLOAD = ROOT / "s5ii_os" / "build" / "pwch_warm_hook.bin"
HANDLER_VA = 0x1_1FCF02D0
HANDLER = 0xAA0003E4
CAVE = 0x1_1FCF0000
SITE_A = 0x1_1D0ABA10
SITE_B = 0x1_1D0ABB80
STOCK_A = 0x97FFFCAC
STOCK_B = 0x97F09EBC
PATCH_A = 0x94B111C8
PATCH_B = 0x94B1116C
MARKER_VA = 0x1_1FCF02C0
MARKER = 0x50574152
LOG = 0x1_C8C0F800


def r32(cam, va: int) -> int:
    time.sleep(0.02)
    return fb.read32_75(cam, va)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--execute", action="store_true")
    ap.add_argument("--confirm", default="")
    args = ap.parse_args()
    if not args.execute:
        print("DRY RUN: add --execute --confirm INSTALL-PWCH-WARM")
        return 0
    if args.confirm != "INSTALL-PWCH-WARM":
        raise SystemExit("confirmation token must be INSTALL-PWCH-WARM")

    data = PAYLOAD.read_bytes()
    if len(data) > 0x2C0:
        raise SystemExit(f"payload {len(data)} overlaps the cave save area")

    cam = S5IIReadOnly(timeout=8000)
    out: dict = {"ok": False}
    try:
        pre = {
            "handler": r32(cam, HANDLER_VA),
            "site_a": r32(cam, SITE_A),
            "site_b": r32(cam, SITE_B),
            "cave0": r32(cam, CAVE),
        }
        out["preflight"] = {k: f"0x{v:08x}" for k, v in pre.items()}
        if pre["handler"] != HANDLER or pre["site_a"] != STOCK_A or pre["site_b"] != STOCK_B:
            out["stage"] = "preflight-failed"
            print(json.dumps(out, indent=2))
            return 1

        # Clear the 2 KiB log ring.
        fb.write_block(cam, LOG, b"\x00" * 0x800)
        out["log_zeroed"] = r32(cam, LOG) == 0

        # Upload the installer and verify.
        fb.write_block(cam, CAVE, data)
        back = fb.read_block(cam, CAVE, len(data))
        if back != data:
            out["stage"] = "upload-mismatch"
            print(json.dumps(out, indent=2))
            return 1
        out["upload_ok"] = True

        fb.arm_branch(cam)
        out["trigger"] = repr(fb.trigger(cam))

        marker = 0
        deadline = time.time() + 5.0
        while time.time() < deadline:
            marker = r32(cam, MARKER_VA)
            if marker == MARKER:
                break
            time.sleep(0.05)
        out["marker"] = f"0x{marker:08x}"
        out["handler_after"] = f"0x{r32(cam, HANDLER_VA):08x}"
        out["site_a_after"] = f"0x{r32(cam, SITE_A):08x}"
        out["site_b_after"] = f"0x{r32(cam, SITE_B):08x}"

        # Let the hook run for ~1 s, then read the log index and first entry.
        time.sleep(1.0)
        idx = r32(cam, LOG)
        out["log_index"] = idx
        out["log_entry0"] = [f"0x{r32(cam, LOG + 0x10 + i * 4):08x}" for i in range(6)]

        ok = (marker == MARKER and out["handler_after"] == f"0x{HANDLER:08x}"
              and out["site_a_after"] == f"0x{PATCH_A:08x}"
              and out["site_b_after"] == f"0x{PATCH_B:08x}")
        out["ok"] = ok
        out["stage"] = "installed" if ok else "verify-failed"
        print(json.dumps(out, indent=2))
        return 0 if ok else 1
    finally:
        try:
            cam.close()
        except Exception:
            pass


if __name__ == "__main__":
    raise SystemExit(main())

#!/usr/bin/env python3
"""
Lightbulb Studio USB helper.

A deliberately tiny line-protocol wrapper around the proven Lightbulb USB
transport, so the native app can talk to the camera until the vendor protocol
is ported to C++. All checks (guardrails, preconditions, backups, verification,
RIG! mailbox handling) lives in the app. This helper only moves bytes:

  -> {"op":"read","va":<int>,"len":<int>}      <- {"ok":true,"hex":"..."}   op 0x75 (DRAM)
  -> {"op":"read_u32","va":<int>}              <- {"ok":true,"hex":"..."}   op 0x48 (MMIO)
  -> {"op":"write_u32","va":<int>,"val":<int>} <- {"ok":true}               op 0x76 (DRAM)
  -> {"op":"run66"}                            <- {"ok":true}               op 0x66
  -> {"op":"close"}                            (exits)

On start it prints one hello line: {"ok":true,"backend":...} or {"ok":false,"error":"..."}.

Two transport generations are supported:
  * current:  s5ii_usb_check.S5IIReadOnly + s5ii_m5_fbscan.read_bytes75 / read32
              + write_block (s5ii_poke76.write16), exactly as rig.py uses them
  * legacy:   s5ii_m5_fbscan.S5II() with read_mem_75 / read_u32 / write_u32
"""

import argparse
import json
import struct
import sys

UNCACHED_DELTA = 0x3_00000000


def reply(obj):
    sys.stdout.write(json.dumps(obj) + "\n")
    sys.stdout.flush()


def is_mmio(va):
    return 0x16000000 <= va < 0x17000000


class Current:
    name = "s5ii_usb_check + fbscan (op 0x75/0x48/0x76)"

    def __init__(self, fb):
        from s5ii_usb_check import S5IIReadOnly  # type: ignore

        self.fb = fb
        self.cam = S5IIReadOnly(timeout=8000)

    def read(self, va, n):
        return self.fb.read_bytes75(self.cam, va, n)

    def read_u32(self, va):
        return self.fb.read32(self.cam, va) & 0xFFFFFFFF

    def write_u32(self, va, val):
        if is_mmio(va):
            raise ValueError("MMIO writes are not available over op 0x76")
        if 0x4_00000000 <= va < 0x5_00000000:
            va -= UNCACHED_DELTA  # rig.py writes through the cached 0x1_ alias
        if not 0x1_00000000 <= va < 0x2_00000000:
            raise ValueError(f"op 0x76 write needs a DRAM address, got 0x{va:x}")
        self.fb.write_block(self.cam, va, struct.pack("<I", val & 0xFFFFFFFF))

    def run66(self):
        from s5ii_usb_check import build_frame  # type: ignore

        self.cam.setup(0)
        self.cam.ep_out.write(build_frame(0x08, 0x66, b"\x01"), timeout=self.cam.timeout)
        self.fb.read_one_frame(self.cam, self.cam.timeout)

    def close(self):
        self.cam.close()


class Legacy:
    name = "s5ii_m5_fbscan.S5II (legacy)"

    def __init__(self, fb):
        self.dev = fb.S5II()

    def read(self, va, n):
        return self.dev.read_mem_75(va, n)

    def read_u32(self, va):
        return self.dev.read_u32(va) & 0xFFFFFFFF

    def write_u32(self, va, val):
        self.dev.write_u32(va, val & 0xFFFFFFFF)

    def close(self):
        self.dev.close()


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--tools", required=True, help="path to s5ii_os/tools")
    ap.add_argument("--repo", default="", help="Lightbulb checkout root (where s5ii_usb_check.py lives)")
    args = ap.parse_args()
    for p in (args.repo, args.tools):
        if p:
            sys.path.insert(0, p)

    try:
        import s5ii_m5_fbscan as fb  # type: ignore

        if hasattr(fb, "read_bytes75"):
            dev = Current(fb)
        elif hasattr(fb, "S5II"):
            dev = Legacy(fb)
        else:
            raise RuntimeError("s5ii_m5_fbscan has neither read_bytes75 nor S5II")
    except Exception as exc:  # no camera, no permissions, missing pyusb or modules, ...
        reply({"ok": False, "error": f"Camera not reachable: {type(exc).__name__}: {exc}"})
        return 1
    reply({"ok": True, "backend": dev.name})

    try:
        for line in sys.stdin:
            line = line.strip()
            if not line:
                continue
            try:
                req = json.loads(line)
                op = req.get("op")
                if op == "close":
                    break
                if op == "read":
                    n = int(req["len"])
                    if not 0 < n <= 1024:
                        raise ValueError("len must be 1..1024")
                    reply({"ok": True, "hex": bytes(dev.read(int(req["va"]), n)).hex()})
                elif op == "read_u32":
                    va = int(req["va"])
                    if not is_mmio(va):
                        raise ValueError("read_u32 is MMIO only")
                    reply({"ok": True, "hex": struct.pack("<I", dev.read_u32(va)).hex()})
                elif op == "write_u32":
                    dev.write_u32(int(req["va"]), int(req["val"]))
                    reply({"ok": True})
                elif op == "run66":
                    if not hasattr(dev, "run66"):
                        raise ValueError("these USB tools are too old to apply recording modes")
                    dev.run66()
                    reply({"ok": True})
                else:
                    reply({"ok": False, "error": f"unknown op {op!r}"})
            except Exception as exc:
                reply({"ok": False, "error": f"{type(exc).__name__}: {exc}"})
    finally:
        try:
            dev.close()
        except Exception:
            pass
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

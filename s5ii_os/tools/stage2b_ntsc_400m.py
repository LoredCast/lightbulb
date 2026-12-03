#!/usr/bin/env python3
"""
Stage 2b — NTSC MOV 400 Mbps All-I (0x00A2) volatile gate experiment.

Writes exactly three live structures, with stock-byte checks and restore:

  1. P001 pair 0 (sacrificial MP4 Lite pair):
       VA 0x1_1E75_70E0, stock 0x01F8/0x81F8 -> 0x00A2/0x80A2
  2. NTSC MOV template index 1 (hidden bit-15 alternate):
       VA 0x1_0FA0_0348, stock 0x8138/vis=1 -> 0x00A2/vis=1
  3. Live NTSC MOV buffer index 1 (same hidden alternate):
       VA 0x1_0F9F_F0A8, stock 0x8138/vis=1 -> 0x00A2/vis=4

No flash, EEPROM, calibration, boot-chain, or op 0x9C access. DRAM only.
The patch is reversible by `--restore`; battery pull is the final fallback.

This is a rung-4 live-structure volatile experiment. `--apply` requires
`--approve-stage2b` and the exact confirmation token.
"""

from __future__ import annotations

import argparse
import json
import struct
import sys
import time
from datetime import datetime, timezone
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT))

from s5ii_usb_check import S5IIReadOnly  # noqa: E402
from s5ii_poke76 import (  # noqa: E402
    index_from_va,
    read16,
    read32_cached,
    write16,
)

P001_VA = 0x1_1E75_70E0
TEMPLATE_VA = 0x1_0FA0_0348
LIVE_VA = 0x1_0F9F_F0A8

MODEL_VA = 0x1_0F93_601C
SYSFREQ_VA = 0x1_16D2_DBB4
FMT_VA = 0x1_1609_1ADA
HANDLER_VA = 0x1_1FCF_02D0
SITE_A_VA = 0x1_1D0A_BA10
SITE_B_VA = 0x1_1D0A_BB80

P001_SENTINEL_VA = P001_VA + 166 * 2
P001_00A2_INDEX = 0
P001_00A2_OFFSET = P001_00A2_INDEX * 4

STOCK = {
    P001_VA: bytes.fromhex("f8 01 f8 81"),
    TEMPLATE_VA: bytes.fromhex("38 81 01 01" + "00" * 12),
    LIVE_VA: bytes.fromhex("38 81 01 01" + "00" * 12),
}

PATCH = {
    P001_VA: bytes.fromhex("a2 00 a2 80"),
    TEMPLATE_VA: bytes.fromhex("a2 00 01 01" + "00" * 12),
    LIVE_VA: bytes.fromhex("a2 00 04 01" + "00" * 12),
}

LOG_PATH = Path(__file__).resolve().parents[2] / "research" / "evidence" / "stage2b_ntsc_400m_2026-11-28.json"


class Stage2B:
    def __init__(self, timeout: int = 1500) -> None:
        self.cam = S5IIReadOnly(cfg_val=0, timeout=timeout)

    def close(self) -> None:
        self.cam.close()

    def read_u16(self, va: int) -> int:
        return read16(self.cam, index_from_va(va))[0]

    def read_bytes(self, va: int, length: int) -> bytes:
        out = bytearray()
        for i in range(0, length, 2):
            out += struct.pack("<H", self.read_u16(va + i))
        return bytes(out)

    def write_bytes(self, va: int, data: bytes) -> None:
        if len(data) % 2:
            raise ValueError("write length must be even")
        for i in range(0, len(data), 2):
            value = struct.unpack_from("<H", data, i)[0]
            write16(self.cam, index_from_va(va + i), value)
            time.sleep(0.003)

    def read_state(self) -> dict:
        model = self.read_u16(MODEL_VA)
        sysfreq = self.read_u16(SYSFREQ_VA)
        fmt = self.read_u16(FMT_VA) & 0xFF
        return {
            "model": model,
            "sys_freq": sysfreq,
            "active_fmt": fmt,
            "handler": read32_cached(self.cam, HANDLER_VA),
            "site_a": read32_cached(self.cam, SITE_A_VA),
            "site_b": read32_cached(self.cam, SITE_B_VA),
            "p001": self.read_bytes(P001_VA, 4),
            "template": self.read_bytes(TEMPLATE_VA, 16),
            "live": self.read_bytes(LIVE_VA, 16),
            "p001_sentinel": self.read_u16(P001_SENTINEL_VA),
        }

    def preflight(self) -> tuple[bool, list[str]]:
        st = self.read_state()
        errs: list[str] = []
        if st["model"] != 0x0157:
            errs.append(f"model: expected 0x0157, got 0x{st['model']:04x}")
        if st["sys_freq"] != 0:
            errs.append(f"sys_freq: expected 0 (NTSC), got 0x{st['sys_freq']:04x}")
        if st["active_fmt"] != 6:
            errs.append(f"active_fmt: expected 6 (MOV), got 0x{st['active_fmt']:02x}")
        if st["handler"] != 0xAA0003E4:
            errs.append(f"handler: expected 0xAA0003E4, got 0x{st['handler']:08x}")
        if st["site_a"] != 0x97FFFCAC:
            errs.append(f"site_a: expected 0x97FFFCAC, got 0x{st['site_a']:08x}")
        if st["site_b"] != 0x97F09EBC:
            errs.append(f"site_b: expected 0x97F09EBC, got 0x{st['site_b']:08x}")
        for name, va in (("p001", P001_VA), ("template", TEMPLATE_VA), ("live", LIVE_VA)):
            if st[name] != STOCK[va]:
                errs.append(
                    f"{name}: stock mismatch at 0x{va:x}: "
                    f"{st[name].hex(' ')} != {STOCK[va].hex(' ')}"
                )
        if st["p001_sentinel"] != 0xFFFF:
            errs.append(f"P001 sentinel: expected 0xFFFF, got 0x{st['p001_sentinel']:04x}")
        return not errs, errs

    def apply(self) -> dict:
        ok, errs = self.preflight()
        if not ok:
            return {"ok": False, "stage": "preflight", "errors": errs}

        before = self.read_state()
        try:
            self.write_bytes(P001_VA, PATCH[P001_VA])
            self.write_bytes(TEMPLATE_VA, PATCH[TEMPLATE_VA])
            self.write_bytes(LIVE_VA, PATCH[LIVE_VA])
            after = self.read_state()
            for name, va in (("p001", P001_VA), ("template", TEMPLATE_VA), ("live", LIVE_VA)):
                if after[name] != PATCH[va]:
                    raise RuntimeError(
                        f"{name} readback mismatch: {after[name].hex(' ')}"
                    )
            return {
                "ok": True,
                "stage": "applied",
                "before": self._json_state(before),
                "after": self._json_state(after),
                "writes": [
                    {"va": f"0x{P001_VA:x}", "stock": STOCK[P001_VA].hex(), "patch": PATCH[P001_VA].hex()},
                    {"va": f"0x{TEMPLATE_VA:x}", "stock": STOCK[TEMPLATE_VA].hex(), "patch": PATCH[TEMPLATE_VA].hex()},
                    {"va": f"0x{LIVE_VA:x}", "stock": STOCK[LIVE_VA].hex(), "patch": PATCH[LIVE_VA].hex()},
                ],
            }
        except Exception as exc:
            restore = self.restore()
            return {
                "ok": False,
                "stage": "apply-failed-and-restored",
                "error": str(exc),
                "restore": restore,
            }

    def restore(self) -> dict:
        try:
            before = self.read_state()
            for va, data in STOCK.items():
                self.write_bytes(va, data)
            after = self.read_state()
            ok = all(after[name] == STOCK[va] for name, va in (("p001", P001_VA), ("template", TEMPLATE_VA), ("live", LIVE_VA)))
            return {
                "ok": ok,
                "stage": "restored" if ok else "restore-mismatch",
                "before": self._json_state(before),
                "after": self._json_state(after),
            }
        except Exception as exc:
            return {"ok": False, "stage": "restore-failed", "error": str(exc)}

    @staticmethod
    def _json_state(st: dict) -> dict:
        return {
            "model": f"0x{st['model']:04x}",
            "sys_freq": st["sys_freq"],
            "active_fmt": st["active_fmt"],
            "handler": f"0x{st['handler']:08x}",
            "site_a": f"0x{st['site_a']:08x}",
            "site_b": f"0x{st['site_b']:08x}",
            "p001": st["p001"].hex(),
            "template": st["template"].hex(),
            "live": st["live"].hex(),
            "p001_sentinel": f"0x{st['p001_sentinel']:04x}",
        }


def main() -> int:
    ap = argparse.ArgumentParser(description="Stage 2b NTSC 400M All-I volatile experiment")
    mode = ap.add_mutually_exclusive_group()
    mode.add_argument("--status", action="store_true", help="read-only state dump")
    mode.add_argument("--apply", action="store_true", help="apply the three writes")
    mode.add_argument("--restore", action="store_true", help="restore the three stock regions")
    ap.add_argument("--approve-stage2b", action="store_true")
    ap.add_argument("--confirm", default="")
    ap.add_argument("--timeout", type=int, default=1500)
    args = ap.parse_args()

    exp = Stage2B(timeout=args.timeout)
    try:
        if args.status or not (args.apply or args.restore):
            st = exp.read_state()
            ok, errs = exp.preflight()
            print(json.dumps({"preflight_ok": ok, "errors": errs, "state": exp._json_state(st)}, indent=2))
            return 0 if ok else 1

        if args.apply:
            if not args.approve_stage2b or args.confirm != "stage2b-ntsc-400m":
                print(
                    "Refusing: --apply requires --approve-stage2b and "
                    "--confirm stage2b-ntsc-400m",
                    file=sys.stderr,
                )
                return 2
            result = exp.apply()
        else:
            result = exp.restore()

        result["utc"] = datetime.now(timezone.utc).isoformat()
        LOG_PATH.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
        print(json.dumps(result, indent=2))
        return 0 if result.get("ok") else 1
    finally:
        exp.close()


if __name__ == "__main__":
    raise SystemExit(main())

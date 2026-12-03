#!/usr/bin/env python3
"""
Stage 3a — ProRes format/whitelist menu test. NO RECORDING.

Two live substitutions, with stock-byte checks and restore:

  1. Recording File Format buffer slot 0:
       VA 0x1_0F9F_EF48, stock 0x000B/vis=4 -> 0x0009/vis=4
  2. P001 pair[10] (zero-loss duplicate):
       VA 0x1_1E75_7108, stock 0x0038/0x8038 -> 0x01EF/0x81EF

The target quality is 0x01EF, FHD 1920x1080 29.97p ProRes 422 151 Mbps
(f2=4, SD-eligible). Do NOT start recording. This only tests the format menu,
whitelist acceptance, and quality fallback. The ProRes codec is not booted.

No flash, EEPROM, calibration, boot-chain, or op 0x9C access. DRAM only.
`--apply` requires `--approve-stage3a` and the exact confirmation token.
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

FORMAT_VA = 0x1_0F9F_EF48
FORMAT_PRE_SENTINEL_VA = 0x1_0F9F_EF38
FORMAT_POST_SENTINEL_VA = 0x1_0F9F_EF78
P001_VA = 0x1_1E75_7108
PRORES_TP_ENTRY_VA = 0x1_0FA0_16C8  # prores_ntsc[30], expected 0x01EF

MODEL_VA = 0x1_0F93_601C
SYSFREQ_VA = 0x1_16D2_DBB4
FMT_VA = 0x1_1609_1ADA
PROXY_VA = 0x1_1609_26B2
HANDLER_VA = 0x1_1FCF_02D0
SITE_A_VA = 0x1_1D0A_BA10
SITE_B_VA = 0x1_1D0A_BB80

STOCK = {
    FORMAT_VA: bytes.fromhex("0b 00 04 00" + "00" * 12),
    P001_VA: bytes.fromhex("38 00 38 80"),
}
PATCH = {
    FORMAT_VA: bytes.fromhex("09 00 04 00" + "00" * 12),
    P001_VA: bytes.fromhex("ef 01 ef 81"),
}

LOG_PATH = Path(__file__).resolve().parents[2] / "research" / "evidence" / "stage3a_prores_menu_2026-11-28.json"


class Stage3A:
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
        for i in range(0, len(data), 2):
            write16(self.cam, index_from_va(va + i), struct.unpack_from("<H", data, i)[0])
            time.sleep(0.003)

    def read_state(self) -> dict:
        return {
            "model": self.read_u16(MODEL_VA),
            "sys_freq": self.read_u16(SYSFREQ_VA),
            "active_fmt": self.read_u16(FMT_VA) & 0xFF,
            "proxy": self.read_u16(PROXY_VA) & 0xFF,
            "handler": struct.unpack("<I", self.read_bytes(HANDLER_VA, 4))[0],
            "site_a": struct.unpack("<I", self.read_bytes(SITE_A_VA, 4))[0],
            "site_b": struct.unpack("<I", self.read_bytes(SITE_B_VA, 4))[0],
            "format": self.read_bytes(FORMAT_VA, 16),
            "p001_pair10": self.read_bytes(P001_VA, 4),
            "format_pre_sentinel": self.read_u16(FORMAT_PRE_SENTINEL_VA),
            "format_post_sentinel": self.read_u16(FORMAT_POST_SENTINEL_VA),
            "prores_tpl_01ef": self.read_u16(PRORES_TP_ENTRY_VA),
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
        if st["proxy"] != 0:
            errs.append(f"proxy: expected 0 (OFF), got 0x{st['proxy']:02x}")
        if st["handler"] != 0xAA0003E4:
            errs.append(f"handler: expected 0xAA0003E4, got 0x{st['handler']:08x}")
        if st["site_a"] != 0x97FFFCAC:
            errs.append(f"site_a: expected 0x97FFFCAC, got 0x{st['site_a']:08x}")
        if st["site_b"] != 0x97F09EBC:
            errs.append(f"site_b: expected 0x97F09EBC, got 0x{st['site_b']:08x}")
        for name, va in (("format", FORMAT_VA), ("p001_pair10", P001_VA)):
            if st[name] != STOCK[va]:
                errs.append(f"{name}: stock mismatch at 0x{va:x}: {st[name].hex(' ')}")
        if st["format_pre_sentinel"] != 0xFFFF:
            errs.append(f"format pre-sentinel: expected 0xFFFF, got 0x{st['format_pre_sentinel']:04x}")
        if st["format_post_sentinel"] != 0xFFFF:
            errs.append(f"format post-sentinel: expected 0xFFFF, got 0x{st['format_post_sentinel']:04x}")
        if st["prores_tpl_01ef"] != 0x01EF:
            errs.append(f"prores template [30]: expected 0x01EF, got 0x{st['prores_tpl_01ef']:04x}")
        return not errs, errs

    def apply(self) -> dict:
        ok, errs = self.preflight()
        if not ok:
            return {"ok": False, "stage": "preflight", "errors": errs}
        before = self.read_state()
        try:
            self.write_bytes(FORMAT_VA, PATCH[FORMAT_VA])
            self.write_bytes(P001_VA, PATCH[P001_VA])
            after = self.read_state()
            for name, va in (("format", FORMAT_VA), ("p001_pair10", P001_VA)):
                if after[name] != PATCH[va]:
                    raise RuntimeError(f"{name} readback mismatch: {after[name].hex(' ')}")
            return {
                "ok": True,
                "stage": "applied-no-recording",
                "before": self._json_state(before),
                "after": self._json_state(after),
                "writes": [
                    {"va": f"0x{FORMAT_VA:x}", "stock": STOCK[FORMAT_VA].hex(), "patch": PATCH[FORMAT_VA].hex()},
                    {"va": f"0x{P001_VA:x}", "stock": STOCK[P001_VA].hex(), "patch": PATCH[P001_VA].hex()},
                ],
                "warning": "DO NOT RECORD. This is the format/quality menu test only.",
            }
        except Exception as exc:
            restore = self.restore()
            return {"ok": False, "stage": "apply-failed-and-restored", "error": str(exc), "restore": restore}

    def restore(self) -> dict:
        try:
            before = self.read_state()
            for va, data in STOCK.items():
                self.write_bytes(va, data)
            after = self.read_state()
            ok = all(after[name] == STOCK[va] for name, va in (("format", FORMAT_VA), ("p001_pair10", P001_VA)))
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
            "proxy": st["proxy"],
            "handler": f"0x{st['handler']:08x}",
            "site_a": f"0x{st['site_a']:08x}",
            "site_b": f"0x{st['site_b']:08x}",
            "format": st["format"].hex(),
            "p001_pair10": st["p001_pair10"].hex(),
            "format_pre_sentinel": f"0x{st['format_pre_sentinel']:04x}",
            "format_post_sentinel": f"0x{st['format_post_sentinel']:04x}",
            "prores_tpl_01ef": f"0x{st['prores_tpl_01ef']:04x}",
        }


def main() -> int:
    ap = argparse.ArgumentParser(description="Stage 3a ProRes format/whitelist menu test (no recording)")
    mode = ap.add_mutually_exclusive_group()
    mode.add_argument("--status", action="store_true", help="read-only state dump")
    mode.add_argument("--apply", action="store_true", help="apply the two substitutions")
    mode.add_argument("--restore", action="store_true", help="restore the two stock regions")
    ap.add_argument("--approve-stage3a", action="store_true")
    ap.add_argument("--confirm", default="")
    ap.add_argument("--timeout", type=int, default=1500)
    args = ap.parse_args()

    exp = Stage3A(timeout=args.timeout)
    try:
        if args.status or not (args.apply or args.restore):
            st = exp.read_state()
            ok, errs = exp.preflight()
            print(json.dumps({"preflight_ok": ok, "errors": errs, "state": exp._json_state(st)}, indent=2))
            return 0 if ok else 1

        if args.apply:
            if not args.approve_stage3a or args.confirm != "stage3a-prores-menu":
                print(
                    "Refusing: --apply requires --approve-stage3a and "
                    "--confirm stage3a-prores-menu",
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

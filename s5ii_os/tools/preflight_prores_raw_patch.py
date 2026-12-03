#!/usr/bin/env python3
"""Read-only live preflight for the ProRes RAW six-location patch.

Connects to the S5 II service interface (04DA:2370), reads the exact stock words
through op 0x75, and prints PASS/FAIL. It does not write anything.

Run this before loading the T1 payload. It deliberately refuses to proceed if
any stock anchor, model, firmware, format, or proxy state differs.
"""
from __future__ import annotations

import argparse
import json
import struct
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT))

from s5ii_poke76 import index_from_va, read16  # noqa: E402
from s5ii_usb_check import S5IIReadOnly  # noqa: E402

MODEL_VA = 0x1_0F93_601C
FW_VA = 0x1_0F93_6008
SYSFREQ_VA = 0x1_16D2_DBB4
FMT_VA = 0x1_1609_1ADA
PROXY_VA = 0x1_1609_26B2
HANDLER_VA = 0x1_1FCF_02D0
CAVE_VA = 0x1_1FCF_0000
CAVE_SIZE = 720
MASTER_VA = 0x1_0FA52138
DESCRIPTOR_VA = 0x1_1E6CA8D8
GATE_VA = 0x1_1D063FCC
P001_VA = 0x1_1E757108
P001_SENTINEL_VA = 0x1_1E75722C
P002_FIRST_VA = 0x1_1E757230
UI_VA = 0x1_0FA016D8
FMTBUF_VA = 0x1_0F9F_EF48
EEP_FMT_VA = 0x1_0F81_F0C6
EEP_QUAL_VA = 0x1_0F81_FB80

EXPECT = {
    "model": 0x0157,
    "fw_low16": 0x0374,
    "sys_freq": 0,
    "active_fmt": 6,
    "proxy": 0,
    "handler": 0xAA0003E4,
    "master": bytes.fromhex(
        "58 01 00 00 09 00 00 00 0a 00 00 00 00 00 00 00"
        "01 00 00 00 a7 08 00 00 01 00 00 00 02 00 00 00"
        "03 00 00 00 02 00 00 00"
    ),
    "descriptor": bytes.fromhex(
        "b1 03 00 00 0a 00 00 00 00 00 00 00 10 00 00 00"
        "04 00 00 00 04 00 00 00 c0 37 06 84 02 00 00 00"
        "16 00 00 00 01 00 00 00 00 00 00 00 01 30 00 00"
        "01 30 00 00 52 44 47 00 42 00 00 00"
    ),
    "gate": 0xD2804861,
    "p001": bytes.fromhex("38 00 38 80"),
    "p001_sentinel": bytes.fromhex("ff ff 00 00"),
    "p002_first": bytes.fromhex("f9 01 f9 81"),
    "ui": bytes.fromhex("ef 81 01 01"),
    "fmtbuf": bytes.fromhex("0b 00 04 00"),
}


def read_bytes(cam, va: int, length: int) -> bytes:
    out = bytearray()
    for off in range(0, length, 2):
        value, _ = read16(cam, index_from_va(va + off))
        out += struct.pack("<H", value)
    return bytes(out)


def read_u32(cam, va: int) -> int:
    return struct.unpack("<I", read_bytes(cam, va, 4))[0]


def optional_read_bytes(cam, va: int, length: int):
    try:
        return read_bytes(cam, va, length)
    except Exception:
        return None


def main() -> int:
    ap = argparse.ArgumentParser(description="Read-only ProRes RAW patch preflight")
    ap.add_argument("--json", metavar="PATH")
    ap.add_argument("--timeout", type=int, default=1500)
    args = ap.parse_args()

    cam = S5IIReadOnly(cfg_val=0, timeout=args.timeout)
    errors: list[str] = []
    state: dict = {}
    try:
        state["model"] = read_u32(cam, MODEL_VA) & 0xFFFF
        state["fw"] = read_u32(cam, FW_VA)
        state["fw_low16"] = state["fw"] & 0xFFFF
        state["sys_freq"] = read_u32(cam, SYSFREQ_VA) & 0xFFFF
        state["active_fmt"] = read_u32(cam, FMT_VA) & 0xFF
        state["proxy"] = read_u32(cam, PROXY_VA) & 0xFF
        state["handler"] = read_u32(cam, HANDLER_VA)
        state["master"] = read_bytes(cam, MASTER_VA, 40)
        state["descriptor"] = read_bytes(cam, DESCRIPTOR_VA, 60)
        state["gate"] = read_u32(cam, GATE_VA)
        state["p001"] = read_bytes(cam, P001_VA, 4)
        state["p001_sentinel"] = read_bytes(cam, P001_SENTINEL_VA, 4)
        state["p002_first"] = read_bytes(cam, P002_FIRST_VA, 4)
        state["ui"] = read_bytes(cam, UI_VA, 4)
        state["fmtbuf"] = read_bytes(cam, FMTBUF_VA, 4)
        state["eep_fmt"] = optional_read_bytes(cam, EEP_FMT_VA, 2)
        state["eep_qual"] = optional_read_bytes(cam, EEP_QUAL_VA, 2)
        state["cave_all"] = read_bytes(cam, CAVE_VA, CAVE_SIZE)
    finally:
        cam.close()

    for key in ("model", "fw_low16", "sys_freq", "active_fmt", "proxy",
                "handler", "gate"):
        if state[key] != EXPECT[key]:
            errors.append(f"{key}: got {state[key]!r}, expect {EXPECT[key]!r}")
    for key in ("master", "descriptor", "p001", "p001_sentinel", "p002_first", "ui", "fmtbuf"):
        if state[key] != EXPECT[key]:
            errors.append(f"{key}: got {state[key].hex(' ')}, expect {EXPECT[key].hex(' ')}")
    if any(state["cave_all"]):
        nz = sum(1 for b in state["cave_all"] if b)
        errors.append(f"cave not fully zero: {nz}/{CAVE_SIZE} nonzero bytes")

    report = {
        "ok": not errors,
        "errors": errors,
        "state": {
            "model": f"0x{state['model']:04x}",
            "fw": f"0x{state['fw']:08x}",
            "sys_freq": state["sys_freq"],
            "active_fmt": state["active_fmt"],
            "proxy": state["proxy"],
            "handler": f"0x{state['handler']:08x}",
            "gate": f"0x{state['gate']:08x}",
            "master": state["master"].hex(),
            "descriptor": state["descriptor"].hex(),
            "p001": state["p001"].hex(),
            "p001_sentinel": state["p001_sentinel"].hex(),
            "p002_first": state["p002_first"].hex(),
            "ui": state["ui"].hex(),
            "fmtbuf": state["fmtbuf"].hex(),
            "eep_fmt": state["eep_fmt"].hex() if state["eep_fmt"] is not None else "unavailable",
            "eep_qual": state["eep_qual"].hex() if state["eep_qual"] is not None else "unavailable",
            "cave_sha256": __import__("hashlib").sha256(state["cave_all"]).hexdigest(),
            "cave_nonzero": sum(1 for b in state["cave_all"] if b),
        },
    }
    print(json.dumps(report, indent=2))
    if args.json:
        Path(args.json).parent.mkdir(parents=True, exist_ok=True)
        Path(args.json).write_text(json.dumps(report, indent=2) + "\n")
    return 0 if not errors else 1


if __name__ == "__main__":
    sys.exit(main())

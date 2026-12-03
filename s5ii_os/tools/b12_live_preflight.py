#!/usr/bin/env python3
"""B12 T1a live read-only preflight (Service Mode 04DA:2370).

Reads only; no op 0x76 write and no op 0x66 trigger.  Uses stable op 0x75
2-byte reads and reports the stock words that T1a would change, plus the
quality/master/descriptor/mode-row anchors.
"""
from __future__ import annotations
import json, struct, sys, time

sys.path.insert(0, str(__import__('pathlib').Path(__file__).resolve().parents[2]))
from s5ii_usb_check import S5IIReadOnly  # noqa: E402
import s5ii_m5_fbscan as fb  # noqa: E402

MODEL_VA = 0x1_0F93_601C
FW_VA = 0x1_0F93_6008
SYSFREQ_VA = 0x1_16D2_DBB4
FMT_VA = 0x1_1609_1ADA
HANDLER_VA = 0x1_1FCF_02D0
CAVE_VA = 0x1_1FCF_0000
GATE_VA = 0x1_1D063FCC
P001_VA = 0x1_1E75722C
UI_VA = 0x1_0FA016D8
FMTBUF_VA = 0x1_0F9FEF48
MASTER_F2_VA = 0x1_0FA52140
MASTER_F5_VA = 0x1_0FA5214C
DESC_BPS_VA = 0x1_1E6CA8F0
DESC_PROF_VA = 0x1_1E6CA910
MODE_VA = 0x1_1DC3D1A0
EEP_FMT_VA = 0x1_0F81_F0C6
EEP_QUAL_VA = 0x1_0F81_FB80

EXPECT = {
    "model": 0x0157,
    "fw_low16": 0x0374,
    "sys_freq": 0,
    "handler": 0xAA0003E4,
    "cave_first4": 0,
    "gate": 0xD2804861,
    "p001": 0x0000FFFF,
    "ui": 0x010181EF,
    "fmtbuf": 0x0004000B,
    "master_f2": 0x0A,
    "master_f5": 2215,
    "desc_bps": 0x840637C0,
    "desc_profile": 0x42,
    "mode_w": 5728,
    "mode_h": 3024,
    "mode_f3c": 9,
    "mode_bps": 0x840533EB,
}


def main() -> int:
    cam = S5IIReadOnly(timeout=8000)
    out: dict[str, int | str | None] = {}
    errors: list[str] = []

    def r32(va: int) -> int | None:
        try:
            time.sleep(0.02)
            return fb.read32_75(cam, va)
        except Exception as exc:  # noqa: BLE001
            errors.append(f"0x{va:x}: {type(exc).__name__}: {exc}")
            return None

    def r16(va: int) -> int | None:
        try:
            time.sleep(0.02)
            return int.from_bytes(fb.read_bytes75(cam, va, 2), "little")
        except Exception as exc:  # noqa: BLE001
            errors.append(f"0x{va:x}: {type(exc).__name__}: {exc}")
            return None

    out["model"] = r16(MODEL_VA)
    fw = r32(FW_VA)
    out["fw_low16"] = fw & 0xFFFF if fw is not None else None
    out["sys_freq"] = r16(SYSFREQ_VA)
    fmt = r32(FMT_VA)
    out["active_fmt"] = fmt & 0xFF if fmt is not None else None
    out["handler"] = r32(HANDLER_VA)
    cave = r32(CAVE_VA)
    out["cave_first4"] = cave
    out["gate"] = r32(GATE_VA)
    out["p001"] = r32(P001_VA)
    out["ui"] = r32(UI_VA)
    out["fmtbuf"] = r32(FMTBUF_VA)
    out["master_f2"] = r32(MASTER_F2_VA)
    out["master_f5"] = r32(MASTER_F5_VA)
    out["desc_bps"] = r32(DESC_BPS_VA)
    out["desc_profile"] = r32(DESC_PROF_VA)
    out["mode_w"] = r32(MODE_VA + 0x2C)
    out["mode_h"] = r32(MODE_VA + 0x30)
    out["mode_f3c"] = r32(MODE_VA + 0x3C)
    out["mode_bps"] = r32(MODE_VA + 0x54)
    out["eep_fmt"] = r16(EEP_FMT_VA)
    out["eep_qual"] = r16(EEP_QUAL_VA)

    fails = []
    for key, want in EXPECT.items():
        got = out.get(key)
        if got != want:
            fails.append(f"{key}: expected {want!r}, got {got!r}")

    result = {
        "ok": not fails and not errors,
        "fails": fails,
        "errors": errors,
        "state": {k: (f"0x{v:x}" if isinstance(v, int) else v) for k, v in out.items()},
    }
    print(json.dumps(result, indent=2))
    cam.close()
    return 0 if result["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())

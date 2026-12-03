#!/usr/bin/env python3
"""Read-only active-recording snapshot for B20.

Reads mode pointers, TDNRFRM, TDNR0 Wght, pq_3dnr ctx, pq_r2y ctx, and the
pq_pro_b2b ELF struct. No writes, no op 0x76, no op 0x66.
"""
from __future__ import annotations

import argparse
import json
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from s5ii_usb_check import S5IIReadOnly  # noqa: E402
import s5ii_m5_fbscan as fb  # noqa: E402

MODEL_VA = 0x1_0F93_601C
FW_VA = 0x1_0F93_6008

REGIONS = [
    ("imx410_timing_bss", 0x1_172B_1140, 0x100),
    ("imx410_commit_ptrs", 0x1_172B_1498, 0x10),
    ("imx410_crop_bss", 0x1_172C_1FC0, 0x80),
    ("pq_r2y_main_ctx", 0x1_10C8_9898, 0xE0),
    ("pq_pro_b2b_elf_ctx", 0x1_10C8_5C68, 0x140),
    ("pq_3dnr_live_ctx", 0x1_10C8_9638, 0x90),
]
MMIO = [("tdnr_frm", 0x162C_0040, 4), ("tdnr_wght", 0x162C_04B0, 0x58)]


def dram(cam, va, length):
    out = bytearray()
    pos = 0
    while pos < length:
        n = min(64, length - pos)
        out += fb.read_bytes75(cam, va + pos, n)
        pos += n
        time.sleep(0.003)
    return bytes(out)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--label", required=True)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--timeout", type=int, default=4000)
    args = ap.parse_args()

    cam = S5IIReadOnly(timeout=args.timeout)
    out = {"schema": "s5ii-b20-active-recording-v1", "label": args.label,
           "regions": {}, "mmio": {}, "errors": []}
    try:
        model = int.from_bytes(fb.read_bytes75(cam, MODEL_VA, 2), "little")
        fw = int.from_bytes(fb.read_bytes75(cam, FW_VA, 4), "little") & 0xFFFF
        out["model"] = f"0x{model:x}"
        out["fw_low16"] = f"0x{fw:x}"
        for name, va, length in REGIONS:
            try:
                out["regions"][name] = {"va_hex": f"0x{va:x}",
                                        "bytes": dram(cam, va, length).hex()}
            except Exception as exc:  # noqa: BLE001
                out["errors"].append(f"{name}: {type(exc).__name__}: {exc}")
                break
        for name, va, length in MMIO:
            if out["errors"]:
                break
            try:
                words = [fb.read32(cam, va + off) for off in range(0, length, 4)]
                out["mmio"][name] = [f"0x{w:08x}" for w in words]
            except Exception as exc:  # noqa: BLE001
                out["errors"].append(f"{name}: {type(exc).__name__}: {exc}")
    finally:
        cam.close()

    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(out, indent=2) + "\n")
    print(json.dumps({k: out[k] for k in ("label", "model", "errors")}, indent=1))
    if "imx410_commit_ptrs" in out["regions"]:
        b = bytes.fromhex(out["regions"]["imx410_commit_ptrs"]["bytes"])
        for i, off in enumerate((0, 8)):
            ptr = int.from_bytes(b[off:off + 8], "little")
            idx = (ptr - 0x1_1EAD_94B0) // 0xC0 if ptr >= 0x1_1EAD_94B0 else None
            print(f"ptr{i} 0x{ptr:x} mode_idx {idx}")
    if "tdnr_frm" in out["mmio"]:
        print("TDNRFRM", out["mmio"]["tdnr_frm"][0])
    if "tdnr_wght" in out["mmio"]:
        w = [int(x, 16) for x in out["mmio"]["tdnr_wght"]]
        print("TDNR0 ch0", w[0:5])
    if "pq_r2y_main_ctx" in out["regions"]:
        b = bytes.fromhex(out["regions"]["pq_r2y_main_ctx"]["bytes"])
        print("a74 bucket", int.from_bytes(b[0xD8:0xDC], "little"))
    if "pq_pro_b2b_elf_ctx" in out["regions"]:
        b = bytes.fromhex(out["regions"]["pq_pro_b2b_elf_ctx"]["bytes"])
        print("b2b elf_en", b[0x34:0x38].hex(), "scaled", list(b[0x9E:0xC0]))
    return 0 if not out["errors"] else 1


if __name__ == "__main__":
    raise SystemExit(main())

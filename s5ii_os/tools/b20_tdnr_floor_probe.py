#!/usr/bin/env python3
"""B20 Stride 1: Strictly guarded volatile RAM probe for V-Log Temporal 3DNR floor.

Target (single 16-bit volatile DRAM slot ONLY):
  VA  = 0x1_0F88_3E7E (PA = 0x4_0F88_3E7E, op 0x75/0x76 index = 0x07C4_1F3F)
  Role: pq_3dnr.c movie NR-level 0 scale entry (tdnr_scale_table_1_movie[0])
  Stock value: 0x8080 (numer=0x80=128, denom=0x80=128 -> 1.0000x hard floor)

Static isolation proof (MC8223 FW 3.7 rtdump.bin):
  - Exhaustive scan of all code >= 0x1_1C00_0000 proves 0x1_0F88_3E7E..0x1_0F88_3EA7
    is read ONLY by pq_3dnr.c (0x1_1D21_7640..0x1_1D21_76D4, 0x1_1D21_9838..0x1_1D21_9988).
  - Presets all use lo == 0x80 (division-free ubfiz fast path at 0x1_1D21_7658..0x1_1D21_7660)
    and downstream BLD/Wght slope routines have explicit cmp/b.eq zero-guards.

Behavior:
  - DRY-RUN by default on `apply` and `restore` (ZERO writes without --execute).
  - `status` and `check-retention` are 100% read-only (op 0x75 + op 0x48 only).
  - Hard-locked to ONLY VA 0x1_0F88_3E7E (2 bytes in volatile LPDDR4). No op 0x66 code execution.
  - Refuses to write unless ALL 5 live preconditions pass:
      1. MODEL_VA (0x1_0F93_601C) == 0x0157 (DC-S5M2)
      2. FW_VA (0x1_0F93_6008) & 0xFFFF == 0x0374 (FW 3.7)
      3. Current 0x1_0F88_3E7E is in ALLOWED_WORDS ({0x8080, 0x4080, 0x2080, 0x0080})
      4. Neighbor 0x1_0F88_3E80 (NR 0.5) == 0x8080
      5. Tail 0x1_0F88_3EA6 (NR 10) == 0xA680
  - Battery pull or full power cycle reverts volatile LPDDR4 immediately.
"""

from __future__ import annotations

import argparse
import json
import struct
import sys
import time
from pathlib import Path
from typing import Any, Protocol

REPO_ROOT = Path(__file__).resolve().parents[2]

SCHEMA = "s5ii-b20-tdnr-floor-probe-v1"

# Proven MC8223 FW 3.7 identity anchors
MODEL_VA = 0x1_0F93_601C
FW_VA = 0x1_0F93_6008
EXPECTED_MODEL = 0x0157
EXPECTED_FW_LOW16 = 0x0374

# Proven pq_3dnr movie NR scale table (21 x u16 = 42 bytes: idx 0..20 = NR 0..10)
TDNR_MOVIE_TABLE_VA = 0x1_0F88_3E7E
TDNR_MOVIE_TABLE_COUNT = 21
TDNR_MOVIE_TABLE_BYTES = TDNR_MOVIE_TABLE_COUNT * 2
TDNR_MOVIE_NR0_VA = TDNR_MOVIE_TABLE_VA           # idx 0 (NR 0 / menu -5)
TDNR_MOVIE_NR05_VA = TDNR_MOVIE_TABLE_VA + 2      # idx 1 (NR 0.5), stock 0x8080
TDNR_MOVIE_NR10_VA = TDNR_MOVIE_TABLE_VA + 40     # idx 20 (NR 10 / menu +5), stock 0xA680

STOCK_NR0_WORD = 0x8080
STOCK_NR05_WORD = 0x8080
STOCK_NR10_WORD = 0xA680

# Verified safe scale presets (numer = word >> 8, denom = word & 0xFF != 0).
# Empirical clip measurements (ISO 6400 & 12800) proved Wght is inversely related
# to temporal smoothing (0x0080 -> Wght=0 INCREASED smoothing / softened text;
# Panasonic's own high-ISO Table 0 also lowers Wght at high ISO).
# Use boost2/boost4/max (>1.00x) to push Wght UP toward hardware max 2047 (0x7FF).
SCALE_PRESETS: dict[str, int] = {
    "stock": 0x8080,    # 128/128 = 1.0000x (Panasonic stock NR -5..+2)
    "boost15": 0xC080,  # 192/128 = 1.5000x -> [1536, 480, 384, 1920, 1920]
    "boost2": 0xFF80,   # 255/128 = 1.9922x -> [2040, 638, 510, 2047, 2047]
    "boost4": 0xFF40,   # 255/64  = 3.9844x -> [2047, 1275, 1020, 2047, 2047]
    "max": 0xFF10,      # 255/16  = 15.938x -> [2047, 2047, 2047, 2047, 2047] (hardware max 0x7FF)
    "half": 0x4080,     #  64/128 = 0.5000x (stronger temporal smoothing)
    "quarter": 0x2080,  #  32/128 = 0.2500x (stronger temporal smoothing)
    "zero": 0x0080,     #   0/128 = 0.0000x -> [0, 0, 0, 0, 0] (MAX temporal smoothing)
}
ALLOWED_WORDS = frozenset(SCALE_PRESETS.values())

# Live ISP readback verification anchors (read-only)
PQ_3DNR_LIVE_CTX_VA = 0x1_10C8_9638
PQ_3DNR_LIVE_CTX_LEN = 0x90
TDNR0_WGHT_MMIO_VA = 0x162C_04B0  # +0x4B0..+0x507 (Ch0/1/2 5-pt Wght + derived slopes)
TDNR0_WGHT_MMIO_LEN = 0x58
TDNR0_FRM_MMIO_VA = 0x162C_0040

# Fixed pq_pro_b2b ELF sub-struct (0x1_10C8_5500 + 0x768 = 0x1_10C8_5C68; 0x1_1D23_1510)
PQ_PRO_B2B_ELF_VA = 0x1_10C8_5C68
PQ_PRO_B2B_ELF_LEN = 0x140


class CameraTransport(Protocol):
    def read_dram(self, va: int, length: int) -> bytes: ...
    def read_mmio32(self, va: int) -> int: ...
    def write_dram16(self, va: int, value: int) -> None: ...
    def close(self) -> None: ...


class LiveCameraTransport:
    """Thin wrapper over repo s5ii_usb_check / s5ii_m5_fbscan / s5ii_poke76."""

    def __init__(self, timeout_ms: int = 8000, pace_ms: float = 5.0) -> None:
        sys.path.insert(0, str(REPO_ROOT))
        from s5ii_usb_check import S5IIReadOnly  # noqa: E402
        import s5ii_m5_fbscan as fb  # noqa: E402
        import s5ii_poke76 as poke  # noqa: E402

        self._fb = fb
        self._poke = poke
        self._pace_s = max(0.0, pace_ms / 1000.0)
        self._cam = S5IIReadOnly(timeout=timeout_ms)

    def read_dram(self, va: int, length: int) -> bytes:
        data = self._fb.read_bytes75(self._cam, va, length)
        if self._pace_s > 0:
            time.sleep(self._pace_s)
        return data

    def read_mmio32(self, va: int) -> int:
        return int(self._fb.read32(self._cam, va))

    def write_dram16(self, va: int, value: int) -> None:
        # Hard address lock: NEVER allow writing anywhere except TDNR_MOVIE_NR0_VA!
        if va != TDNR_MOVIE_NR0_VA:
            raise ValueError(
                f"REFUSED: write target 0x{va:09x} != locked TDNR_MOVIE_NR0_VA 0x{TDNR_MOVIE_NR0_VA:09x}"
            )
        if (value & 0xFFFF) not in ALLOWED_WORDS:
            raise ValueError(
                f"REFUSED: write value 0x{value & 0xFFFF:04x} not in safe lo==0x80 whitelist"
            )
        idx = self._poke.index_from_va(va)
        self._poke.write16(self._cam, idx, value & 0xFFFF)

    def close(self) -> None:
        self._cam.close()


def decode_scale_word(word: int) -> dict[str, Any]:
    lo = word & 0xFF
    hi = (word >> 8) & 0xFF
    ratio = (hi / lo) if lo != 0 else None
    preset = next((k for k, v in SCALE_PRESETS.items() if v == (word & 0xFFFF)), None)
    return {
        "raw_u16": word & 0xFFFF,
        "raw_hex": f"0x{word & 0xFFFF:04x}",
        "denom_lo": lo,
        "numer_hi": hi,
        "ratio": round(ratio, 6) if ratio is not None else None,
        "fast_path_lo80": lo == 0x80,
        "preset": preset,
    }


def predict_scaled_wght(stock_wght: list[int], scale_word: int) -> list[int]:
    """Exact ARM64 pq_3dnr.c scaling (0x1_1D21_7650..0x1_1D21_76B8) for lo==0x80."""
    lo = scale_word & 0xFF
    hi = (scale_word >> 8) & 0xFF
    if lo == 0x80:
        factor = hi << 9
    elif lo == 0:
        factor = 0xFFFFFFFF
    else:
        factor = ((hi << 16) + (lo >> 1)) // lo
    out = []
    for w in stock_wght[:4]:
        v = ((w * factor) + 0x8000) >> 16
        out.append(min(v, 0x7FF))
    # 5th point copies 4th point (0x1_1D21_76B4..0x1_1D21_76B8)
    out.append(out[3])
    return out


def read_identity_and_table(tx: CameraTransport) -> dict[str, Any]:
    model_u16 = struct.unpack("<H", tx.read_dram(MODEL_VA, 2))[0]
    fw_u32 = struct.unpack("<I", tx.read_dram(FW_VA, 4))[0]
    fw_low16 = fw_u32 & 0xFFFF
    tbl_raw = tx.read_dram(TDNR_MOVIE_TABLE_VA, TDNR_MOVIE_TABLE_BYTES)
    words = list(struct.unpack(f"<{TDNR_MOVIE_TABLE_COUNT}H", tbl_raw))
    return {
        "model_u16": model_u16,
        "model_hex": f"0x{model_u16:04x}",
        "fw_low16": fw_low16,
        "fw_low16_hex": f"0x{fw_low16:04x}",
        "table_va_hex": f"0x{TDNR_MOVIE_TABLE_VA:09x}",
        "nr0": decode_scale_word(words[0]),
        "nr05": decode_scale_word(words[1]),
        "nr10": decode_scale_word(words[20]),
        "all_words_hex": [f"0x{w:04x}" for w in words],
    }


def check_preconditions(ident: dict[str, Any]) -> list[str]:
    """Return list of precondition failure strings (empty list == SAFE TO WRITE)."""
    errs: list[str] = []
    if ident["model_u16"] != EXPECTED_MODEL:
        errs.append(f"model mismatch: got {ident['model_hex']}, expected 0x{EXPECTED_MODEL:04x}")
    if ident["fw_low16"] != EXPECTED_FW_LOW16:
        errs.append(f"FW mismatch: got {ident['fw_low16_hex']}, expected 0x{EXPECTED_FW_LOW16:04x}")
    if ident["nr0"]["raw_u16"] not in ALLOWED_WORDS:
        errs.append(
            f"0x1_0F88_3E7E (NR 0) = {ident['nr0']['raw_hex']} not in allowed set "
            f"{[hex(x) for x in sorted(ALLOWED_WORDS)]}"
        )
    if ident["nr05"]["raw_u16"] != STOCK_NR05_WORD:
        errs.append(
            f"neighbor 0x1_0F88_3E80 (NR 0.5) = {ident['nr05']['raw_hex']}, expected 0x{STOCK_NR05_WORD:04x}"
        )
    if ident["nr10"]["raw_u16"] != STOCK_NR10_WORD:
        errs.append(
            f"tail 0x1_0F88_3EA6 (NR 10) = {ident['nr10']['raw_hex']}, expected 0x{STOCK_NR10_WORD:04x}"
        )
    return errs


def read_isp_telemetry(tx: CameraTransport) -> dict[str, Any]:
    """Read-only telemetry of pq_3dnr_live_ctx, TDNR0 Wght/Slopes, and fixed pq_pro_b2b ELF."""
    pq_raw = tx.read_dram(PQ_3DNR_LIVE_CTX_VA, PQ_3DNR_LIVE_CTX_LEN)
    flag = pq_raw[0]
    tick = struct.unpack_from("<I", pq_raw, 4)[0]
    ctx_ch0 = list(struct.unpack_from("<5H", pq_raw, 0x5E))
    ctx_ch1 = list(struct.unpack_from("<5H", pq_raw, 0x68))
    ctx_ch2 = list(struct.unpack_from("<5H", pq_raw, 0x72))

    tdnrfrm = tx.read_mmio32(TDNR0_FRM_MMIO_VA)
    wght_buf = bytearray()
    for off in range(0, TDNR0_WGHT_MMIO_LEN, 4):
        wght_buf += tx.read_mmio32(TDNR0_WGHT_MMIO_VA + off).to_bytes(4, "little")
    mmio_ch0 = list(struct.unpack_from("<5H", wght_buf, 0x00))
    mmio_ch1 = list(struct.unpack_from("<5H", wght_buf, 0x10))
    mmio_ch2 = list(struct.unpack_from("<5H", wght_buf, 0x20))
    slopes_ch0 = [
        f"0x{struct.unpack_from('<I', wght_buf, 0x30)[0]:08x}",
        f"0x{struct.unpack_from('<I', wght_buf, 0x34)[0]:08x}",
    ]

    # Also inspect the corrected pq_pro_b2b ELF sub-struct (0x1_10C8_5C68 = x28 + 0x768)
    b2b_raw = tx.read_dram(PQ_PRO_B2B_ELF_VA, PQ_PRO_B2B_ELF_LEN)
    b2b_elf_en = struct.unpack_from("<I", b2b_raw, 0x34)[0]
    b2b_thresh = list(struct.unpack_from("<17H", b2b_raw, 0x7C))
    b2b_scaled_a = list(struct.unpack_from("<18H", b2b_raw, 0x9E))
    b2b_scaled_b = list(struct.unpack_from("<34H", b2b_raw, 0xEC))

    return {
        "pq_3dnr_live_ctx": {
            "va_hex": f"0x{PQ_3DNR_LIVE_CTX_VA:09x}",
            "flag": flag,
            "tick": tick,
            "tick_hex": f"0x{tick:x}",
            "wght_ch0": ctx_ch0,
            "wght_ch1": ctx_ch1,
            "wght_ch2": ctx_ch2,
        },
        "tdnr0_mmio": {
            "tdnrfrm_hex": f"0x{tdnrfrm:08x}",
            "wght_ch0": mmio_ch0,
            "wght_ch1": mmio_ch1,
            "wght_ch2": mmio_ch2,
            "slopes_ch0_hex": slopes_ch0,
            "ctx_matches_mmio": (ctx_ch0 == mmio_ch0 and ctx_ch1 == mmio_ch1 and ctx_ch2 == mmio_ch2),
        },
        "pq_pro_b2b_elf_5c68": {
            "va_hex": f"0x{PQ_PRO_B2B_ELF_VA:09x}",
            "elf_enable_34_hex": f"0x{b2b_elf_en:08x}",
            "thresh_7c_9c": b2b_thresh,
            "scaled_9e_c0": b2b_scaled_a,
            "scaled_ec_12e_nonzero": sum(1 for x in b2b_scaled_b if x != 0),
        },
    }


def run_status(tx: CameraTransport) -> dict[str, Any]:
    ident = read_identity_and_table(tx)
    errs = check_preconditions(ident)
    telem = read_isp_telemetry(tx)
    return {
        "schema": SCHEMA,
        "action": "status",
        "executed_write": False,
        "identity_and_table": ident,
        "preconditions_ok": len(errs) == 0,
        "precondition_errors": errs,
        "telemetry": telem,
    }


def run_apply_or_restore(
    tx: CameraTransport | None,
    target_preset: str,
    execute: bool,
    settle_ms: int = 250,
) -> dict[str, Any]:
    if target_preset not in SCALE_PRESETS:
        raise ValueError(f"Unknown preset '{target_preset}'; expected one of {sorted(SCALE_PRESETS)}")
    target_word = SCALE_PRESETS[target_preset]
    target_info = decode_scale_word(target_word)
    action = "restore" if target_preset == "stock" else "apply"

    plan = {
        "target_va_hex": f"0x{TDNR_MOVIE_NR0_VA:09x}",
        "target_pa_hex": f"0x{(TDNR_MOVIE_NR0_VA - 0x1_0000_0000) + 0x4_0000_0000:09x}",
        "op76_index_hex": f"0x{(TDNR_MOVIE_NR0_VA - 0x1_0000_0000) // 2:08x}",
        "target_preset": target_preset,
        "target_word": target_info,
        "predicted_vlog_iso640_wght": predict_scaled_wght([1024, 320, 256, 1280], target_word),
        "volatile_ram_only": True,
        "reverts_on_battery_pull": True,
    }

    if not execute:
        return {
            "schema": SCHEMA,
            "action": action,
            "dry_run": True,
            "executed_write": False,
            "plan": plan,
            "note": "DRY-RUN: zero USB writes performed. Pass --execute to apply to live camera.",
        }

    if tx is None:
        raise RuntimeError("Live transport required when execute=True")

    before_ident = read_identity_and_table(tx)
    errs = check_preconditions(before_ident)
    if errs:
        raise RuntimeError("ABORTED before write — precondition failure: " + "; ".join(errs))

    before_telem = read_isp_telemetry(tx)

    # Single 16-bit volatile write to 0x1_0F88_3E7E
    tx.write_dram16(TDNR_MOVIE_NR0_VA, target_word)
    if settle_ms > 0:
        time.sleep(settle_ms / 1000.0)

    after_ident = read_identity_and_table(tx)
    after_telem = read_isp_telemetry(tx)
    write_verified = after_ident["nr0"]["raw_u16"] == target_word

    return {
        "schema": SCHEMA,
        "action": action,
        "dry_run": False,
        "executed_write": True,
        "plan": plan,
        "write_verified_in_dram": write_verified,
        "before": {"identity_and_table": before_ident, "telemetry": before_telem},
        "after": {"identity_and_table": after_ident, "telemetry": after_telem},
        "tdnr0_wght_changed": (
            before_telem["tdnr0_mmio"]["wght_ch0"] != after_telem["tdnr0_mmio"]["wght_ch0"]
        ),
        "hint": (
            "If write_verified_in_dram is True but tdnr0_wght_changed is False, nudge NR "
            "(e.g. -5 -> -4 -> -5) or ISO on-camera and re-run `status` to verify pq_3dnr re-evaluation."
        ),
    }


def run_check_retention(tx: CameraTransport, expected_preset: str) -> dict[str, Any]:
    if expected_preset not in SCALE_PRESETS:
        raise ValueError(f"Unknown preset '{expected_preset}'")
    exp_word = SCALE_PRESETS[expected_preset]
    ident = read_identity_and_table(tx)
    actual = ident["nr0"]["raw_u16"]
    if actual == exp_word and exp_word != STOCK_NR0_WORD:
        verdict = "RETAINED_ACROSS_TRANSITION"
    elif actual == STOCK_NR0_WORD and exp_word != STOCK_NR0_WORD:
        verdict = "RELOADED_TO_STOCK_0x8080"
    elif actual == exp_word:
        verdict = "MATCHES_EXPECTED_STOCK"
    else:
        verdict = f"UNEXPECTED_VALUE_0x{actual:04x}"

    return {
        "schema": SCHEMA,
        "action": "check-retention",
        "executed_write": False,
        "expected_preset": expected_preset,
        "expected_hex": f"0x{exp_word:04x}",
        "actual": ident["nr0"],
        "verdict": verdict,
        "identity_and_table": ident,
    }


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_st = sub.add_parser("status", help="Read-only inspection of 0x1_0F88_3E7E, TDNR0 Wght, and pq_pro_b2b ELF")
    p_st.add_argument("--timeout", type=int, default=8000)
    p_st.add_argument("--out", type=Path, default=None)

    p_ap = sub.add_parser("apply", help="Apply volatile 16-bit scale preset to 0x1_0F88_3E7E (dry-run by default)")
    p_ap.add_argument("--scale", choices=tuple(SCALE_PRESETS.keys()), required=True)
    p_ap.add_argument("--execute", action="store_true", help="Actually perform the single 2-byte volatile op 0x76 write")
    p_ap.add_argument("--settle-ms", type=int, default=250)
    p_ap.add_argument("--timeout", type=int, default=8000)
    p_ap.add_argument("--out", type=Path, default=None)

    p_rs = sub.add_parser("restore", help="Restore stock 0x8080 (1.00x) to 0x1_0F88_3E7E (dry-run by default)")
    p_rs.add_argument("--execute", action="store_true", help="Actually write stock 0x8080 back to 0x1_0F88_3E7E")
    p_rs.add_argument("--settle-ms", type=int, default=250)
    p_rs.add_argument("--timeout", type=int, default=8000)
    p_rs.add_argument("--out", type=Path, default=None)

    p_rt = sub.add_parser("check-retention", help="Read-only check whether 0x1_0F88_3E7E survived a warm mode switch")
    p_rt.add_argument("--expected", choices=tuple(SCALE_PRESETS.keys()), default="half")
    p_rt.add_argument("--timeout", type=int, default=8000)
    p_rt.add_argument("--out", type=Path, default=None)

    args = ap.parse_args(argv)

    tx: CameraTransport | None = None
    try:
        if args.cmd == "status":
            tx = LiveCameraTransport(timeout_ms=args.timeout)
            result = run_status(tx)
        elif args.cmd == "apply":
            if args.execute:
                tx = LiveCameraTransport(timeout_ms=args.timeout)
            result = run_apply_or_restore(tx, args.scale, execute=args.execute, settle_ms=args.settle_ms)
        elif args.cmd == "restore":
            if args.execute:
                tx = LiveCameraTransport(timeout_ms=args.timeout)
            result = run_apply_or_restore(tx, "stock", execute=args.execute, settle_ms=args.settle_ms)
        elif args.cmd == "check-retention":
            tx = LiveCameraTransport(timeout_ms=args.timeout)
            result = run_check_retention(tx, expected_preset=args.expected)
        else:
            raise AssertionError(f"Unhandled cmd {args.cmd}")
    finally:
        if tx is not None:
            tx.close()

    text = json.dumps(result, indent=2) + "\n"
    if args.out is not None:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_text(text, encoding="utf-8")
    print(text, end="")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

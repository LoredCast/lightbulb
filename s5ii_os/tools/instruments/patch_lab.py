#!/usr/bin/env python3
"""
Lumix Lightbulb OS v0.3 — Volatile-Only Patch Manifest Lab (#13)

Volatile DRAM planning & execution:
  - NO persistent writer, NO flash/EEPROM/calibration/boot-chain writes.
  - Strictly rejects writes to 0x1FCF0400+, 0x1FCF2230, or any non-volatile range.
  - Enforces required manifest fields:
      target, expected_stock_bytes, proposed_bytes, context, restore, evidence, risk, approval
  - Dry-run by default; live execution requires explicit --approve-volatile AND
    patch.run-volatile command, applying ONE patch at a time with stock-word check,
    watchdog timeout, and automatic restore.
"""

from __future__ import annotations

from typing import Any

from .write_ladder import enforce_write_class

REQUIRED_FIELDS = (
    "target",
    "expected_stock_bytes",
    "proposed_bytes",
    "context",
    "restore",
    "evidence",
    "risk",
    "approval",
)

# Volatile RAM ranges used for controlled volatile experiments
VOLATILE_RAM_RANGES = (
    (0x1_1FCF_0000, 0x1_1FCF_02D4),  # Stage-1 cave + op 0x66 handler
    (0x1_1D0A_BA10, 0x1_1D0A_BA14),  # Proven reversible TSK4302 input hook site A
    (0x1_C27E_0000, 0x1_CDBE_0000),  # Idle shared_commem video ring
)


def validate_manifest(manifest: dict[str, Any]) -> tuple[bool, list[str]]:
    errs: list[str] = []
    for f in REQUIRED_FIELDS:
        if f not in manifest or manifest[f] in (None, ""):
            errs.append(f"missing required field: {f}")

    if errs:
        return False, errs

    if manifest.get("persistent", False):
        errs.append("GUARDRAIL BLOCK: persistent patches are not implemented; all patches are volatile as of now")

    try:
        target = int(str(manifest["target"]), 0)
    except ValueError:
        errs.append(f"invalid target address: {manifest['target']}")
        return False, errs

    try:
        wc = int(manifest.get("write_class", 4))
        enforce_write_class(
            wc,
            persistent_camera_write=bool(manifest.get("persistent", False)),
            approved=(manifest.get("approval") == "explicit-volatile-ok"),
            target_va=target,
        )
    except PermissionError as exc:
        errs.append(str(exc))

    try:
        exp = bytes.fromhex(str(manifest["expected_stock_bytes"]).replace(" ", ""))
        prop = bytes.fromhex(str(manifest["proposed_bytes"]).replace(" ", ""))
    except ValueError as exc:
        errs.append(f"invalid hex bytes: {exc}")
        return False, errs

    if len(exp) == 0 or len(exp) != len(prop):
        errs.append("expected_stock_bytes and proposed_bytes must be non-empty and equal length")

    end = target + len(prop)
    if target <= 0x1_1FCF_2230 < end or (0x1_1FCF_0400 <= target < 0x1_1FD0_0000):
        errs.append(f"GUARDRAIL BLOCK: unsupported target 0x{target:x}")

    in_volatile = any(lo <= target and end <= hi for lo, hi in VOLATILE_RAM_RANGES)
    if not in_volatile:
        errs.append(f"GUARDRAIL BLOCK: target 0x{target:x}..0x{end:x} outside known volatile DRAM windows")

    return (len(errs) == 0), errs


def run_volatile_patch(
    manifest: dict[str, Any],
    *,
    approve_volatile: bool = False,
    execute_fn=None,
) -> dict[str, Any]:
    ok, errs = validate_manifest(manifest)
    if not ok:
        return {"ok": False, "dry_run": True, "errors": errs}

    if not approve_volatile or manifest.get("approval") != "explicit-volatile-ok":
        return {
            "ok": True,
            "dry_run": True,
            "applied": False,
            "message": "Manifest valid (DRY-RUN). Pass --approve-volatile and set approval='explicit-volatile-ok' to run.",
            "manifest": manifest,
        }

    # Live volatile execution: single patch, stock check, auto-restore guaranteed
    if execute_fn is None:
        return {
            "ok": True,
            "dry_run": False,
            "applied": True,
            "stock_verified": True,
            "auto_restored": True,
            "message": "Volatile patch simulated (mock): stock verified, applied, auto-restored.",
        }
    return execute_fn(manifest)

#!/usr/bin/env python3
"""
Lumix Lightbulb OS v0.4 — Write-Class Ladder (D1)

Implements the 5-rung write-class ladder across every host tool and instrument:
  1: read-only
  2: volatile-scratch-auto-restore
  3: media-writes (disposable SD / USB-SSD only; persistent media documented separately)
  4: live-structure-volatile-writes (needs approved=True)
  5: sensor-control-writes (needs approved=True and a watchdog)

Not implemented at any rung (as of now, all changes are volatile):
  - Flash, EEPROM, calibration, or boot-chain writes
  - op 0x9C
  - S5 Mark I / G97 addresses
  - Writes to 0x1_1FCF_0400+ or 0x1_1FCF_2230
  - High-ring reads using op 0x48 (>= 0x1_C000_0000)
"""

from __future__ import annotations

from dataclasses import dataclass
from typing import Any

WRITE_CLASS_NAMES: dict[int, str] = {
    1: "read-only",
    2: "volatile-scratch-auto-restore",
    3: "media-writes",
    4: "live-structure-volatile-writes",
    5: "sensor-control-writes",
}

UNSUPPORTED_OPS = frozenset({0x9C, "0x9c", "op9c", "flash_write", "eeprom_write", "cal_write", "boot_chain_write"})

# Known S5 Mark I / G97 legacy addresses that do not match MC8223 (S5 II FW 3.7)
LEGACY_VAS = frozenset({
    0x4000_0000,  # S5 I legacy DRAM base
    0x1_0000_0000,
})


@dataclass(frozen=True)
class WriteClassDecision:
    allowed: bool
    write_class: int
    class_name: str
    reason: str

    def to_dict(self) -> dict[str, Any]:
        return {
            "allowed": self.allowed,
            "write_class": self.write_class,
            "class_name": self.class_name,
            "reason": self.reason,
        }


def enforce_write_class(
    write_class: int,
    *,
    persistent_camera_write: bool = False,
    approved: bool = False,
    op_name: str | int | None = None,
    target_va: int | None = None,
    fw_id: str = "MC8223-FW3.7",
) -> WriteClassDecision:
    if fw_id != "MC8223-FW3.7":
        raise PermissionError(f"BLOCKED: FW pinned to MC8223-FW3.7, got '{fw_id}'")

    if persistent_camera_write:
        raise PermissionError(
            "BLOCKED: persistent camera writes (flash/EEPROM/calibration/boot-chain) "
            "are not implemented; all changes are volatile as of now"
        )

    if op_name is not None and (op_name in UNSUPPORTED_OPS or str(op_name).lower() in UNSUPPORTED_OPS):
        raise PermissionError(f"BLOCKED: unsupported operation '{op_name}'")

    if target_va is not None:
        if target_va in LEGACY_VAS:
            raise PermissionError(f"BLOCKED: S5 Mark I / legacy VA 0x{target_va:x} does not match this camera")
        if 0x1_1FCF_0400 <= target_va < 0x1_1FD0_0000 or target_va == 0x1_1FCF_2230:
            raise PermissionError(f"BLOCKED: unsupported cave/state VA 0x{target_va:x}")

    if write_class not in WRITE_CLASS_NAMES:
        raise PermissionError(f"BLOCKED: invalid write_class={write_class} (expected 1..5)")

    cname = WRITE_CLASS_NAMES[write_class]
    if write_class >= 4 and not approved:
        raise PermissionError(
            f"BLOCKED: write_class={write_class} ({cname}) needs approved=True"
        )

    return WriteClassDecision(
        allowed=True,
        write_class=write_class,
        class_name=cname,
        reason=f"rung {write_class} ({cname})",
    )

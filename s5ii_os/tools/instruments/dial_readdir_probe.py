#!/usr/bin/env python3
"""
Lumix Lightbulb OS v0.4 — Read-Only Dial & DFS Readdir Probe Spec (C10 Stretch)

Strictly read-only (write_class=1):
  - T2 rotary dial hardware MMIO observation at 0x0E00_4000 (verified in NEON T2 notes).
  - DFS directory enumeration descriptor for DFS_FindFirst / DFS_FindNext so future
    file browsers can list \\GAMES\\ and \\DATA\\ without hardcoded filenames.
"""

from __future__ import annotations

from typing import Any

from .write_ladder import enforce_write_class

ROTARY_DIAL_MMIO_BASE = 0x0E00_4000

PROBE_TARGETS: tuple[dict[str, Any], ...] = (
    {
        "name": "T2_ROTARY_DIAL_MMIO",
        "va": f"0x{ROTARY_DIAL_MMIO_BASE:08x}",
        "width_bytes": 4,
        "access": "read-only",
        "write_class": 1,
        "evidence": "NEON T2 rotary dial hardware block",
        "purpose": "Observe front/rear/control dial quadrature ticks without modifying GPIO/IRQ state",
    },
    {
        "name": "DFS_DIR_ENUM",
        "symbols": ["DFS_FindFirst", "DFS_FindNext", "DFS_FindClose"],
        "access": "read-only",
        "write_class": 1,
        "evidence": "DFS OSAL table adjacent to proven DFS_Open/DFS_Read/DFS_Write/DFS_Close",
        "purpose": "Enumerate \\GAMES\\ and \\DATA\\ on SD without hardcoded filenames",
    },
)


def run_dial_readdir_probe(*, mock: bool = True) -> dict[str, Any]:
    wclass = enforce_write_class(1, persistent_camera_write=False)
    return {
        "instrument": "dial-readdir-probe",
        "schema": "lightbulb-dial-readdir-v0.4",
        "mode_tag": "service",
        "write_class": wclass.write_class,
        "write_class_name": wclass.class_name,
        "result_vocab": "OK" if mock else "UNAVAILABLE",
        "targets": list(PROBE_TARGETS),
        "mock_sample": {
            "rotary_mmio_0e004000": "0x00000000",
            "dfs_entries_sample": ["\\GAMES\\FREEDOOM.WAD", "\\DATA\\PWCH00.TXT"],
        } if mock else None,
    }

#!/usr/bin/env python3
"""
Lumix Lightbulb OS v0.3 — Config-Frequency Hook Capture Planner (#14)

Strictly restricts hookcap to low-frequency configuration paths ONLY:
  - ce_imgpipe_sen*
  - ce_imgpipe_sro*
  - ce_senctrl callbacks
Does not support per-frame HAL/ISR hooks, enforces single target per run,
stock-word verification, and automatic unhook!
"""

from __future__ import annotations

from typing import Any

CONFIG_TARGETS: dict[str, dict[str, Any]] = {
    "ce_imgpipe_sen_setup": {
        "symbol": "ce_imgpipe_sen_container_setup",
        "va": "0x1_1D4B_B570",
        "frequency": "config-change-only",
        "stock_word": "verify-via-op48-before-hook",
        "auto_unhook": True,
        "notes": "Container/strip/PWCH geometry setup (LDIV/BS/w_addr) on mode change.",
    },
    "ce_imgpipe_sro_setup": {
        "symbol": "ce_imgpipe_sro_config",
        "va": "0x1_1D4C_1EE0",
        "frequency": "config-change-only",
        "stock_word": "verify-via-op48-before-hook",
        "auto_unhook": True,
        "notes": "SRO pipe configuration entry on mode transition.",
    },
    "ce_senctrl_sentop": {
        "symbol": "ce_senctrl_sentop_cb",
        "va": "0x1_1D4F_2CC0",
        "frequency": "config-change-only",
        "stock_word": "verify-via-op48-before-hook",
        "auto_unhook": True,
        "notes": "SensorCtrl SENTOP registration callback (NOT per-frame VD/HD ISR!).",
    },
}

BANNED_PER_FRAME_PATTERNS = ("vd_isr", "hd_isr", "pwch_irq", "im_pro_hal", "per_frame")


def plan_hookcap(target_name: str) -> dict[str, Any]:
    low = target_name.lower()
    if any(b in low for b in BANNED_PER_FRAME_PATTERNS):
        return {
            "ok": False,
            "error": f"GUARDRAIL BLOCK: '{target_name}' is a per-frame/ISR path (banned in hookcap)",
        }
    if target_name not in CONFIG_TARGETS:
        return {
            "ok": False,
            "error": f"Unknown target '{target_name}'. Known: {sorted(CONFIG_TARGETS.keys())}",
        }
    spec = CONFIG_TARGETS[target_name]
    return {
        "instrument": "hookcap",
        "ok": True,
        "dry_run": True,
        "single_target_enforced": True,
        "stock_word_check_required": True,
        "auto_unhook_required": True,
        "target": target_name,
        "spec": spec,
    }

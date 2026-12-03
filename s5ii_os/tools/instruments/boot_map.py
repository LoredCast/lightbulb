#!/usr/bin/env python3
"""
Lumix Lightbulb OS v0.3 — Read-Only Boot Surface Map & Candidate Scorer (#12)

Strictly read-only analysis of S5 II (MC8223 FW 3.7) boot & SD-loading surfaces:
  - Scans repo firmware analysis documents (loader1, usermain, Linux init scripts,
    Service Mode handlers, DFS call sites, update detection, boot config).
  - Builds a directed graph of who reads SD at boot, privilege level, execution
    context, recoverability, stock-word check availability, and persistence reqs.
  - Scores each candidate deterministically -> boot.json (ZERO writes!).
"""

from __future__ import annotations

from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parent.parent.parent.parent

CANDIDATES_SPEC: list[dict[str, Any]] = [
    {
        "id": "svc_op66_cave",
        "stage": "Service Mode USB Handler (op 0x66)",
        "entry_va": "0x1_1FCF_02D0",
        "privilege": "EL1h RTOS OSAL (Core 0)",
        "reads_sd": True,
        "can_exec_sd": True,
        "persistence_required": False,
        "recoverability": "battery-pull-instant",
        "stock_word_check": "0xAA0003E4 @ 0x1_1FCF_02D0",
        "keywords": ["0x1FCF02D0", "op 0x66", "DFS_Open"],
        "risk": "low",
        "notes": "Proven live volatile launcher used by Lightbulb OS v0.3.",
    },
    {
        "id": "rtos_dfs_service_handlers",
        "stage": "Service Mode DFS Handlers (0x1_1FCE_AE98..B2C4)",
        "entry_va": "0x1_1FCE_AE98",
        "privilege": "EL1h RTOS OSAL (Core 0)",
        "reads_sd": True,
        "can_exec_sd": False,
        "persistence_required": False,
        "recoverability": "battery-pull-instant",
        "stock_word_check": "verified in s5ii_svc_class_16k_b.dis",
        "keywords": ["USBTEST0.tmp", "DFS_Open", "0x1_1CF325D0"],
        "risk": "low",
        "notes": "On-demand USB commands only; audited to confirm no automatic SD execution at boot.",
    },
    {
        "id": "linux_init_scripts",
        "stage": "Linux Init (finit / rcS / rc.local / S02-mount / mediastart)",
        "entry_va": "rootfs:/etc/init.d/*",
        "privilege": "Linux root (Core 3)",
        "reads_sd": True,
        "can_exec_sd": False,
        "persistence_required": True,
        "recoverability": "requires-firmware-reinstall",
        "stock_word_check": "rootfs hash",
        "keywords": ["rcS", "rc.local", "S02-mount", "mediastart", "finit"],
        "risk": "high",
        "notes": "Requires rootfs persistence or signed update; strictly read-only audit in v0.3.",
    },
    {
        "id": "rtos_usermain",
        "stage": "RTOS usermain() & 308 OSAL Task Init",
        "entry_va": "usermain",
        "privilege": "EL1h RTOS Early Boot",
        "reads_sd": True,
        "can_exec_sd": False,
        "persistence_required": True,
        "recoverability": "high-risk-flash",
        "stock_word_check": "firmware image SHA-256",
        "keywords": ["usermain", "308 OSAL"],
        "risk": "high",
        "notes": "Requires persistent firmware modification (banned in v0.3); read-only xref candidate.",
    },
    {
        "id": "loader1_storage_init",
        "stage": "Bootloader loader1 (0x1980_0000 storage init / update check)",
        "entry_va": "0x1980_0000",
        "privilege": "Early Bootloader (EL1/EL3)",
        "reads_sd": True,
        "can_exec_sd": False,
        "persistence_required": True,
        "recoverability": "brick-risk-no-write",
        "stock_word_check": "signed package header",
        "keywords": ["loader1", "0x1980_0000"],
        "risk": "critical",
        "notes": "Early boot chain; NEVER written in v0.3. Read-only static disassembly target only.",
    },
]


def _score_candidate(c: dict[str, Any], evidence_files: list[str]) -> int:
    score = 0
    if not c["persistence_required"]:
        score += 40
    if c["recoverability"] == "battery-pull-instant":
        score += 30
    elif c["recoverability"] == "requires-firmware-reinstall":
        score += 10
    if c["reads_sd"]:
        score += 10
    if c["can_exec_sd"]:
        score += 15
    if evidence_files:
        score += 5
    return min(score, 100)


def run_boot_map() -> dict[str, Any]:
    md_files = sorted(REPO_ROOT.glob("*.md"))
    file_texts: dict[str, str] = {}
    for mf in md_files:
        try:
            file_texts[mf.name] = mf.read_text(encoding="utf-8", errors="ignore")
        except Exception:
            pass

    scored: list[dict[str, Any]] = []
    edges: list[dict[str, str]] = [
        {"from": "loader1_storage_init", "to": "rtos_usermain", "rel": "loads_rtos"},
        {"from": "rtos_usermain", "to": "linux_init_scripts", "rel": "boots_linux_amp"},
        {"from": "rtos_usermain", "to": "rtos_dfs_service_handlers", "rel": "starts_service_mode"},
        {"from": "rtos_dfs_service_handlers", "to": "svc_op66_cave", "rel": "dispatches_op_0x66"},
    ]

    for c in CANDIDATES_SPEC:
        ev_files: list[str] = []
        for fname, txt in file_texts.items():
            if any(kw.lower() in txt.lower() for kw in c["keywords"]):
                ev_files.append(fname)
        sc = _score_candidate(c, ev_files)
        scored.append({
            **{k: v for k, v in c.items() if k != "keywords"},
            "evidence_files": ev_files[:8],
            "score": sc,
        })

    scored.sort(key=lambda x: x["score"], reverse=True)
    return {
        "instrument": "boot-map",
        "read_only": True,
        "body": "DC-S5M2 (MC8223)",
        "fw_id": "MC8223-FW3.7",
        "graph": {
            "nodes": [c["id"] for c in scored],
            "edges": edges,
        },
        "candidates": scored,
        "recommended_volatile_entry": scored[0]["id"] if scored else None,
    }

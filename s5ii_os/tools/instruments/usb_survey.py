#!/usr/bin/env python3
"""
Lumix Lightbulb OS v0.3 — USB Host & Disposable SSD Survey (#10)

Read-only investigation of the S5 II camera-side USB host/storage stack:
  - Scans repo firmware notes/binaries for usbhoststart, xhci-plat-hcd.ko,
    dwc3-milbeaut.ko (hostmode=1), uha, nwa evidence.
  - Optionally inspects a disposable mounted SSD read-only (filesystem, free
    space, descriptor) and runs a bounded read/write throughput benchmark to
    the disposable drive ONLY (NEVER touches camera flash!).
  - Supports HIL mock mode for automated CI verification.
"""

from __future__ import annotations

import os
import shutil
import time
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parent.parent.parent.parent

USB_STACK_ARTIFACTS = [
    ("usbhoststart", "Linux USB host mode startup script / trigger"),
    ("xhci-plat-hcd", "xHCI platform host controller kernel module"),
    ("dwc3-milbeaut", "Synopsys DWC3 Milbeaut glue (hostmode=1 parameter)"),
    ("uha", "Panasonic USB Host Application daemon"),
    ("nwa", "Network/USB application bridge"),
]


def _scan_repo_usb_evidence() -> list[dict[str, Any]]:
    evidence: list[dict[str, Any]] = []
    md_files = sorted(REPO_ROOT.glob("*.md"))
    for sym, desc in USB_STACK_ARTIFACTS:
        hits: list[str] = []
        for mf in md_files:
            try:
                txt = mf.read_text(encoding="utf-8", errors="ignore")
                if sym.lower() in txt.lower():
                    hits.append(mf.name)
            except Exception:
                pass
        evidence.append({
            "component": sym,
            "role": desc,
            "referenced_in_repo": hits[:8],
            "present_in_analysis": len(hits) > 0,
        })
    return evidence


def run_usb_survey(
    *,
    ssd_mount: Path | None = None,
    benchmark_mb: int = 0,
    mock: bool = False,
) -> dict[str, Any]:
    stack_evidence = _scan_repo_usb_evidence()
    ssd_info: dict[str, Any] = {"present": False, "read_only_probe": True}

    if mock:
        ssd_info = {
            "present": True,
            "mock": True,
            "role": "usb-host-xhci",
            "bus_speed": "SuperSpeed 5Gbps (mock)",
            "mount_path": "/mnt/disposable_ssd_mock",
            "filesystem": "exfat",
            "free_bytes": 120 * 1024 * 1024 * 1024,
            "throughput_mb_s": {"seq_read": 312.4, "seq_write": 248.1},
        }
    elif ssd_mount and ssd_mount.exists():
        usage = shutil.disk_usage(ssd_mount)
        ssd_info = {
            "present": True,
            "mock": False,
            "mount_path": str(ssd_mount),
            "total_bytes": usage.total,
            "free_bytes": usage.free,
            "read_only_probe": benchmark_mb == 0,
        }
        if benchmark_mb > 0:
            mb = min(benchmark_mb, 64)
            tmp = ssd_mount / ".lightbulb_bench.tmp"
            chunk = os.urandom(1024 * 1024)
            t0 = time.monotonic()
            with tmp.open("wb") as f:
                for _ in range(mb):
                    f.write(chunk)
                f.flush()
                os.fsync(f.fileno())
            w_s = max(time.monotonic() - t0, 1e-6)
            t1 = time.monotonic()
            with tmp.open("rb") as f:
                while f.read(1024 * 1024):
                    pass
            r_s = max(time.monotonic() - t1, 1e-6)
            tmp.unlink(missing_ok=True)
            ssd_info["throughput_mb_s"] = {
                "seq_write": round(mb / w_s, 2),
                "seq_read": round(mb / r_s, 2),
                "sample_mb": mb,
            }

    return {
        "instrument": "usb-survey",
        "read_only_camera_flash": True,
        "body": "DC-S5M2 (MC8223)",
        "fw_id": "MC8223-FW3.7",
        "model_comparison": {
            "s5ii_stock": "USB-SSD recording menu gated by model check (0x0160 S5 IIX only); hardware DWC3 + xHCI modules present in Linux rootfs",
            "s5iix_stock": "USB-SSD recording enabled via dwc3-milbeaut hostmode=1 + xhci-plat-hcd",
        },
        "camera_usb_stack": stack_evidence,
        "disposable_ssd": ssd_info,
    }

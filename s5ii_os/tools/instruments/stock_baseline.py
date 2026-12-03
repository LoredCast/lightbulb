#!/usr/bin/env python3
"""
Lumix Lightbulb OS v0.4 — Stock-Mode Read-Only Baseline Tool (C9.1)

Strictly read-only (write_class=1), tagged `mode_tag="stock"`:
  - Supports read-only cam.cgi HTTP GET inspection (User-Agent: "LUMIX Sync") and
    deterministic offline/HIL mock scenarios (`accepted`, `rejected`, `mixed`,
    `precondition_failed`).
  - ZERO setting writes (no `setsetting`), ZERO media writes, ZERO camera memory writes.
  - Records the session-precondition outcome explicitly (`session_precondition`).
  - CRITICAL RULE (C9.1): If the session precondition fails (e.g. `err_critical`,
    unreachable host, or no active stock control session), emits
    `result_vocab="indeterminate"` and `codec_conclusion=None` — NEVER a guessed
    codec conclusion!
  - Produces structured accepted-evidence records consumable directly by
    `codec_inventory.py` (`extract_accepted_evidence`), without ever promoting
    acceptance to `produced`!
"""

from __future__ import annotations

import re
import urllib.error
import urllib.parse
import urllib.request
import xml.etree.ElementTree as ET
from typing import Any

from .write_ladder import enforce_write_class

CAM_CGI_UA = "LUMIX Sync"
RESULT_RE = re.compile(r"<result>\s*([^<]+?)\s*</result>", re.I)

# Verified live MC8223 FW 3.7 PTP stock-mode observations (acceptance ONLY; never produced!)
VERIFIED_STOCK_PTP_PROBES: tuple[dict[str, Any], ...] = (
    {
        "mode_id": "0x01e6",
        "name": "mov_60p_200mbps_c4k_422_10bit",
        "ptp_prop": "0x06000013",
        "ptp_rc": "0x2001",
        "accepted": True,
        "accepted_source": "PTP 0x9409/0x06000013 (0x2001 OK, stock S5 II)",
        "produced": None,
        "result_vocab": "OK",
        "mode_tag": "stock",
        "notes": "Stock S5 II control mode accepted via PTP; clip validation still required for produced=true",
    },
    {
        "mode_id": "0x01e4",
        "name": "mov_60p_800mbps_c4k_422_10bit",
        "ptp_prop": "0x06000013",
        "ptp_rc": "0x201D",
        "accepted": False,
        "accepted_source": "PTP 0x9409/0x06000013 (0x201D InvalidParameter, stock S5 II)",
        "produced": None,
        "result_vocab": "sensor-reject",
        "mode_tag": "stock",
        "notes": "S5 IIX 800 Mbps All-Intra candidate rejected at RTOS model gate",
    },
    {
        "mode_id": "0x00e5",
        "name": "mov_30p_400mbps_4k_10bit",
        "ptp_prop": "0x06000013",
        "ptp_rc": "0x201D",
        "accepted": False,
        "accepted_source": "PTP 0x9409/0x06000013 (0x201D InvalidParameter, stock S5 II)",
        "produced": None,
        "result_vocab": "sensor-reject",
        "mode_tag": "stock",
        "notes": "S5 IIX 4K30 400 Mbps All-Intra candidate rejected at RTOS model gate",
    },
    {
        "mode_id": "0x017a",
        "name": "mov_30p_400mbps_c4k_10bit",
        "ptp_prop": "0x06000013",
        "ptp_rc": "0x201D",
        "accepted": False,
        "accepted_source": "PTP 0x9409/0x06000013 (0x201D InvalidParameter, stock S5 II)",
        "produced": None,
        "result_vocab": "sensor-reject",
        "mode_tag": "stock",
        "notes": "S5 IIX C4K30 400 Mbps All-Intra candidate rejected at RTOS model gate",
    },
)


def _parse_camcgi_result(body: str, error: str | None = None) -> str:
    m = RESULT_RE.search(body or "")
    if m:
        return m.group(1).strip()
    text = (body or "").strip()
    if text.startswith("ok"):
        return "ok"
    if text.startswith("err_"):
        return text.split(",", 1)[0]
    if error:
        return f"transport_error: {error}"
    return "unknown"


def _parse_setting_value(body: str, name: str) -> str | None:
    try:
        root = ET.fromstring(body)
        node = root.find("settingvalue")
        if node is not None:
            if name in node.attrib:
                return node.attrib[name]
            if node.attrib:
                return next(iter(node.attrib.values()))
            if (node.text or "").strip():
                return node.text.strip()
    except Exception:
        pass
    m = re.search(rf'{re.escape(name)}="([^"]*)"', body or "")
    return m.group(1) if m else None


def _camcgi_ro_get(host: str, params: dict[str, str], timeout_s: float = 3.0) -> tuple[int | None, str, str | None]:
    # Strictly read-only guard: never allow setsetting or write verbs!
    mode = params.get("mode", "")
    if mode not in ("getstate", "getsetting", "getinfo"):
        raise PermissionError(f"GUARDRAIL BLOCK: stock_baseline does not support non-RO cam.cgi mode '{mode}'")
    url = f"http://{host}/cam.cgi?{urllib.parse.urlencode(params)}"
    req = urllib.request.Request(url, headers={"User-Agent": CAM_CGI_UA, "Accept": "*/*"}, method="GET")
    try:
        with urllib.request.urlopen(req, timeout=timeout_s) as handle:
            return handle.status, handle.read().decode("utf-8", "replace"), None
    except urllib.error.HTTPError as exc:
        return exc.code, exc.read().decode("utf-8", "replace"), str(exc)
    except Exception as exc:
        return None, "", str(exc)


def run_stock_baseline(
    *,
    mock: bool = True,
    mock_scenario: str = "mixed",
    host: str | None = None,
    timeout_s: float = 3.0,
    control_run_id: str | None = None,
) -> dict[str, Any]:
    """Run read-only stock-mode baseline (`mode_tag='stock'`, `write_class=1`)."""
    wclass = enforce_write_class(1, persistent_camera_write=False)

    if not mock:
        if not host:
            precond = {
                "passed": False,
                "transport": "cam.cgi-ro",
                "raw_result": "no_host_specified",
                "reason": "No stock cam.cgi host provided; session precondition not met",
            }
            return _build_indeterminate_baseline(wclass, precond, control_run_id)

        _, state_body, state_err = _camcgi_ro_get(host, {"mode": "getstate"}, timeout_s=timeout_s)
        state_rc = _parse_camcgi_result(state_body, state_err)
        if state_rc != "ok":
            precond = {
                "passed": False,
                "transport": "cam.cgi-ro",
                "host": host,
                "raw_result": state_rc,
                "reason": f"cam.cgi getstate failed ({state_rc}); cannot draw codec conclusions",
            }
            return _build_indeterminate_baseline(wclass, precond, control_run_id)

        _, vq_body, vq_err = _camcgi_ro_get(host, {"mode": "getsetting", "type": "videoquality"}, timeout_s=timeout_s)
        vq_rc = _parse_camcgi_result(vq_body, vq_err)
        cur_vq = _parse_setting_value(vq_body, "videoquality") if vq_rc == "ok" else None
        precond = {
            "passed": True,
            "transport": "cam.cgi-ro",
            "host": host,
            "raw_result": state_rc,
            "reason": "cam.cgi getstate returned ok (read-only session active)",
        }
        probes: list[dict[str, Any]] = []
        if cur_vq:
            probes.append({
                "mode_id": None,
                "name": cur_vq,
                "accepted": True,
                "accepted_source": f"cam.cgi getsetting(videoquality) on {host}",
                "produced": None,
                "result_vocab": "OK",
                "mode_tag": "stock",
                "control_run_id": control_run_id,
                "notes": "Read-only active videoquality readback (no setsetting issued)",
            })
        return _build_completed_baseline(wclass, precond, probes, control_run_id, cur_vq)

    # Deterministic mock scenarios for offline / HIL testing
    if mock_scenario == "precondition_failed":
        precond = {
            "passed": False,
            "transport": "mock-stock-camcgi",
            "raw_result": "err_critical",
            "reason": "Session precondition failed (cam.cgi getstate returned err_critical; mirrors s5ii_stock_allintra_test.log)",
        }
        return _build_indeterminate_baseline(wclass, precond, control_run_id)

    precond = {
        "passed": True,
        "transport": "mock-stock-ptp",
        "raw_result": "ok",
        "reason": "Mock stock-mode read-only session precondition satisfied",
    }
    if mock_scenario == "accepted":
        probes = [dict(VERIFIED_STOCK_PTP_PROBES[0], control_run_id=control_run_id)]
    elif mock_scenario == "rejected":
        probes = [dict(p, control_run_id=control_run_id) for p in VERIFIED_STOCK_PTP_PROBES[1:]]
    elif mock_scenario == "mixed":
        probes = [dict(p, control_run_id=control_run_id) for p in VERIFIED_STOCK_PTP_PROBES]
    else:
        raise ValueError(f"Unknown mock_scenario: {mock_scenario}")

    return _build_completed_baseline(wclass, precond, probes, control_run_id, "mov_60p_200mbps_c4k_422_10bit")


def _build_indeterminate_baseline(
    wclass: Any,
    precond: dict[str, Any],
    control_run_id: str | None,
) -> dict[str, Any]:
    return {
        "instrument": "stock-baseline",
        "schema": "lightbulb-stock-baseline-v0.4",
        "read_only": True,
        "mode_tag": "stock",
        "write_class": wclass.write_class,
        "write_class_name": wclass.class_name,
        "body": "DC-S5M2 (MC8223)",
        "fw_id": "MC8223-FW3.7",
        "control_run_id": control_run_id,
        "session_precondition": precond,
        "codec_conclusion": None,
        "result_vocab": "indeterminate",
        "probes_total": None,
        "accepted_count": None,
        "rejected_count": None,
        "probes": [],
    }


def _build_completed_baseline(
    wclass: Any,
    precond: dict[str, Any],
    probes: list[dict[str, Any]],
    control_run_id: str | None,
    active_videoquality: str | None,
) -> dict[str, Any]:
    accepted_count = sum(1 for p in probes if p.get("accepted") is True)
    rejected_count = sum(1 for p in probes if p.get("accepted") is False)
    indet_count = sum(1 for p in probes if p.get("accepted") is None)
    return {
        "instrument": "stock-baseline",
        "schema": "lightbulb-stock-baseline-v0.4",
        "read_only": True,
        "mode_tag": "stock",
        "write_class": wclass.write_class,
        "write_class_name": wclass.class_name,
        "body": "DC-S5M2 (MC8223)",
        "fw_id": "MC8223-FW3.7",
        "control_run_id": control_run_id,
        "active_videoquality": active_videoquality,
        "session_precondition": precond,
        "codec_conclusion": "evaluated",
        "result_vocab": "OK" if indet_count == 0 else "indeterminate",
        "probes_total": len(probes),
        "accepted_count": accepted_count,
        "rejected_count": rejected_count,
        "indeterminate_count": indet_count,
        "probes": probes,
    }


def extract_accepted_evidence(baseline_report: dict[str, Any]) -> dict[str, dict[str, Any]]:
    """Convert a completed stock-baseline report into accepted_evidence for codec_inventory."""
    if not baseline_report.get("session_precondition", {}).get("passed"):
        return {}
    out: dict[str, dict[str, Any]] = {}
    for p in baseline_report.get("probes", []):
        key = (p.get("mode_id") or p.get("name") or "").strip().lower()
        if not key:
            continue
        out[key] = {
            "accepted": p.get("accepted"),
            "accepted_source": p.get("accepted_source"),
            "control_run_id": p.get("control_run_id") or baseline_report.get("control_run_id"),
            "mode_tag": "stock",
        }
    return out

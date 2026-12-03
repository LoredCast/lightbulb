#!/usr/bin/env python3
"""Host-only unit tests for b22_isp_pipeline_audit.py (ZERO USB / ZERO camera)."""

from __future__ import annotations

import struct
import sys
import unittest
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS_DIR))

import b22_isp_pipeline_audit as audit  # noqa: E402


class MockReadOnlyTransport:
    def __init__(self, bypassed: bool = False) -> None:
        self.bypassed = bypassed
        self.dram_reads: list[tuple[int, int]] = []
        self.mmio_reads: list[int] = []

    def read_dram(self, va: int, length: int) -> bytes:
        self.dram_reads.append((va, length))
        if va == audit.MODEL_VA:
            return struct.pack("<H", audit.EXPECTED_MODEL)
        if va == audit.FW_VA:
            return struct.pack("<I", 0x00010000 | audit.EXPECTED_FW_LOW16)
        if va == 0x1_0F88_3E7E:
            tbl = [0xFF10 if self.bypassed else 0x8080] * 15 + [0x8680, 0x8C80, 0x9380, 0x9980, 0xA080, 0xA680]
            return struct.pack("<21H", *tbl)
        if va == 0x1_10C8_5C68:
            buf = bytearray(length)
            struct.pack_into("<I", buf, 0x34, 0)
            return bytes(buf)
        return bytes(length)

    def read_mmio32(self, va: int) -> int:
        self.mmio_reads.append(va)
        if va == 0x1624_0B3C:
            return 0x04000400
        if va == 0x1624_0B40:
            return 0x04000400
        if va == 0x1624_0B44:
            return 0x04000400
        if va == 0x162C_0490:
            return 0x03000000
        if va == 0x162C_04B0:
            return 0x07FF07FF if self.bypassed else 0x01400400
        if va == 0x162C_0780:
            return 1 if self.bypassed else 0
        if va == 0x162C_0784:
            return 0x00FFFFFF if self.bypassed else 0
        if va == 0x1630_2F00:
            return 0 if self.bypassed else 1
        if va == 0x1630_3000:
            return 0x08110304 if self.bypassed else 0x08110305
        if va == 0x1630_3080:
            return 0x00550004 if self.bypassed else 0x00550005
        if va == 0x1640_5000:
            return 0 if self.bypassed else 1
        return 0

    def close(self) -> None:
        pass


class TestB22IspPipelineAudit(unittest.TestCase):
    def test_audit_detects_active_stages_vs_all_bypassed(self) -> None:
        s_stock = audit.capture_audit(MockReadOnlyTransport(bypassed=False), label="stock")
        s_clean = audit.capture_audit(MockReadOnlyTransport(bypassed=True), label="clean")
        self.assertTrue(s_stock["identity"]["identity_ok"])
        self.assertEqual(s_stock["decoded"]["stage_count"], 11)
        # Stock mock has 4 active stages: TDNR_TEMP, R2Y_YNR, R2Y_EDGE, CNR_OTF
        self.assertEqual(s_stock["decoded"]["active_count"], 4)
        # Clean bypassed mock has 0 active stages!
        self.assertEqual(s_clean["decoded"]["active_count"], 0)

        df = audit.diff_snapshots(s_stock, s_clean)
        self.assertGreaterEqual(df["changed_regions"], 5)
        changed_names = {c["region"] for c in df["changes"]}
        self.assertIn("tdnr0_alpha", changed_names)
        self.assertIn("r2y_ynr", changed_names)
        self.assertIn("r2y_med_edge", changed_names)
        self.assertIn("cnr_otf_c_en", changed_names)


if __name__ == "__main__":
    unittest.main()

#!/usr/bin/env python3
"""Host-only unit tests for b18_tdnr_tuning_dump.py. Zero camera or pyusb access."""

from __future__ import annotations

import json
import subprocess
import sys
import tempfile
import types
import unittest
from pathlib import Path
from unittest.mock import patch

TOOLS = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS))
import b18_tdnr_tuning_dump as b18  # noqa: E402


class B18TdnrTuningDumpTests(unittest.TestCase):
    def setUp(self) -> None:
        self.layout = json.loads(b18.DEFAULT_LAYOUT.read_text())

    def test_mock_tag_and_address_space_classification(self) -> None:
        snap = b18.make_mock_snapshot(include_low_dram=True)
        self.assertTrue(snap["mock"])
        self.assertIn("HOST-ONLY MOCK", snap["note"])
        self.assertEqual(snap["schema"], b18.SNAPSHOT_SCHEMA)
        self.assertTrue(b18.is_mmio_va(0x162C_0000))
        self.assertFalse(b18.is_dram_va(0x162C_0000))
        self.assertTrue(b18.is_dram_va(0x1_0F87_0000))
        self.assertFalse(b18.is_mmio_va(0x1_0F87_0000))
        self.assertEqual(snap["regions"]["low_dram_pq_window"]["length"], b18.LOW_DRAM_SIZE)

    def test_bld_alphaval_formula_matches_arm64_fixed_point(self) -> None:
        # dx = 48 - 16 = 32; dy = 8 => q = ((32 << 16) + 4) // 8 = 0x40000 => (0x40000 + 0x800) >> 12 = 64
        self.assertEqual(b18.compute_bld_alphaval_segment(16, 48, 8), 64)
        # dx = 0 or dy = 0 => 0
        self.assertEqual(b18.compute_bld_alphaval_segment(32, 32, 8), 0)
        self.assertEqual(b18.compute_bld_alphaval_segment(16, 48, 0), 0)
        # Negative dx => clamped to 0
        self.assertEqual(b18.compute_bld_alphaval_segment(64, 16, 8), 0)
        # Exact 16-bit shift before clamp: dx=255, dy=1 => q=0xFF0000 => 0xFF0 (4080)
        self.assertEqual(b18.compute_bld_alphaval_segment(0, 255, 1), 0xFF0)
        # Clamp upper bound at 0xFFF (12-bit max): dx=256, dy=1 => q=0x1000000 -> clamped to 0xFFF000 -> 0xFFF
        self.assertEqual(b18.compute_bld_alphaval_segment(0, 256, 1), 0xFFF)
        # Triad test
        triad = b18.compute_bld_alphaval_triad([16, 48, 96, 160], [8, 24, 56])
        self.assertEqual(triad, [64, 48, 32])

    def test_unpack_tdnr_bld_alphaval_mmio_5x12bit(self) -> None:
        r480 = 0x123 | (0x456 << 16) | (0xF000_F000)  # upper nibbles masked out
        r484 = 0x789 | (0xABC << 16)
        r488 = 0xDEF | (0x999 << 16)
        self.assertEqual(
            b18.unpack_tdnr_bld_alphaval_mmio(r480, r484, r488),
            [0x123, 0x456, 0x789, 0xABC, 0xDEF],
        )

    def test_capture_uses_strict_readonly_op48_mmio_and_op75_dram(self) -> None:
        calls48: list[int] = []
        calls75: list[tuple[int, int]] = []

        class FakeCam:
            def close(self) -> None:
                pass

        fb = types.SimpleNamespace()

        def read75(cam: object, va: int, length: int) -> bytes:
            calls75.append((va, length))
            if va == b18.MODEL_VA:
                return (0x0157).to_bytes(2, "little")
            if va == b18.FW_VA:
                return (0x0374).to_bytes(4, "little")
            return bytes(length)

        def read32(cam: object, va: int) -> int:
            calls48.append(va)
            return 0x0000_0100 if va == b18.TDNR0_BASE + 0x040 else 0

        fb.read_bytes75 = read75
        fb.read32 = read32
        # Deliberately omit write / op76 / op66 to ensure capture never touches them
        fake_usb = types.SimpleNamespace(S5IIReadOnly=lambda timeout: FakeCam())
        args = types.SimpleNamespace(
            mock=False,
            label="unit-test-cam",
            setting_name="profile",
            setting_value="vlog",
            pipe=0,
            include_low_dram=True,
            timeout=100,
            low_dram_chunk=0x200,
            pace_ms=0.0,
            mock_alpha_scale=1,
        )
        with patch.dict(sys.modules, {"s5ii_usb_check": fake_usb, "s5ii_m5_fbscan": fb}):
            snap = b18.capture_snapshot(args)

        self.assertFalse(snap["mock"])
        self.assertEqual(snap["errors"], [])
        self.assertEqual(snap["model"], "0x157")
        # Every op48 read must be in 0x16xx_xxxx MMIO space
        self.assertTrue(calls48)
        self.assertTrue(all(b18.is_mmio_va(va) for va in calls48))
        self.assertIn(b18.TDNR0_BASE + 0x040, calls48)
        self.assertIn(b18.TDNR0_BASE + 0x480, calls48)
        self.assertIn(b18.TDNR0_BASE + 0x4B0, calls48)
        self.assertIn(b18.TDNR0_BASE + 0x640, calls48)
        self.assertIn(b18.LTM_BASE + 0x0A3C, calls48)
        self.assertIn(b18.CNR_BASE + 0x2D00, calls48)
        self.assertIn(b18.R2Y_BASE + 0x2F00, calls48)
        self.assertIn(b18.R2Y_BASE + 0x2F88, calls48)
        self.assertIn(b18.R2Y_BASE + 0x3000, calls48)
        self.assertIn(b18.R2Y_BASE + 0x3080, calls48)
        self.assertIn(b18.R2Y_BASE + 0x3200, calls48)
        # Every op75 read must be in DRAM space, including 32 x 4KiB chunks of 0x1_0F87_0000
        self.assertTrue(all(b18.is_dram_va(va) for va, _ in calls75))
        low_chunks = [c for c in calls75 if b18.LOW_DRAM_BASE_VA <= c[0] < b18.LOW_DRAM_BASE_VA + b18.LOW_DRAM_SIZE]
        self.assertEqual(len(low_chunks), b18.LOW_DRAM_SIZE // 0x200)
        self.assertIn((b18.PQ_DRV_CTX_BASE_VA + b18.PQ_PRO_B2B_CTX_OFF, b18.PQ_PRO_B2B_CTX_LEN), calls75)
        self.assertIn((b18.PQ_DRV_CTX_BASE_VA + b18.PQ_PRO_B2B_ELF_OFF, b18.PQ_PRO_B2B_ELF_LEN), calls75)
        self.assertIn((b18.PQ_DRV_CTX_BASE_VA + b18.PQ_R2Y_BIT1_CTX_OFF, b18.PQ_R2Y_BIT1_CTX_LEN), calls75)
        self.assertIn((b18.PQ_DRV_CTX_BASE_VA + b18.PQ_3DNR_CTX_OFF, b18.PQ_3DNR_CTX_LEN), calls75)
        self.assertIn((b18.PQ_DRV_CTX_BASE_VA + b18.PQ_R2Y_MAIN_CTX_OFF, b18.PQ_R2Y_MAIN_CTX_LEN), calls75)
        self.assertIn((b18.PQ_DRV_CTX_BASE_VA + b18.PQ_R2Y_HEDGE_LUT_OFF, b18.PQ_R2Y_HEDGE_LUT_LEN), calls75)
        self.assertIn((b18.PQ_DRV_CTX_BASE_VA + b18.PQ_R2Y_MEDGE_LUT_OFF, b18.PQ_R2Y_MEDGE_LUT_LEN), calls75)
        self.assertIn((b18.ISP_REC_ARR_VA, b18.ISP_REC_READ_LEN), calls75)

    def test_offline_parser_decodes_all_30_curves_and_verifies_live_formula(self) -> None:
        snap = b18.make_mock_snapshot(include_low_dram=True, alpha_scale=1)
        parsed = b18.parse_snapshot_offline(snap, self.layout)
        self.assertTrue(parsed["mock"])
        self.assertTrue(parsed["mmio_decoded"]["tdnrfrm_en_bit8"])
        self.assertEqual(parsed["mmio_decoded"]["bld_alphaval_5x12b"][:3], [64, 48, 32])
        self.assertTrue(parsed["pq_3dnr_live_ctx_decoded"]["formula_matches_live_0_2"])
        self.assertEqual(parsed["shared_isp_record_decoded"]["tdnr_alpha_flag_0x2d"], 1)

        low = parsed["low_dram_decoded"]
        self.assertEqual(low["curve_table_count"], 30)
        self.assertEqual(len(low["scalar_bld_blocks"]), 4)
        for blk in low["scalar_bld_blocks"]:
            self.assertEqual(blk["predicted_bld_alphaval_0_2"], [64, 48, 32])
        for tbl in low["curve_tables"]:
            self.assertEqual(len(tbl["steps"]), 7)
            self.assertEqual([s["iso_bp_s16"] for s in tbl["steps"]], [100, 200, 400, 800, 1600, 3200, 6400])

    def test_diff_detects_monotonic_tdnr_and_ltm_changes(self) -> None:
        s1 = b18.make_mock_snapshot(label="scale-1", include_low_dram=False, alpha_scale=1)
        s2 = b18.make_mock_snapshot(label="scale-2", include_low_dram=False, alpha_scale=2)
        s3 = b18.make_mock_snapshot(label="scale-3", include_low_dram=False, alpha_scale=3)
        diff = b18.diff_snapshots([s1, s2, s3])
        self.assertTrue(diff["mock"])
        self.assertTrue(diff["regions"]["tdnr_mvdet_bld"]["changed"])
        self.assertTrue(diff["regions"]["tdnr_alpha"]["changed"])
        self.assertTrue(diff["regions"]["ltm_hf_strength"]["changed"])
        self.assertTrue(diff["regions"]["pq_3dnr_live_ctx"]["changed"])
        self.assertFalse(diff["regions"]["tdnr_spnr"]["changed"])
        # Verify monotonic increase on ltm_hf_strength
        ltm_u32 = diff["regions"]["ltm_hf_strength"]["changed_u32le"][0]
        self.assertEqual(ltm_u32["values"], [0x40, 0x80, 0xC0])
        self.assertTrue(ltm_u32["monotonic"])

    def test_cli_end_to_end_mock_capture_parse_and_diff(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            p1 = Path(td) / "s1.json"
            p2 = Path(td) / "s2.json"
            parsed_out = Path(td) / "parsed.json"
            diff_out = Path(td) / "diff.json"
            raw_bin = Path(td) / "low.bin"

            subprocess.run(
                [sys.executable, str(TOOLS / "b18_tdnr_tuning_dump.py"), "capture",
                 "--mock", "--include-low-dram", "--mock-alpha-scale", "1", "--out", str(p1)],
                check=True, capture_output=True, text=True,
            )
            subprocess.run(
                [sys.executable, str(TOOLS / "b18_tdnr_tuning_dump.py"), "capture",
                 "--mock", "--mock-alpha-scale", "2", "--out", str(p2)],
                check=True, capture_output=True, text=True,
            )
            subprocess.run(
                [sys.executable, str(TOOLS / "b18_tdnr_tuning_dump.py"), "parse-offline",
                 str(p1), "--out", str(parsed_out)],
                check=True, capture_output=True, text=True,
            )
            subprocess.run(
                [sys.executable, str(TOOLS / "b18_tdnr_tuning_dump.py"), "diff",
                 str(p1), str(p2), "--out", str(diff_out)],
                check=True, capture_output=True, text=True,
            )
            # Also test --raw-low-dram binary mode
            s1_data = json.loads(p1.read_text())
            raw_bin.write_bytes(bytes.fromhex(s1_data["regions"]["low_dram_pq_window"]["bytes"]))
            proc = subprocess.run(
                [sys.executable, str(TOOLS / "b18_tdnr_tuning_dump.py"), "parse-offline",
                 "--raw-low-dram", str(raw_bin)],
                check=True, capture_output=True, text=True,
            )
            raw_parsed = json.loads(proc.stdout)
            self.assertEqual(raw_parsed["low_dram_decoded"]["curve_table_count"], 30)
            self.assertEqual(len(raw_parsed["low_dram_decoded"]["tdnr_scale_table_1_movie_0x13e7e"]), 21)
            self.assertTrue(json.loads(parsed_out.read_text())["pq_3dnr_live_ctx_decoded"]["formula_matches_live_0_2"])
            self.assertTrue(json.loads(diff_out.read_text())["regions"]["tdnr_mvdet_bld"]["changed"])

    def test_live_low_dram_scale_tables_match_nr10_ratio(self) -> None:
        live_bin = Path(__file__).resolve().parents[2] / "research" / "evidence" / "b18_live_2026-12-01" / "low_dram_128k.bin"
        if not live_bin.exists():
            self.skipTest("live low_dram_128k.bin not present")
        decoded = b18.parse_low_dram_buffer(live_bin.read_bytes(), self.layout)
        t_movie = decoded["tdnr_scale_table_1_movie_0x13e7e"]
        # Proven hard floor: idx 0..14 are all 0x8080 (128/128 = 1.0x)
        for idx in range(15):
            self.assertEqual(t_movie[idx]["raw_hex"], "0x8080")
            self.assertEqual(t_movie[idx]["ratio"], 1.0)
        # Proven NR 10 ceiling: idx 20 is 0xA680 (166/128 = 1.296875x)
        self.assertEqual(t_movie[20]["raw_hex"], "0xa680")
        self.assertAlmostEqual(t_movie[20]["ratio"], 166 / 128, places=6)
        # Adjacent pq_pro_b2b table B goes all the way down to 0.0x at idx=0
        t_b2b_b = decoded["b2b_scale_table_b_0x13e54"]
        self.assertEqual(t_b2b_b[0]["raw_hex"], "0x0080")
        self.assertEqual(t_b2b_b[0]["ratio"], 0.0)
        # Proven pq_r2y Sharpness movie table goes 0.00x (idx=0) -> 0.625x (idx=10) -> 1.25x (idx=20)
        t_sharp_mov = decoded["r2y_sharp_scale_movie_0x17bd2"]
        self.assertEqual(t_sharp_mov[0]["raw_hex"], "0x0080")
        self.assertEqual(t_sharp_mov[0]["ratio"], 0.0)
        self.assertEqual(t_sharp_mov[10]["raw_hex"], "0x5080")
        self.assertEqual(t_sharp_mov[10]["ratio"], 0.625)
        self.assertEqual(t_sharp_mov[20]["raw_hex"], "0xa080")
        self.assertEqual(t_sharp_mov[20]["ratio"], 1.25)


if __name__ == "__main__":
    unittest.main()

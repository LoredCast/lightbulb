#!/usr/bin/env python3
"""Host-only tests for b15_video_nr_diff.py. No camera or pyusb required."""
from __future__ import annotations

import copy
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
import b15_video_nr_diff as b15  # noqa: E402
import b15_readout_snapshot as readout  # noqa: E402


class B15VideoNrDiffTests(unittest.TestCase):
    def series(self, name="sharpness"):
        return [
            b15.make_mock_snapshot(name, value, caller_struct=0x1_1D020000)
            for value in (-5, 0, 5)
        ]

    def test_mock_is_explicitly_not_camera_evidence(self):
        snap = self.series()[0]
        self.assertTrue(snap["mock"])
        self.assertIn("HOST-ONLY MOCK", snap["note"])
        self.assertEqual(snap["model"], "0x157")
        self.assertEqual(snap["regions"]["caller_bytes"]["length"], 4)
        self.assertEqual(snap["pointers"]["r2y_param_base"], 0x1630_0000)
        self.assertTrue(b15.is_mmio_va(0x1630_0000))
        self.assertFalse(b15.is_dram_va(0x1630_0000))

    def test_sharpness_diff_is_ordered_and_monotonic(self):
        result = b15.diff_snapshots(self.series())
        change = result["regions"]["r2y_params"]["changed_u32le"][0]
        self.assertEqual(change["offset"], 0)
        self.assertEqual(change["values"], [0, 5, 10])
        self.assertTrue(change["monotonic"])
        self.assertTrue(result["regions"]["r2y_params"]["candidate"])
        self.assertTrue(result["mock"])

    def test_nr_uses_independent_word(self):
        result = b15.diff_snapshots(self.series("nr"))
        offsets = [c["offset"] for c in result["regions"]["r2y_params"]["changed_u32le"]]
        self.assertEqual(offsets, [4])
        self.assertNotIn(0, offsets)

    def test_unchanged_input_is_not_a_candidate(self):
        snaps = [b15.make_mock_snapshot("nr", 0), b15.make_mock_snapshot("nr", 0)]
        result = b15.diff_snapshots(snaps)
        self.assertFalse(result["regions"]["r2y_params"]["candidate"])
        self.assertEqual(result["regions"]["r2y_params"]["changed_bytes"], [])

    def test_capture_uses_op48_for_r2y_mmio_and_op75_for_dram(self):
        calls48, calls75 = [], []

        class FakeCam:
            def close(self):
                pass

        fb = types.SimpleNamespace()

        def read75(cam, va, length):
            calls75.append((va, length))
            if va == b15.MODEL_VA:
                return (0x0157).to_bytes(2, "little")
            if va == b15.FW_VA:
                return (0x0374).to_bytes(4, "little")
            if va == b15.R2Y_PARAM_PTR_VA:
                return (0x1630_0000).to_bytes(8, "little")
            if va == b15.R2Y_CONTROL_TABLE_PTR_VA:
                return (0x1_1D010000).to_bytes(8, "little")
            return bytes(length)

        def read32(cam, va):
            calls48.append(va)
            return 0

        fb.read_bytes75 = read75
        fb.read32 = read32
        fake_usb = types.SimpleNamespace(S5IIReadOnly=lambda timeout: FakeCam())
        args = types.SimpleNamespace(
            mock=False, setting_name="nr", setting_value=0, label=None,
            pipe=0, caller_struct=0x1_1D020000, ipu_field=[], cnr_field=[],
            timeout=100,
        )
        with patch.dict(sys.modules, {"s5ii_usb_check": fake_usb, "s5ii_m5_fbscan": fb}):
            result = b15.capture_snapshot(args)
        self.assertEqual(calls48[0], 0x1630_0000 + b15.R2Y_PARAM_OFF)
        self.assertEqual(len(calls48), b15.R2Y_PARAM_LEN // 4)
        self.assertIn((0x1_1D010000, 8), calls75)
        self.assertIn((0x1_1D020000 + 0xB8, 4), calls75)
        self.assertFalse(result["errors"])

    def test_capture_auto_resolves_nested_caller_pointer(self):
        calls75 = []

        class FakeCam:
            def close(self):
                pass

        fb = types.SimpleNamespace()

        def read75(cam, va, length):
            calls75.append((va, length))
            if va == b15.MODEL_VA:
                return (0x0157).to_bytes(2, "little")
            if va == b15.FW_VA:
                return (0x0374).to_bytes(4, "little")
            if va == b15.R2Y_PARAM_PTR_VA:
                return (0x1630_0000).to_bytes(8, "little")
            if va == b15.R2Y_CONTROL_TABLE_PTR_VA:
                return (0x1_1D010000).to_bytes(8, "little")
            if va == b15.R2Y_RECORD_ARRAY_PTR_VA:
                return (0x1_1786FB38).to_bytes(8, "little")
            if va == 0x1_1786FB38 + 0x28:
                return (0x1_17862EA8).to_bytes(8, "little")
            return bytes(length)

        fb.read_bytes75 = read75
        fb.read32 = lambda cam, va: 0
        fake_usb = types.SimpleNamespace(S5IIReadOnly=lambda timeout: FakeCam())
        args = types.SimpleNamespace(
            mock=False, setting_name="nr", setting_value=0, label=None,
            pipe=0, caller_struct=None, ipu_field=[], cnr_field=[], timeout=100,
        )
        with patch.dict(sys.modules, {"s5ii_usb_check": fake_usb, "s5ii_m5_fbscan": fb}):
            result = b15.capture_snapshot(args)
        self.assertEqual(result["pointers"]["caller_struct"], 0x1_17862EA8)
        self.assertEqual(result["regions"]["caller_bytes"]["va"], 0x1_17862EA8 + 0xB8)

    def test_mixed_settings_or_pipes_are_rejected(self):
        with self.assertRaises(ValueError):
            b15.diff_snapshots([
                b15.make_mock_snapshot("sharpness", 0),
                b15.make_mock_snapshot("nr", 0),
            ])
        with self.assertRaises(ValueError):
            b15.diff_snapshots([
                b15.make_mock_snapshot("nr", 0, pipe=0),
                b15.make_mock_snapshot("nr", 0, pipe=1),
            ])

    def test_changed_base_va_invalidates_comparison(self):
        snaps = self.series()
        moved = copy.deepcopy(snaps[1])
        moved["regions"]["r2y_params"]["va"] += 0x1000
        moved["regions"]["r2y_params"]["va_hex"] = "0x1_1d001000"
        result = b15.diff_snapshots([snaps[0], moved, snaps[2]])
        self.assertIn("base VA changed", result["regions"]["r2y_params"]["error"])
        self.assertNotIn("candidate", result["regions"]["r2y_params"])

    def test_missing_region_is_an_error_not_a_zero(self):
        snaps = self.series()
        del snaps[1]["regions"]["caller_bytes"]
        result = b15.diff_snapshots(snaps)
        self.assertIn("missing", result["regions"]["caller_bytes"]["error"])

    def test_cli_mock_capture_and_diff(self):
        with tempfile.TemporaryDirectory() as td:
            out = Path(td) / "mock.json"
            cp = subprocess.run(
                [sys.executable, str(TOOLS / "b15_video_nr_diff.py"), "capture",
                 "--setting-name", "sharpness", "--setting-value=-5", "--mock",
                 "--caller-struct", "0x1_1d020000", "--out", str(out)],
                check=False, capture_output=True, text=True)
            self.assertEqual(cp.returncode, 0, cp.stderr)
            snap = json.loads(out.read_text())
            self.assertTrue(snap["mock"])
            dp = subprocess.run(
                [sys.executable, str(TOOLS / "b15_video_nr_diff.py"), "diff", str(out), str(out)],
                check=False, capture_output=True, text=True)
            self.assertEqual(dp.returncode, 0, dp.stderr)
            result = json.loads(dp.stdout)
            self.assertFalse(result["regions"]["r2y_params"]["candidate"])


class B15ReadoutSnapshotTests(unittest.TestCase):
    def test_mmio_survey_addresses(self):
        regions = dict((name, (va, length)) for name, va, length in readout.survey_regions())
        self.assertEqual(len(regions), 13)
        self.assertEqual(regions["pwch_ch0"][0], 0x1600_7000)
        self.assertEqual(regions["pwch_ch7"][0], 0x1600_7700)
        self.assertEqual(regions["p2m_ch0"][0], 0x1600_6800)
        self.assertEqual(regions["prch"][0], 0x1600_F500)

    def test_mock_readout_is_explicit_and_diffable(self):
        a = readout.make_mock_snapshot("mode-a")
        b = readout.make_mock_snapshot("mode-b")
        self.assertTrue(a["mock"])
        changed = b["regions"]["pwch_ch0"]["bytes"][:8]
        self.assertEqual(changed, "00000000")
        result = b15.diff_snapshots([a, b])
        self.assertIn("pwch_ch7", result["regions"])
        self.assertFalse(result["regions"]["pwch_ch0"]["candidate"])


if __name__ == "__main__":
    unittest.main()

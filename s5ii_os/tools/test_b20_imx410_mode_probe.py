#!/usr/bin/env python3
"""Host-only unit tests for b20_imx410_mode_probe.py (ZERO USB / ZERO camera access)."""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS_DIR))
sys.path.insert(0, str(TOOLS_DIR / "instruments"))

import b20_imx410_mode_probe as mprobe  # noqa: E402


class TestB20Imx410ModeProbe(unittest.TestCase):
    def test_catalog_loads_all_24_modes(self) -> None:
        cat = mprobe.load_imx410_catalog()
        self.assertEqual(len(cat), 24)
        # Verify key known IMX410 modes
        self.assertEqual((cat[1]["active_w"], cat[1]["active_h"], cat[1]["bin"]), (6064, 4040, [1, 1]))
        self.assertEqual((cat[9]["active_w"], cat[9]["active_h"], cat[9]["bin"]), (2020, 1342, [3, 3]))
        self.assertEqual((cat[12]["active_w"], cat[12]["active_h"], cat[12]["bin"]), (3032, 2012, [2, 2]))
        self.assertEqual((cat[16]["active_w"], cat[16]["active_h"], cat[16]["bin"]), (3032, 1176, [2, 2]))
        self.assertEqual((cat[17]["active_w"], cat[17]["active_h"], cat[17]["f50_line_ticks"]), (3032, 2012, 350))
        self.assertFalse(cat[17]["stock_wired"])
        self.assertTrue(cat[12]["stock_wired"])

    def test_decode_mock_snapshot_and_diff(self) -> None:
        s_6k = mprobe.make_mock_snapshot(mode_name="stock_6k30", mode_index=1, crop_w=5952, crop_h=3968)
        s_3k60 = mprobe.make_mock_snapshot(mode_name="stock_3k60", mode_index=12, crop_w=3032, crop_h=2012)

        d6 = mprobe.decode_snapshot(s_6k)
        self.assertTrue(d6["all_mode_ptrs_agree"])
        self.assertEqual(d6["active_imx410_mode"]["mode_index"], 1)
        self.assertEqual(d6["active_imx410_mode"]["descriptor"]["active_w"], 6064)
        self.assertEqual(d6["crop_geometry"], {"out_w": 5952, "out_h": 3968})
        self.assertEqual(d6["pq"]["a74_bucket"], 16)

        diff = mprobe.diff_snapshots([s_6k, s_3k60])
        self.assertEqual(diff["schema"], mprobe.DIFF_SCHEMA)
        self.assertEqual(len(diff["modes"]), 2)
        changed_names = {r["region"] for r in diff["region_diffs_vs_base"]["stock_3k60"]}
        self.assertIn("imx410_timing_bss", changed_names)
        self.assertIn("imx410_commit_ptrs", changed_names)
        self.assertIn("imx410_crop_bss", changed_names)

    def test_decode_against_real_rtdump_live_bss(self) -> None:
        from rtdump_index import DEFAULT_IMAGE, DEFAULT_RANGES, RtdumpIndex

        if not DEFAULT_IMAGE.exists() or not DEFAULT_RANGES.exists():
            self.skipTest("rtdump.bin not present")
        with RtdumpIndex(DEFAULT_IMAGE, DEFAULT_RANGES) as idx:
            regions = {}
            for name, va, length in mprobe.DRAM_REGIONS:
                if idx.span_for_va(va) is not None:
                    regions[name] = mprobe.region_entry(name, va, idx.read_va(va, length))
        snap = {"label": "rtdump_service_mode", "regions": regions}
        dec = mprobe.decode_snapshot(snap)
        self.assertTrue(dec["all_mode_ptrs_agree"])
        self.assertEqual(dec["active_imx410_mode"]["mode_index"], 9)
        self.assertEqual(dec["active_imx410_mode"]["descriptor"]["active_w"], 2020)
        self.assertEqual(dec["active_imx410_mode"]["descriptor"]["active_h"], 1342)
        self.assertEqual(dec["active_imx410_mode"]["descriptor"]["bin"], [3, 3])
        self.assertEqual(dec["crop_geometry"], {"out_w": 2000, "out_h": 1336})
        self.assertEqual(dec["timing"]["inck_khz"], 96000)

    def test_regression_against_real_b20_live_captures(self) -> None:
        import json

        live_dir = TOOLS_DIR.parents[1] / "research" / "evidence" / "b20_live"
        expected = [
            ("mode_6k30.json", 1, 5952, 3968, 16),
            ("mode_4k60_apsc.json", 22, 3984, 2240, 10),
            ("mode_fhd60_ff.json", 11, 3000, 1684, 12),
            ("mode_fhd120_after_record.json", 7, 2000, 1124, 13),
        ]
        for fname, exp_mi, exp_w, exp_h, exp_a74 in expected:
            p = live_dir / fname
            if not p.exists():
                self.skipTest(f"{fname} not present")
            dec = mprobe.decode_snapshot(json.loads(p.read_text(encoding="utf-8")))
            self.assertEqual(dec["active_imx410_mode"]["mode_index"], exp_mi)
            self.assertEqual(dec["crop_geometry"], {"out_w": exp_w, "out_h": exp_h})
            self.assertEqual(dec["pq"]["a74_bucket"], exp_a74)
            self.assertEqual(dec["mode_ptrs_hex"]["bss_172b1220"], dec["mode_ptrs_hex"]["bss_172b1498"])
            self.assertEqual(dec["mode_ptrs_hex"]["bss_172b1220"], dec["mode_ptrs_hex"]["bss_172c1fd8"])


if __name__ == "__main__":
    unittest.main()

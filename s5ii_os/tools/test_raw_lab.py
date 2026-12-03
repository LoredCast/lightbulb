#!/usr/bin/env python3
"""Offline unit tests + rtdump.bin VA cross-checks for raw_lab.py (Internal RAW Milestone 1)."""

import json
import struct
import tempfile
import unittest
from argparse import Namespace
from pathlib import Path

import raw_lab as rl


class TestRawLab(unittest.TestCase):
    def test_mock_probe_plan_and_dng_grab_produce_valid_dng14(self):
        self.assertEqual(rl.cmd_probe(Namespace(mock=True, pace=0.0)), 0)
        self.assertEqual(rl.cmd_plan(Namespace()), 0)
        with tempfile.TemporaryDirectory() as td:
            out = Path(td) / "frame.dng"
            rc = rl.cmd_grab(Namespace(mock=True, pace=0.0, out=str(out), addr="", width=64, rows=16, stride=96, packing="12p", force=False))
            self.assertEqual(rc, 0)
            blob = out.read_bytes()
            # Valid little-endian TIFF header + 19 ascending IFD tags + DNG 1.4 version tag
            magic, ver, ifd_off = struct.unpack_from("<2sHI", blob, 0)
            self.assertEqual((magic, ver, ifd_off), (b"II", 42, 8))
            n_tags = struct.unpack_from("<H", blob, ifd_off)[0]
            self.assertEqual(n_tags, 19)
            tags = [struct.unpack_from("<HHII", blob, ifd_off + 2 + i * 12) for i in range(n_tags)]
            tag_ids = [t[0] for t in tags]
            self.assertEqual(tag_ids, sorted(tag_ids))  # Strictly ascending per TIFF/DNG spec!
            self.assertIn(33422, tag_ids)  # CFAPattern
            self.assertIn(50706, tag_ids)  # DNGVersion
            # Verify exact pixel payload length (64 * 16 * 2 = 2048 bytes)
            strip_off = dict((t[0], t[3]) for t in tags)[273]
            strip_len = dict((t[0], t[3]) for t in tags)[279]
            self.assertEqual(strip_len, 64 * 16 * 2)
            self.assertEqual(len(blob), strip_off + strip_len)

    def test_unpack_bayer_12le_packed_roundtrip(self):
        # Pack two known 12-bit pixels: p0 = 0xABC (2748), p1 = 0x123 (291)
        b0 = 0xBC
        b1 = (0xA) | ((0x3) << 4)
        b2 = 0x12
        out = rl.unpack_bayer_12le_packed(bytes([b0, b1, b2]), 2, 1, 3)
        p0, p1 = struct.unpack("<HH", out)
        self.assertEqual((p0, p1), (0xABC, 0x123))

    def test_normalize_ddr_va_handles_32bit_offsets_and_b2r_placeholder(self):
        va, warn = rl.normalize_ddr_va(0x00FC00000)
        self.assertEqual(va, 0x10FC00000)
        self.assertIsNotNone(warn)
        va2, warn2 = rl.normalize_ddr_va(0x543D2000)
        self.assertEqual(va2, 0x1543D2000)
        self.assertIsNone(warn2)
        va3, warn3 = rl.normalize_ddr_va(0x4A0000000)
        self.assertEqual(va3, 0x1A0000000)
        self.assertIsNone(warn3)

    def test_rtdump_verifies_b2r_and_sro_pwch_mmio_anchors(self):
        dump_dir = rl.ml.RTDUMP_DIR
        if not (dump_dir / "rtdump.bin").is_file():
            self.skipTest("rtdump.bin not present")
        ranges = json.loads((dump_dir / "s5ii_rtdump_full_ranges.json").read_text())["ranges"]
        pr = [(r["start"], r["len"], r["offset"]) for r in ranges]
        with (dump_dir / "rtdump.bin").open("rb") as f:
            def r64(va: int) -> int:
                for s, sz, fo in pr:
                    if s <= va < s + sz:
                        f.seek(fo + va - s)
                        return struct.unpack("<Q", f.read(8))[0]
                raise AssertionError(f"VA 0x{va:09x} not in rtdump")

            # Verify B2R MMIO base 0x16220000 & shadow .bss 0x117D18B90 in IM_B2R_Set_InAddr_Info
            self.assertEqual(r64(0x11DA64C08), 0x117D18B90)
            self.assertEqual(r64(0x11DA64C18), 0x16220000)
            # Verify IM_PRO_SRO_PWCH base 0x16000000 in IM_PRO_SRO_PWCH_Ctrl_Bank
            self.assertEqual(r64(0x11DAAFE88), 0x16000000)


if __name__ == "__main__":
    unittest.main()

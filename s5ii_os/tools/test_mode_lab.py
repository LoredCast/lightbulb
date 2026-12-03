#!/usr/bin/env python3
"""Offline unit tests + rtdump.bin VA cross-checks for mode_lab.py (v7)."""

import json
import shutil
import struct
import subprocess
import tempfile
import unittest
from argparse import Namespace
from pathlib import Path
from unittest import mock

import mode_lab as ml


class TestModeLab(unittest.TestCase):
    def test_all_modes_bitrates_and_unified_all_pack_pass_guardrails(self):
        modes = ml.build_modes()
        self.assertEqual(len(modes), 16)  # 15 individual modes + `all` pack
        self.assertIn("all", modes)
        self.assertEqual(len(modes["all"]["append_qids"]), 6)
        forbidden_stock_labels = (
            (0x11F200770, 0x11F20079E),  # C4K 59.94p
            (0x11F2004A0, 0x11F2004CE),  # 4K 59.94p
            (0x11F200560, 0x11F20058E),  # 4K 50.00p
            (0x11F200CB0, 0x11F200CDE),  # 4K 47.95p
            (0x11F2005F0, 0x11F20061E),  # 6K OG 23.98p
            (0x11F200680, 0x11F2006AE),  # 5.9K 23.98p
            (0x11F200C50, 0x11F200C7E),  # 3.3K 47.95p
        )
        for br in ml.BITRATE_PRESETS:
            for with_422 in (False, True):
                bm = ml.build_modes(bitrate=br, with_422=with_422)
                for key, m in bm.items():
                    self.assertTrue(len(m.get("append_qids", [])) >= 1, f"{key} must append dedicated QID(s)")
                    for op in m["ops"]:
                        self.assertTrue(
                            ml._addr_allowed(op["kind"], op["addr"]),
                            f"Guardrail rejected {key} ({br}) {op['kind']} @0x{op['addr']:09x}",
                        )
                        self.assertFalse(
                            0x1C8C0E000 <= op["addr"] < 0x1C8C0EC00,
                            f"{key} must NOT use volatile 0x1C8C0E000 ring RAM for TILEs!",
                        )
                        for lo, hi in forbidden_stock_labels:
                            self.assertFalse(
                                lo <= op["addr"] < hi,
                                f"{key} must NOT modify stock UTF-16 label @0x{op['addr']:09x}",
                            )
        for key in modes:
            rc = ml.cmd_apply(Namespace(mock=True, mode=key, all=False, bitrate="stock", with_422=False, execute=True, no_menu_append=False, strict_verify=True))
            self.assertEqual(rc, 0, f"Mock apply failed for {key}")
        for br in ("low", "med", "high"):
            self.assertEqual(
                ml.cmd_apply(Namespace(mock=True, mode="6k_xpan_48p", all=False, bitrate=br, with_422=True, execute=True, no_menu_append=False, strict_verify=True)),
                0,
                f"Mock apply failed for bitrate={br}",
            )
        self.assertEqual(
            ml.cmd_apply(Namespace(mock=True, mode=None, all=True, bitrate="stock", with_422=False, execute=True, no_menu_append=False, strict_verify=True)),
            0,
        )

    def test_mock_sensor_and_verify_nr_pass(self):
        self.assertEqual(ml.cmd_sensor(Namespace(mock=True)), 0)
        self.assertEqual(ml.cmd_verify_nr(Namespace(mock=True)), 0)

    def test_commit_stub_v61_integrity_and_disassembly(self):
        self.assertEqual(len(ml.COMMIT_STUB), 264)
        word0 = struct.unpack_from("<I", ml.COMMIT_STUB, 0)[0]
        word3 = struct.unpack_from("<I", ml.COMMIT_STUB, 12)[0]
        self.assertEqual(word0, ml.COMMIT_STUB_MAGIC)
        self.assertEqual(word3, 0xF2C00089)  # movk x9, #4, lsl #32 -> UNCACHED 0x4C8C04000!
        self.assertNotEqual(word0, 0xD2805A0B)
        self.assertNotEqual(word0, 0xD2880009)
        self.assertNotEqual(word0, 0xD28AC6D0)
        if shutil.which("llvm-mc"):
            lines = [
                " ".join(f"0x{ml.COMMIT_STUB[i+k]:02x}" for k in range(4))
                for i in range(0, len(ml.COMMIT_STUB), 4)
            ]
            dis = subprocess.check_output(
                ["llvm-mc", "--disassemble", "--triple=aarch64"],
                input="\n".join(lines) + "\n",
                text=True,
            )
            self.assertIn("dc\tcivac, x10", dis)
            self.assertIn("dc\tcvac, x10", dis)
            self.assertIn("ic\tialluis", dis)
            self.assertIn("tbz\tw12, #0", dis)
            self.assertIn("tbnz\tw10, #0", dis)
            self.assertIn("br\tx11", dis)

    def test_export_cpp_produces_valid_studio_catalog_entries(self):
        with tempfile.TemporaryDirectory() as td:
            out = Path(td) / "modes.json"
            rc = ml.cmd_export_cpp(Namespace(modes=["6k_xpan_48p", "3k_og_48p", "full_height_48p", "6k_xpan_60p"], bitrate="stock", with_422=False, out=str(out)))
            self.assertEqual(rc, 0)
            data = json.loads(out.read_text())
            self.assertEqual(len(data), 4)
            self.assertEqual(data[0]["id"], "lab_6k_xpan_48p")
            self.assertIn("probe", data[0])
            self.assertEqual(len(data[0]["choices"]), 2)

    def test_rtdump_verifies_all_v7_lut_desc_tiles_scalers_and_menu_ptrs(self):
        dump_dir = Path(__file__).resolve().parents[2].joinpath("dumps/full_ram_dump_261MB_2026-11-28")
        if not (dump_dir / "rtdump.bin").is_file():
            self.skipTest("rtdump.bin not present")
        ranges = json.loads((dump_dir / "s5ii_rtdump_full_ranges.json").read_text())["ranges"]
        pr = [(r["start"], r["len"], r["offset"]) for r in ranges]

        with (dump_dir / "rtdump.bin").open("rb") as f:
            def r16(va: int) -> int:
                for s, sz, fo in pr:
                    if s <= va < s + sz:
                        f.seek(fo + va - s)
                        return struct.unpack("<H", f.read(2))[0]
                raise AssertionError(f"VA 0x{va:09x} not in rtdump")

            def r32(va: int) -> int:
                for s, sz, fo in pr:
                    if s <= va < s + sz:
                        f.seek(fo + va - s)
                        return struct.unpack("<I", f.read(4))[0]
                raise AssertionError(f"VA 0x{va:09x} not in rtdump")

            def r64(va: int) -> int:
                return r32(va) | (r32(va + 4) << 32)

            for s in ml.LUT_SLOTS_APSC_4K60:
                self.assertEqual(r32(ml.LUT_DRV_BASE + s * 4), 0x0D)
            for s in ml.LUT_SLOTS_FF_6K:
                self.assertEqual(r32(ml.LUT_DRV_BASE + s * 4), 0x01)
            for s in ml.LUT_SLOTS_APSC_33K:
                self.assertEqual(r32(ml.LUT_DRV_BASE + s * 4), 0x0C)
            for s in ml.LUT_SLOTS_FF_FHD60:
                self.assertEqual(r32(ml.LUT_DRV_BASE + s * 4), 0x12)

            # Verify EVERY code32 op across ALL 15 modes against rtdump.bin
            for key, m in ml.build_modes().items():
                for op in m["ops"]:
                    if op["kind"] == "code32":
                        self.assertEqual(
                            r32(op["addr"]), op["stock"],
                            f"CODE32 mismatch in {key} @0x{op['addr']:09x}",
                        )

            # Verify ALL 2-col AND 1-col multi-slice HEVC TILE entries (incl. wired FHD HFR!)
            for entry_va, rects_va, wh_va in (
                (ml.TILE_4K_ENTRY, ml.TILE_4K_RECTS, ml.TILE_4K_WH),
                (ml.TILE_C4K_ENTRY, ml.TILE_C4K_RECTS, ml.TILE_C4K_WH),
                (ml.TILE_59K_ENTRY, ml.TILE_59K_RECTS, ml.TILE_59K_WH),
                (ml.TILE_6KOG_ENTRY, ml.TILE_6KOG_RECTS, ml.TILE_6KOG_WH),
                (ml.TILE_33KB_ENTRY, ml.TILE_33KB_RECTS, ml.TILE_33KB_WH),
                (ml.TILE_33KA_ENTRY, ml.TILE_33KA_RECTS, ml.TILE_33KA_WH),
                (ml.TILE_4K_1T_4R_ENTRY, ml.TILE_4K_1T_4R_RECTS, ml.TILE_4K_1T_WH),
                (ml.TILE_4K_1T_8R_ENTRY, ml.TILE_4K_1T_8R_RECTS, ml.TILE_4K_1T_WH),
                (ml.TILE_4K_1T_6R_ENTRY, ml.TILE_4K_1T_6R_RECTS, ml.TILE_4K_1T_WH),
                (ml.TILE_C4K_1T_8RB_ENTRY, ml.TILE_C4K_1T_8RB_RECTS, ml.TILE_C4K_1T_WH),
                (ml.TILE_C4K_1T_8R_ENTRY, ml.TILE_C4K_1T_8R_RECTS, ml.TILE_C4K_1T_WH),
                (ml.TILE_C4K_1T_6R_ENTRY, ml.TILE_C4K_1T_6R_RECTS, ml.TILE_C4K_1T_WH),
                (ml.TILE_33K_1T_4R_ENTRY, ml.TILE_33K_1T_4R_RECTS, ml.TILE_33K_1T_WH),
                (ml.TILE_33K_1T_8R_ENTRY, ml.TILE_33K_1T_8R_RECTS, ml.TILE_33K_1T_WH),
                (ml.TILE_FHD_1T_4RA_ENTRY, ml.TILE_FHD_1T_1SL_RECTS, ml.TILE_FHD_1T_WH),
                (ml.TILE_FHD_1T_4RC_ENTRY, ml.TILE_FHD_1T_1SL_RECTS, ml.TILE_FHD_1T_WH),
                (ml.TILE_FHD_1T_4RB_ENTRY, ml.TILE_FHD_1T_2SL_RECTS, ml.TILE_FHD_1T_WH),
                (ml.TILE_FHD_1T_4RD_ENTRY, ml.TILE_FHD_1T_2SL_RECTS, ml.TILE_FHD_1T_WH),
            ):
                self.assertEqual(r64(entry_va + 0x40), rects_va, f"TILE rects ptr @0x{entry_va:09x}")
                self.assertEqual(r64(entry_va + 0x48), wh_va, f"TILE wh ptr @0x{entry_va:09x}")

            # Verify ALL DESCs are strictly LongGOP (+0x1C=1, +0x28=1) + matching HDRs!
            for d, sl, hs, co in (
                ml.C4K_48P_DESCS + ml.UHD4K_48P_DESCS + ml.UHD4K_50_60P_DESCS
                + ml.ANAM33K_48_50P_DESCS + ml.FHD_HFR_WIRED_DESCS + ml.FHD_50_60P_DESCS + ml.OG6K_24P_DESCS
            ):
                self.assertEqual(r32(d + 0x1C), 1, f"DESC @0x{d:09x} must be LongGOP (+0x1C==1)")
                self.assertEqual(r32(d + 0x28), 1, f"DESC @0x{d:09x} must be LongGOP (+0x28==1)")
                if hs is not None:
                    hdr = r64(hs)
                    self.assertEqual(r32(hdr), co, f"HDR codec mismatch @0x{hs:09x} -> 0x{hdr:09x}")
                    self.assertEqual(r32(hdr + 4), 3, f"HDR LongGOP flag mismatch @0x{hdr:09x}")

            # Verify photo-only ROM slots (incl. ROM_SLOT_FHD_ROWS4) are zero-padded
            for slot in (
                ml.ROM_SLOT_4K_COLS, ml.ROM_SLOT_4K_ROWS4, ml.ROM_SLOT_4K_ROWS8, ml.ROM_SLOT_4K_ROWS6,
                ml.ROM_SLOT_C4K_COLS, ml.ROM_SLOT_C4K_ROWS4, ml.ROM_SLOT_C4K_ROWS8, ml.ROM_SLOT_C4K_ROWS6,
                ml.ROM_SLOT_33K_COLS, ml.ROM_SLOT_33K_ROWS4, ml.ROM_SLOT_33K_ROWS8,
                ml.ROM_SLOT_6K_COLS, ml.ROM_SLOT_6K_ROWS4, ml.ROM_SLOT_59K_COLS, ml.ROM_SLOT_FHD_ROWS4,
            ):
                for idx in range(8, 33):
                    self.assertEqual(r16(slot + idx * 2), 0, f"ROM slot 0x{slot:09x}[{idx}] not zero!")

    def test_live_bus_v61_compact_single_shot_commit_offline(self):
        import s5ii_usb_check
        import s5ii_m5_fbscan as fb

        mem: dict[int, int] = {
            ml.HANDLER_VA: ml.HANDLER_STOCK & 0xFFFF,
            ml.HANDLER_VA + 2: (ml.HANDLER_STOCK >> 16) & 0xFFFF,
        }

        class FakeEp:
            def __init__(self, on_write):
                self._on_write = on_write

            def write(self, data, timeout=8000):
                self._on_write(data)
                return len(data)

        class FakeCam:
            def __init__(self, timeout=8000):
                self.timeout = timeout
                self.mps = 512
                self.closed = False
                self.triggers = 0
                self.op75_count = 0
                self.op76_count = 0
                self.ep_out = FakeEp(self._on_trigger)

            def setup(self, windex):
                pass

            def _r32(self, va):
                return mem.get(va, 0) | (mem.get(va + 2, 0) << 16)

            def _w32(self, va, v):
                mem[va] = v & 0xFFFF
                mem[va + 2] = (v >> 16) & 0xFFFF

            def _on_trigger(self, frame):
                self.triggers += 1
                assert self._r32(ml.STAGE_CACHED) == ml.STAGE_MAGIC
                op_cnt = self._r32(ml.STAGE_CACHED + 4)
                flags = self._r32(ml.STAGE_CACHED + 8)
                mc_cnt = self._r32(ml.STAGE_CACHED + 12)
                assert mc_cnt == (1 if self.triggers == 1 else 0)
                if flags & 1:
                    self._w32(ml.HANDLER_VA, ml.HANDLER_STOCK)
                self._w32(ml.STAGE_CACHED + 8, ml.STAGE_DONE_OK)
                self._w32(ml.STAGE_CACHED + 12, op_cnt)

            def xfer(self, cls, op, operands=b"", verbose=False):
                if op == 0x75:
                    self.op75_count += 1
                    idx = struct.unpack("<I", operands)[0]
                    va = 0x100000000 + idx * 2
                    v = mem.get(va, 0)
                    return 0x01, bytes([0x01, 0x00, 0xFF, 0x36, v & 0xFF, (v >> 8) & 0xFF]), True
                if op == 0x76:
                    self.op76_count += 1
                    idx, v = struct.unpack("<IH", operands)
                    va = 0x100000000 + idx * 2
                    mem[va] = v
                    return 0x01, bytes([0x01, 0x00, 0xFF, 0x01, 0x00, 0x00]), True
                if op == 0x48:
                    return 0x01, bytes([0x01, 0x00, 0xFF, 0x49, 0x03, 0x78, 0x56, 0x34, 0x12]), True
                raise AssertionError(f"unexpected op 0x{op:02x}")

            def close(self):
                self.closed = True

        with mock.patch.object(s5ii_usb_check, "S5IIReadOnly", FakeCam), \
             mock.patch.object(fb, "read_one_frame", return_value=(0x01, b"\x01\x00\xff\x05" + b"\x00" * 16)):
            bus = ml._LiveBus(pace_ms=0.0)
            n = bus.commit_ops([
                (ml.RING_UI_NTSC_VA, ml.UI_MOV_NTSC_STOCK & 0xFFFFFFFF, ml.UI_MOV_NTSC_BYTES),
                (ml.LUT_DRV_BASE + 30 * 4, ml.DRV_6K_SCOPE_11B, 4),
                (ml.ROM_SLOT_4K_COLS + 2, 45, 2),
            ], unarm_handler=False)
            self.assertEqual(n, 2)
            self.assertEqual(bus.read32(ml.HANDLER_VA), ml.HANDLER_BRANCH)
            r_before, w_before = bus.cam.op75_count, bus.cam.op76_count
            n2 = bus.commit_ops([(ml.LUT_DRV_BASE + 30 * 4, 0x0D, 4)], unarm_handler=True)
            self.assertEqual(n2, 1)
            self.assertEqual(bus.cam.op75_count - r_before, 8)
            self.assertEqual(bus.cam.op76_count - w_before, 12)
            self.assertEqual(bus.read32(ml.HANDLER_VA), ml.HANDLER_STOCK)
            bus.close()
            self.assertTrue(bus.cam.closed)


if __name__ == "__main__":
    unittest.main()

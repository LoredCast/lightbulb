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
    def test_3k_48_preserves_stock_area_selection(self):
        ops = ml.build_modes()["3k_og_48p"]["ops"]
        self.assertNotIn(ml.MENU_FULL_BADGE_VA, [op["addr"] for op in ops])

    def test_all_modes_bitrates_and_unified_all_pack_pass_guardrails(self):
        modes = ml.build_modes()
        self.assertEqual(len(modes), 20 + len(ml.ALLI_MODES) + len(ml.PRORES_MODES) + 1)  # + `all` pack (B25: +4 XPan variants; +3K CinemaScope 3 pipes; +3K XPan and 3K Open Gate 96p, -the old 3k_og_hfr)
        self.assertIn("all", modes)
        self.assertNotIn("6k_pano_48p", modes)
        self.assertEqual(len(modes["all"]["append_qids"]), 6)
        # Verify full_height_48p and 6k_xpan_60p have ZERO conflicting cells
        fh_cells = {(o["kind"], o["addr"]): o["val"] for o in modes["full_height_48p"]["ops"]}
        xp_cells = {(o["kind"], o["addr"]): o["val"] for o in modes["6k_xpan_60p"]["ops"]}
        clashes = [k for k in fh_cells if k in xp_cells and fh_cells[k] != xp_cells[k]]
        self.assertEqual(clashes, [], f"full_height_48p & 6k_xpan_60p should stack cleanly, got {clashes}")
        forbidden_stock_labels = (
            (0x11F200770, 0x11F20079E),  # C4K 59.94p
            (0x11F200CB0, 0x11F200CDE),  # 4K 47.95p
            (0x11F2005F0, 0x11F20061E),  # 6K OG 23.98p
            (0x11F200680, 0x11F2006AE),  # 5.9K 23.98p
            (0x11F200C50, 0x11F200C7E),  # 3.3K 47.95p
        )
        for br in ml.BITRATE_PRESETS:
            for with_422 in (False, True):
                bm = ml.build_modes(bitrate=br, with_422=with_422)
                for key, m in bm.items():
                    self.assertTrue(any(ml.menu_rows(m)), f"{key} must append dedicated QID(s)")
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

    def test_menu_tables_and_list_modes(self):
        modes = ml.build_modes()
        rows = [set(), set(), set(), set(), set(), set()]
        for key, m in modes.items():
            if key == "all":
                continue
            r = ml.menu_rows(m)
            for i in range(0, 6, 2):
                self.assertTrue(set(r[i]) <= set(r[i + 1]), key)  # shown entries are always allowed
            for i in range(6):
                rows[i] |= set(r[i])
        sizes = [(0x1028CF000, 0x1028CFA00, 0x4C0), (0x1028CFA00, 0x1028D0000, 332), (0x1028D0000, 0x1028D0A00, 0x2A0),
                 (0x1028D0A00, 0x1028D0F00, 212), (0x1028D1000, 0x1028D1A00, 0x260), (0x1028D1A00, 0x1028D2000, 124)]
        for i, (lo, hi, stock) in enumerate(sizes):  # everything at once fits
            self.assertLessEqual(lo + stock + (len(rows[i]) + 1) * (4 if i & 1 else 16), hi, i)
        for key in ml.PRORES_MODES:
            r = ml.menu_rows(modes[key])
            self.assertFalse(r[0] or r[2] or r[4], "ProRes entries are never added to the MOV lists")
        bus = ml._MockBus()
        w = ml._build_menu_append_writes(bus, ml.menu_rows(modes["prores_c4k"]), {}, record_backup=False)
        self.assertTrue(all(ml._addr_allowed("dram32", a) for a, _, _ in w))
        self.assertIn((ml.RING_WL_24_VA + ml.WL_P000_24_BYTES, 0x81E801E8, 4), w)
        self.assertFalse(any(a == ml.UI_MOV_24_PTR_VA for a, _, _ in w))

    def test_sensor_timing_exists_for_fixed_modes(self):
        dump = ml._LocalRtdump()
        if dump.read(ml.TIMING_ROW_2K100, 4) is None:
            self.skipTest("rtdump.bin not present")
        rows, a = {}, 0x11EADAC00
        while dump.read(a, 4) < 0x18:
            rows[a] = (dump.read(a, 4), dump.read(a + 4, 2))
            a += 16
        dump.close()
        fps_of = {0x16F: 11988, 0xFB: 10000, 0x13F: 2400, 0x13B: 2400, 0xB5: 5994, 0xB6: 5000, 0xB8: 4800,
                  0x94: 4800, 0xA6: 4800, 0xDB: 4800, 0xD9: 5000, 0xFD: 5994, 0xFE: 5000, 0xFC: 9590}
        for key, m in ml.build_modes().items():
            if key == "all" or not m["append_qids"]:
                continue
            now = dict(rows)
            for op in m["ops"]:
                if op["addr"] in now:
                    now[op["addr"]] = (op["val"], now[op["addr"]][1])
                elif op["addr"] - 4 in now:
                    now[op["addr"] - 4] = (now[op["addr"] - 4][0], op["val"])
            drv = {op["val"] for op in m["ops"] if ml.LUT_DRV_BASE <= op["addr"] < ml.LUT_DRV_BASE + 0x180}
            self.assertEqual(len(drv), 1, key)
            for q in m["append_qids"]:
                self.assertIn((next(iter(drv)), fps_of[q]), now.values(), f"{key}: no sensor timing for 0x{q:x}")
        for row in (ml.TIMING_ROW_2K100, ml.TIMING_ROW_XPAN24, ml.TIMING_ROW_3KOG24):
            self.assertEqual(rows[row][0], 0x02)  # a sensor mode no recording uses

    def test_three_slice_rows_follow_stock(self):
        self.assertEqual(ml._ctu_rows_3sl(2160), [6, 11, 12, 11, 12, 11])  # stock 4K 59.94p
        for h in (960, 1056, 1152, 1440, 1600, 1920):
            rows = ml._ctu_rows_3sl(h)[1:]
            total = (h + 31) // 32
            slices = [sum(rows[0:2]), sum(rows[2:4]), total - sum(rows[0:4])]
            self.assertLessEqual(max(slices) - min(slices), 1, h)

    def test_wide_hfr_motion_search_and_buffers(self):
        # Pictures wider than 2048 on the Full HD 95.90-120p profiles need the wide motion search block
        # (the wrong one moves the search window 32 lines down: smearing), and the encoder buffer
        # pointers of every setup stay stock (a bigger set for 95.90/100p shut the camera off).
        buffers = {0x11DD08860 + 24 * k for k in range(-3, 4)} | {0x11DD09508 + 24 * k for k in range(-3, 4)}
        wide = 0
        for bitrate in ("stock", "high"):
            for mid, m in ml.build_modes(bitrate).items():
                now = {o["addr"]: o for o in m["ops"] if o["kind"] != "memcpy"}
                self.assertFalse(buffers & set(now), mid)
                w = now.get(0x11DC260C8 + 0x04)          # width in the 119.88p descriptor
                if w is None or w["val"] <= 2048:
                    self.assertNotIn(0x11DB802D8, now, mid)
                    continue
                wide += 1
                self.assertEqual([now[a]["val"] for a in (0x11DB802D8, 0x11DB80342, 0x11DB8037C)],
                                 [0x2314141E, 0x1414, 0x14141423], mid)
                for rc in ml.FHD_HFR_RC_TABLES:
                    self.assertEqual([now[rc + o]["val"] for o in (0xF4, 0xF8, 0x100, 0x104, 0x108, 0x110)],
                                     [121, 73, 80, 89, 45, 48], mid)
        self.assertGreaterEqual(wide, 10)

    def test_full_hd_hfr_sensor_lookup(self):
        """Follow the camera's own steps for every Full HD 95.90/100/119.88p mode: record -> slot -> sensor mode
        and frame rate -> timing. The rate must be right and the whole readout must fit in a frame."""
        dump = ml._LocalRtdump()
        if dump.read(ml.TIMING_ROW_2K100, 4) is None:
            self.skipTest("rtdump.bin not present")
        # quality: (record table, rows, keys for full frame / APS-C / pixel:pixel, frame rate x100)
        stock_lookup = {0x16F: (0x11EAB5E90, 113, (0x04, 0x104, 0x204), 11988), 0xFB: (0x11EAB6928, 70, (0x04, 0x104, 0x204), 10000),
                        0xFC: (0x11EAB5E90, 113, (0x0E, 0x10D, 0x20C), 9590)}
        self.addCleanup(dump.close)
        checked = set()
        for key, m in ml.build_modes().items():
            if key == "all" or not set(m["append_qids"]) & set(stock_lookup):
                continue
            mem = {}
            for op in m["ops"]:
                if op["kind"] == "code32":
                    continue
                self.assertTrue(ml._addr_allowed(op["kind"], op["addr"]), hex(op["addr"]))
                n = 2 if op["kind"] == "dram16" else 4
                if "stock" in op:
                    self.assertEqual(dump.read(op["addr"], n), op["stock"], f"{key} {op['addr']:#x}")
                for i in range(n):
                    mem[op["addr"] + i] = op["val"] >> (8 * i) & 0xFF

            def rd(a, n=4):
                return sum((mem[b] if b in mem else dump.read(b & ~1, 2) >> (8 * (b & 1)) & 0xFF) << (8 * (b - a)) for b in range(a, a + n))

            for q in m["append_qids"]:
                table, count, keys, fps100 = stock_lookup[q]
                records = {}
                for i in range(count):
                    records.setdefault(rd(table + 24 * i), table + 24 * i)
                for k in keys[:2]:  # pixel:pixel keeps its stock readout
                    self.assertIn(k, records, f"{key} {q:#x}: no sensor record")
                    slot = rd(records[k] + 8)
                    drv = rd(ml.LUT_DRV_BASE + 4 * slot)
                    self.assertTrue(0x40000014 <= rd(ml.SLOT_CTL_VA + 4 * slot) <= 0x4000001F)
                    self.assertEqual(rd(ml.SLOT_FPS100_VA + 2 * slot, 2), fps100, f"{key} {q:#x}")
                    row = next((a for a in range(0x11EADAC00, 0x11EADB0F0, 16) if (rd(a), rd(a + 4, 2)) == (drv, fps100)), None)
                    self.assertIsNotNone(row, f"{key} {q:#x}: no timing for sensor mode {drv:#x}")
                    t = rd(row + 8, 8)
                    hmax, last, vmax, start = (rd(t + o, 2) for o in (0x08, 0x0A, 0x0C, 0x14))
                    rate = rd(t) * 1000 / (hmax * (vmax - 1) + last)
                    self.assertAlmostEqual(rate, fps100 / 100, delta=0.011, msg=f"{key} {q:#x}")
                    lines = rd(rd(0x11EADA6B8 + 16 * drv, 8) + 0x80) >> 16
                    self.assertGreaterEqual(vmax - start, lines, f"{key} {q:#x}: frame ends before the readout")
                checked.add((key, q))
        for want in [(k, q) for k in ("3k_scope_hfr_3p", "3k_xpan_hfr", "3k_ultra_hfr") for q in stock_lookup] + [("3k_og_96p", 0xFC), ("3k_og_96p", 0xFB)]:
            self.assertIn(want, checked)

    def test_sensor_mov_quality_slots(self):
        bus = ml._MockBus()
        bus.mem[0x10F81FB7C] = (0x013A << 16) | 0x0180
        bus.mem[0x11609258C] = 0x01380013
        bus.mem[0x116092590] = 0x013A0138
        with mock.patch("builtins.print") as output:
            ml._print_sensor_state(bus)
        output.assert_any_call("  Saved MP4=0x0180  Saved MOV=0x013a  MOV RAM=0x013a")

    def test_mock_sensor_and_verify_nr_pass(self):
        self.assertEqual(ml.cmd_sensor(Namespace(mock=True)), 0)
        self.assertEqual(ml.cmd_verify_nr(Namespace(mock=True)), 0)

    def test_commit_stub_v61_integrity_and_disassembly(self):
        self.assertEqual(len(ml.COMMIT_STUB), 496)
        self.assertLessEqual(len(ml.COMMIT_STUB), 720)
        word0 = struct.unpack_from("<I", ml.COMMIT_STUB, 0)[0]
        word3 = struct.unpack_from("<I", ml.COMMIT_STUB, 12)[0]
        self.assertEqual(word0, ml.COMMIT_STUB_MAGIC)
        self.assertEqual(word3, 0xF2C00089)  # movk x9, #4, lsl #32 -> UNCACHED 0x4C8C04000!
        self.assertNotEqual(word0, 0xD28AC6F0)  # distinct from unguarded V7 stub
        # EEPROM mirror must be blocked by guardrails
        self.assertFalse(ml._addr_allowed("dram16", 0x10F883E7E))
        self.assertFalse(ml._addr_allowed("dram16", 0x10F881BD8))
        self.assertFalse(ml._addr_allowed("dram16", 0x10F883E56))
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
            self.assertIn("dc\tcvac, x10", dis)
            self.assertIn("dc\tcvac, x8", dis)
            self.assertIn("ic\tialluis", dis)
            self.assertIn("tbnz\tw10, #0", dis)
            self.assertIn("br\tx11", dis)
            # V8 stub intentionally never restores OP66_STOCK (keeps hook armed until battery pull)
            self.assertNotIn("dc\tcivac", dis)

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
        dump_dir = ml.RTDUMP_DIR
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

            # Verify ALL 14 ROM slots are zero-padded AND completely unreferenced in 0x11DD0C000..0x11DD12000
            used_ptrs = {r64(va) for va in range(0x11DD0C000, 0x11DD12000, 8)}
            for slot in (
                ml.ROM_SLOT_4K_COLS, ml.ROM_SLOT_4K_ROWS4, ml.ROM_SLOT_4K_ROWS8, ml.ROM_SLOT_4K_ROWS6,
                ml.ROM_SLOT_C4K_COLS, ml.ROM_SLOT_C4K_ROWS4, ml.ROM_SLOT_C4K_ROWS8,
                ml.ROM_SLOT_33K_COLS, ml.ROM_SLOT_33K_ROWS4, ml.ROM_SLOT_33K_ROWS8,
                ml.ROM_SLOT_6K_COLS, ml.ROM_SLOT_6K_ROWS4, ml.ROM_SLOT_59K_COLS, ml.ROM_SLOT_FHD_ROWS4,
            ):
                self.assertNotIn(slot, used_ptrs, f"ROM slot 0x{slot:09x} is referenced by stock firmware!")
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
            # Full byte-for-byte readback of cave (496B = 248 reads) + stage (24B = 12 reads) + checks
            self.assertGreaterEqual(bus.cam.op75_count - r_before, len(ml.COMMIT_STUB) // 2 + 12)
            self.assertEqual(bus.cam.op76_count - w_before, 12)
            # V8 keeps OP66_VA armed until battery pull to prevent ARM64 I-cache poison!
            self.assertEqual(bus.read32(ml.HANDLER_VA), ml.HANDLER_BRANCH)
            bus.close()
            self.assertTrue(bus.cam.closed)


if __name__ == "__main__":
    unittest.main()

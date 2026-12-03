#!/usr/bin/env python3
"""Host-only unit tests for b20_tdnr_floor_probe.py (ZERO USB / ZERO camera access)."""

from __future__ import annotations

import struct
import sys
import unittest
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS_DIR))

import b20_tdnr_floor_probe as probe  # noqa: E402


class FakeCameraTransport:
    """In-memory mock transport simulating DC-S5M2 FW 3.7 DRAM + TDNR0 MMIO."""

    def __init__(
        self,
        model: int = probe.EXPECTED_MODEL,
        fw_low16: int = probe.EXPECTED_FW_LOW16,
        nr0_word: int = 0x8080,
        nr05_word: int = 0x8080,
        nr10_word: int = 0xA680,
        auto_propagate: bool = True,
    ) -> None:
        self.model = model
        self.fw_low16 = fw_low16
        self.table = [0x8080] * 15 + [0x8680, 0x8C80, 0x9380, 0x9980, 0xA080, 0xA680]
        self.table[0] = nr0_word
        self.table[1] = nr05_word
        self.table[20] = nr10_word
        self.auto_propagate = auto_propagate
        self.writes: list[tuple[int, int]] = []
        self.base_wght = [1024, 320, 256, 1280]
        self.active_wght = probe.predict_scaled_wght(self.base_wght, nr0_word)
        self.b2b_elf_en = 1
        self.b2b_scaled_9e = [40, 20, 10] + [0] * 15

    def read_dram(self, va: int, length: int) -> bytes:
        if va == probe.MODEL_VA and length == 2:
            return struct.pack("<H", self.model)
        if va == probe.FW_VA and length == 4:
            return struct.pack("<I", 0x00010000 | self.fw_low16)
        if va == probe.TDNR_MOVIE_TABLE_VA and length == probe.TDNR_MOVIE_TABLE_BYTES:
            return struct.pack(f"<{len(self.table)}H", *self.table)
        if va == probe.PQ_3DNR_LIVE_CTX_VA and length == probe.PQ_3DNR_LIVE_CTX_LEN:
            buf = bytearray(length)
            buf[0] = 1
            struct.pack_into("<I", buf, 4, 0x474)
            for off in (0x5E, 0x68, 0x72):
                struct.pack_into("<5H", buf, off, *self.active_wght)
            return bytes(buf)
        if va == probe.PQ_PRO_B2B_ELF_VA and length == probe.PQ_PRO_B2B_ELF_LEN:
            buf = bytearray(length)
            struct.pack_into("<I", buf, 0x34, self.b2b_elf_en)
            struct.pack_into("<18H", buf, 0x9E, *self.b2b_scaled_9e)
            return bytes(buf)
        raise AssertionError(f"Unexpected read_dram(0x{va:09x}, {length})")

    def read_mmio32(self, va: int) -> int:
        if va == probe.TDNR0_FRM_MMIO_VA:
            return 0x00000022
        if probe.TDNR0_WGHT_MMIO_VA <= va < probe.TDNR0_WGHT_MMIO_VA + probe.TDNR0_WGHT_MMIO_LEN:
            buf = bytearray(probe.TDNR0_WGHT_MMIO_LEN)
            for off in (0x00, 0x10, 0x20):
                struct.pack_into("<5H", buf, off, *self.active_wght)
            return struct.unpack_from("<I", buf, va - probe.TDNR0_WGHT_MMIO_VA)[0]
        raise AssertionError(f"Unexpected read_mmio32(0x{va:08x})")

    def write_dram16(self, va: int, value: int) -> None:
        if va != probe.TDNR_MOVIE_NR0_VA:
            raise ValueError("address lock violation")
        self.writes.append((va, value & 0xFFFF))
        self.table[0] = value & 0xFFFF
        if self.auto_propagate:
            self.active_wght = probe.predict_scaled_wght(self.base_wght, value & 0xFFFF)

    def close(self) -> None:
        pass


class TestB20TdnrFloorProbe(unittest.TestCase):
    def test_exact_pq_3dnr_wght_scaling_matches_live_hardware(self) -> None:
        base = [1024, 320, 256, 1280]
        # Proven live captures: NR 0/5/7 (0x8080), NR 8 (0x8C80), NR 10 (0xA680)
        self.assertEqual(probe.predict_scaled_wght(base, 0x8080), [1024, 320, 256, 1280, 1280])
        self.assertEqual(probe.predict_scaled_wght(base, 0x8C80), [1120, 350, 280, 1400, 1400])
        self.assertEqual(probe.predict_scaled_wght(base, 0xA680), [1328, 415, 332, 1660, 1660])
        # Stride 1 safe presets (lo == 0x80 and >1.0x boost / hardware max clamp)
        self.assertEqual(probe.predict_scaled_wght(base, 0x4080), [512, 160, 128, 640, 640])
        self.assertEqual(probe.predict_scaled_wght(base, 0x2080), [256, 80, 64, 320, 320])
        self.assertEqual(probe.predict_scaled_wght(base, 0x0080), [0, 0, 0, 0, 0])
        self.assertEqual(probe.predict_scaled_wght(base, 0xFF80), [2040, 638, 510, 2047, 2047])
        self.assertEqual(probe.predict_scaled_wght(base, 0xFF40), [2047, 1275, 1020, 2047, 2047])
        self.assertEqual(probe.predict_scaled_wght(base, 0xFF10), [2047, 2047, 2047, 2047, 2047])

    def test_dry_run_performs_zero_writes_without_transport(self) -> None:
        res = probe.run_apply_or_restore(None, "half", execute=False)
        self.assertTrue(res["dry_run"])
        self.assertFalse(res["executed_write"])
        self.assertEqual(res["plan"]["target_va_hex"], "0x10f883e7e")
        self.assertEqual(res["plan"]["op76_index_hex"], "0x07c41f3f")
        self.assertEqual(res["plan"]["predicted_vlog_iso640_wght"], [512, 160, 128, 640, 640])

    def test_status_reads_table_tdnr0_and_corrected_b2b_elf(self) -> None:
        tx = FakeCameraTransport()
        res = probe.run_status(tx)
        self.assertFalse(res["executed_write"])
        self.assertTrue(res["preconditions_ok"])
        self.assertEqual(tx.writes, [])
        self.assertEqual(res["telemetry"]["tdnr0_mmio"]["wght_ch0"], [1024, 320, 256, 1280, 1280])
        self.assertTrue(res["telemetry"]["tdnr0_mmio"]["ctx_matches_mmio"])
        self.assertEqual(res["telemetry"]["pq_pro_b2b_elf_5c68"]["va_hex"], "0x110c85c68")
        self.assertEqual(res["telemetry"]["pq_pro_b2b_elf_5c68"]["elf_enable_34_hex"], "0x00000001")

    def test_apply_half_then_zero_then_restore_stock(self) -> None:
        tx = FakeCameraTransport()
        r_half = probe.run_apply_or_restore(tx, "half", execute=True, settle_ms=0)
        self.assertTrue(r_half["write_verified_in_dram"])
        self.assertTrue(r_half["tdnr0_wght_changed"])
        self.assertEqual(r_half["after"]["telemetry"]["tdnr0_mmio"]["wght_ch0"], [512, 160, 128, 640, 640])
        self.assertEqual(tx.writes, [(probe.TDNR_MOVIE_NR0_VA, 0x4080)])

        r_zero = probe.run_apply_or_restore(tx, "zero", execute=True, settle_ms=0)
        self.assertEqual(r_zero["after"]["telemetry"]["tdnr0_mmio"]["wght_ch0"], [0, 0, 0, 0, 0])

        r_rest = probe.run_apply_or_restore(tx, "stock", execute=True, settle_ms=0)
        self.assertEqual(r_rest["action"], "restore")
        self.assertEqual(r_rest["after"]["telemetry"]["tdnr0_mmio"]["wght_ch0"], [1024, 320, 256, 1280, 1280])

    def test_precondition_failures_abort_before_any_write(self) -> None:
        for bad_kwargs in [
            {"model": 0x9999},
            {"fw_low16": 0x0360},
            {"nr0_word": 0x1234},
            {"nr05_word": 0x9999},
            {"nr10_word": 0x8080},
        ]:
            tx = FakeCameraTransport(**bad_kwargs)
            with self.assertRaises(RuntimeError):
                probe.run_apply_or_restore(tx, "half", execute=True, settle_ms=0)
            self.assertEqual(tx.writes, [], f"Must not write on bad preconditions {bad_kwargs}")

    def test_check_retention_verdicts(self) -> None:
        tx_kept = FakeCameraTransport(nr0_word=0x4080)
        self.assertEqual(probe.run_check_retention(tx_kept, "half")["verdict"], "RETAINED_ACROSS_TRANSITION")
        self.assertEqual(tx_kept.writes, [])

        tx_reset = FakeCameraTransport(nr0_word=0x8080)
        self.assertEqual(probe.run_check_retention(tx_reset, "half")["verdict"], "RELOADED_TO_STOCK_0x8080")

    def test_real_live_low_dram_128k_matches_preconditions(self) -> None:
        low_path = TOOLS_DIR.parents[1] / "research" / "evidence" / "b18_live_2026-12-01" / "low_dram_128k.bin"
        if not low_path.exists():
            self.skipTest("live low_dram_128k.bin not present")
        low = low_path.read_bytes()
        off = probe.TDNR_MOVIE_TABLE_VA - 0x1_0F87_0000
        words = list(struct.unpack_from(f"<{probe.TDNR_MOVIE_TABLE_COUNT}H", low, off))
        self.assertEqual(words[0], 0x8080)
        self.assertEqual(words[1], 0x8080)
        self.assertEqual(words[14], 0x8080)
        self.assertEqual(words[16], 0x8C80)
        self.assertEqual(words[20], 0xA680)


if __name__ == "__main__":
    unittest.main()

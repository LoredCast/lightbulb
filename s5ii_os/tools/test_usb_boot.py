"""Offline regression tests for USB boot ownership. No camera or socket needed."""
import struct
import unittest
from unittest.mock import Mock

import rigd


class UsbBootTest(unittest.TestCase):
    def setUp(self):
        self.cam = rigd.MockCamera()
        self.rig = rigd.RigDaemon(self.cam)

    def test_running_hook_overrides_cached_preflight(self):
        self.assertTrue(self.rig.preflight()["ok"])
        self.cam.mem_anchors[rigd.TSK4302_SITE_A_VA] = 0x94B11218
        with self.assertRaises(RuntimeError):
            self.rig.boot(0)
        self.assertEqual(self.cam.op76_writes, 0)
        self.assertEqual(self.cam.boot_count, 0)

    def test_warm_loader_owns_shared_workspace(self):
        for state in (3, 4, 6, 7):
            self.cam.read75 = Mock(return_value=struct.pack("<I", state))
            with self.assertRaisesRegex(RuntimeError, "auto-start is busy"):
                self.rig.boot(0)
            self.cam.read75.assert_called_once_with(0x10F937BF0, 4)
        self.assertEqual(self.cam.op76_writes, 0)

    def test_resume_during_upload(self):
        self.cam.read75 = Mock(side_effect=[bytes(4), struct.pack("<I", 4)])
        with self.assertRaisesRegex(RuntimeError, "auto-start is busy"):
            self.rig.boot(0)
        self.assertEqual(self.cam.boot_count, 0)

    def test_trigger_is_never_replayed_after_timeout(self):
        self.cam.arm_and_trigger = Mock(side_effect=TimeoutError())
        with self.assertRaisesRegex(RuntimeError, "Boot interrupted"):
            self.rig.boot(0)
        self.cam.arm_and_trigger.assert_called_once()

    def test_recovery_never_clears_live_button_handler(self):
        for hook, handler, writes in [(0x94B11218, 0x17FFFF4C, 0),
                                      (rigd.TSK4302_SITE_A_OK, rigd.HANDLER_STOCK, 0),
                                      (rigd.TSK4302_SITE_A_OK, 0x17FFFF4C, 1)]:
            link = Mock()
            link.read32_anchor.side_effect = [hook, handler]
            rigd.LiveUSBCamera.restore_stock_handler(link)
            self.assertEqual(link.write76_paced.call_count, writes)
            if writes:
                self.assertEqual(link.write76_paced.call_args.args[0], rigd.HANDLER_VA)

    def test_manual_start_after_failed_warm_boot(self):
        self.cam.read75 = Mock(return_value=struct.pack("<I", 5))
        self.assertTrue(self.rig.boot(0x00650000)["ok"])
        self.assertEqual(self.cam.boot_count, 1)

    def test_warm_and_usb_stubs_invariants(self):
        from pathlib import Path
        import subprocess
        root = Path(__file__).resolve().parent.parent
        warm_bin = (root / "build" / "lantern_warm_boot_stub.bin").read_bytes()
        self.assertLessEqual(len(warm_bin), 1488)
        # Every retained .app hook cleanup anchor must be present in the warm stub:
        # op66, TSK4302, 4 DPROBE sites, FWERR, 2 PLANE sites, legacy VOTE probe, DMOV magic
        for word in (0x1FCF02D0, 0x1D0ABA10, 0x1DA3B7D0, 0x1DA4E950, 0x1DA3B7B4,
                     0x1DA4E964, 0x1D3B3A20, 0x1F051174, 0x1EF386EC, 0x1CE2F6C0,
                     0x564F4D44, 0x17FFFF4C, 0x17F3EED0):
            self.assertIn(struct.pack("<I", word), warm_bin, f"missing 0x{word:08x} in warm stub")
        # Loader binary must match Studio asset, stay <= 512 B, and use SMP ic ialluis
        warm_dis = subprocess.check_output(["llvm-objdump", "-d", str(root / "build" / "warm_boot_stub.o")], text=True)
        self.assertIn("#0xa407", warm_dis, "warm stub must treat DFS_Read EOF (0xA407) as clean end-of-file")
        self.assertNotIn("lsl #12\n", warm_dis.split("0xe002")[1],
                         "warm stub must accept domain-1 T-Kernel task IDs (e.g. 0x010001FD), not reject >0x8000")
        self.assertIn("b.le\t", warm_dis.split("0xe002")[1],
                      "warm stub must classify signed w0 <= 0 (0, negative err, 0xB0AD10AD) as failed")
        loader_bin = (root / "build" / "lantern_loader_payload.bin").read_bytes()
        studio_bin = (root.parent / "studio" / "assets" / "loader" / "lantern_loader_payload.bin").read_bytes()
        self.assertLessEqual(len(loader_bin), 512)
        self.assertEqual(loader_bin, studio_bin)
        dis = subprocess.check_output(["llvm-objdump", "-d", str(root / "build" / "loader.o")], text=True)
        self.assertNotIn("ic\tiallu\n", dis)
        self.assertGreaterEqual(dis.count("ic\tialluis"), 2)
        self.assertIn("cbz\tx0,", dis)


if __name__ == "__main__":
    unittest.main()

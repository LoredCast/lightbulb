#!/usr/bin/env python3
"""
Lumix Lightbulb OS v0.3 — Persistent Camera Session Daemon (tools/rigd.py)

Transport behavior and write checks:
  - Persistent USB session for 04DA:2370 (or --mock HIL Camera for offline/CI).
  - Auto-reset / re-enumerate on USB timeout; waits for device to return.
  - Exactly THREE 4-byte op 0x48 anchor reads (refreshed on every boot):
      0x1_1FCF_02D0 (0xAA0003E4), 0x1_1D0A_BA10 (0x97FFFCAC), 0x1_1D0A_BB80 (0x97F09EBC).
  - op 0x75 ONLY for all high-ring status/log/command reads (op 0x48 is not used >= 0x1_C000_0000).
  - Conservative paced op 0x76 uploads (2.0 ms/word default, 8 s transfer timeout).
  - 1.5 s timeout ONLY for the op 0x66 trigger reply.
  - Volatile as of now (writes go to cave 0x1FCF0000..0x1FCF02D3 and cmd page 0x1F100F100..F).
  - Never clear a potentially live input trampoline from USB.
"""

from __future__ import annotations

import argparse
import json
import os
import socket
import struct
import sys
import time
from pathlib import Path
from typing import Any

TOOLS_DIR = Path(__file__).resolve().parent
LANTERN_ROOT = TOOLS_DIR.parent
REPO_ROOT = LANTERN_ROOT.parent
sys.path.insert(0, str(REPO_ROOT))
sys.path.insert(0, str(TOOLS_DIR))

from instruments.experiment_engine import RequestDeduplicator
from instruments.write_ladder import enforce_write_class

DEFAULT_SOCKET = "/tmp/lightbulb_rigd.sock"
LOADER_BIN = LANTERN_ROOT / "build" / "lantern_loader_payload.bin"

# Proven MC8223 FW 3.7 anchors
HANDLER_VA = 0x1_1FCF02D0
HANDLER_STOCK = 0xAA0003E4
TSK4302_SITE_A_VA = 0x1_1D0A_BA10
TSK4302_SITE_A_OK = 0x97FFFCAC
TSK4302_SITE_B_VA = 0x1_1D0A_BB80
TSK4302_SITE_B_OK = 0x97F09EBC
TRAMP_SLOT_VA = 0x1_1FCF0270
CAVE_PAYLOAD_VA = 0x1_1FCF0000
CAVE_PARAM0_VA = 0x1_1FCF0200
CAVE_PATH_VA = 0x1_1FCF0210
CAVE_MARKER_VA = 0x1_1FCF02C0

LOG_VA = 0x1_F100_0000
STATUS_VA = 0x1_F100_F000
STATUS_SIZE = 152
CMD_VA = 0x1_F100_F100
CMD_MAGIC = 0x52494721  # "RIG!"

# Strict allowed write windows
ALLOWED_WRITE_RANGES = (
    (0x1_1FCF_0000, 0x1_1FCF_02D4),  # Stage-1 cave + op 0x66 handler word only (NEVER 0x1FCF0400+ or 0x1FCF2230!)
    (0x1_F100_F100, 0x1_F101_0000),  # RIG! command page only
)

CMD_MAP = {
    "mod.list": 1,
    "mod.launch": 2,
    "mod.stop": 3,
    "job.list": 4,
    "job.result": 5,
    "key": 6,
    "inject.export_fail": 7,
    "inject.missing_reg": 8,
    "recipe.run_sd": 9,
    "recipe.run_buf": 10,
    "frame.probe": 11,
    "recovery.audit": 12,
    "dump.stop": 13,
    "quit": 99,
}


def assert_write_allowed(va: int, length: int) -> None:
    end = va + length
    if 0x1_1FCF_0400 <= va or (va <= 0x1_1FCF_2230 < end):
        if not (0x1_F100_F100 <= va and end <= 0x1_F101_0000):
            raise PermissionError(f"GUARDRAIL BLOCK: write outside the supported range, VA 0x{va:x}..0x{end:x}")
    for lo, hi in ALLOWED_WRITE_RANGES:
        if lo <= va and end <= hi:
            return
    raise PermissionError(f"GUARDRAIL BLOCK: write 0x{va:x}..0x{end:x} outside volatile cave/cmd ranges")


def assert_op48_anchor_only(va: int) -> None:
    if va >= 0x1_C000_0000:
        raise PermissionError(f"GUARDRAIL BLOCK: op 0x48 strictly banned on high ring VA 0x{va:x} (use op 0x75)")
    if va not in (HANDLER_VA, TSK4302_SITE_A_VA, TSK4302_SITE_B_VA, CAVE_PAYLOAD_VA, CAVE_PATH_VA, TRAMP_SLOT_VA):
        raise PermissionError(f"GUARDRAIL BLOCK: op 0x48 restricted to stock anchors/cave, got 0x{va:x}")


class CameraTransport:
    """Abstract transport interface for live USB (04DA:2370) or HIL MockCamera."""

    def connect(self) -> None:
        raise NotImplementedError

    def reset_link(self) -> None:
        raise NotImplementedError

    def read32_anchor(self, va: int) -> int:
        raise NotImplementedError

    def read75(self, va: int, length: int) -> bytes:
        raise NotImplementedError

    def write76_paced(self, va: int, data: bytes, pace_ms: float = 2.0) -> None:
        raise NotImplementedError

    def arm_and_trigger(self, trigger_timeout_s: float = 1.5) -> dict[str, Any]:
        raise NotImplementedError

    def restore_stock_handler(self) -> None:
        raise NotImplementedError

    def close(self) -> None:
        raise NotImplementedError


class LiveUSBCamera(CameraTransport):
    """Conservative, auto-recovering live USB transport for S5 II Service Mode (04DA:2370)."""

    def __init__(self, xfer_timeout_ms: int = 8000):
        self.xfer_timeout_ms = xfer_timeout_ms
        self.cam = None

    def connect(self) -> None:
        if self.cam is not None:
            return
        from s5ii_usb_check import S5IIReadOnly
        last_exc: Exception | None = None
        for _ in range(16):
            try:
                self.cam = S5IIReadOnly(timeout=self.xfer_timeout_ms)
                return
            except Exception as exc:
                last_exc = exc
                time.sleep(0.4)
        raise RuntimeError(f"Cannot connect to 04DA:2370: {last_exc}")

    def reset_link(self) -> None:
        self.close()
        try:
            import usb.core
            d = usb.core.find(idVendor=0x04DA, idProduct=0x2370)
            if d is not None:
                d.reset()
        except Exception:
            pass
        time.sleep(2.5)
        self.connect()

    def read32_anchor(self, va: int) -> int:
        assert_op48_anchor_only(va)
        self.connect()
        import s5ii_m5_fbscan as fb
        return fb.read32(self.cam, va)

    def read75(self, va: int, length: int) -> bytes:
        self.connect()
        import s5ii_m5_fbscan as fb
        return fb.read_bytes75(self.cam, va, length)

    def write76_paced(self, va: int, data: bytes, pace_ms: float = 2.0) -> None:
        assert_write_allowed(va, len(data))
        self.connect()
        from s5ii_poke76 import index_from_va, write16
        if len(data) & 1:
            data = data + b"\x00"
        base = index_from_va(va)
        delay_s = max(0.0, pace_ms / 1000.0)
        for off in range(0, len(data), 2):
            val = int.from_bytes(data[off:off + 2], "little")
            idx = base + off // 2
            last_exc: Exception | None = None
            for attempt in range(4):
                try:
                    write16(self.cam, idx, val)
                    last_exc = None
                    break
                except Exception as exc:
                    last_exc = exc
                    try:
                        self.cam.ep_in.read(self.cam.mps, timeout=20)
                    except Exception:
                        pass
                    time.sleep(0.05 * (attempt + 1))
            if last_exc is not None:
                raise last_exc
            if delay_s > 0:
                time.sleep(delay_s)

    def arm_and_trigger(self, trigger_timeout_s: float = 1.5) -> dict[str, Any]:
        self.connect()
        import s5ii_m5_fbscan as fb
        fb.arm_branch(self.cam)
        old_to = getattr(self.cam, "timeout", self.xfer_timeout_ms)
        self.cam.timeout = int(trigger_timeout_s * 1000)
        dropped = False
        try:
            fb.trigger(self.cam)
        except Exception:
            dropped = True
        finally:
            self.cam.timeout = old_to
        return {"armed": True, "trigger_dropped": dropped}

    def restore_stock_handler(self) -> None:
        # No writes after an uncertain trigger if the camera already took
        # ownership. The input trampoline belongs to the running shell.
        if self.read32_anchor(TSK4302_SITE_A_VA) != TSK4302_SITE_A_OK:
            return
        if self.read32_anchor(HANDLER_VA) == 0x17FFFF4C:
            self.write76_paced(HANDLER_VA, struct.pack("<I", HANDLER_STOCK), pace_ms=2.0)

    def close(self) -> None:
        if self.cam is not None:
            try:
                self.cam.close()
            except Exception:
                pass
            self.cam = None


class MockCamera(CameraTransport):
    """Deterministic HIL MockCamera for offline testing, timeout simulation & golden checksums."""

    def __init__(self, simulate_timeouts: int = 0):
        self.connected = False
        self.resets = 0
        self.remaining_timeouts = simulate_timeouts
        self.op48_reads = 0
        self.op75_reads = 0
        self.op76_writes = 0
        self.cold_uploads = 0
        self.last_upload_pace_ms = 0.0
        self.drop_next_ack = False
        self.cmd_exec_count = 0
        self.mem_anchors = {
            HANDLER_VA: HANDLER_STOCK,
            TSK4302_SITE_A_VA: TSK4302_SITE_A_OK,
            TSK4302_SITE_B_VA: TSK4302_SITE_B_OK,
            TRAMP_SLOT_VA: 0,
            CAVE_PAYLOAD_VA: 0,
        }
        self.cave = bytearray(0x2D4)
        self.high_ring = bytearray(0x10000)  # 64 KiB covering LOG + STATUS + CMD
        self.running = False
        self.boot_count = 0
        self.log_lines: list[str] = []
        self.datasets = 0
        self.jobs = 0
        self.recipe_runs = 0
        self.last_param0 = 0
        self.audio_cb_hits = 0
        self.home_active_ms = 240
        self.home_idle_ms = 3200
        self.runtime_degraded = 0
        self.dump_active = 0
        self.dump_chunks = 0
        self.dump_bytes = 0
        self.dump_total = 0
        self.dump_errors = 0
        self.dump_eta_ms = 0
        self._init_status(0)

    def _init_status(self, magic: int) -> None:
        gr1 = 1 if self.running and (self.last_param0 & (1 << 21)) else 0
        aud = 1 if self.running and (self.last_param0 & (1 << 22)) else 0
        tsk = 1 if self.running else 0
        log_bytes = "".join(self.log_lines).encode("ascii")[:0xDF00]
        self.high_ring[0:len(log_bytes)] = log_bytes
        if len(log_bytes) < 0xE000:
            self.high_ring[len(log_bytes)] = 0
        st = struct.pack(
            "<18Ii13I2Q2I",
            magic, self.boot_count * 100 + self.jobs + 1, 1250, 0xFFFFFFFF, 0,
            0, self.jobs, self.datasets, len(log_bytes), 407520,
            self.last_param0 & 0xFFFFFFFF, 0x10001FD, 128000, 16777216, gr1,
            tsk, aud, 0, 0,
            0, 1, 0, 0, 0, self.recipe_runs, 1,
            self.home_active_ms, self.home_idle_ms, self.audio_cb_hits, self.runtime_degraded,
            self.dump_active, self.dump_chunks, self.dump_bytes, self.dump_total,
            self.dump_errors, self.dump_eta_ms,
        )
        self.high_ring[0xF000:0xF000 + len(st)] = st

    def _maybe_timeout(self) -> None:
        if self.remaining_timeouts > 0:
            self.remaining_timeouts -= 1
            raise TimeoutError("Simulated USB bulk timeout (HIL fault injection)")

    def connect(self) -> None:
        self.connected = True

    def reset_link(self) -> None:
        self.resets += 1
        self.connected = True

    def read32_anchor(self, va: int) -> int:
        assert_op48_anchor_only(va)
        self._maybe_timeout()
        self.op48_reads += 1
        if va == CAVE_PAYLOAD_VA:
            return struct.unpack_from("<I", self.cave, 0)[0]
        if va == CAVE_PATH_VA:
            return struct.unpack_from("<I", self.cave, 0x210)[0]
        return self.mem_anchors.get(va, 0)

    def read75(self, va: int, length: int) -> bytes:
        self._maybe_timeout()
        self.op75_reads += 1
        off = va - LOG_VA
        if 0 <= off and off + length <= len(self.high_ring):
            return bytes(self.high_ring[off:off + length])
        return b"\x00" * length

    def write76_paced(self, va: int, data: bytes, pace_ms: float = 2.0) -> None:
        assert_write_allowed(va, len(data))
        self._maybe_timeout()
        self.op76_writes += 1
        if va == CAVE_PAYLOAD_VA and len(data) >= 256:
            self.cold_uploads += 1
            self.last_upload_pace_ms = float(pace_ms)
        if CAVE_PAYLOAD_VA <= va < HANDLER_VA + 4:
            off = va - CAVE_PAYLOAD_VA
            self.cave[off:off + len(data)] = data
            if va == HANDLER_VA and len(data) >= 4:
                self.mem_anchors[HANDLER_VA] = struct.unpack_from("<I", data, 0)[0]
            if va == TRAMP_SLOT_VA and len(data) >= 4:
                self.mem_anchors[TRAMP_SLOT_VA] = struct.unpack_from("<I", data, 0)[0]
            return
        if CMD_VA <= va < CMD_VA + 0xF00:
            off = va - LOG_VA
            self.high_ring[off:off + len(data)] = data
            # Process command whenever seq (CMD_VA+4) is written
            if va <= CMD_VA + 4 < va + len(data):
                self._process_mock_cmd()

    def _process_mock_cmd(self) -> None:
        magic, seq, ack, cmd, arg0, arg1 = struct.unpack_from("<6I", self.high_ring, 0xF100)
        if magic != CMD_MAGIC or seq == ack:
            return
        self.cmd_exec_count += 1
        rc = 0
        resp = ""
        if cmd == CMD_MAP["mod.list"]:
            resp = "0:Workbench:cat=1:st=0:mask=0x0fb\n1:Inspector:cat=1:st=0:mask=0x0e3\n2:Doom:cat=2:st=0:mask=0x00f\n3:Settings:cat=3:st=0:mask=0x103\n"
        elif cmd == CMD_MAP["recipe.run_buf"] or cmd == CMD_MAP["recipe.run_sd"]:
            self.recipe_runs += 1
            self.datasets += 2
            self.jobs += 3
            if self.last_param0 & (1 << 22):
                self.audio_cb_hits += 16
            plen = struct.unpack_from("<I", self.high_ring, 0xF520)[0]
            payload_txt = self.high_ring[0xF524:0xF524 + min(plen, 2048)].decode("ascii", errors="replace")
            if "rtdump" in payload_txt:
                self.dump_active = 0
                self.dump_chunks = 63
                self.dump_bytes = 261105648
                self.dump_total = 261105648
                self.dump_errors = 0
                self.dump_eta_ms = 0
            self.log_lines.append(f"RECIPE[{self.recipe_runs - 1}]: snap/diff/frame/status/export OK\n")
            resp = json.dumps({
                "run_id": self.recipe_runs - 1,
                "steps_ok": 7,
                "steps_err": 0,
                "snaps": 2,
                "frame_status": 1,
                "audio_enabled": bool(self.last_param0 & (1 << 22)),
                "audio_cb_hits": self.audio_cb_hits,
                "dump_chunks": self.dump_chunks,
                "dump_bytes": self.dump_bytes,
                "manifest": f"\\DATA\\RUN{self.recipe_runs - 1:02d}\\manifest.json",
            })
        elif cmd == CMD_MAP["dump.stop"]:
            self.dump_active = 0
            resp = "{\"dump_stop_requested\":true}"
        elif cmd == CMD_MAP["frame.probe"]:
            self.jobs += 1
            self.log_lines.append("INST: frame_probe CAPTURED 3840x2160 stride=7680 vd=16667us\n")
            resp = json.dumps({
                "status": 1,
                "pwsa": "0x4c2800000",
                "width": 3840,
                "height": 2160,
                "stride": 7680,
                "bytes": 65536,
                "vd_us": 16667,
                "crc32": "0xa1b2c3d4",
                "detail": "CAPTURED 3840x2160 stride=7680 65536B vd=16667us",
            })
        elif cmd == CMD_MAP["recovery.audit"]:
            resp = json.dumps({
                "os": "Lightbulb OS v0.4",
                "fw": "MC8223-FW3.7",
                "anchor_ok": 1,
                "gr1_hidden": 1 if self.running else 0,
                "tsk4302": 1 if self.running else 0,
                "audio": 1 if (self.running and (self.last_param0 & (1 << 22))) else 0,
                "audio_cb_hits": self.audio_cb_hits,
                "datasets": self.datasets,
                "uptime_ms": 1250,
            })
        elif cmd == CMD_MAP["quit"]:
            self.running = False
            self.mem_anchors[HANDLER_VA] = HANDLER_STOCK
            self.mem_anchors[TSK4302_SITE_A_VA] = TSK4302_SITE_A_OK
            self.mem_anchors[TSK4302_SITE_B_VA] = TSK4302_SITE_B_OK
            self.mem_anchors[TRAMP_SLOT_VA] = 0
            self.log_lines.append("KERN: clean shutdown complete\n")
            self._init_status(0x4C424F02)
            resp = "{\"shutdown\":true}"
        else:
            resp = f"{{\"cmd\":{cmd},\"arg0\":{arg0},\"arg1\":{arg1},\"ok\":true}}"

        rb = resp.encode("ascii")[:1023]
        struct.pack_into("<iI", self.high_ring, 0xF118, rc, len(rb))
        self.high_ring[0xF120:0xF120 + len(rb)] = rb
        self.high_ring[0xF120 + len(rb)] = 0
        if self.drop_next_ack:
            # Simulate dropped ACK / timeout: command ran, ACK stays stale -> host sees indeterminate!
            self.drop_next_ack = False
        else:
            struct.pack_into("<I", self.high_ring, 0xF108, seq)
        if self.running:
            self._init_status(0x4C424F01)

    def arm_and_trigger(self, trigger_timeout_s: float = 1.5) -> dict[str, Any]:
        self._maybe_timeout()
        self.boot_count += 1
        self.last_param0 = struct.unpack_from("<Q", self.cave, 0x200)[0]
        self.cave[0x210:0x219] = b"\\BULB.TXT"
        # A8: Unconditionally scrub stale RIG! CMD page on every boot (matching kern_main.c)
        struct.pack_into("<6IiI", self.high_ring, 0xF100, CMD_MAGIC, 0, 0, 0, 0, 0, 0, 0)
        self.running = True
        if self.last_param0 & (1 << 22):
            self.audio_cb_hits = max(self.audio_cb_hits, 8)
        self.mem_anchors[HANDLER_VA] = HANDLER_STOCK  # loader restores op 0x66 immediately
        self.log_lines.append(f"=== Lightbulb OS v0.4 boot #{self.boot_count} param0=0x{self.last_param0:x} ===\n")
        self._init_status(0x4C424F01)
        return {"armed": True, "trigger_dropped": False}

    def restore_stock_handler(self) -> None:
        self.mem_anchors[HANDLER_VA] = HANDLER_STOCK
        self.mem_anchors[TSK4302_SITE_A_VA] = TSK4302_SITE_A_OK
        self.mem_anchors[TSK4302_SITE_B_VA] = TSK4302_SITE_B_OK
        self.mem_anchors[TRAMP_SLOT_VA] = 0
        self.running = False
        self._init_status(0x4C424F02)

    def close(self) -> None:
        self.connected = False


class RigDaemon:
    """Session-stateful RPC controller handling transport, warm boot & recovery."""

    def __init__(self, transport: CameraTransport, pace_ms: float = 2.0):
        self.tx = transport
        self.pace_ms = pace_ms
        self.preflight_done = False
        self.anchors_cache: dict[str, str] = {}
        self.loader_resident_sha: str | None = None
        self.log_cursor: int = 0
        self.dedup = RequestDeduplicator()
        self.total_resets = 0
        self.total_timeouts = 0

    def _with_recovery(self, fn):
        last_exc: Exception | None = None
        for attempt in range(3):
            try:
                return fn()
            except Exception as exc:
                last_exc = exc
                if isinstance(exc, TimeoutError):
                    self.total_timeouts += 1
                if attempt < 2:
                    self.total_resets += 1
                    self.tx.reset_link()
        raise last_exc  # type: ignore[misc]

    def preflight(self, force: bool = False) -> dict[str, Any]:
        if self.preflight_done and not force:
            return {"cached": True, "ok": True, "anchors": self.anchors_cache}

        def _do():
            w_h = self.tx.read32_anchor(HANDLER_VA)
            w_a = self.tx.read32_anchor(TSK4302_SITE_A_VA)
            w_b = self.tx.read32_anchor(TSK4302_SITE_B_VA)
            return w_h, w_a, w_b

        w_h, w_a, w_b = self._with_recovery(_do)
        ok = (w_h == HANDLER_STOCK and w_a == TSK4302_SITE_A_OK and w_b == TSK4302_SITE_B_OK)
        self.anchors_cache = {
            "op66_handler": f"0x{w_h:08x}",
            "tsk4302_site_a": f"0x{w_a:08x}",
            "tsk4302_site_b": f"0x{w_b:08x}",
            "trampoline_word": "0x00000000",
            "stock_match": ok,
        }
        self.preflight_done = ok
        return {"cached": False, "ok": ok, "anchors": self.anchors_cache}

    def _check_boot_idle(self) -> None:
        # Never reuse an earlier clean result across a power switch or a second boot.
        pf = self.preflight(force=True)
        if not pf["ok"]:
            raise RuntimeError(f"Anchor mismatch before boot: {pf['anchors']}")

        resume = self._with_recovery(lambda: self.tx.read75(0x1_0F93_7BF0, 4))
        if struct.unpack("<I", resume)[0] in (3, 4, 6, 7):
            raise RuntimeError("Camera auto-start is busy")

    def boot(self, param0: int, warm: bool = True) -> dict[str, Any]:
        enforce_write_class(2, persistent_camera_write=False)
        self._check_boot_idle()
        if not LOADER_BIN.exists():
            raise RuntimeError(f"Missing loader binary: {LOADER_BIN}")
        loader_bytes = LOADER_BIN.read_bytes()
        import hashlib
        loader_sha = hashlib.sha256(loader_bytes).hexdigest()
        exp_first4 = struct.unpack_from("<I", loader_bytes, 0)[0]

        used_warm = False
        warm_reject_reason = ""
        exp_path4 = int.from_bytes(b"\\BUL", "little")
        if warm and self.loader_resident_sha == loader_sha:
            cur_first4 = self._with_recovery(lambda: self.tx.read32_anchor(CAVE_PAYLOAD_VA))
            cur_path4 = self._with_recovery(lambda: self.tx.read32_anchor(CAVE_PATH_VA))
            if cur_first4 == exp_first4 and cur_path4 == exp_path4:
                used_warm = True
            else:
                warm_reject_reason = f"marker mismatch first4=0x{cur_first4:08x} path4=0x{cur_path4:08x}"

        arming = False
        try:
            if not used_warm:
                self._with_recovery(lambda: self.tx.write76_paced(CAVE_PAYLOAD_VA, loader_bytes, self.pace_ms))
                self.loader_resident_sha = loader_sha
            self._with_recovery(lambda: self.tx.write76_paced(CAVE_PARAM0_VA, struct.pack("<Q", param0), self.pace_ms))
            self._with_recovery(lambda: self.tx.write76_paced(CAVE_MARKER_VA, struct.pack("<I", 0), self.pace_ms))
            # A timeout may mean the camera already started. Do not retry
            # this non-idempotent step or touch the live input hook.
            self._check_boot_idle()
            arming = True
            trig = self.tx.arm_and_trigger(trigger_timeout_s=1.5)
        except Exception as exc:
            self.loader_resident_sha = None
            self.preflight_done = False
            if arming:
                try:
                    self.tx.restore_stock_handler()
                except Exception:
                    pass
            raise RuntimeError(f"Boot interrupted. Check camera status before retrying. {exc}") from exc

        return {
            "ok": True,
            "warm_boot": used_warm,
            "warm_reject_reason": warm_reject_reason,
            "upload_pace_ms": self.pace_ms,
            "loader_sha256": loader_sha,
            "param0": f"0x{param0:08x}",
            "audio_enabled": bool(param0 & (1 << 22)),
            "trigger": trig,
            "anchors": self.anchors_cache,
        }

    def status(self) -> dict[str, Any]:
        raw = self._with_recovery(lambda: self.tx.read75(STATUS_VA, STATUS_SIZE))
        vals = struct.unpack("<18Ii13I2Q2I", raw[:STATUS_SIZE])
        names = [
            "magic", "heartbeat", "uptime_ms", "active_mod_id", "active_mod_state",
            "active_jobs", "total_jobs", "dataset_count", "log_len", "loaded_size",
            "param0", "shell_tskid", "kheap_used", "doom_arena_peak", "gr1_hidden",
            "tsk4302_hooked", "audio_active", "last_cmd_seq", "last_cmd_rc",
            "exit_code", "anchor_audit_ok", "doom_launches", "wb_exports", "err_count",
            "recipe_runs", "last_frame_status",
            "home_active_ms", "home_idle_ms", "audio_cb_hits", "runtime_degraded",
            "dump_active", "dump_chunks", "dump_bytes", "dump_total",
            "dump_errors", "dump_eta_ms",
        ]
        d = dict(zip(names, vals))
        d["state"] = {0x4C424F01: "RUNNING", 0x4C424F02: "CLEAN_EXIT", 0x4C424FEE: "ERROR"}.get(
            d["magic"], f"0x{d['magic']:08x}"
        )
        return d

    def log_incremental(self, reset_cursor: bool = False) -> dict[str, Any]:
        if reset_cursor:
            self.log_cursor = 0
        st = self.status()
        total = min(int(st["log_len"]), 0xE000)
        if total < self.log_cursor:
            self.log_cursor = 0
        delta = total - self.log_cursor
        text = ""
        if delta > 0:
            raw = self._with_recovery(lambda: self.tx.read75(LOG_VA + self.log_cursor, delta))
            text = raw.decode("ascii", errors="replace")
            self.log_cursor = total
        return {"cursor": self.log_cursor, "total": total, "delta": delta, "text": text}

    def send_cmd(
        self,
        name: str,
        arg0: int = 0,
        arg1: int = 0,
        payload: str = "",
        timeout_s: float = 8.0,
        request_id: str | None = None,
    ) -> dict[str, Any]:
        if name not in CMD_MAP:
            raise ValueError(f"Unknown RIG! command: {name}")

        # B7: Idempotent request-ID deduplication (prevents double execution after timeout!)
        prev = self.dedup.check(request_id)
        if prev is not None:
            out = dict(prev)
            out["duplicate_suppressed"] = True
            return out

        cid = CMD_MAP[name]
        hdr = self._with_recovery(lambda: self.tx.read75(CMD_VA, 16))
        magic, cur_seq, _, _ = struct.unpack("<4I", hdr)
        next_seq = (cur_seq + 1) & 0xFFFFFFFF
        if next_seq == 0:
            next_seq = 1

        if payload:
            pb = payload.encode("ascii", errors="replace")[:2040] + b"\x00"
            self._with_recovery(lambda: self.tx.write76_paced(CMD_VA + 0x420, struct.pack("<I", len(pb) - 1), self.pace_ms))
            self._with_recovery(lambda: self.tx.write76_paced(CMD_VA + 0x424, pb, self.pace_ms))

        self._with_recovery(lambda: self.tx.write76_paced(CMD_VA + 0x0C, struct.pack("<3I", cid, arg0, arg1), self.pace_ms))
        if magic != CMD_MAGIC:
            self._with_recovery(lambda: self.tx.write76_paced(CMD_VA, struct.pack("<I", CMD_MAGIC), self.pace_ms))
        self._with_recovery(lambda: self.tx.write76_paced(CMD_VA + 0x04, struct.pack("<I", next_seq), self.pace_ms))

        t0 = time.time()
        while time.time() - t0 < timeout_s:
            resp_hdr = self._with_recovery(lambda: self.tx.read75(CMD_VA, 32))
            _, _, ack, _, _, _, rrc, rlen = struct.unpack("<6IiI", resp_hdr)
            if ack == next_seq:
                body = ""
                if rlen > 0:
                    raw = self._with_recovery(lambda: self.tx.read75(CMD_VA + 0x20, min(rlen, 1024)))
                    body = raw.decode("ascii", errors="replace")
                res = {
                    "ok": rrc == 0,
                    "seq": ack,
                    "rc": rrc,
                    "result_vocab": "OK" if rrc == 0 else "pipeline-error",
                    "duplicate_suppressed": False,
                    "body": body,
                }
                self.dedup.record(request_id, res)
                return res
            time.sleep(0.03)

        # B7/B8: Timeout yields explicit 'indeterminate' (never silently treated as OK or re-fired!)
        self.total_timeouts += 1
        indet = {
            "ok": False,
            "seq": next_seq,
            "rc": -110,
            "result_vocab": "indeterminate",
            "duplicate_suppressed": False,
            "error": f"Timeout waiting for RIG! ACK on '{name}'",
            "body": "",
        }
        self.dedup.record(request_id, indet)
        return indet

    def recover(self) -> dict[str, Any]:
        # 1. Preserve emergency status & log BEFORE link reset
        emerg_status: dict[str, Any] = {}
        emerg_log = ""
        try:
            emerg_status = self.status()
            emerg_log = self.log_incremental(reset_cursor=True)["text"]
        except Exception:
            pass

        # 2. Reset USB link and check the stock handler
        self.tx.reset_link()
        self.tx.restore_stock_handler()
        self.loader_resident_sha = None
        self.preflight_done = False

        # 3. Verify stock anchors & final status
        pf = self.preflight(force=True)
        post_status: dict[str, Any] = {}
        try:
            post_status = self.status()
        except Exception:
            pass

        return {
            "ok": pf["ok"],
            "anchors": pf["anchors"],
            "pre_reset_status": emerg_status,
            "pre_reset_log_bytes": len(emerg_log),
            "post_status": post_status,
            "gr1_restored": post_status.get("gr1_hidden", 0) == 0,
            "audio_stopped": post_status.get("audio_active", 0) == 0,
            "tsk4302_unhooked": post_status.get("tsk4302_hooked", 0) == 0,
        }

    def handle_rpc(self, req: dict[str, Any]) -> dict[str, Any]:
        op = req.get("op", "")
        try:
            if op == "ping":
                return {"ok": True, "pid": os.getpid(), "mock": isinstance(self.tx, MockCamera)}
            if op == "up":
                return {"ok": True, "preflight": self.preflight(force=bool(req.get("force", False)))}
            if op == "boot":
                return self.boot(int(req.get("param0", 0x00650000)), warm=bool(req.get("warm", True)))
            if op == "status":
                return {"ok": True, "status": self.status()}
            if op == "log":
                return {"ok": True, "log": self.log_incremental(reset_cursor=bool(req.get("reset", False)))}
            if op == "cmd":
                return self.send_cmd(
                    str(req["name"]),
                    int(req.get("arg0", 0)),
                    int(req.get("arg1", 0)),
                    str(req.get("payload", "")),
                    float(req.get("timeout", 8.0)),
                    request_id=req.get("request_id"),
                )
            if op == "recover":
                return self.recover()
            if op == "mock.inject_stale_cmd":
                if not isinstance(self.tx, MockCamera):
                    return {"ok": False, "error": "mock-only RPC"}
                struct.pack_into("<6I", self.tx.high_ring, 0xF100, CMD_MAGIC, 77, 76, CMD_MAP["quit"], 0, 0)
                return {"ok": True, "stale_seq": 77, "stale_cmd": CMD_MAP["quit"]}
            if op == "mock.inject_old_loader_marker":
                if not isinstance(self.tx, MockCamera):
                    return {"ok": False, "error": "mock-only RPC"}
                self.tx.cave[0x210:0x219] = b"\\LANTERN\x00"
                return {"ok": True, "injected_marker": "\\LAN"}
            if op == "mock.drop_next_ack":
                if not isinstance(self.tx, MockCamera):
                    return {"ok": False, "error": "mock-only RPC"}
                self.tx.drop_next_ack = True
                return {"ok": True}
            if op == "stats":
                info: dict[str, Any] = {
                    "preflight_done": self.preflight_done,
                    "loader_cached": self.loader_resident_sha is not None,
                    "log_cursor": self.log_cursor,
                    "total_resets": self.total_resets,
                    "total_timeouts": self.total_timeouts,
                }
                if isinstance(self.tx, MockCamera):
                    info.update({
                        "resets": self.tx.resets,
                        "op48_reads": self.tx.op48_reads,
                        "op75_reads": self.tx.op75_reads,
                        "op76_writes": self.tx.op76_writes,
                        "cold_uploads": self.tx.cold_uploads,
                        "last_upload_pace_ms": self.tx.last_upload_pace_ms,
                        "cmd_exec_count": self.tx.cmd_exec_count,
                    })
                return {"ok": True, "stats": info}
            if op == "stop_daemon":
                return {"ok": True, "stopping": True}
            return {"ok": False, "error": f"unknown rpc op: {op}"}
        except Exception as exc:
            return {"ok": False, "error": str(exc)}


def serve_forever(sock_path: str, daemon: RigDaemon) -> int:
    sp = Path(sock_path)
    if sp.exists():
        sp.unlink()
    srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    srv.bind(sock_path)
    srv.listen(8)
    os.chmod(sock_path, 0o660)
    try:
        while True:
            conn, _ = srv.accept()
            with conn:
                buf = b""
                while b"\n" not in buf:
                    chunk = conn.recv(65536)
                    if not chunk:
                        break
                    buf += chunk
                if not buf:
                    continue
                req = json.loads(buf.decode("utf-8").strip())
                resp = daemon.handle_rpc(req)
                conn.sendall((json.dumps(resp) + "\n").encode("utf-8"))
                if req.get("op") == "stop_daemon":
                    break
    finally:
        srv.close()
        if sp.exists():
            sp.unlink()
        daemon.tx.close()
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description="Lumix Lightbulb OS v0.3 Persistent Camera Session Daemon (rigd)")
    ap.add_argument("--socket", default=os.environ.get("RIGD_SOCK", DEFAULT_SOCKET))
    ap.add_argument("--mock", action="store_true", help="Run with HIL MockCamera (offline/CI)")
    ap.add_argument("--simulate-timeouts", type=int, default=0, help="MockCamera: inject N USB timeouts")
    ap.add_argument("--pace-ms", type=float, default=2.0, help="op 0x76 word pacing in ms (default 2.0)")
    args = ap.parse_args()

    tx: CameraTransport = MockCamera(simulate_timeouts=args.simulate_timeouts) if args.mock else LiveUSBCamera()
    daemon = RigDaemon(tx, pace_ms=args.pace_ms)
    return serve_forever(args.socket, daemon)


if __name__ == "__main__":
    sys.exit(main())

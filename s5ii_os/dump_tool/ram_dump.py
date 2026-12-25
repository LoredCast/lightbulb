#!/usr/bin/env python3
"""Whole-RAM-to-SD-card dumper for Panasonic LUMIX DC-S5 IIX (FW 2.7) and DC-S9 (FW 2.1).

Strictly volatile and read-only with respect to camera flash/EEPROM:
  - DC-S5 IIX (FW 2.7): uses Factory Service Mode USB (04DA:2370) op 0x75/0x76/0x66
    with the unused postboot5 zero cave at 0x1_1FC1_6400..0x1_1FC1_6FFF.
  - DC-S9 (FW 2.1): enables the volatile RAM-only USB console selector (word 0x9340)
    over Service Mode USB (04DA:2370), then loads the dumper into unused RAM slack
    (0x1_1E5A_A400) via the USB CDC serial console and immediately restores word 0x9340
    and all touched RAM afterwards.

Every 4 KiB page is checked on-camera with ARMv8 AT S1E1R / PAR_EL1 before being read;
unmapped and device-memory pages are never dereferenced. Output files (RTDMP00.BIN,
RTDMP.TXT, ...) are compatible with s5ii_os/tools/instruments/rtdump_assemble.py and
Lightbulb Studio's RTOS dump importer.

Build the camera payloads first:
  make -C s5ii_os dump-payloads

Examples (dry-run by default; pass --execute to run on a connected camera):
  python3 ram_dump.py s5iix --profile rtos
  python3 ram_dump.py s5iix --profile rtos --execute
  python3 ram_dump.py s9 enable-console --execute
  python3 ram_dump.py s9 dump --profile rtos --execute
  python3 ram_dump.py verify /media/card/LUMIX /tmp/s9_rtdump
"""
from __future__ import annotations

import argparse
import glob
import hashlib
import json
import os
import random
import re
import struct
import subprocess
import sys
import time
from pathlib import Path
from typing import Callable, Optional

HERE = Path(__file__).resolve().parent
BUILD_DIR = HERE / "build"
sys.path.insert(0, str(HERE.parent.parent))

# ---------------------------------------------------------------------------
# Shared protocol / parameter constants (must match ram_dump_core.h)
# ---------------------------------------------------------------------------

RDMP_MAGIC = 0x504D4452
RDMP_RUNNING = 0x52554E31
RDMP_DONE = 0x44444444

RDMP_FLAG_SKIP_EMPTY_CHUNKS = 1 << 0
RDMP_FLAG_WRITE_MANIFEST = 1 << 1

RDMP_PAGE_SIZE = 4096
RDMP_DEFAULT_CHUNK = 4 * 1024 * 1024
RDMP_DEFAULT_SEG_MAX = 1024 * 1024 * 1024  # 1 GiB FAT32-safe

STEPS = {
    0: "ok",
    1: "could not create output segment file",
    2: "SD write error",
    3: "SD close error",
    4: "manifest write error",
    5: "bad parameters",
    6: "storage backend initialization failed",
    7: "no readable normal-RAM pages found in requested range",
}

PROFILES = {
    "smoke":   (0x10F926000, 0x00400000, "4 MiB smoke test at RTOS base"),
    "rtos":    (0x10F800000, 0x11800000, "280 MiB full RTOS/app/postboot/GUI window"),
    "full":    (0x100000000, 0x40000000, "1 GiB mapped DRAM scan (skips empty 4 MiB holes)"),
    "full-4g": (0x100000000, 0x100000000, "4 GiB full VA window scan (skips empty 4 MiB holes)"),
}

VID_PANA = 0x04DA
PID_SVC = 0x2370


class Stop(Exception):
    """Expected, clean abort with a user-facing reason."""


def pack_params(
    start_va: int,
    total_len: int,
    dir_prefix: str,
    chunk_size: int = RDMP_DEFAULT_CHUNK,
    seg_max_bytes: int = RDMP_DEFAULT_SEG_MAX,
    range_base: str = "ram",
    skip_empty: bool = True,
    write_manifest: bool = True,
) -> bytes:
    if total_len <= 0 or total_len > 0x100000000:
        raise Stop(f"invalid total_len {total_len:#x}")
    if (start_va & 0xFFF) or (total_len & 0xFFF) or (chunk_size & 0xFFF):
        raise Stop("start_va, total_len, and chunk_size must be 4 KiB aligned")
    end_va = start_va + total_len
    if (start_va >> 32) != 1 or ((end_va - 1) >> 32) != 1:
        raise Stop(f"VA range {start_va:#x}..{end_va:#x} must stay within 0x1_0000_0000..0x1_FFFF_FFFF")
    if not (RDMP_PAGE_SIZE <= chunk_size <= RDMP_DEFAULT_CHUNK):
        raise Stop(f"chunk_size {chunk_size:#x} must be 4 KiB .. 4 MiB")
    if seg_max_bytes < chunk_size:
        raise Stop("seg_max_bytes must be >= chunk_size")
    flags = 0
    if skip_empty:
        flags |= RDMP_FLAG_SKIP_EMPTY_CHUNKS
    if write_manifest:
        flags |= RDMP_FLAG_WRITE_MANIFEST
    dp = dir_prefix.encode("ascii")
    rb = range_base.encode("ascii")
    if len(dp) >= 16 or len(rb) >= 8:
        raise Stop("dir_prefix or range_base too long")
    blob = struct.pack(
        "<IIQQII16s8sII",
        RDMP_MAGIC,
        flags,
        start_va,
        total_len,
        chunk_size,
        seg_max_bytes,
        dp.ljust(16, b"\0"),
        rb.ljust(8, b"\0"),
        0,
        0,
    )
    assert len(blob) == 64
    return blob


def unpack_status(raw: bytes) -> dict:
    assert len(raw) == 64
    (
        done,
        status,
        bytes_written,
        current_va,
        chunks_written,
        chunks_skipped,
        hole_pages,
        files_created,
        last_fnv,
        manifest_bytes,
    ) = struct.unpack_from("<IIQQIIIIII", raw, 0)
    step = status >> 16
    rc = status & 0xFFFF
    return {
        "done": done,
        "status": status,
        "step": step,
        "step_text": STEPS.get(step, f"step {step}"),
        "rc": rc,
        "bytes_written": bytes_written,
        "current_va": current_va,
        "chunks_written": chunks_written,
        "chunks_skipped": chunks_skipped,
        "hole_pages": hole_pages,
        "files_created": files_created,
        "last_fnv": f"0x{last_fnv:08x}",
        "manifest_bytes": manifest_bytes,
        "ok": done == RDMP_DONE and status == 0 and chunks_written > 0,
    }


def _usb_holders(dev) -> list[int]:
    node = f"/dev/bus/usb/{dev.bus:03d}/{dev.address:03d}"
    found: set[int] = set()
    for p in glob.glob("/proc/[0-9]*/fd/*"):
        try:
            if os.readlink(p) == node:
                pid = int(p.split("/")[2])
                if pid != os.getpid():
                    found.add(pid)
        except OSError:
            pass
    return sorted(found)


# ===========================================================================
# DC-S5 IIX (MC8223X, FW 2.7) — Service Mode USB (op 0x75 / 0x76 / 0x66)
# ===========================================================================

S5IIX_CAVE = 0x11FC16400
S5IIX_CAVE_LEN = 0xC00  # 0x11FC16400..0x11FC16FFF (3,072 B)
S5IIX_CODE_MAX = 0xB80  # 0x11FC16400..0x11FC16F7F (2,944 B)
S5IIX_PARAMS_VA = 0x11FC16F80
S5IIX_STATUS_VA = 0x11FC16FC0
S5IIX_HANDLER = 0x11FCEFD50
S5IIX_STOCK = 0xAA0003E4
S5IIX_BRANCH = 0x14000000 | (((S5IIX_CAVE - S5IIX_HANDLER) >> 2) & 0x03FFFFFF)
assert S5IIX_BRANCH == 0x17FC99AC

S5IIX_ANCHORS = {
    S5IIX_HANDLER: S5IIX_STOCK,       # op 0x66 handler: mov x4, x0
    S5IIX_HANDLER + 4: 0x39401001,    # ldrb w1, [x0, #4]
    0x11CF35F90: 0xD10943FF,          # DFS_Open: sub sp, sp, #0x250
    0x11CF36400: 0xD10983FF,          # DFS_Write entry (identical to DFS_Read)
    0x11CF3654C: 0x52800180,          # DFS_Write command 0x0C, not DFS_Read command 0x0A
    0x11CF36110: 0xD108C3FF,          # DFS_Close: sub sp, sp, #0x230
}

S5IIX_KNOWN = {
    0x10F936008: b"\x74\x02",  # FW 2.7
    0x10F93601C: b"\x60\x01",  # Model DC-S5 IIX
    0x10F936018: b"\x19\x20",
    0x10F93601A: b"\x10\x02",
}


class S5IIXLink:
    """Paced op 0x75 reads and strictly whitelisted op 0x76 writes."""

    def __init__(self, port, delay: float = 0.008, log: Callable = print):
        self.p = port
        self.delay = delay
        self.log = log
        self.timeouts = 0

    def _check_write_va(self, va: int) -> None:
        in_cave = S5IIX_CAVE <= va <= (S5IIX_CAVE + S5IIX_CAVE_LEN - 2)
        in_handler = S5IIX_HANDLER <= va <= (S5IIX_HANDLER + 2)
        if (va & 1) or not (in_cave or in_handler):
            raise SystemExit(f"refused write address {va:#x}")

    def r16(self, va: int) -> bytes:
        r = self.p.raw(0x75, struct.pack("<I", (va - 0x100000000) // 2))
        if len(r) < 6 or r[3] != 0x36:
            raise IOError(f"bad read reply at {va:#x}")
        if self.delay:
            time.sleep(self.delay)
        return bytes(r[4:6])

    def w16(self, va: int, two: bytes) -> None:
        self._check_write_va(va)
        r = self.p.raw(0x76, struct.pack("<I", (va - 0x100000000) // 2) + two)
        if len(r) < 6 or r[3] != 0x01:
            raise IOError(f"bad write reply at {va:#x}")
        if self.delay:
            time.sleep(self.delay)

    def resync(self) -> None:
        for n in range(8):
            if self.delay:
                time.sleep(0.3 + 0.2 * n)
            self.p.drain()
            try:
                seq = [random.choice(list(S5IIX_KNOWN)) for _ in range(8)]
                if all(self.r16(v) == S5IIX_KNOWN[v] for v in seq):
                    return
            except OSError:
                pass
        raise Stop("could not get back in sync with the S5 IIX")

    def read(self, va: int, n: int) -> bytes:
        out = bytearray()
        for o in range(0, n, 64):
            piece = min(64, n - o)
            for _ in range(8):
                try:
                    blk = b"".join(self.r16(va + o + i) for i in range(0, piece, 2))
                    break
                except OSError:
                    self.timeouts += 1
                    self.resync()
            else:
                raise Stop(f"could not read {va + o:#x}")
            out += blk
        return bytes(out)

    def u32(self, va: int) -> int:
        return int.from_bytes(self.read(va, 4), "little")

    def write(self, va: int, data: bytes) -> None:
        if len(data) & 1:
            data = data + b"\0"
        for _ in range(6):
            back = self.read(va, len(data))
            bad = [i for i in range(0, len(data), 2) if back[i : i + 2] != data[i : i + 2]]
            if not bad:
                return
            for i in bad:
                try:
                    self.w16(va + i, data[i : i + 2])
                except OSError:
                    self.timeouts += 1
                    self.resync()
            self.resync()
        raise Stop(f"write at {va:#x} did not stick")


def s5iix_preflight(link: S5IIXLink) -> None:
    link.resync()
    ident = link.read(0x10F936000, 0x20)
    fw = struct.unpack_from("<H", ident, 8)[0]
    model = struct.unpack_from("<H", ident, 0x1C)[0]
    if fw != 0x0274 or model != 0x0160:
        raise Stop(
            f"unexpected camera identity (model=0x{model:04x}, fw=0x{fw:04x}); "
            f"expected DC-S5 IIX (0x0160) on firmware 2.7 (0x0274)"
        )
    for va, want in S5IIX_ANCHORS.items():
        got = link.u32(va)
        if got != want:
            raise Stop(
                f"anchor {va:#x} is {got:#010x}, expected {want:#010x}: "
                "pull battery for 30s and restart in clean Service Mode"
            )
    if any(link.read(S5IIX_CAVE, S5IIX_CAVE_LEN)):
        raise Stop(
            f"cave {S5IIX_CAVE:#x}..{S5IIX_CAVE + S5IIX_CAVE_LEN:#x} is not empty: "
            "pull battery for 30s and restart in clean Service Mode"
        )


def s5iix_cleanup(link: S5IIXLink) -> None:
    link.resync()
    if link.u32(S5IIX_HANDLER) != S5IIX_STOCK:
        link.write(S5IIX_HANDLER, struct.pack("<I", S5IIX_STOCK))
        link.log("handler was still armed: restored stock instruction")
    link.write(S5IIX_CAVE, b"\0" * S5IIX_CAVE_LEN)
    if link.u32(S5IIX_HANDLER) != S5IIX_STOCK or any(link.read(S5IIX_CAVE, S5IIX_CAVE_LEN)):
        raise Stop("cleanup could not be confirmed")


def run_s5iix(
    link: S5IIXLink,
    payload: bytes,
    start_va: int,
    total_len: int,
    chunk_size: int = RDMP_DEFAULT_CHUNK,
    seg_max_bytes: int = RDMP_DEFAULT_SEG_MAX,
    wait: float = 300.0,
) -> dict:
    # A previous build may still exist in the ignored build directory or
    # be selected explicitly. Its SD writer was bound to DFS_Read.
    if hashlib.sha256(payload).hexdigest() == "8c7f39128ecb799c82a1680453de4be3ac1b2716dcc02e1823cce0c62ce18e50":
        raise Stop("Obsolete S5 IIX SD writer. Rebuild with make -C s5ii_os dump-payloads.")
    if len(payload) == 0 or len(payload) > S5IIX_CODE_MAX:
        raise Stop(f"S5 IIX payload size {len(payload)} exceeds cave budget {S5IIX_CODE_MAX}")
    params = pack_params(
        start_va=start_va,
        total_len=total_len,
        dir_prefix="\\",
        chunk_size=chunk_size,
        seg_max_bytes=seg_max_bytes,
    )
    armed_once = False
    s5iix_preflight(link)
    link.log("S5 IIX FW 2.7 preflight checks passed")
    try:
        armed_once = True
        link.write(S5IIX_CAVE, payload)
        link.write(S5IIX_PARAMS_VA, params)
        link.write(S5IIX_STATUS_VA, b"\0" * 64)
        link.log(f"payload ({len(payload)} B) and parameters loaded and verified")
        link.write(S5IIX_HANDLER, struct.pack("<I", S5IIX_BRANCH))
        link.log(
            f"starting S5 IIX dump: {start_va:#x}..{start_va + total_len:#x} "
            f"({total_len // (1024 * 1024)} MiB)"
        )
        try:
            link.p.trigger(wait)
        except OSError as e:
            link.log(
                f"start trigger returned {type(e).__name__} (normal for long dumps); "
                "polling status without re-triggering"
            )
        deadline = time.time() + wait
        last_va = -1
        st = None
        while True:
            try:
                link.resync()
                st = unpack_status(link.read(S5IIX_STATUS_VA, 64))
            except (Stop, OSError):
                if time.time() > deadline:
                    raise Stop("dumper did not finish before timeout")
                if link.delay:
                    time.sleep(2.0)
                continue
            if st["current_va"] != last_va:
                last_va = st["current_va"]
                link.log(
                    f"  progress: va={st['current_va']:#x} "
                    f"written={st['bytes_written'] / (1024 * 1024):.1f} MiB "
                    f"chunks={st['chunks_written']} skipped={st['chunks_skipped']} "
                    f"holes={st['hole_pages']}"
                )
            if st["done"] == RDMP_DONE or time.time() > deadline:
                break
            if link.delay:
                time.sleep(1.5)
        if st is None or st["done"] != RDMP_DONE:
            raise Stop("dumper did not finish before timeout")
        if link.u32(S5IIX_HANDLER) != S5IIX_STOCK:
            raise Stop("op 0x66 handler was not restored by payload")
        if not st["ok"]:
            raise Stop(
                f"dump failed at {st['step_text']} (status=0x{st['status']:08x}, rc=0x{st['rc']:04x})"
            )
        link.log(
            f"S5 IIX dump complete: {st['bytes_written']:,} B across {st['files_created']} file(s), "
            f"{st['chunks_written']} chunk(s), {st['chunks_skipped']} empty chunk(s) skipped, "
            f"{st['hole_pages']} hole page(s) zero-filled"
        )
        return st
    finally:
        if armed_once:
            for n in range(4):
                try:
                    s5iix_cleanup(link)
                    link.log("cleaned up: S5 IIX cave zeroed and op 0x66 handler restored")
                    break
                except (Stop, OSError) as e:
                    link.log(f"cleanup try {n + 1} failed: {e}")
            else:
                link.log("CLEANUP FAILED. Unplug USB and pull battery for 30 seconds.")
                raise Stop("cleanup could not be confirmed: pull battery")


def open_s5iix_usb_port():
    import usb.core
    import usb.util
    from s5ii_usb_check import CLASS_LEN, S5IIReadOnly, build_frame

    dev = usb.core.find(idVendor=VID_PANA, idProduct=PID_SVC)
    if dev is None:
        raise Stop("no Panasonic camera found in Service Mode (04DA:2370)")
    h = _usb_holders(dev)
    if h:
        raise Stop(f"camera USB device is in use by process {h}: close it first")

    class Port(S5IIReadOnly):
        def __init__(self):
            self.reqtype, self.timeout, self.dev = 0x40, 1500, dev
            self.cfg = dev.get_active_configuration()
            self.intf = self.cfg[(0, 0)]
            usb.util.claim_interface(dev, self.intf.bInterfaceNumber)
            bulk = [
                e
                for e in self.intf
                if usb.util.endpoint_type(e.bmAttributes) == usb.util.ENDPOINT_TYPE_BULK
            ]
            self.ep_out = next(
                e for e in bulk if usb.util.endpoint_direction(e.bEndpointAddress) == usb.util.ENDPOINT_OUT
            )
            self.ep_in = next(
                e for e in bulk if usb.util.endpoint_direction(e.bEndpointAddress) == usb.util.ENDPOINT_IN
            )
            self.mps = self.ep_in.wMaxPacketSize

        def raw(self, op: int, operands: bytes) -> bytes:
            if op not in (0x75, 0x76):
                raise SystemExit(f"refused opcode {op:#x}")
            _, r, ok = self.xfer(0x08, op, operands)
            if not ok:
                raise IOError("bad checksum")
            return r

        def drain(self) -> None:
            for _ in range(8):
                try:
                    self.ep_in.read(self.mps, timeout=150)
                except usb.core.USBError:
                    break

        def trigger(self, wait: float) -> bytes:
            old, self.timeout = self.timeout, int(wait * 1000)
            try:
                self.setup(0)
                self.ep_out.write(build_frame(0x08, 0x66, b"\x01"), timeout=2000)
                self.setup(1)
                t = self.ep_in.read(self.mps, timeout=self.timeout).tobytes()
                self.setup(1)
                return self.read_bulk_exact(CLASS_LEN.get(t[0], 16) if len(t) == 1 else 16)
            finally:
                self.timeout = old

    return Port()


# ===========================================================================
# DC-S9 (MC8259, FW 2.1 / 0210) — Service Mode USB + Serial Console
# ===========================================================================

S9_USB_MODEL_TAG = b"DSCD641"
# Hardware reply of stock DC-S9 FW 2.1 (2025-08-14 build) to service cmd 0x73
S9_USB_FW21_TAG = bytes((0x10, 0x02, 0x25, 0x08, 0x14, 0x03, 0x8C, 0x13, 0x00, 0x00))
S9_SEL_WORD = 0x9340
S9_SEL_OFFSET = 0x680  # byte offset of word 0x9340 inside 8 KiB config mirror

# Necessary DC-S9 FW 2.1 RTOS runtime addresses
S9_DIAG_STOCK_FN = 0x11C758BE0
S9_DIAG_SLOT_VA = 0x11F60B908
S9_CPU_ID_FN = 0x10F97C420
S9_DCACHE_FLUSH_FN = 0x11CEF5AF0
S9_ICACHE_INVAL_FN = 0x11CEF5C10

S9_PAYLOAD_VA = 0x11E5AA400
S9_CODE_MAX = 0x1200  # 0x11E5AA400..0x11E5AB5FF (4,608 B)
S9_PARAMS_VA = 0x11E5AB600
S9_STATUS_VA = 0x11E5AB640
S9_BACKUP_END_VA = 0x11E5AB680

S9_ALLOWED_TARGETS = {
    S9_DIAG_STOCK_FN,
    S9_CPU_ID_FN,
    S9_DCACHE_FLUSH_FN,
    S9_ICACHE_INVAL_FN,
    S9_PAYLOAD_VA,
}

# Standard AArch64 instruction encodings checked before calling RTOS helpers
ARM64_MRS_X0_MPIDR_EL1 = 0xD53800A0
ARM64_STR_X30_SP_PRE16 = 0xF81F0FFE

ANSI_RE = re.compile(r"\x1b\[[0-9;]*[A-Za-z]")
DQ_LINE_RE = re.compile(r"([0-9A-Fa-f]{8,16}):\s*([0-9A-Fa-f]{16})\s+([0-9A-Fa-f]{16})")
STAT_RE = re.compile(r"LB_S9_STAT_(-?\d+)")


def s9_short_packet(cmd: int, payload: bytes = b"") -> bytes:
    buf = bytearray(16)
    buf[0] = 0x08
    buf[2] = 0xFF
    buf[3] = cmd & 0xFF
    buf[4 : 4 + len(payload)] = payload[:10]
    buf[14] = sum(buf[1:14]) & 0xFF
    return bytes(buf)


def s9_selector_packet(value: int) -> bytes:
    if value not in (0, 1):
        raise Stop(f"invalid console selector value {value}")
    payload = struct.pack("<HHB", S9_SEL_WORD, value, 0x10)
    return s9_short_packet(0x34, payload)


def s9_config_cbw(bank: int, live: int) -> bytes:
    buf = bytearray(31)
    buf[0:8] = b"USBC\x00\x01\x02\x03"
    struct.pack_into("<I", buf, 8, 8192)
    buf[12] = 0x80
    buf[14] = 0x0C
    buf[15] = 0xE5
    buf[17] = 0x3E
    buf[18] = bank & 0xFF
    struct.pack_into("<HH", buf, 19, 0x9000, 0x2000)
    buf[23] = 1 if live else 0
    return bytes(buf)


def s9_parse_short_reply(cmd: int, data: bytes) -> bytes:
    if (
        len(data) != 16
        or data[0] != 0x08
        or data[1] != 0x00
        or data[2] != 0xFF
        or data[3] != (cmd & 0xFF)
        or data[15] != 0x00
        or data[14] != (sum(data[1:14]) & 0xFF)
    ):
        raise Stop(f"S9 short reply validation failed for cmd 0x{cmd:02x}")
    return bytes(data[4:14])


class S9ServiceUSB:
    """Service-mode USB bridge for DC-S9 (04DA:2370) — selector toggle only."""

    def __init__(self, transport, log: Callable = print):
        self.t = transport
        self.log = log

    def short_cmd(self, cmd: int, packet: Optional[bytes] = None) -> bytes:
        pkt = packet if packet is not None else s9_short_packet(cmd)
        raw = self.t.short_xfer(pkt)
        return s9_parse_short_reply(cmd, raw)

    def read_config(self, bank: int, live: int) -> bytes:
        data, csw = self.t.cbw_read(s9_config_cbw(bank, live), 8192)
        if len(csw) != 13 or csw[:8] != b"USBS\x00\x01\x02\x03" or csw[12] != 0:
            raise Stop("S9 configuration transfer failed CSW validation")
        residue = struct.unpack_from("<I", csw, 8)[0]
        if residue not in (0, 8192) or len(data) != 8192:
            raise Stop("S9 configuration transfer returned unexpected length/residue")
        return bytes(data)

    def set_console_selector(self, value: int) -> dict:
        ident = self.short_cmd(0x02)
        if ident[:7] != S9_USB_MODEL_TAG:
            raise Stop(f"unexpected S9 identity {ident[:7]!r} (expected {S9_USB_MODEL_TAG!r})")
        fw_info = self.short_cmd(0x73)
        if fw_info != S9_USB_FW21_TAG:
            raise Stop(
                f"unexpected S9 firmware info {fw_info.hex()} "
                f"(expected FW 2.1 {S9_USB_FW21_TAG.hex()})"
            )
        live_before = self.read_config(0x10, 1)
        b10_before = self.read_config(0x10, 0)
        b11_before = self.read_config(0x11, 0)
        cur = struct.unpack_from("<H", live_before, S9_SEL_OFFSET)[0]
        if cur == value:
            self.log(f"S9 RAM word 0x9340 is already 0x{value:04x}")
            return {"changed": False, "selector": cur}
        if cur not in (0, 1):
            raise Stop(f"unexpected live RAM word 0x9340 = 0x{cur:04x}; refusing write")
        rep = self.short_cmd(0x34, s9_selector_packet(value))
        if rep != b"\0" * 10:
            raise Stop(f"selector write returned non-zero status: {rep.hex()}")
        live_after = self.read_config(0x10, 1)
        b10_after = self.read_config(0x10, 0)
        b11_after = self.read_config(0x11, 0)
        if b10_after != b10_before or b11_after != b11_before:
            raise Stop("saved EEPROM bank changed unexpectedly during RAM selector check")
        diffs = [i for i in range(8192) if live_before[i] != live_after[i]]
        if diffs != [S9_SEL_OFFSET] or live_after[S9_SEL_OFFSET] != value:
            raise Stop(f"unexpected live RAM diff offsets {diffs[:16]}")
        self.log(
            f"verified RAM-only word 0x9340 = 0x{value:04x} "
            "(both saved EEPROM banks unchanged)"
        )
        return {"changed": True, "selector": value}


def open_s9_usb_transport():
    import usb.core
    import usb.util

    devs = list(usb.core.find(find_all=True, idVendor=VID_PANA, idProduct=PID_SVC))
    if len(devs) != 1:
        raise Stop(f"expected exactly 1 DC-S9 in Service Mode (04DA:2370), found {len(devs)}")
    dev = devs[0]
    h = _usb_holders(dev)
    if h:
        raise Stop(f"camera USB device is in use by process {h}: close it first")
    cfg = dev.get_active_configuration()
    intf = cfg[(0, 0)]
    if (intf.bInterfaceClass, intf.bInterfaceSubClass, intf.bInterfaceProtocol) != (0xFF, 0xA0, 0xB0):
        raise Stop("USB interface is not Panasonic Service Mode (FF/A0/B0)")
    usb.util.claim_interface(dev, intf.bInterfaceNumber)
    bulk = [e for e in intf if usb.util.endpoint_type(e.bmAttributes) == usb.util.ENDPOINT_TYPE_BULK]
    ep_out = next(e for e in bulk if usb.util.endpoint_direction(e.bEndpointAddress) == usb.util.ENDPOINT_OUT)
    ep_in = next(e for e in bulk if usb.util.endpoint_direction(e.bEndpointAddress) == usb.util.ENDPOINT_IN)

    class UsbTransport:
        def ctrl(self, windex: int) -> None:
            dev.ctrl_transfer(0x40, 0x00, 0, windex, None, timeout=2000)

        def short_xfer(self, pkt: bytes) -> bytes:
            self.ctrl(0)
            ep_out.write(pkt, timeout=2000)
            time.sleep(0.10)
            self.ctrl(1)
            r = ep_in.read(max(512, ep_in.wMaxPacketSize), timeout=2000).tobytes()
            if len(r) == 1 and r[0] == 0x08:
                self.ctrl(1)
                r = ep_in.read(max(512, ep_in.wMaxPacketSize), timeout=2000).tobytes()
            return r

        def cbw_read(self, cbw: bytes, length: int) -> tuple[bytes, bytes]:
            ep_out.write(cbw, timeout=2000)
            buf = bytearray()
            while len(buf) < length + 13:
                chunk = ep_in.read(max(4096, length + 13 - len(buf)), timeout=4000).tobytes()
                if not chunk:
                    break
                buf += chunk
            return bytes(buf[:length]), bytes(buf[length : length + 13])

        def close(self) -> None:
            try:
                usb.util.release_interface(dev, intf.bInterfaceNumber)
            except Exception:
                pass

    return UsbTransport()


class S9Console:
    """Strictly whitelisted DC-S9 FW 2.1 serial console client."""

    def __init__(self, port, log: Callable = print):
        self.p = port
        self.log = log

    def cmd(self, text: str, timeout: float = 5.0) -> str:
        raw = self.p.exchange(text, timeout=timeout)
        return ANSI_RE.sub("", raw)

    def _check_eq(self, va: int, val: int) -> None:
        if va & 7:
            raise SystemExit(f"unaligned eq address {va:#x}")
        if va == S9_DIAG_SLOT_VA:
            if val not in S9_ALLOWED_TARGETS:
                raise SystemExit(f"refused callback slot target {val:#x}")
            return
        if S9_PAYLOAD_VA <= va <= (S9_BACKUP_END_VA - 8):
            return
        raise SystemExit(f"refused eq address {va:#x}")

    def dq(self, va: int, length: int) -> bytes:
        if (va & 7) or (length & 7) or length <= 0:
            raise Stop(f"dq requires 8-byte alignment (va={va:#x}, len={length})")
        out = bytearray()
        cur = va
        end = va + length
        while cur < end:
            # dq prints 16 bytes per line; always align start down to 16 B so start <= end.
            req_start = cur & ~0xF
            blk_end = min(end, req_start + 256)
            last_line = (blk_end - 1) & ~0xF
            text = self.cmd(f"dq {req_start:x} {last_line:x}", timeout=5.0)
            rows: dict[int, bytes] = {}
            for m in DQ_LINE_RE.finditer(text):
                addr = int(m.group(1), 16)
                w0 = int(m.group(2), 16)
                w1 = int(m.group(3), 16)
                rows[addr] = struct.pack("<QQ", w0, w1)
            line_va = cur & ~0xF
            while line_va < blk_end:
                if line_va not in rows:
                    raise Stop(f"missing dq output for {line_va:#x}")
                row = rows[line_va]
                lo = max(cur, line_va) - line_va
                hi = min(blk_end, line_va + 16) - line_va
                out += row[lo:hi]
                line_va += 16
            cur = blk_end
        return bytes(out)

    def u64(self, va: int) -> int:
        return struct.unpack("<Q", self.dq(va, 8))[0]

    def u32(self, va: int) -> int:
        aligned = va & ~7
        q = self.u64(aligned)
        return (q >> 32) & 0xFFFFFFFF if (va & 4) else (q & 0xFFFFFFFF)

    def eq(self, va: int, val: int) -> None:
        self._check_eq(va, val)
        self.cmd(f"eq {va:x} {val:016x}", timeout=3.0)

    def write_bytes(self, va: int, data: bytes) -> None:
        pad = (-len(data)) & 7
        blob = data + b"\0" * pad
        for off in range(0, len(blob), 8):
            val = struct.unpack_from("<Q", blob, off)[0]
            self.eq(va + off, val)
        back = self.dq(va, len(blob))
        if back != blob:
            raise Stop(f"S9 RAM verify mismatch at {va:#x}")

    def set_diag_target(self, target: int) -> None:
        self.eq(S9_DIAG_SLOT_VA, target)
        if self.u64(S9_DIAG_SLOT_VA) != target:
            raise Stop(f"failed to set diagnostic callback slot to {target:#x}")

    def call_diag(self, arg: Optional[int] = None, timeout: float = 10.0) -> int:
        c = "avio_lut_read_test" if arg is None else f"avio_lut_read_test {arg}"
        self.cmd(c, timeout=timeout)
        out = self.cmd("echo LB_S9_STAT_${_STAT}", timeout=5.0)
        m = STAT_RE.search(out)
        if not m:
            raise Stop(f"missing diagnostic return status after {c!r}")
        return int(m.group(1))

    def flush_icache_dcache(self) -> None:
        self.set_diag_target(S9_CPU_ID_FN)
        cpu_before = self.call_diag()
        if not (1 <= cpu_before <= 4):
            raise Stop(f"unexpected CPU id {cpu_before} before cache flush")
        self.set_diag_target(S9_DCACHE_FLUSH_FN)
        if self.call_diag(0) != 0:
            raise Stop("RTOS D-cache flush failed")
        self.set_diag_target(S9_ICACHE_INVAL_FN)
        if self.call_diag(0) != 0:
            raise Stop("RTOS I-cache invalidate failed")
        self.set_diag_target(S9_CPU_ID_FN)
        cpu_after = self.call_diag()
        if cpu_after != cpu_before:
            raise Stop(f"CPU migrated during cache sync ({cpu_before} -> {cpu_after}); aborting")


def _parse_version_kv(text: str) -> dict[str, str]:
    info: dict[str, str] = {}
    for raw_line in text.splitlines():
        if ":" not in raw_line:
            continue
        k, v = raw_line.split(":", 1)
        key = k.strip()
        val = v.strip().split()[0] if v.strip() else ""
        if key and val:
            info[key] = val
    return info


def _parse_ow_word(text: str) -> Optional[int]:
    for raw_line in text.splitlines():
        line = raw_line.strip()
        if not line or line == ">":
            continue
        if ":" in line:
            line = line.split(":", 1)[1].strip()
        for tok in line.split():
            clean = tok.lower().removeprefix("0x")
            if len(clean) == 4 and all(c in "0123456789abcdef" for c in clean):
                return int(clean, 16)
    return None


def s9_preflight(con: S9Console) -> None:
    con.cmd("", timeout=2.0)
    ver_fields = _parse_version_kv(con.cmd("version", timeout=3.0))
    if ver_fields.get("Modelname") != "DC-S9" or ver_fields.get("Version") != "0210":
        raise Stop(
            f"unexpected camera version info {ver_fields!r} (expected DC-S9 / 0210)"
        )
    # Immediately restore RAM USB selector word 0x9340 -> 0 so unplugging returns to stock USB.
    sel_before = _parse_ow_word(con.cmd("read_ow 9340", timeout=3.0))
    if sel_before not in (0, 1):
        raise Stop(f"unexpected word 0x9340 value: {sel_before!r}")
    con.cmd("write_ow 9340 0", timeout=3.0)
    sel_after = _parse_ow_word(con.cmd("read_ow 9340", timeout=3.0))
    if sel_after != 0:
        raise Stop(f"failed to restore word 0x9340 to 0 (got {sel_after!r})")
    # Verify stock diagnostic slot and architectural prologues of cache/CPU helpers.
    slot_val = con.u64(S9_DIAG_SLOT_VA)
    if slot_val != S9_DIAG_STOCK_FN:
        raise Stop(
            f"diagnostic slot {S9_DIAG_SLOT_VA:#x} holds {slot_val:#x}, "
            f"expected stock {S9_DIAG_STOCK_FN:#x}; power-cycle camera and retry"
        )
    insn_checks = (
        (S9_CPU_ID_FN, ARM64_MRS_X0_MPIDR_EL1, "CPU id helper"),
        (S9_DCACHE_FLUSH_FN, ARM64_STR_X30_SP_PRE16, "D-cache flush helper"),
        (S9_ICACHE_INVAL_FN, ARM64_STR_X30_SP_PRE16, "I-cache invalidate helper"),
    )
    for va, expected_insn, label in insn_checks:
        got_insn = con.u32(va)
        if got_insn != expected_insn:
            raise Stop(
                f"{label} at {va:#x} has opcode {got_insn:#010x} "
                f"(expected {expected_insn:#010x}); power-cycle camera and retry"
            )
    # Verify stock diagnostic call probe returns -10
    probe = con.call_diag()
    if probe != -10:
        raise Stop(f"stock diagnostic probe returned {probe}, expected -10")


def run_s9_dump(
    con: S9Console,
    payload: bytes,
    start_va: int,
    total_len: int,
    chunk_size: int = RDMP_DEFAULT_CHUNK,
    seg_max_bytes: int = RDMP_DEFAULT_SEG_MAX,
    wait: float = 600.0,
) -> dict:
    if len(payload) == 0 or len(payload) > S9_CODE_MAX:
        raise Stop(f"S9 payload size {len(payload)} exceeds budget {S9_CODE_MAX}")
    params = pack_params(
        start_va=start_va,
        total_len=total_len,
        dir_prefix="A:\\",
        chunk_size=chunk_size,
        seg_max_bytes=seg_max_bytes,
    )
    s9_preflight(con)
    con.log("DC-S9 FW 2.1 preflight passed (selector 9340 restored to 0)")

    code_len = (len(payload) + 7) & ~7
    backup_code = con.dq(S9_PAYLOAD_VA, code_len)
    backup_ctrl = con.dq(S9_PARAMS_VA, 128)
    # Double-read backup to confirm stability
    if con.dq(S9_PAYLOAD_VA, code_len) != backup_code or con.dq(S9_PARAMS_VA, 128) != backup_ctrl:
        raise Stop("S9 scratch RAM changed during backup; aborting")

    changed = False
    try:
        changed = True
        con.write_bytes(S9_PAYLOAD_VA, payload)
        con.write_bytes(S9_PARAMS_VA, params)
        con.write_bytes(S9_STATUS_VA, b"\0" * 64)
        con.flush_icache_dcache()
        con.log(f"S9 payload ({len(payload)} B) loaded, verified, and cache-synced")

        con.set_diag_target(S9_PAYLOAD_VA)
        con.log(
            f"starting DC-S9 dump: {start_va:#x}..{start_va + total_len:#x} "
            f"({total_len // (1024 * 1024)} MiB) — writing to SD card..."
        )
        ret = con.call_diag(timeout=wait)
        con.flush_icache_dcache()
        st = unpack_status(con.dq(S9_STATUS_VA, 64))
        if not st["ok"] or ret != 0:
            raise Stop(
                f"S9 dump failed (ret={ret}, {st['step_text']}, "
                f"status=0x{st['status']:08x}, rc=0x{st['rc']:04x})"
            )
        con.log(
            f"DC-S9 dump complete: {st['bytes_written']:,} B across {st['files_created']} file(s), "
            f"{st['chunks_written']} chunk(s), {st['chunks_skipped']} empty chunk(s) skipped, "
            f"{st['hole_pages']} hole page(s) zero-filled"
        )
        return st
    finally:
        if changed:
            try:
                con.set_diag_target(S9_DIAG_STOCK_FN)
                con.write_bytes(S9_PAYLOAD_VA, backup_code)
                con.write_bytes(S9_PARAMS_VA, backup_ctrl)
                con.flush_icache_dcache()
                con.set_diag_target(S9_DIAG_STOCK_FN)
                if con.call_diag() != -10:
                    raise Stop("stock diagnostic probe did not return -10 after restore")
                con.log("cleaned up: DC-S9 scratch RAM and callback slot restored and verified")
            except (Stop, OSError) as e:
                con.log(
                    f"RESTORE FAILED ({e}). Disconnect USB and pull battery for 30 seconds. "
                    "Camera flash was never written."
                )
                raise Stop(f"S9 RAM restore failed: {e}")


def auto_detect_serial_port() -> str:
    cands = sorted(glob.glob("/dev/ttyACM*") + glob.glob("/dev/cu.usbmodem*"))
    if not cands:
        raise Stop("no USB CDC serial console found (/dev/ttyACM* or /dev/cu.usbmodem*); pass --port")
    if len(cands) > 1:
        raise Stop(f"multiple serial ports found ({cands}); specify one with --port")
    return cands[0]


def open_s9_serial_port(device: str):
    import serial

    ser = serial.Serial(device, baudrate=115200, bytesize=8, parity="N", stopbits=1, timeout=0.15)
    ser.dtr = True
    ser.rts = True
    time.sleep(0.15)
    ser.reset_input_buffer()

    class SerialPort:
        def exchange(self, text: str, timeout: float = 5.0) -> str:
            ser.write((text + "\r").encode("ascii"))
            ser.flush()
            buf = bytearray()
            deadline = time.time() + timeout
            while time.time() < deadline:
                chunk = ser.read(4096)
                if chunk:
                    buf += chunk
                    if len(buf) > 262144:
                        raise Stop("serial response exceeded 256 KiB limit")
                    clean = ANSI_RE.sub("", buf.decode("utf-8", "replace")).rstrip()
                    if clean.endswith(">"):
                        time.sleep(0.15)
                        more = ser.read(4096)
                        if not more:
                            return buf.decode("utf-8", "replace")
                        buf += more
            raise Stop(f"camera console did not return '>' prompt after {text!r}")

        def close(self) -> None:
            try:
                ser.close()
            except Exception:
                pass

    return SerialPort()


# ===========================================================================
# CLI
# ===========================================================================

def _parse_int(s: str) -> int:
    return int(s, 0)


def _resolve_range(args) -> tuple[int, int]:
    if args.profile == "custom":
        if args.start is None or args.size is None:
            raise Stop("--profile custom requires --start and --size")
        return args.start, args.size
    start, size, _ = PROFILES[args.profile]
    if args.start is not None:
        start = args.start
    if args.size is not None:
        size = args.size
    return start, size


def _load_payload(name: str, custom_path: Optional[str]) -> bytes:
    path = Path(custom_path) if custom_path else (BUILD_DIR / f"{name}.bin")
    if not path.is_file():
        raise Stop(f"missing payload {path} — run: make -C s5ii_os dump-payloads")
    return path.read_bytes()


def main(argv: Optional[list[str]] = None) -> int:
    ap = argparse.ArgumentParser(
        description="Whole-RAM-to-SD dumper for DC-S5 IIX (FW 2.7) and DC-S9 (FW 2.1)",
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    sub = ap.add_subparsers(dest="cmd", required=True)

    # S5 IIX
    p_iix = sub.add_parser("s5iix", help="Dump DC-S5 IIX (FW 2.7) RAM to SD card over Service Mode USB")
    p_iix.add_argument("--profile", choices=list(PROFILES) + ["custom"], default="rtos")
    p_iix.add_argument("--start", type=_parse_int, default=None)
    p_iix.add_argument("--size", type=_parse_int, default=None)
    p_iix.add_argument("--chunk-size", type=_parse_int, default=RDMP_DEFAULT_CHUNK)
    p_iix.add_argument("--seg-max", type=_parse_int, default=RDMP_DEFAULT_SEG_MAX)
    p_iix.add_argument("--timeout", type=float, default=300.0)
    p_iix.add_argument("--payload", default=None)
    p_iix.add_argument("--results", default=None, help="Optional JSON result output path")
    p_iix.add_argument("--execute", action="store_true", help="Actually execute on the connected camera")

    # S9
    p_s9 = sub.add_parser("s9", help="DC-S9 (FW 2.1) Service Mode console helper & RAM dumper")
    s9_sub = p_s9.add_subparsers(dest="s9_cmd", required=True)

    p_s9_en = s9_sub.add_parser("enable-console", help="Set volatile RAM selector 0x9340=1 over Service Mode USB")
    p_s9_en.add_argument("--execute", action="store_true")

    p_s9_dis = s9_sub.add_parser("disable-console", help="Reset volatile RAM selector 0x9340=0 over Service Mode USB")
    p_s9_dis.add_argument("--execute", action="store_true")

    p_s9_d = s9_sub.add_parser("dump", help="Dump DC-S9 (FW 2.1) RAM to SD card via serial console")
    p_s9_d.add_argument("--port", default=None, help="Serial port (auto-detects /dev/ttyACM* or /dev/cu.usbmodem*)")
    p_s9_d.add_argument("--profile", choices=list(PROFILES) + ["custom"], default="rtos")
    p_s9_d.add_argument("--start", type=_parse_int, default=None)
    p_s9_d.add_argument("--size", type=_parse_int, default=None)
    p_s9_d.add_argument("--chunk-size", type=_parse_int, default=RDMP_DEFAULT_CHUNK)
    p_s9_d.add_argument("--seg-max", type=_parse_int, default=RDMP_DEFAULT_SEG_MAX)
    p_s9_d.add_argument("--timeout", type=float, default=600.0)
    p_s9_d.add_argument("--payload", default=None)
    p_s9_d.add_argument("--results", default=None)
    p_s9_d.add_argument("--execute", action="store_true")

    # Verify / Assemble
    p_ver = sub.add_parser("verify", help="Verify RTDMP.TXT checksums and assemble flat .bin image")
    p_ver.add_argument("sd_dir", help="SD card folder containing RTDMP.TXT and RTDMP00.BIN")
    p_ver.add_argument("output_prefix", help="Output prefix (writes <prefix>.bin and <prefix>_ranges.json)")
    p_ver.add_argument("--allow-mismatch", action="store_true")

    args = ap.parse_args(argv)
    log = lambda *m: print(time.strftime("%H:%M:%S"), *m, flush=True)

    try:
        if args.cmd == "verify":
            asm = HERE.parent / "tools" / "instruments" / "rtdump_assemble.py"
            cmd = [sys.executable, str(asm), args.sd_dir, args.output_prefix]
            if args.allow_mismatch:
                cmd.append("--allow-mismatch")
            return subprocess.call(cmd)

        if args.cmd == "s5iix":
            start, size = _resolve_range(args)
            payload = _load_payload("s5iix_ram_dump", args.payload)
            print(f"Target : DC-S5 IIX (MC8223X, FW 2.7)")
            print(f"Range  : {start:#x} .. {start + size:#x} ({size / (1024 * 1024):.1f} MiB)")
            print(f"Payload: {len(payload)} / {S5IIX_CODE_MAX} B (cave {S5IIX_CAVE:#x})")
            print(f"Output : SD root \\RTDMP00.BIN + \\RTDMP.TXT")
            if not args.execute:
                print("Dry run only: pass --execute to run on the connected camera.")
                return 0
            port = open_s5iix_usb_port()
            try:
                link = S5IIXLink(port, log=log)
                st = run_s5iix(
                    link, payload, start, size,
                    chunk_size=args.chunk_size, seg_max_bytes=args.seg_max, wait=args.timeout,
                )
                if args.results:
                    Path(args.results).write_text(json.dumps(st, indent=2))
                return 0
            finally:
                port.close()

        if args.cmd == "s9":
            if args.s9_cmd in ("enable-console", "disable-console"):
                val = 1 if args.s9_cmd == "enable-console" else 0
                print(f"Target : DC-S9 (MC8259, FW 2.1)")
                print(f"Action : set RAM-only USB selector word 0x9340 = {val} (0 flash writes)")
                if not args.execute:
                    print("Dry run only: pass --execute to run on the connected camera.")
                    return 0
                tr = open_s9_usb_transport()
                try:
                    svc = S9ServiceUSB(tr, log=log)
                    svc.set_console_selector(val)
                    if val == 1:
                        print("Keep camera ON, unplug and replug USB, then run: ram_dump.py s9 dump --execute")
                    return 0
                finally:
                    tr.close()

            if args.s9_cmd == "dump":
                start, size = _resolve_range(args)
                payload = _load_payload("s9_ram_dump", args.payload)
                print(f"Target : DC-S9 (MC8259, FW 2.1)")
                print(f"Range  : {start:#x} .. {start + size:#x} ({size / (1024 * 1024):.1f} MiB)")
                print(f"Payload: {len(payload)} / {S9_CODE_MAX} B (scratch {S9_PAYLOAD_VA:#x})")
                print(f"Output : SD root A:\\RTDMP00.BIN + A:\\RTDMP.TXT")
                if not args.execute:
                    print("Dry run only: pass --execute to run on the connected camera.")
                    return 0
                dev = args.port or auto_detect_serial_port()
                log(f"opening DC-S9 console on {dev}")
                sp = open_s9_serial_port(dev)
                try:
                    con = S9Console(sp, log=log)
                    st = run_s9_dump(
                        con, payload, start, size,
                        chunk_size=args.chunk_size, seg_max_bytes=args.seg_max, wait=args.timeout,
                    )
                    if args.results:
                        Path(args.results).write_text(json.dumps(st, indent=2))
                    return 0
                finally:
                    sp.close()

    except Stop as e:
        log("STOPPED:", e)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

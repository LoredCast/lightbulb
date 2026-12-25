#!/usr/bin/env python3
"""Host-side unit tests for ram_dump.py (DC-S5 IIX FW 2.7 and DC-S9 FW 2.1).

Exercises:
  - S5 IIX Service Mode USB protocol: preflight identity/anchors/dirty-cave guards,
    write-whitelist enforcement, lost/late USB replies, lost trigger reply, error codes,
    and guaranteed handler + cave cleanup.
  - S9 Service Mode USB selector toggle: identity/FW checks, RAM-only diff verification,
    and EEPROM-untouched assertion.
  - S9 Serial Console dumper: version check, automatic word 9340 -> 0 restore, anchor checks,
    write-whitelist enforcement, CPU-core-change abort during cache sync, backup/restore
    verification on both success and failure.
"""
from __future__ import annotations

import random
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import ram_dump as rd

S5IIX_PAY = (HERE / "build" / "s5iix_ram_dump.bin").read_bytes()
S9_PAY = (HERE / "build" / "s9_ram_dump.bin").read_bytes()

passed = 0


def ok(name: str, cond: bool) -> None:
    global passed
    assert cond, f"FAILED: {name}"
    passed += 1
    print("ok:", name)


# ---------------------------------------------------------------------------
# S5 IIX Mock Camera
# ---------------------------------------------------------------------------

class FakeS5IIX:
    def __init__(self, seed: int = 0, lose: float = 0.0, late: float = 0.0, **kw):
        self.m: dict[int, int] = {}
        self.q: list[bytes] = []
        self.r = random.Random(seed)
        self.lose = lose
        self.late = late
        self.kw = kw
        self.writes: set[int] = set()
        self.triggers = 0

        ident = bytearray(0x20)
        ident[8:10] = b"\x70\x02" if kw.get("bad_fw") else b"\x74\x02"
        ident[0x18:0x1E] = b"\x19\x20\x10\x02" + (b"\x57\x01" if kw.get("bad_model") else b"\x60\x01")
        self.put(0x10F936000, ident)
        for va, w in rd.S5IIX_ANCHORS.items():
            self.put(va, struct.pack("<I", w))
        if kw.get("bad_anchor"):
            self.put(0x11CF35F90, b"\0\0\0\0")
        if kw.get("read_instead_of_write"):
            self.put(0x11CF3654C, struct.pack("<I", 0x52800140))
        if kw.get("dirty_cave"):
            self.put(rd.S5IIX_CAVE + 0x100, b"\x55")

    def put(self, va: int, data: bytes) -> None:
        for i, b in enumerate(data):
            self.m[va + i] = b

    def get(self, va: int, n: int) -> bytes:
        return bytes(self.m.get(va + i, 0) for i in range(n))

    def raw(self, op: int, d: bytes) -> bytes:
        va = 0x100000000 + 2 * struct.unpack_from("<I", d)[0]
        if op == 0x75:
            rep = b"\0\0\0\x36" + self.get(va, 2)
        else:
            in_cave = rd.S5IIX_CAVE <= va <= rd.S5IIX_CAVE + rd.S5IIX_CAVE_LEN - 2
            in_hnd = rd.S5IIX_HANDLER <= va <= rd.S5IIX_HANDLER + 2
            assert in_cave or in_hnd, f"unexpected write {va:#x}"
            armed = self.get(rd.S5IIX_HANDLER, 4) == struct.pack("<I", rd.S5IIX_BRANCH)
            if not (self.kw.get("stuck") and armed and in_hnd):
                self.put(va, d[4:6])
            self.writes.add(va)
            rep = b"\0\0\0\x01\0\0"
        x = self.r.random()
        if x < self.lose:
            raise TimeoutError("lost")
        self.q.append(rep)
        if x < self.lose + self.late:
            raise TimeoutError("late")
        return self.q.pop(0)

    def drain(self) -> None:
        self.q.clear()

    def trigger(self, wait: float) -> bytes:
        self.triggers += 1
        assert self.get(rd.S5IIX_HANDLER, 4) == struct.pack("<I", rd.S5IIX_BRANCH)
        assert self.get(rd.S5IIX_CAVE, len(S5IIX_PAY)) == S5IIX_PAY
        magic, flags, start_va, total_len, chunk_sz, seg_max = struct.unpack_from(
            "<IIQQII", self.get(rd.S5IIX_PARAMS_VA, 64), 0
        )
        assert magic == rd.RDMP_MAGIC
        if self.kw.get("dead"):
            raise TimeoutError("dead")
        st_code = self.kw.get("status", 0)
        if not self.kw.get("stuck"):
            self.put(rd.S5IIX_HANDLER, struct.pack("<I", rd.S5IIX_STOCK))
        chunks = 0 if st_code else max(1, total_len // chunk_sz)
        written = 0 if st_code else total_len
        status_blob = struct.pack(
            "<IIQQIIIIII16x",
            rd.RDMP_DONE,
            st_code,
            written,
            start_va + written,
            chunks,
            0,
            0,
            1 if written else 0,
            0xABCDEF01,
            256,
        )
        self.put(rd.S5IIX_STATUS_VA, status_blob)
        if self.kw.get("noreply"):
            raise TimeoutError("noreply")
        return b"\0" * 16


def run_iix_case(**kw):
    fake = FakeS5IIX(**kw)
    logs: list[str] = []
    err = None
    res = None
    try:
        res = rd.run_s5iix(
            rd.S5IIXLink(fake, delay=0, log=lambda *a: logs.append(" ".join(map(str, a)))),
            S5IIX_PAY,
            0x10F800000,
            0x00800000,
            wait=0.2,
        )
    except rd.Stop as e:
        err = str(e)
    return fake, res, err, logs


def iix_clean(f: FakeS5IIX) -> bool:
    return (
        f.get(rd.S5IIX_HANDLER, 4) == struct.pack("<I", rd.S5IIX_STOCK)
        and not any(f.get(rd.S5IIX_CAVE, rd.S5IIX_CAVE_LEN))
    )


# ---------------------------------------------------------------------------
# S9 Mock Service USB + Serial Console
# ---------------------------------------------------------------------------

class FakeS9USB:
    def __init__(self, **kw):
        self.kw = kw
        self.live = bytearray(8192)
        self.b10 = bytearray(8192)
        self.b11 = bytearray(8192)
        if kw.get("already_on"):
            self.live[rd.S9_SEL_OFFSET] = 1

    def short_xfer(self, pkt: bytes) -> bytes:
        cmd = pkt[3]
        if cmd == 0x02:
            ident = b"DSCD999" if self.kw.get("bad_ident") else rd.S9_USB_MODEL_TAG
            return rd.s9_short_packet(0x02, ident.ljust(10, b"\0"))
        if cmd == 0x73:
            fw = b"\0" * 10 if self.kw.get("bad_fw") else rd.S9_USB_FW21_TAG
            return rd.s9_short_packet(0x73, fw)
        if cmd == 0x34:
            word, val, bank = struct.unpack_from("<HHB", pkt, 4)
            assert word == rd.S9_SEL_WORD and bank == 0x10
            self.live[rd.S9_SEL_OFFSET] = val
            if self.kw.get("corrupt_eeprom"):
                self.b10[0] ^= 1
            return rd.s9_short_packet(0x34, b"\0" * 10)
        raise AssertionError(f"unexpected S9 cmd {cmd:#x}")

    def cbw_read(self, cbw: bytes, length: int) -> tuple[bytes, bytes]:
        bank, live = cbw[18], cbw[23]
        if live:
            data = bytes(self.live)
        elif bank == 0x10:
            data = bytes(self.b10)
        else:
            data = bytes(self.b11)
        csw = b"USBS\x00\x01\x02\x03" + struct.pack("<IB", 0, 0)
        return data, csw


class FakeS9Serial:
    def __init__(self, **kw):
        self.kw = kw
        self.mem: dict[int, int] = {}
        self.ow9340 = 1
        self.last_stat = 0
        self.core_calls = 0
        self.dump_calls = 0

        self.put_u64(rd.S9_DIAG_SLOT_VA, rd.S9_DIAG_STOCK_FN)
        self.put_u64(rd.S9_CPU_ID_FN, rd.ARM64_MRS_X0_MPIDR_EL1)
        self.put_u64(rd.S9_DCACHE_FLUSH_FN, rd.ARM64_STR_X30_SP_PRE16)
        self.put_u64(rd.S9_ICACHE_INVAL_FN, rd.ARM64_STR_X30_SP_PRE16)
        if kw.get("bad_anchor"):
            self.put_u64(rd.S9_CPU_ID_FN, 0xD503201F)
        # Seed deterministic non-zero sentinel bytes in scratch RAM to prove exact backup/restore!
        for off in range(0, 0x1280, 8):
            self.put_u64(rd.S9_PAYLOAD_VA + off, 0xA5A5000000000000 | off)
        self.orig_scratch = {
            va: self.mem[va] for va in range(rd.S9_PAYLOAD_VA, rd.S9_BACKUP_END_VA)
        }

    def put_u64(self, va: int, val: int) -> None:
        raw = struct.pack("<Q", val)
        for i, b in enumerate(raw):
            self.mem[va + i] = b

    def get_u64(self, va: int) -> int:
        return struct.unpack("<Q", bytes(self.mem.get(va + i, 0) for i in range(8)))[0]

    def exchange(self, text: str, timeout: float = 5.0) -> str:
        t = text.strip()
        if t == "":
            return ">"
        if t == "version":
            if self.kw.get("bad_version"):
                return "Modelname: DC-S9\nVersion: 0200\n>"
            return "Modelname: DC-S9\nVersion: 0210\n>"
        if t == "read_ow 9340":
            return f"0x9340: {self.ow9340:04X}\n>"
        if t == "write_ow 9340 0":
            self.ow9340 = 0
            return "OK\n>"
        if t.startswith("dq "):
            _, a_s, b_s = t.split()
            a, b = int(a_s, 16), int(b_s, 16)
            assert (a & 0xF) == 0 and (b & 0xF) == 0 and a <= b, f"bad dq range {a:#x}..{b:#x}"
            lines = []
            for addr in range(a, b + 1, 16):
                w0 = self.get_u64(addr)
                w1 = self.get_u64(addr + 8)
                lines.append(f"{addr:016x}: {w0:016x} {w1:016x}")
            return "\n".join(lines) + "\n>"
        if t.startswith("eq "):
            _, a_s, v_s = t.split()
            self.put_u64(int(a_s, 16), int(v_s, 16))
            return ">"
        if t.startswith("avio_lut_read_test"):
            target = self.get_u64(rd.S9_DIAG_SLOT_VA)
            if target == rd.S9_DIAG_STOCK_FN:
                self.last_stat = -10
            elif target == rd.S9_CPU_ID_FN:
                self.core_calls += 1
                self.last_stat = 2 if (self.kw.get("core_drift") and self.core_calls == 2) else 1
            elif target in (rd.S9_DCACHE_FLUSH_FN, rd.S9_ICACHE_INVAL_FN):
                self.last_stat = 0
            elif target == rd.S9_PAYLOAD_VA:
                self.dump_calls += 1
                got_code = bytes(self.mem.get(rd.S9_PAYLOAD_VA + i, 0) for i in range(len(S9_PAY)))
                assert got_code == S9_PAY
                pblob = bytes(self.mem.get(rd.S9_PARAMS_VA + i, 0) for i in range(64))
                magic, _, start_va, total_len, chunk_sz, _ = struct.unpack_from("<IIQQII", pblob, 0)
                assert magic == rd.RDMP_MAGIC
                st_code = self.kw.get("dump_status", 0)
                written = 0 if st_code else total_len
                chunks = 0 if st_code else max(1, total_len // chunk_sz)
                sblob = struct.pack(
                    "<IIQQIIIIII16x",
                    rd.RDMP_DONE, st_code, written, start_va + written,
                    chunks, 0, 0, 1 if written else 0, 0x11223344, 512,
                )
                for i, b in enumerate(sblob):
                    self.mem[rd.S9_STATUS_VA + i] = b
                self.last_stat = 0 if st_code == 0 else -1
            else:
                raise AssertionError(f"unexpected callback target {target:#x}")
            return ">"
        if t == "echo LB_S9_STAT_${_STAT}":
            return f"LB_S9_STAT_{self.last_stat}\n>"
        raise AssertionError(f"unexpected console command: {t!r}")

    def scratch_restored(self) -> bool:
        return (
            self.get_u64(rd.S9_DIAG_SLOT_VA) == rd.S9_DIAG_STOCK_FN
            and all(self.mem[va] == val for va, val in self.orig_scratch.items())
        )


def run_s9_case(**kw):
    fake = FakeS9Serial(**kw)
    logs: list[str] = []
    err = None
    res = None
    try:
        res = rd.run_s9_dump(
            rd.S9Console(fake, log=lambda *a: logs.append(" ".join(map(str, a)))),
            S9_PAY,
            0x10F800000,
            0x00800000,
            wait=5.0,
        )
    except rd.Stop as e:
        err = str(e)
    return fake, res, err, logs


# ===========================================================================
# Run all tests
# ===========================================================================

# 1. S5 IIX tests
f, r, e, _ = run_iix_case()
ok("S5 IIX clean dump: 1 trigger, ok status, handler & cave cleaned", e is None and r["ok"] and f.triggers == 1 and iix_clean(f))

failed_noisy = 0
for seed in range(25):
    f, r, e, logs = run_iix_case(seed=seed, lose=0.008, late=0.008)
    if e:
        failed_noisy += 1
        assert iix_clean(f) or any("CLEANUP FAILED" in x for x in logs), seed
    else:
        assert r["ok"] and f.triggers == 1 and iix_clean(f), seed
ok(f"S5 IIX 25 noisy USB runs: {25 - failed_noisy} succeeded, {failed_noisy} stopped cleanly", failed_noisy < 25)

f, r, e, _ = run_iix_case(noreply=True)
ok("S5 IIX lost trigger reply: polls status without re-triggering", e is None and r["ok"] and f.triggers == 1 and iix_clean(f))

f, r, e, _ = run_iix_case(status=0x00010021)
ok("S5 IIX SD open error: reports failure and cleans up", e is not None and "create output segment" in e and iix_clean(f))

f, r, e, _ = run_iix_case(dead=True)
ok("S5 IIX dead payload: times out once and cleans up", e is not None and "timeout" in e and f.triggers == 1 and iix_clean(f))

f, r, e, logs = run_iix_case(stuck=True)
ok("S5 IIX stuck handler: reports battery-pull recovery", e is not None and "pull battery" in e and any("CLEANUP FAILED" in x for x in logs))

for guard in ("bad_fw", "bad_model", "bad_anchor", "read_instead_of_write", "dirty_cave"):
    f, r, e, _ = run_iix_case(**{guard: True})
    ok(f"S5 IIX {guard}: refused with zero writes", e is not None and not f.writes and f.triggers == 0)

# Write whitelist negative test on S5 IIX
link = rd.S5IIXLink(FakeS5IIX(), delay=0)
refused = False
try:
    link.w16(0x10F810000, b"\x00\x00")
except SystemExit:
    refused = True
ok("S5 IIX write whitelist refuses EEPROM/out-of-cave address", refused)

# 2. S9 Service Mode USB selector tests
u = FakeS9USB()
svc = rd.S9ServiceUSB(u, log=lambda *a: None)
res = svc.set_console_selector(1)
ok("S9 USB enable-console sets RAM word 0x9340=1 with 0 EEPROM changes", res["changed"] and u.live[rd.S9_SEL_OFFSET] == 1 and not any(u.b10) and not any(u.b11))

for bad_kw in ({"bad_ident": True}, {"bad_fw": True}, {"corrupt_eeprom": True}):
    threw = False
    try:
        rd.S9ServiceUSB(FakeS9USB(**bad_kw), log=lambda *a: None).set_console_selector(1)
    except rd.Stop:
        threw = True
    ok(f"S9 USB guard {list(bad_kw)[0]}: aborts safely", threw)

# 3. S9 Serial Console dumper tests
sf, r, e, _ = run_s9_case()
ok(
    "S9 clean dump: restores 9340=0, executes once, restores scratch RAM & pointer",
    e is None and r["ok"] and sf.ow9340 == 0 and sf.dump_calls == 1 and sf.scratch_restored(),
)

sf, r, e, _ = run_s9_case(dump_status=0x00020099)
ok(
    "S9 dump failure: rolls back scratch RAM & callback pointer cleanly",
    e is not None and "SD write error" in e and sf.scratch_restored(),
)

sf, r, e, _ = run_s9_case(core_drift=True)
ok(
    "S9 CPU core drift during cache sync: aborts before calling payload and rolls back",
    e is not None and "CPU migrated" in e and sf.dump_calls == 0 and sf.scratch_restored(),
)

for guard in ("bad_version", "bad_anchor"):
    sf, r, e, _ = run_s9_case(**{guard: True})
    ok(f"S9 {guard}: refused before touching RAM", e is not None and sf.dump_calls == 0 and sf.scratch_restored())

# Write whitelist negative tests on S9
scon = rd.S9Console(FakeS9Serial(), log=lambda *a: None)
for bad_va, bad_val in ((0x10F810000, 0), (rd.S9_DIAG_SLOT_VA, 0x1122334455)):
    refused = False
    try:
        scon.eq(bad_va, bad_val)
    except SystemExit:
        refused = True
    ok(f"S9 eq whitelist refuses ({bad_va:#x}, {bad_val:#x})", refused)

print(f"\nALL {passed} ram_dump.py CHECKS PASSED")

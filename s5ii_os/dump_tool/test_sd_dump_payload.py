#!/usr/bin/env python3
"""Runs sd_dump_payload.bin in an ARM64 emulator with fake DFS calls.
The MMU is off: the test supplies the answer of each page check (AT/PAR) itself,
and the 0x4_ view of the cave shares memory with the 0x1_ view.
Usage: <python with unicorn> test_sd_dump_payload.py <sd_dump_payload.bin>"""
import ctypes, random, struct, sys
from unicorn import *
from unicorn.arm64_const import *

CODE = open(sys.argv[1], 'rb').read()
CAVE, UNC, HND = 0x11FCF0000, 0x41FCF0000, 0x2D0
OPEN, WRITE, CLOSE, VOL, RESUME = 0x11CF325D0, 0x11CF32A40, 0x11CF32750, 0x115D48A38, 0x11FCF02D4
SP0 = 0x1C0010000
AT_X9, MRS_PAR_X10, AT_ANY = 0xD5087809, 0xD538740A, 0xD5087800
REGS = [UC_ARM64_REG_X19, UC_ARM64_REG_X20, UC_ARM64_REG_X21, UC_ARM64_REG_X22, UC_ARM64_REG_X23,
        UC_ARM64_REG_X24, UC_ARM64_REG_X25, UC_ARM64_REG_X28, UC_ARM64_REG_X29, UC_ARM64_REG_X30]
M2 = 0x200000

def cp(uc, crn, crm, op0, op1, op2, val):
    uc.reg_write(UC_ARM64_REG_CP_REG, (crn, crm, op0, op1, op2, val))

def run(src, length, path=b'\\LBSETT.BIN', data=None, magic=0x504D4453, hole=None, device=None,
        open_rc=0, write_rc=None, short=False, close_rc=0):
    uc = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    pages = {}
    buf = ctypes.create_string_buffer(M2)
    def back(base, size):
        for a in range(base & ~(M2 - 1), base + size, M2):
            if a in pages: continue
            pages[a] = True
            if a == CAVE & ~(M2 - 1):
                uc.mem_map_ptr(a, M2, UC_PROT_ALL, ctypes.addressof(buf))
                uc.mem_map_ptr(a + 0x300000000, M2, UC_PROT_ALL, ctypes.addressof(buf))
            else: uc.mem_map(a, M2)
    for a in (CAVE, OPEN, VOL, SP0 - 0x1000): back(a, 0x1000)
    if data is None:
        data = random.Random(src ^ length).randbytes(min(length, 0x2000000)) if 0 < length <= 0x2000000 else b''
    if (src >> 32) == 1 and data:
        back(src, len(data)); uc.mem_write(src, data)
    uc.mem_write(CAVE, CODE + b'\0' * (0x2D0 - len(CODE)))
    uc.mem_write(CAVE + HND, struct.pack('<I', 0x17FFFF4C))
    uc.mem_write(CAVE + 0x270, struct.pack('<QII', src, length, magic) + path.ljust(32, b'\0'))
    uc.mem_write(VOL, struct.pack('<Q', 0xABCD1234))
    for a in (OPEN, WRITE, CLOSE): uc.mem_write(a, struct.pack('<I', 0xD65F03C0))
    log = {'path': None, 'out': bytearray(), 'writes': [], 'closed': 0, 'touched': [], 'checked': []}
    def ret(v): uc.reg_write(UC_ARM64_REG_X0, v); uc.reg_write(UC_ARM64_REG_PC, uc.reg_read(UC_ARM64_REG_X30))
    def hook(u, a, s, _):
        r = lambda n: uc.reg_read(UC_ARM64_REG_X0 + n)
        w = struct.unpack('<I', uc.mem_read(a, 4))[0] if CAVE <= a < CAVE + 0x2D0 else 0
        if w & 0xFFFFFFE0 == AT_ANY & 0xFFFFFFE0:
            assert w == AT_X9; log['page'] = r(9); log['checked'].append(r(9)); uc.reg_write(UC_ARM64_REG_PC, a + 4); return
        if w == MRS_PAR_X10:
            p = log['page']; uc.reg_write(UC_ARM64_REG_X10, 1 if p == hole else (0x04 << 56 if p == device else 0xFF << 56) | p)
            uc.reg_write(UC_ARM64_REG_PC, a + 4); return
        if a == OPEN:
            assert (r(0), r(3), r(4), r(5)) == (0xABCD1234, 1, 3, 0)
            log['path'] = bytes(uc.mem_read(r(2), 32)).split(b'\0')[0]
            uc.mem_write(r(1), struct.pack('<Q', 0x77)); ret(open_rc | 0xDEAD0000)
        elif a == WRITE:
            assert r(0) == 0x77 and r(4) == 0 and r(5) == 0
            n = r(2) & 0xFFFFFFFF; log['writes'].append(n)
            rc = write_rc[1] if write_rc and len(log['writes']) == write_rc[0] else 0
            w = 0 if rc else (n - 1 if short else n)
            log['out'] += uc.mem_read(r(1), w); uc.mem_write(r(3), struct.pack('<I', w)); ret(rc | 0x5500000000)
        elif a == CLOSE:
            assert r(0) == 0x77; log['closed'] += 1; ret(close_rc)
    uc.hook_add(UC_HOOK_CODE, hook)
    uc.hook_add(UC_HOOK_MEM_READ, lambda u, t, a, s, v, _: log['touched'].append(a) if hole and hole <= a < hole + 0x1000 or device and device <= a < device + 0x1000 else None)
    before = [random.getrandbits(63) for _ in REGS]
    for g, v in zip(REGS, before): uc.reg_write(g, v)
    x0 = random.getrandbits(63); uc.reg_write(UC_ARM64_REG_X0, x0); uc.reg_write(UC_ARM64_REG_SP, SP0)
    uc.emu_start(CAVE, RESUME, timeout=120_000_000)
    assert uc.reg_read(UC_ARM64_REG_PC) == RESUME, hex(uc.reg_read(UC_ARM64_REG_PC))
    assert uc.reg_read(UC_ARM64_REG_X4) == x0 and uc.reg_read(UC_ARM64_REG_X0) == x0
    assert [uc.reg_read(g) for g in REGS] == before, 'callee-saved registers changed'
    assert uc.reg_read(UC_ARM64_REG_SP) == SP0, 'stack pointer changed'
    assert struct.unpack('<I', uc.mem_read(CAVE + HND, 4))[0] == 0xAA0003E4, 'handler not restored'
    assert bytes(uc.mem_read(CAVE, len(CODE))) == CODE, 'code changed'
    done, st, n, fnv = struct.unpack('<IIII', uc.mem_read(CAVE + 0x2C0, 16))
    assert done == 0x44444444
    return log, st, n, fnv, data

def fnv(b):
    h = 0x811C9DC5
    for x in b: h = (h ^ x) * 0x01000193 & 0xFFFFFFFF
    return h

tests = 0
def ok(name, cond):
    global tests; assert cond, name; tests += 1; print('ok:', name)

for src, ln in ((0x10F810000, 0x106400), (0x1028CF000, 0x3000), (0x10F870000, 0x20000), (0x130000000, 1), (0x130000040, 0x10001)):
    log, st, n, h, d = run(src, ln)
    ok(f'copies {src:#x} {ln:#x} exactly', log['checked'] == list(range(src & ~0xFFF, src + ln, 0x1000)) and st == 0 and n == ln and bytes(log['out']) == d and log['closed'] == 1 and log['path'] == b'\\LBSETT.BIN' and h == fnv(d))
log, st, n, h, d = run(0x130000000, 0x50000)
ok('64 KiB pieces', log['writes'] == [0x10000] * 5)
log, st, n, h, d = run(0x130000000, 0x30000, open_rc=0x21)
ok('open error: no write, no close', st == 0x10021 and n == 0 and not log['writes'] and not log['closed'])
log, st, n, h, d = run(0x130000000, 0x30000, write_rc=(2, 0x99))
ok('write error: stops, closes', st == 0x20099 and n == 0x10000 and log['closed'] == 1)
log, st, n, h, d = run(0x130000000, 0x30000, short=True)
ok('short write: stops, closes', st == 0x2FFFF and log['closed'] == 1)
log, st, n, h, d = run(0x130000000, 0x1000, close_rc=5)
ok('close error reported', st == 0x30005)
log, st, n, h, d = run(0x130000000, 0x200000, hole=0x1300F0000)
ok('missing page: refused before any file is made, not touched', st == 0x40000 and n == 0 and log['path'] is None and not log['touched'])
log, st, n, h, d = run(0x130000000, 0x200000, device=0x130007000)
ok('device page: refused, not touched', st == 0x40000 and log['path'] is None and not log['touched'])
for name, kw in (('wrong magic', dict(src=0x130000000, length=0x1000, magic=1)), ('length 0', dict(src=0x130000000, length=0)),
                 ('length over 16 MiB', dict(src=0x130000000, length=0x1000001)), ('address below range', dict(src=0x30000000, length=0x1000)),
                 ('address above range', dict(src=0x230000000, length=0x1000))):
    log, st, n, h, d = run(**kw)
    ok(f'{name}: refused', st == 0x50000 and n == 0 and log['path'] is None)
print(f'{tests} checks passed, payload {len(CODE)} bytes')

#!/usr/bin/env python3
"""sd_dump.py against a fake camera that loses replies, answers late, or misbehaves."""
import random, struct
from pathlib import Path
import sd_dump as s
PAY = (Path(__file__).parent / 'sd_dump_payload.bin').read_bytes()

class Fake:
    def __init__(self, seed=0, lose=0.0, late=0.0, **kw):
        self.m, self.q, self.r, self.lose, self.late, self.kw = {}, [], random.Random(seed), lose, late, kw
        self.writes, self.triggers, self.files = set(), 0, []
        ident = bytearray(0x20); ident[8:10] = b'\x74\x03'; ident[0x18:0x1E] = b'\x18\x20\x10\x02\x57\x01'
        if kw.get('fw'): ident[8:10] = b'\x70\x03'
        self.put(0x10F936000, ident)
        for va, w in s.ANCHORS.items(): self.put(va, struct.pack('<I', w))
        if kw.get('anchor'): self.put(0x11D0ABA10, b'\0\0\0\0')
        if kw.get('dirty'): self.put(s.CAVE + 0x100, b'\1')
    def put(self, va, b):
        for i, x in enumerate(b): self.m[va + i] = x
    def get(self, va, n): return bytes(self.m.get(va + i, 0) for i in range(n))
    def raw(self, op, d):
        va = 0x100000000 + 2 * struct.unpack_from('<I', d)[0]
        if op == 0x75: rep = b'\0\0\0\x36' + self.get(va, 2)
        else:
            assert s.CAVE <= va <= s.HANDLER + 2, hex(va)
            armed = self.get(s.HANDLER, 4) == struct.pack('<I', s.BRANCH)      # stuck: once armed, the handler can't be changed
            if not (self.kw.get('stuck') and armed and va >= s.HANDLER): self.put(va, d[4:6])
            self.writes.add(va); rep = b'\0\0\0\x01\0\0'
        x = self.r.random()
        if x < self.lose: raise TimeoutError('lost')
        self.q.append(rep)
        if x < self.lose + self.late: raise TimeoutError('late')      # reply stays queued: wrong answer for the next read
        return self.q.pop(0)
    def drain(self): self.q.clear()
    def trigger(self, wait):
        self.triggers += 1
        assert self.get(s.HANDLER, 4) == struct.pack('<I', s.BRANCH) and self.get(s.CAVE, len(PAY)) == PAY
        src, n, magic = struct.unpack('<QII', self.get(s.CAVE + 0x270, 16)); assert magic == s.MAGIC
        path = self.get(s.CAVE + 0x280, 32).split(b'\0')[0].decode()
        if self.kw.get('dead'): raise TimeoutError
        st = self.kw.get('status', 0)
        if not self.kw.get('stuck'): self.put(s.HANDLER, struct.pack('<I', s.STOCK))
        self.put(s.CAVE + 0x2C0, struct.pack('<IIII', s.DONE, st, 0 if st else n, 0x1234))
        if not st: self.files.append((path, src, n))
        if self.kw.get('noreply'): raise TimeoutError

def go(jobs, **kw):
    f = Fake(**kw); out = []; err = None
    try: res = s.run(s.Link(f, delay=0, log=lambda *a: out.append(' '.join(map(str, a)))), jobs, PAY)
    except s.Stop as e: res, err = None, str(e)
    return f, res, err, out
def clean(f): return f.get(s.HANDLER, 4) == struct.pack('<I', s.STOCK) and not any(f.get(s.CAVE, s.CAVE_LEN))
n = 0
def ok(name, cond):
    global n; assert cond, name; n += 1; print('ok:', name)
S, G = [s.JOBS['settings']], [s.JOBS['gap']]
f, r, e, o = go(S); ok('normal run: 1 file, 1 start, all cleaned up', len(f.files) == 1 and f.triggers == 1 and clean(f) and all(x['ok'] for x in r))
bad = 0
for seed in range(40):
    f, r, e, o = go(S, seed=seed, lose=0.01, late=0.01)
    if e: bad += 1; assert clean(f) or any('CLEANUP FAILED' in x for x in o), seed
    else: assert len(f.files) == 1 and f.triggers == 1 and clean(f), seed
ok(f'40 runs with lost and late replies: {40 - bad} finished, {bad} stopped safely, never a wrong write or second start', bad < 40)
f, r, e, o = go(S, noreply=True); ok('reply to start lost: result still found, not started again', f.triggers == 1 and clean(f) and len(r) == 1)
f, r, e, o = go(S, status=0x10021); ok('file error: stops after 1 start, cleans up', f.triggers == 1 and clean(f) and 'failed' in e)
f, r, e, o = go(G, status=0x40000); ok('range not normal memory: stops, cleans up', f.triggers == 1 and clean(f))
s.run_one.__defaults__ = (0.2,)
f, r, e, o = go(S, dead=True); ok('program never runs: one start, handler put back', f.triggers == 1 and clean(f) and 'never reported' in e)
f, r, e, o = go(S, stuck=True); ok('handler stays wrong: reported as a failure with battery pull', 'pull the battery' in e and any('CLEANUP FAILED' in x for x in o))
for k in ('fw', 'anchor', 'dirty'):
    f, r, e, o = go(S, **{k: True}); ok(f'{k} check fails: nothing written', e and not f.writes and not f.triggers)
try: s.run(s.Link(Fake(), delay=0), S + G, PAY); two = False
except SystemExit: two = True
ok('two files in one session: refused', two)
ok('gap range', G[0][0] == 0x11BF90500 and G[0][0] + G[0][1] == 0x11CA39000)
ok('file names fit 8.3', all(len(x[2].split('.')[0]) <= 8 for x in S + G))
print(n, 'checks passed')

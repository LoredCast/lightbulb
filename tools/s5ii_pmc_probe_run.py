#!/usr/bin/env python3
"""Arm the PMC-only probe, wait 25 s, run 30 s, dump the edge log from 0x4_23F30000."""
import sys, time, struct
sys.path.insert(0, str(__import__('pathlib').Path(__file__).resolve().parents[1]))
from pathlib import Path
import s5ii_m5_fbscan as fb
from s5ii_usb_check import S5IIReadOnly

p = Path(__file__).resolve().parents[1].joinpath('research/payloads/s5ii_pmc_probe_payload.bin').read_bytes()
cam = S5IIReadOnly(timeout=12000)
print('handler', hex(fb.read32(cam, fb.HANDLER_VA)), flush=True)
if fb.read32(cam, fb.HANDLER_UNCACHED) != fb.HANDLER_ORIG:
    raise SystemExit('handler armed')
fb.write_block(cam, 0x1_1FCF0230, (30000).to_bytes(4, 'little'))
fb.write_block(cam, fb.PAYLOAD_VA, p)
fb.arm_branch(cam)
print('PMC PROBE ARMED: starts in 25 s, lasts 30 s', flush=True)
time.sleep(25)
print('PROBE STARTED', flush=True)
t0 = time.time()
try:
    fb.trigger(cam)
except Exception as e:
    print('trigger timeout (expected):', type(e).__name__, flush=True)
print('trigger returned after %.1fs' % (time.time() - t0), flush=True)
time.sleep(35)
raw = fb.read_block(cam, 0x4_23F30000, 2064)
count = int.from_bytes(raw[:4], 'little')
print('count', count, flush=True)
for i in range(min(count, 128)):
    off = 8 + i * 16
    ms, p0, p1 = struct.unpack('<III', raw[off:off+12])
    print(f'  {ms:5d} ms  PMC0=0x{p0:08x} PMC1=0x{p1:08x}', flush=True)
# clean cave
try:
    fb.write_block(cam, fb.PAYLOAD_VA, b'\x00' * fb.CAVE_CLEAR_LEN)
    print('cave zero:', not any(fb.read_block(cam, 0x4_1FCF0000, fb.CAVE_CLEAR_LEN)), flush=True)
except Exception as e:
    print('cleanup failed', e, flush=True)

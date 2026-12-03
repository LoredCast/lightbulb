#!/usr/bin/env python3
"""Run \\DOOM.TXT (smoke test) through the M6 cave loader and report statuses."""
import sys, time
sys.path.insert(0, str(__import__('pathlib').Path(__file__).resolve().parents[2]))
from pathlib import Path
import s5ii_m5_fbscan as fb
from s5ii_usb_check import S5IIReadOnly

loader = Path(__file__).resolve().parents[2].joinpath('s5ii_doom/build/s5ii_m6_doom_loader_payload.bin').read_bytes()
cam = S5IIReadOnly(timeout=15000)
print('handler', hex(fb.read32(cam, fb.HANDLER_VA)),
      'cave', fb.read_block(cam, 0x4_1FCF0000, 8).hex(' '))
if fb.read32(cam, fb.HANDLER_UNCACHED) != fb.HANDLER_ORIG:
    raise SystemExit('not clean')

# param0 = 0: sync mode, no forced WAD reload, 20 s max
fb.write_block(cam, 0x1_1FCF0200, (0).to_bytes(8, 'little'))
fb.write_block(cam, fb.PAYLOAD_VA, loader)
fb.arm_branch(cam)
print('LOADER ARMED: smoke test should show 4 color bars for ~2 s')
t0 = time.time()
try:
    fb.trigger(cam)
except Exception as e:
    print('trigger exception (expected if engine is slow):', type(e).__name__, e)
print('trigger elapsed %.1fs' % (time.time() - t0))
time.sleep(0.5)
for name, off in (('open', 0x2B0), ('read', 0x2B4), ('close', 0x2B8),
                  ('marker', 0x2C0), ('total_bytes', 0x2BC), ('doom_ret', 0x2C4)):
    try:
        print(' ', name, hex(fb.read32(cam, 0x4_1FCF0000 + off)))
    except Exception as e:
        print(' ', name, 'read failed', type(e).__name__, e)
        break
try:
    tel = fb.read_block(cam, 0x4_23F3F000, 48)
    print('telemetry', tel.hex(' '))
except Exception as e:
    print('telemetry read failed', type(e).__name__, e)
try:
    if fb.read32(cam, fb.HANDLER_UNCACHED) == fb.HANDLER_ORIG:
        fb.write_block(cam, fb.PAYLOAD_VA, b'\x00' * fb.CAVE_CLEAR_LEN)
        print('cave zero:', not any(fb.read_block(cam, 0x4_1FCF0000, fb.CAVE_CLEAR_LEN)))
except Exception as e:
    print('cleanup failed', e)

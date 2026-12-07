# Research log — B26: flash-coupled burst rate and release lag

External report. **Not measured on our camera.** Independent RE on the same
3.7 dump (`app`, 36,029,824 B, base `0x1_1CA3_6000`) plus a QEMU `-M s5m2`
emulator.

Question: with a flash fitted, H burst drops from ~9 fps to 1–4 fps and release
lag grows. Where does it happen, and can it be patched in RAM?

## Vendor confirms the symptom [PROVEN]

Release notes, 2026-10-13 batch:

| Model | Version | Text |
|---|---|---|
| DC-S1M2 | V1.5 | 外部フラッシュ使用時のレリーズタイムラグおよび、連写速度を改善しました |
| DC-S1M2ES | V1.5 | same |
| DC-S1RM2 | V1.6 | same |

S5 II V3.7 notes contain no such line. So the gate is real and was fixed on
sibling bodies, not on ours.

## Location [PROVEN]

One function, `0x1_1CE6_C200`–`0x1_1CE6_D380` (~4.3 KB). It holds two parallel
mechanisms: interval clamping and the pre-flash/re-meter decision.

| Address | Stock | Meaning |
|---|---|---|
| `0x1_1CE6_C384` | `79401F20` `ldrh w0,[x25,#0xe]` | base frame interval, 0.1 ms units, derived from flash-reported timing |
| `0x1_1CE6_C394` | `52813885` `mov w5,#0x9c4` | 250 ms floor |
| `0x1_1CE6_D204` | `39433320` `ldrb w0,[x25,#0xcc]` | second-frame-onward decision: re-meter or keep first result |
| `0x1_1CE6_D250` | `540002CC` `b.gt` | out-of-tolerance → re-meter, which drags in pre-flash and recycle wait |

With a flash fitted `[x25+0xe]` is already ≥ 2500, so the floor never binds —
the base value itself is what stretches the interval. The floor only stops it
from going *below* 250 ms.

## Candidate patch (RAM only)

| Address | Stock → patch | Effect |
|---|---|---|
| `0x1_1CE6_C384` | `79401F20` → `52808AE0` | `mov w0,#0x457` = 1111 → 111.1 ms ≈ 9 fps |
| `0x1_1CE6_C394` | `52813885` → `2A0003E5` | `mov w5,w0` — floor disabled |
| `0x1_1CE6_D204` | `39433320` → `14000030` | branch past the re-meter block |
| `0x1_1CE6_D250` | `540002CC` → `D503201F` | `nop` the out-of-tolerance jump |

`units = 10000 / fps`, encoded as `0x52800000 | (units << 5)`:
1111 = 9 fps, 1500 = 6.7 fps, 1000 = 10 fps.

Both clamp sites must be written together. Writing only the floor site removes
the 250 ms protection while the base value still follows the flash, which is a
worse state than stock.

## Why the three AF modes converge [INFERRED]

The stock `ldrh` reads a per-mode value: AF-C fills it widest because it reserves
room for focus plus pre-flash; MF fills it smallest. Replacing the `ldrh` with a
literal removes the read entirely, so `cmp w0,w5` afterwards compares a constant.

If the three modes split into different paths before `0x1_1CE6_C384`, the patch
only covers the shared part. Not yet tested on hardware. If they still differ
after patching, the next suspect is `0x1_1CE7_0920` / `[x23+0x470]`, which appears
to select the slowed flash strategy when burst starts.

## QEMU check [PROVEN]

In the emulator, physical reads at `PA = VA + 0x3_0000_0000` return exactly the
stock words above (`0x41CE6C384: 79401F20 3948FB26`, `0x41CE6C394: 52813885 6B05001F`),
and write → read-back → restore completes cleanly.

Emulator note: its `pmemwrite` takes hex bytes literally, so `52808AE0` has to be
written as `e08a8052`. `pmemsave` in this build parses the path argument as an
expression and fails; `xp` works.

## Open [UNKNOWN]

- Actual fps on hardware, any of the three modes. Nothing has been run on a body.
- Black frames if 1111 ms exceeds what the flash can recycle in.
- Whether release lag is really the pre-flash/re-meter path, or a separate wait.
  Only assumption so far: if it is the meter, the `0x1_1CE6_D204` patch removes it too.
- Whether `0x1_1CE7_0920` / `[x23+0x470]` also forces the slow strategy.

## Scope

RAM only, no NAND writes, no persistent hook, battery pull restores. Same address
space and hook mechanism this project already uses. No firmware, dumps, keys or
listing blocks are included here.

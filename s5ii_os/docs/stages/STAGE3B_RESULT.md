# Stage 3b — FHD ProRes 422 Recording: Result

**Date:** 2026-11-28  
**Run ID:** `stage3b-prores-2026-11-28`  
**Status:** **PASS — the S5 II booted the ProRes codec and produced a valid FHD ProRes 422 clip**  
**Scope:** one FHD ProRes recording after the Stage 3a format/quality commit. No flash, EEPROM, calibration, boot-chain, or `op 0x9C` access.

## Result

The camera produced a valid **FHD ProRes 422** clip while in the committed
ProRes state (`active_fmt=9`, quality `0x01EF`).

| Property | Value |
|---|---|
| Clip | `research/evidence/clips/PS528802.MOV` |
| Size | 313,889,936 B |
| SHA-256 | `f6baf6b3c735bd3561b8b5da8211f5abd972ed5dc57bf09fed51994568023d5c` |
| Container | MOV / ISO BMFF |
| Codec | **ProRes** |
| Profile | **Standard (422)** |
| Raster | 1920 × 1080 |
| Frame rate | 30000/1001 (29.97p) |
| Chroma | 4:2:2 |
| Bit depth | 10-bit (`yuv422p10le`) |
| Bitrate | 150,935,024 bps |
| Frames | 480 |
| Frame types | **480 I, 0 P, 0 B** |
| Duration | 16.016 s |
| Container finalization | clean (`clean_stop=true`) |
| Audio | 4 × PCM 24-bit streams |

Validator output:
[`research/evidence/stage3b_prores_clip_validation_2026-11-28.json`](../../../research/evidence/stage3b_prores_clip_validation_2026-11-28.json)

## Context

This recording happened after the Stage 3a menu/commit test:

- format buffer slot 0 had been `0B → 09`,
- `P001 pair[10]` had been `38 00 38 80 → ef 01 ef 81`,
- the user selected/confirmed ProRes and the FHD quality,
- `active_fmt` became `9` and active quality became `0x01EF`,
- the two gate regions were restored before the recording,
- the camera was still in the active ProRes state and recorded.

The gate regions were stock during the recording; the ProRes state was already
committed. This is a real codec-boot and production result, not a menu-only
result.

## What is proven

- **The S5 II ProRes codec boots and produces a valid stream** `[PROVEN]` for
  FHD ProRes 422 151 Mbps.
- **The ProRes IP block is present/enabled on this body** `[PROVEN]` for FHD;
  `doBootActivate()` did not hang.
- **The ProRes output is true 4:2:2 10-bit intra** `[PROVEN]`: 480/480 I-frames,
  ProRes Standard profile, `yuv422p10le`.
- **The Stage 3a format/quality gate is functional end-to-end** `[PROVEN]`.

## What is not proven

- **C4K / 5.8K ProRes** `[UNKNOWN]`: still USB-SSD-gated by `0x1_1D06_4EA0`
  (`f2 > 4`); not tested.
- **ProRes 422 HQ** `[PROVEN]`: subsequently produced in Stage 3c
  (`PS528803.MOV`, 210/210 I-frames, 226.4 Mbps).
- **USB-SSD ProRes** `[UNKNOWN]`: not tested.
- **Long-duration/thermal ProRes** `[UNKNOWN]`: 16 s only.
- **600/800 Mbps All-I** `[UNKNOWN]`: 600M needs V90; 800M is USB-SSD-gated.

## Restoration

The two gate regions were already restored before the recording:

| Region | Final readback |
|---|---|
| Format buffer slot 0 | `0b 00 04 00 …` |
| `P001 pair[10]` | `38 00 38 80` |

The camera remained in the active ProRes state (`active_fmt=9`,
quality=`0x01EF`) after the gate restore. A **battery pull did not clear it**;
the camera booted back into ProRes because the format selection had been saved
as a persistent camera setting, not because the volatile patch survived.

The stock menu **Reset / Reset All Settings** restored a clean state:

- `active_fmt` = `6` (MOV)
- active quality = `0x0138`
- format buffer = `0b 00 04 00 …` / `05` / `06`
- `P001 pair[10]` = `38 00 38 80`
- all three anchors intact

**Lesson:** a volatile gate patch can expose a mode that the camera then saves
as a persistent setting. Always return format/quality to a stock value before
battery pull, or use the stock reset menu.

## Next options

1. **C4K/5.8K ProRes** requires USB-SSD; map `0x1_1CF8_2970` / `+0x6BF5` first.
2. **FHD ProRes 422 HQ** is now proven (Stage 3c): `PS528803.MOV`,
   210/210 I-frames, 226.4 Mbps.
3. **600 Mbps All-I** still needs a V90 card.
4. **800 Mbps All-I** remains USB-SSD-gated.

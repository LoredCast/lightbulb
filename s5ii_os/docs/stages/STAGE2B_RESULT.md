# Stage 2b — NTSC MOV 400 Mbps All-I: Live Result

**Date:** 2026-11-28  
**Run ID:** `stage2b-ntsc-400m-2026-11-28`  
**Status:** **PASS — produced clip validated; gate regions restored; final battery pull recommended to clear the active quality word**  
**Scope:** one live volatile experiment. No flash, EEPROM, calibration, boot-chain, or `op 0x9C` access.

## Result

The S5 II produced a real **C4K 29.97p 400 Mbps All-I** clip from the IIX-only mode
`0x017A` (`mov_30p_400mbps_c4k_10bit`, internal ID `0x00A2`) after a three-region
volatile gate patch.

| Property | Value |
|---|---|
| Clip | `research/evidence/clips/PS528801.MOV` |
| Size | 341,948,706 B |
| SHA-256 | `0ddc0fcb54c92d9c715e3716e8ac0d542b47fe788ee385da8743ede101a7c186` |
| Container | MOV / ISO BMFF |
| Codec | H.264/AVC |
| Profile | High 4:2:2 Intra |
| Raster | 4096 × 2160 |
| Frame rate | 30000/1001 (29.97p) |
| Chroma | 4:2:2 |
| Bit depth | 10-bit (`yuv422p10le`) |
| Bitrate | 399,875,253 bps |
| Frames | 195 |
| Frame types | **195 I, 0 P, 0 B** |
| Duration | 6.5065 s |
| Container finalization | clean (`moov` + `mdat`, validator `clean_stop=true`) |
| Audio | 4 × PCM 24-bit streams present |

Validator output:
[`research/evidence/stage2b_clip_validation_2026-11-28.json`](../../../research/evidence/stage2b_clip_validation_2026-11-28.json)

## Volatile gate patch

Applied to the live camera after a read-only preflight:

| Target | Stock | Patch |
|---|---|---|
| `0x1_1E75_70E0` (P001 pair 0) | `f8 01 f8 81` | `a2 00 a2 80` |
| `0x1_0FA0_0348` (NTSC MOV template idx 1) | `38 81 01 01 …` | `a2 00 01 01 …` |
| `0x1_0F9F_F0A8` (live buffer idx 1) | `38 81 01 01 …` | `a2 00 04 01 …` |

The P001 pair replaced an unused MP4-Lite pair. The template/live slots replaced
the hidden bit-15 alternate `0x8138`; the base `0x138` entry remained.

Preflight state: model `0x0157`, NTSC (`sys_freq=0`), MOV (`fmt=6`), all three
stock anchors intact.

Apply log:
[`research/evidence/stage2b_ntsc_400m_2026-11-28.json`](../../../research/evidence/stage2b_ntsc_400m_2026-11-28.json)

## Interpretation

- **The three-gate model is confirmed** `[PROVEN]`: with `0x00A2` in the NTSC
  whitelist and in the live UI menu at `vis=4`, the setter accepted it and the
  encoder produced the expected stream.
- **The S5 II H.264 backend supports 400 Mbps All-I** `[PROVEN]` for this mode.
  This is not a missing-encoder case.
- **The stock gate remains closed** `[PROVEN]`: this was produced under a
  volatile patch, not from the stock menu/whitelist.
- **ProRes is not covered** `[UNKNOWN]`: it still has the separate format,
  whitelist, UI, and silicon gates.
- **Persistence is not claimed** `[PROVEN]`: the patch was volatile and the
  three regions were restored.

## Restoration

The first restore attempt hit a USB timeout. The device re-enumerated, the link
recovered, and the retry restored all three regions:

| Region | Final readback |
|---|---|
| P001 pair 0 | `f8 01 f8 81` |
| NTSC template idx 1 | `38 81 01 01 …` |
| Live buffer idx 1 | `38 81 01 01 …` |

Final anchor check:

- handler `0x1_1FCF_02D0` = `0xAA0003E4`
- TSK4302 site A `0x1_1D0A_BA10` = `0x97FFFCAC`
- TSK4302 site B `0x1_1D0A_BB80` = `0x97F09EBC`

The active internal quality word still read `0x00A2` at `0x1_1609_258E`
(`0x1_1608_CBE0 + 0x4000 + 0x19AE`). A **battery pull ≥5 s** is the clean final
reset; it clears the active quality and returns the camera to stock FW 3.7.

## Limits

- One mode, one body, one 6.5 s clip, one V90 SD card.
- No sustained recording, thermal soak, 600/800 Mbps, or ProRes test.
- The patch is not persistent and was restored.
- The clip is evidence of **produced output under a volatile gate patch**, not
  of stock availability.

## Next

The next SD-eligible candidate is **600 Mbps `0x009E`** (C4K 59.94p), using the
same three substitutions and a **V90** card. 800 Mbps and C4K/5.8K ProRes are
hard-gated to USB-SSD; see
[`RTDUMP_NEXT_GATE_REPORT.md`](../rtdump/RTDUMP_NEXT_GATE_REPORT.md).

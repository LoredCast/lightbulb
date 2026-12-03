# Stage 3c — FHD ProRes 422 HQ Recording: Result

**Date:** 2026-11-28  
**Run ID:** `stage3c-prores-hq-2026-11-28`  
**Status:** **PASS — the S5 II produced a valid FHD ProRes 422 HQ clip**  
**Scope:** two volatile substitutions, SD-card recording, then gate restore and stock Reset.

## Result

The S5 II produced a valid **FHD ProRes 422 HQ** clip.

| Property | Value |
|---|---|
| Clip | `research/evidence/clips/PS528803.MOV` |
| Size | 204,823,576 B |
| SHA-256 | `f4665925968c7e710de4afbb1a0fbeb8248dbc0988f51653a20b2db84486ba4d` |
| Container | MOV / ISO BMFF |
| Codec | ProRes |
| Profile | **422 HQ** |
| Raster | 1920 × 1080 |
| Frame rate | 30000/1001 (29.97p) |
| Chroma / depth | 4:2:2 / 10-bit (`yuv422p10le`) |
| Bitrate | 226,397,401 bps |
| Frames | 210 |
| Frame types | **210 I, 0 P, 0 B** |
| Duration | 7.007 s |
| Container finalization | clean (`clean_stop=true`) |
| Audio | 4 × PCM 24-bit streams |

Validator output:
[`research/evidence/stage3c_prores_hq_clip_validation_2026-11-28.json`](../../../research/evidence/stage3c_prores_hq_clip_validation_2026-11-28.json)

## Volatile patch

| Target | Stock | Patch |
|---|---|---|
| Recording File Format buffer slot 0 `0x1_0F9F_EF48` | `0b 00 04 00 …` | `09 00 04 00 …` |
| `P001 pair[10]` `0x1_1E75_7108` | `38 00 38 80` | `67 01 67 81` |

`0x0167` was already in the ProRes template at `prores_ntsc[28]`
(`0x1_0FA0_16A8`), so no UI-template substitution was needed.

Apply log:
[`research/evidence/stage3c_prores_hq_2026-11-28.json`](../../../research/evidence/stage3c_prores_hq_2026-11-28.json)

## What is proven

- **FHD ProRes 422 HQ is producible on the S5 II** `[PROVEN]`:
  1920×1080, 29.97p, 10-bit 4:2:2, 226.4 Mbps, 210/210 I-frames.
- **The `f2=4` SD-eligibility path applies to HQ** `[PROVEN]` for this mode:
  no USB-SSD gate was triggered.
- **The ProRes HQ profile is not a separate silicon blocker** `[PROVEN]` for
  FHD: the existing ProRes block produced it.

## What is not proven

- **C4K / 5.8K ProRes** `[UNKNOWN]`: still USB-SSD-gated (`f2 > 4`).
- **USB-SSD activation** `[UNKNOWN]`: `+0x6BF5` writers and host backend remain
  unmapped.
- **Long-duration/thermal HQ** `[UNKNOWN]`: 7 s only.
- **800 Mbps All-I** `[UNKNOWN]`: USB-SSD-gated.
- **600 Mbps All-I** `[UNKNOWN]`: needs a V90 card.

## Restoration

The two gate regions were restored and verified:

| Region | Final readback |
|---|---|
| Format buffer slot 0 | `0b 00 04 00 …` |
| `P001 pair[10]` | `38 00 38 80` |

Final anchors:

- handler `0x1_1FCF_02D0` = `0xAA0003E4`
- TSK4302 site A `0x1_1D0A_BA10` = `0x97FFFCAC`
- TSK4302 site B `0x1_1D0A_BB80` = `0x97F09EBC`

`active_fmt` read back as `6` (MOV), but the ProRes format/quality selection
may still be saved as a persistent camera setting. Run the stock
**Reset / Reset All Settings** to clear it, then verify MOV.

## Limits

- One FHD HQ mode, one body, one 7 s clip, one SD card.
- No C4K/5.8K ProRes, USB-SSD, 800M, or 600M test.
- Produced under a volatile gate patch; not stock availability.

# B9 — Live Test Plan (When the Camera Returns)

## 0. Preconditions

- Camera enumerates as `04DA:2370`, FW 3.7, Service Mode.
- V90 card, measured ≥90 MB/s, clean/fresh.
- Read-only preflight passes all stock anchors.
- Volatile table changes; no sensor, P2M or PWCH write in this test.

## 1. B9.0 — read-only baseline

1. Record a stock **FHD ProRes 422** clip (`0x01EF`) and a stock **3840×2560
   HEVC** clip.
2. Read on both:
   - `active_fmt`;
   - active quality;
   - candidate format block `0x171500B0`/`0x171500B4`;
   - any accessible mode-table record for the selected mode.
3. Compare the block to the actual encoder input. If it does not track
   geometry, trace `0x1_1F524B90` and the `SAvpiVen_Init_Prores` width/height
   source before patching.
4. Pass condition: the 1080p RAW front-end is identified, not merely a
   metadata 1080p report.

## 2. B9.1 — first FHD RAW clip

Apply the existing seven-word patch only after B9.0 passes:

| Target | Stock | Patch |
| :--- | ---: | ---: |
| Master `0x0158` `w2` | `0x0A` | `0x04` |
| Master `0x0158` `w5` | `0x8A7` (2215) | `0xFA` (250) |
| Descriptor `0x3B1` bitrate | 2215 Mbps | 250 Mbps |
| Gate predicate | `mov x1,#0x243` | `mov x1,#0x241` |
| P001 sentinel | `0xFFFF` | `0xFFFF0158` |
| UI hidden alternate | `0x81EF` | `0x0158` |
| Format buffer | `0b 00 04 00` | `09 00 04 00` |

Then:

1. Select ProRes + `0x0158`; verify `active_fmt=9`, quality `0x0158`, Proxy OFF.
2. Record 3–5 s on V90.
3. Validate MOV `aprh`, 1920×1080, the mode’s actual frame rate (target 23.98p), 12-bit, clean `moov`, no
   buffer-full stop.
4. Pass condition: an independently decodable RAW frame.

If this fails, stop. Do not jump to 4K.

## 3. B9.2 — 4K 3:2

Only after B9.1 passes:

1. Identify the master/mode ID and readout class of the stock 3840×2560 HEVC
   mode.
2. Determine whether the RAW descriptor family can be paired with the same
   geometry without changing the sensor readout.
3. Verify the actual encoder input is 3840×2560 Bayer with the correct stride
   and CFA pattern. A metadata-only report is a fail.
4. Do not simply change width/height in the encoder.

## 4. B9.3 — 600 Mbps

After a valid 4K 3:2 RAW clip:

- use the low-tier descriptors (519–648 Mbps) as candidates;
- measure actual bitrate, quality, dropped frames, thermals;
- do not assume the descriptor is a hard cap;
- keep the first 600 Mbps test short and on a measured V90 card.

## 5. Abort conditions

- Preflight anchor mismatch.
- `doBootActivate` hang (battery pull).
- No `aprh` sample entry or wrong raster.
- Buffer-full stop or dropped frames.
- Any unexpected EEPROM/format persistence change.

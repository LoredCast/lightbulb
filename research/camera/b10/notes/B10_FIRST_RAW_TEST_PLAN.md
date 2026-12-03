# B10 — First Controlled RAW Test Plan

## 0. Notes

- Volatile table changes; no sensor, P2M or PWCH write in this test.
- No seven-word patch until the format namespace and input-frame geometry are
  resolved.
- No speculative sensor configuration.
- A RAW-labelled MOV is not a pass.

## 1. B10.0 — read-only comparison

Compare with the same lens, image area, and frame rate where possible:

| Mode | Current ID | Purpose |
| :--- | ---: | :--- |
| FHD ProRes 422 | `0x01EF` | known working encoder reference |
| 3.8K MP4 Lite | `0x0347` (30p) / `0x0348` (25p) | full-frame 3:2 geometry |
| 6K open-gate HEVC | `0x01` class | full-resolution sensor reference |

For each:

- actual recording configuration and frame rate;
- encoder input geometry and buffer format;
- whether the ISP path is Bayer before debayer;
- whether the encoder receives RAW/CFA or processed YC.

The camera is currently in `0x0347`. Switching modes is a stock operation but
was not performed in B10; it needs a restore plan.

## 2. B10.1 — format namespace

Trace:

- descriptor profile → plug-in format 8–11;
- master/quality row → descriptor ID;
- `SAvpiVen_Init_Prores` width/height source;
- input-frame CFA/stride/buffer ownership.

Do not patch until this is resolved.

## 3. B10.2 — first FHD RAW clip

Only after B10.1:

- apply the seven-word patch;
- select ProRes + `0x0158`;
- verify `active_fmt=9`, quality `0x0158`, Proxy OFF;
- record 3–5 s on V90;
- require `aprh`, 1920×1080, correct frame rate, 12-bit;
- require multiple distinct, independently decodable RAW frames with a correct
  CFA pattern and a recognizable image;
- clean `moov`, no buffer-full stop.

If the samples are processed/YC or the CFA is wrong, fail even if the header
says `aprh`.

## 4. B10.3 — 3.8K RAW

Only after B10.2:

- use the stock 3.8K MP4 Lite geometry/readout as the reference;
- verify the actual encoder input is 3840×2560 Bayer;
- do not simply change width/height fields.

## 5. B10.4 — 600 Mbps

Measure actual bitrate, quality, dropped frames, thermals. Do not assume a
descriptor is a hard cap. Keep the first 600 Mbps test short on a measured V90
card.

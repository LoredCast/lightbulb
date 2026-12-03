# B9 — Native ProRes RAW Status

## 1. What is proven

### Format enum

The dump function at `0x1_1F526C10` reads `w3 = [x1]` (codec format):

| Format | String |
| ---: | :--- |
| 0 | `422HQ` |
| 1 | `422` |
| 2 | `422LT` |
| 3 | `422PROXY` |
| 4 | `4444XQ` |
| 5 | `4444` |
| 8 | `RAWHQ` |
| 9 | `RAW` |
| 10 | `RAWHQ1pass` |
| 11 | `RAW1pass` |

For 8–11 it reads `[x1+0x18]` and prints the Bayer pattern (`/RGrGbB`,
`/GrRBGb`, `/GbBRGr`, `/BGbGrR`).

### MOV fourcc

The MOV builder at `0x1_1F75D7A0` maps quality 1/2/3/4 to `apcn`/`apch`/
`aprn`/`aprh`. The fourcc table is at `0x1_1F9EEDC0`.

### RCP names

The RCP name table contains ProRes RAW/RAW HQ modes at:

- 3840×2160
- 4096×2160
- 5728×3024
- 5376×3024
- 5376×4032
- 4800×3600
- 3392×2544

It does **not** contain a 3840×2560 ProRes RAW name. The 3840×2560 slot is
HEVC only.

## 2. What is not proven

- A continuous internal Bayer producer feeding the ProRes encoder.
- The exact per-frame hardware submission behind the opaque `[x19+0x208]`
  interface.
- Recorder/profile acceptance for a RAW master row.
- A live RAW clip.
- The RAW profile `0x42/0x43/0x44` → plug-in format 8–11 mapping. Only the
  plug-in format strings and the fourcc mux are proven.

## 3. Per-frame path

The ProRes task at `0x1_1F5272A0` dispatches by a command word at `[msg+8]`.
The frame-validation path at `0x1_1F527D74`:

1. checks the frame pointer alignment (`[x0+0x28] & 0x7f`);
2. calls `0x1_1F526A80` (frame-rate/geometry dump);
3. calls `0x1_1F526C10` (codec/CFA dump);
4. calls `0x1_1F5255A0` (state query).

This proves a frame path exists. It does not prove the internal recorder can
feed it a Bayer frame.

The configuration method at `0x1_1F500450` reads width/height from
`x19+0x1ac`/`x19+0x1b0`, fills the config struct at `x19+0x2c0`, and submits
the control object at `x19+0x290`. It is initialization, not per-frame
submission.

## 4. `raw_compress` 1 and 2

No new evidence. Values 0 and 4 are documented by the debug string; 3 selects
the RCM path. Values 1 and 2 remain unknown. RCM continuous/lossy/fixed-rate
behavior remains unproven.

## 5. Consequence

The native RAW codec and mux exist. The first valid RAW clip is still the
decisive test. Do not treat the format/mux evidence as a recording result.

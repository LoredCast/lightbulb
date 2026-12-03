# Research log — B23

Continues [RESEARCH_LOG_B16_B22.md](RESEARCH_LOG_B16_B22.md). Dates: 2026-12-02 and 2026-12-03.
Sources: the full memory dump, read-only USB reads from a camera in Service Mode, test clips from the SD card.

**How sure is it?** `[PROVEN]` measured · `[INFERRED]` follows from the code · `[UNKNOWN]` open.

## Test results on the camera

| Mode | Result | Clip |
|---|---|---|
| Full height 4:3, 48p | ✅ Records `[PROVEN]` | 2560×1920, 48p, 184 Mbps |
| 6K XPan, 60p | ✅ `[PROVEN]` | 3840×1600, 59.94p, 194 Mbps |
| 3K Open Gate, 60p | ✅ `[PROVEN]` | 2880×1920, 59.94p, 197 Mbps |
| Full-frame 12-bit 4K, 48p | ✅ `[PROVEN]` | recorded at 48p |
| 2K Open Gate, 120p | ✅ `[PROVEN]` | 1920×1280, 119.88p, 148 Mbps |
| 6K XPan, 48p | A clip is on the card, not judged yet | 3840×1600, 48p, 195 Mbps |
| 3K CinemaScope, 120p | ❌ The screen goes black after 2 s `[PROVEN]` | 2880×1152, 119.88p, only 2.5 s long |

**Stretched live view:** seen in all of these modes. The recordings are not stretched. Cause `[UNKNOWN]`, still open.

## Sensor timing

- The sensor needs a timing row for each pair of sensor mode and speed. Table: `0x1_1EAD_AC00`, 16 bytes per row: mode, speed × 100, pointer. Lookup: `0x1_1D3A_99B0`.
- No row: the camera reports an error and uses **59.94p** timing (`0x1_1EAD_38D8`). `[INFERRED]`
- Speed = 96,000,000 / (line length × number of lines). `[PROVEN]` against stock modes.

| Sensor mode | Speeds with timing |
|---|---|
| `01` 6K | 23.98, 24, 25, 29.97, 59.94 |
| `02` `03` `07` `0B` `0D` `0E` `12` `17` | 47.95, 48, 50, 59.94 |
| `04` 2K, 12-bit | 50, 59.94 |
| `05` 2K, 11-bit | 59.94, 119.88 |
| `06` | 59.94, 119.88, 239.77 |
| `08` 3K, 11-bit | 47.95, 48, 50, 59.94, 119.09, 119.88 |
| `09` | 479.52 |
| `0A` (stills) | 29.97, 34.67, 59.94 |
| `0C` APS-C | 29.97, 47.95, 48, 50 |
| `0F` `13` | 150, 179.82 |
| `10` Full HD, full frame | 100, 119.88, 125, 149.85 |
| `11` | 119.88 |
| `14` `15` | 125, 149.85 |
| `16` Full HD, 3032 wide | 100, 119.88 |

**What this explains and what changed:**
- 3K CinemaScope and UltraScope used modes `14` and `13`, without 119.88p. They now use `16` (3032×1186) with 5760×2304 and 5760×1920 crops, which is 1:1 for 2880 wide. Not tested again yet.
- 2K Open Gate 100p, 6K XPan 24p and 3K Open Gate 24p had no row. Three rows of mode `02`, which no recording uses, now hold them. Not tested yet.
- 3K Open Gate 100p: no exact timing exists. Removed from Studio and Lightbulb OS.

## Image processing: what was still on

Registers read live from a camera with no processing patch on, and checked against the code that writes them.

| Step | Register | Stock | Now |
|---|---|---|---|
| RAW noise filter (ELF) | table `0x1_0F88_3E54`, 21 values | strength rises with the NR setting; 0 only at the lowest | Off at every setting |
| Spatial noise filter (SPNR0, SPNR1) | `162C_0680`, `162C_0700` | unit 1 was on | Off |
| Color suppression (CSYCTL) | `1630_3480` | `0x81`, on | Off |
| Softening, brightness (SLPFCTL) | `1630_3300` | off in this mode | Off in every mode |
| Softening, color (CLPFCTL) | `1630_3400` | off in this mode | Off in every mode |
| Edge detail (EGDTCTL) | `1630_3100` | off in this mode | Off in every mode |
| Edge curve (EGCRVCTL) | `1630_3214` | on | Off |
| Local contrast (LTM high frequency) | `1624_0A3C` | 0 | not needed |
| Demosaic high-pass | `1622_0970` | 0 | not needed |
| Tone curve, gamma, dynamic range | `1630_2100`, `2220`, `2EC0` | on | left on: they make the picture's look, not noise or sharpness |

The older patches (3DNR, brightness NR, edge smoothing, color NR, sharpening) were checked again: all their code addresses are right.
The camera takes over new settings when it sets up the image pipeline, so switch the recording mode or Photo Style once. `[INFERRED]`

**Corrections to older notes**
- "Edge noise reduction" (`1630_2F40`) is edge *smoothing* (EGSM).
- The audit tool read `30D0` as "edge dot noise"; that is an edge clip level. The real control is `3100`.
- The audit tool read `3400` as "color NR"; that is the color softening filter (CLPF).
- Color suppression is bit 0 of `3480`, not of `34B8`.
- The demosaic patch (`16220970`) wrote a register directly and only cleared one bit of a 10-bit value. Removed from Studio and Lightbulb OS; the filter is already 0.

## All-Intra

- 44 All-Intra entries exist in the firmware with working encoder settings, but are in no menu. `[INFERRED]`; C4K 29.97p at 400 Mbps was recorded in stage 2b `[PROVEN]`.
- A menu entry needs two things: a row in the list and its number in the whitelist. Both can be added to copies of the tables.
- 800 Mbps entries are stopped by `0x1_1D06_4F08` (`cmp w0, #799`). Raised to 4095.
- 600 Mbps entries are only offered with a V90 card: branch at `0x1_1CF8_546C`, unchanged.

| Size | Speeds | Mbps |
|---|---|---|
| Full HD | 23.98 to 59.94p | 200 |
| Full HD | 100, 119.88p | 400 |
| 4K, C4K, 3.3K | 23.98 to 29.97p | 400 |
| 4K, C4K | 47.95 to 59.94p | 600, 800 |
| 3.3K | 47.95 to 50p | 600, 800 |

## ProRes

- Every ProRes list in the camera already contains its rows. Only the whitelists miss them, and the format list misses ProRes itself.
- Format list: `0x1_0F9F_EF48`, first entry `0x0B` (MP4 Lite) becomes `0x09` (ProRes). The list has no free place, so one format has to go.
- Sizes above Full HD are stopped by `0x1_1D06_4EC8` (`cmp w0, #4`). Raised to 8: C4K and 3.3K pass, 5.8K doesn't.
- Full HD 422 and 422 HQ were recorded in stage 3 `[PROVEN]`. Everything larger is `[UNKNOWN]`.
- Not added: entries over 1000 Mbps (5.8K, C4K 50/60p, 3.3K 50p HQ and 422). 3.3K HQ 25p has a broken bitrate (7361) in the table.

## Recording time

- 5.9K and 6K at 25 and 29.97p stop after 1800 s: `0x1_1CF7_F9B0` and `F9B4`. All other modes use 359,999 s (about 100 hours).
- Without the instruction at `F9B4`, these modes use 359,999 s too. Not tested. Whether the heat shutdown works separately is `[UNKNOWN]`.
- Some regions have a 1799 s rule on top, set elsewhere and unchanged.

## Menu tables

| What | Stock | Copy | Pointers |
|---|---|---|---|
| MOV list, 59.94 Hz | `0x1_0FA0_0338`, 76 rows | `0x1_028C_F000` | `0x1_1CB4_AA68` |
| Whitelist, 59.94 Hz | `0x1_1E75_70E0` | `0x1_028C_FA00` | `0x1_1D00_1B00`, `1D50` |
| MOV list, 50 Hz | `0x1_0FA0_0808`, 42 rows | `0x1_028D_0000` | `0x1_1CB4_AA30` |
| Whitelist, 50 Hz | `0x1_1E75_7230` | `0x1_028D_0A00` | `0x1_1D00_1AF0`, `1D40` |
| MOV list, 24 Hz | `0x1_0FA0_00C8`, 38 rows | `0x1_028D_1000` | `0x1_1CB4_A9F8` |
| Whitelist, 24 Hz | `0x1_1E75_7060` | `0x1_028D_1A00` | `0x1_1D00_1AF8`, `1D48` |

- The copies sit in memory filled with `FF`. Nothing in the dump points to it, and the list read back intact on a running camera. `[PROVEN]`
- The old place (`0x1_C8C0_C000`) is inside an image buffer, so recording could overwrite it.
- The camera builds its live list at `0x1_0F9F_F098`. There is room for 215 rows; with every mode on, about 110 are used.

## Other findings

- Rolling shutter from the timing: XPan 14.2 ms, 12-bit 4K 10.9 ms, 3K Open Gate 12.7 ms, 2K Open Gate 120p 6.3 ms, full height 13.0 ms. `[INFERRED]`
- Sensor mode `17` ("panorama") is a full-height readout that skips lines, not a wide strip.
- Hidden 5728×3024 entries at 48 to 60p (300 Mbps) have encoder settings. 5952×2512 at 48 to 60p has settings, but nothing uses them.
- 3.3K 60p has no 59.94p timing, which affects the older "Extra MOV menu modes" patch.
- The smallest internal RAW entry is 1061 Mbps (133 MB/s). Four RAW entries are refused by `0x1_1D06_3FB0`.

## Open questions

1. Why is the live view stretched in the full-sensor modes?
2. Do the new All-Intra and ProRes entries record, and which cards keep up?
3. How much do the five new processing patches change? A clip pair like in B21 would show it.
4. Does the camera still shut down by itself when it gets hot without the time limit?

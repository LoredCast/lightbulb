# Lumix S5 II (MC8223 FW 3.7) — Direct Internal Bayer RAW (`IO_PRO` SEN / SRO / B2B / B2R) Hardware Map

Every address and register offset below is verified directly against FW 3.7 `rtdump.elf` via Panasonic's embedded `dump_SEN_*`, `dump_SRO_*`, `dump_B2B_*`, `IM_PRO_*`, and `IM_B2R_*` routines.

> **Priority:** Direct Internal Bayer RAW (`SEN`/`SRO`/`B2B` → `P2M`/`PWCH` → DDR → SD) is the active RAW track. ProRes RAW (`0x0158`) is deprioritized.

---

## 1. Verified `IO_PRO` MMIO Base Map

| Block | Base Address | Unit / Channel Stride | Firmware Verification Anchor |
|---|---|---|---|
| **`SEN.SENTOP`** | `0x16000000` | single unit | `dump_SEN_SENTOP` (`0x11D923314`), `IM_PRO_SENTOP_Ctrl` (`0x11DAA7888`) |
| **`SEN.P2M[0..7]`** | `0x16006800` | `+ ch * 0x100` | `dump_SEN_P2M0` (`0x11D926500`), `IM_PRO_SEN_P2M_Ctrl` (`0x11DAAB930`) |
| **`SEN.PWCH[0..7]`** | `0x16007000` | `+ ch * 0x100` | `dump_SEN_PWCH0` (`0x11D92A400`), `IM_PRO_SEN_PWCH_Ctrl` (`0x11DAABBA0`) |
| **`SEN.PRCH[0..8]`** | `0x1600F500` | `+ ch * 0x100` | `0x11DAAC6C0 -> 0x11DAA5150` |
| **`SRO[0..2].SROTOP`** | `0x16100000` | `+ unit * 0x8000` | `dump_SRO_SROTOP` (`0x11D99DA08`), `IM_PRO_SROTOP_Ctrl` (`0x11DAACDC0`) |
| **`SRO[0..2].P2M[0..1]`** | `0x16103C00` | `+ unit * 0x8000 + ch * 0x100` | `dump_SRO_P2M0` (`0x11D99F450`), `IM_PRO_SRO_P2M_Ctrl` (`0x11DAAF940`) |
| **`SRO[0..2].PWCH[0..1]`** | `0x16103E00` | `+ unit * 0x8000 + ch * 0x100` | `dump_SRO_PWCH0` (`0x11D9A0400`), `IM_PRO_SRO_PWCH_Ctrl` (`0x11DAAFC10`) |
| **`SRO[0..2].PRCH[0..9]`** | `0x16104800` | `+ unit * 0x8000 + ch * 0x100` | `0x11DAB0320` / `0x11DAB0370` |
| **`B2B[0..2].B2BTOP`** | `0x16200000` | `+ unit * 0x8000` | `dump_B2B_B2BTOP` (`0x11D83F788`) |
| **`B2B[0..2].P2M[0..1]`** | `0x16202500` | `+ unit * 0x8000 + ch * 0x100` | `0x11D840C44` (`+0x202500 + unit * 0x8000`) |
| **`B2B[0..2].PWCH[0..1]`** | `0x16202A00` | `+ unit * 0x8000 + ch * 0x100` | `0x11D842928` (`+0x202A00 + unit * 0x8000`) |
| **`B2R.PIPE0` / `PIPE1`** | `0x16220A90` / `0x16221A90` | 64-bit DDR input addr | `IM_B2R_Set_InAddr_Info` (`0x11DA64C18`); `.bss` shadows `0x117D18BC0` / `0x117D18C18` |

> **Fix applied:** `lantern_mem.h` previously held an unverified placeholder `S5II_IMPRO_SROTOP_BASE = 0x16800000UL`. Confirmed live base is **`0x16100000UL`** (`unit 0..2` at `0x16100000`, `0x16108000`, `0x16110000`).

---

## 2. Shared Register Offsets

### `P2M` (`SEN.P2M[0..7]`, `SRO[0..2].P2M[0..1]`, `B2B[0..2].P2M[0..1]`)
Verified in `0x11DAA4B40..0x11DAA4CA0` and `dump_SEN_P2M0` (`0x11D926500`):

| Offset | Register | Notes |
|---|---|---|
| `+0x00` | `P2MTRG` | Trigger (`1` = running, `2` = stop) |
| `+0x04` | `P2MPAEN` | Clock / PA enable |
| `+0x08` | `P2MCTL` | `[0]` dknen, `[5:4]` bit depth, `[10:8]` packing |
| `+0x0C` | `P2MOFS` | Offset |
| `+0x10` | `PBSFT` | Bit shift |
| `+0x14` | `PCLPH` | High clip |
| `+0x18` | `PKNECTL` | Knee control |
| `+0x50` | `PTRMV` | Vertical crop start |
| `+0x54` | `PTRMH` | Horizontal crop start |
| `+0x58` | `PTRMVW` | Vertical active height (lines) |
| `+0x5C` | `PTRMHW` | Horizontal active width (pixels) |
| `+0x60` | `PTRMXVCYC` | Vertical thinning cycle |
| `+0x64` | `PTRMXHCYC` | Horizontal thinning cycle |
| `+0x68` / `+0x70` | `PTRMXVEN` / `PTRMXHEN` | 64-bit thinning bitmasks |
| `+0x78` | `P2MMIR` | Horizontal mirror |

### `PWCH` (`SEN.PWCH[0..7]`, `SRO[0..2].PWCH[0..1]`, `B2B[0..2].PWCH[0..1]`)
Verified in `0x11DAA4EF0..0x11DAA50E0` and `dump_SEN_PWCH0` (`0x11D92A400`):

| Offset | Register | Notes |
|---|---|---|
| `+0x00` | `PWCHTRG` | Trigger (`1` = running, `2` = stop) |
| `+0x04` | `PWCHPAEN` | Clock / PA enable |
| `+0x08` | `PWS` | Mode (`PWMD`) |
| `+0x0C` | `PWAXCTL` | AXI burst / cache attributes |
| `+0x10` | `PWCHCTL` | Channel control |
| `+0x14` | `PWCHSCCTL` | Ring / circular line control |
| `+0x18` | `PWCHABCTL` | Bank ring (`[0]` en, `[5:4]` bank count `0..3` → `1..4` banks) |
| `+0x1C` | `PWCHINTENB` | Interrupt enable (`bit 0` = `PWF`, `bit 4` = `PWEF`, `bit 8` = `PWXF`) |
| `+0x20` | `_PWCHINTFLG` | Interrupt status flags (write-1-to-clear!) |
| `+0x24` | `PWCHBRESP` | AXI write response status |
| `+0x40..+0x58` | `PWSAA[0..3]` | 4 × 64-bit Bank A DDR addresses |
| `+0x60..+0x78` | `PWSAB[0..3]` | 4 × 64-bit Bank B DDR addresses |
| `+0x80` | `PWLSIZE` | Line stride in bytes |
| `+0x84` | `PWDW` | 2-bit data width |
| `+0x88` | `PWBANKMONI` | Active / completed bank monitor |

### `SENTOP` (`0x16000000`) & `SROTOP` (`0x16100000 + u*0x8000`)
- **`SENTOP` (`dump_SEN_SENTOP`):**
  - `+0x00` `SR`, `+0x08` `CLKSTP` (64b), `+0x10` `MACROEN1` (64b), `+0x18` `MACROEN2` (64b)
  - `+0x20/+0x28/+0x30` `SENTOPCTL1[0..2]` (3 × 64b), `+0x40` `SENTOPCTL2` (64b)
  - `+0x1DC` `CHOUTCTL`, `+0x228` `SENTOPCTL3` (64b), `+0x230` `SENTOPCTL1P` (64b), `+0x238` `SENTOPCTL2P` (64b)
- **`SROTOP` (`dump_SRO_SROTOP` & `IM_PRO_SROTOP_Ctrl` at `0x11DAACDC0`):**
  - `+0x00` `SR`, `+0x04` `CLKSTP`
  - `+0x10` `SROTOPCTL1` (64b): `[0]` input sel, `[4]` mode, `[13:12]` mux A, `[21:20]` mux B, `[24]` P2M0 tap, `[28]` P2M1 tap, `[32]` downstream output
  - `+0x18` `SROTOPCTL2` (`[1:0]`, `[9:8]`), `+0x1C` `SRODWCTL`, `+0x50` `CHOUTCTL`, `+0x60` `SROTOPCTL3`, `+0xA0` `CHOUTSTOP`, `+0xA4` `CHOUTMONI`

---

## 3. Live Camera Probe Results (`2026-12-06`, Gate G1 & Gate G3 Baseline)

From on-camera `\DATA\RAWPROBE.TXT` (Movie live view, `drv=0x05` `2020×1352` 2K Open Gate) and `\DATA\SDBENCH.TXT` (V30 SD card):

- **Live Bayer DMA confirmed active in Movie live view on `B2B0_P2M0/1` → `B2B0_PWCH0/1` (`trg=0x3, paen=1`):**
  - `B2B0_P2M0` (`0x16202500`) & `B2B0_P2M1` (`0x16202600`): `size=2008×672` each (`2008×1344` interleaved even/odd rows), `crop=(0,16)`, `P2MCTL=0x300`, `P2MOFS=0x200`.
  - `B2B0_PWCH0` (`sa0=0x00FC00000`) & `B2B0_PWCH1` (`sa0=0x00FC01200`, `+4608 B`): `PWAXCTL=0x203`, `PWCHCTL=0x101`, `PWCHSCCTL=0x00630001` (100-line-pair circular ring in 1 MiB on-chip SRAM), `PWLSIZE=9216`, `PWDW=1`.
  - `B2R_PIPE0` (`0x16220A90 = 0x00FC00000`) reads directly out of that SRAM circular ring (`.bss` shadow `0x117D18BC0` confirms `2008×1344`, `4608 B/row`).
- **Idle parallel tap channels ready with clocks ON:**
  - `SRO0_TOP` (`0x16100000`) has `clkstp=0`, `ctl1=0x100010`, `ctl2=0x300`, `ctl3=1` while **`SRO0_P2M0/1` & `SRO0_PWCH0/1` are idle** (`trg=0x2, paen=0`).
  - `SEN_P2M0..3` & `SEN_PWCH0..3` are also idle and retain Panasonic's last full-res still setup (`3008×2012` + `3016×2012`, `P2MCTL=0x300`, `P2MOFS=0x800`).
- **Gate G3 Baseline (V30 card, 64 KiB `dfs_write` chunks):** `17.6 MB/s` (`32 MiB` in `1,898 ms`, `47–89 ms/MiB`). Upgraded `SDBENCH` to sweep **`64 KiB` / `256 KiB` / `1 MiB` / `4 MiB`** direct `dfs_write()` chunks (`kern_broker_file_write_fd_chunk`).
- **Gate G2 PASSED (`2026-12-06`, First Live Direct Internal Bayer RAW Frame from Movie Pipeline!):**
  - Captured on first attempt via idle **`SRO0_P2M0/1 → SRO0_PWCH0/1`** parallel tap (`B2B0`/`SRO0_TOP`/`SENTOP` completely untouched; zero live-view disruption; registers cleanly restored).
  - Frame telemetry (`\DATA\RAWTEST.TXT`): `SOURCE=SRO0`, `GEOM=2984x1992` (3K Open Gate), `ROW_STRIDE=6656`, `PAIR_LSIZE=13312`, `FRAME_BYTES=13,258,752`, `NON_SENTINEL=11,866,282` (`iflg0=0x1, iflg1=0x1, bresp0=0, bresp1=0`, elapsed **`41 ms`**).
  - Pixel format verified: **16-bit LE linear Bayer** (`P2MCTL=0x300`, `P2MOFS=0x200` → black level `512`, range `413..63,853`), CFA phase **`RGGB`** confirmed visually on unpacked DNG 1.4 (`rawtest_3k_og.dng`, `rawtest_preview_rggb.png` — sharp full-color frame with zero tearing or banding).
- **Gate G3 Multi-Chunk DFS Sweep PASSED (`2026-12-06`, V30 SD card, 16 MiB/pass):**
  - `64 KiB` chunks: **`15.5 MB/s`** (`50..90 ms/MiB`)
  - `256 KiB` chunks: **`23.8 MB/s`** (`33..66 ms/MiB`)
  - `1 MiB` chunks: **`25.6 MB/s`** (`26..62 ms/MiB`)
  - **`4 MiB` chunks: `39.6 MB/s`** (`99..110 ms / 4 MiB`, **2.55× faster**, zero stalls — exceeds V30 rating!)
  - Confirms `dfs_write` accepts 4 MiB buffers directly with massive throughput gains.

---

## 4. Direct RAW Video Recorder (`S5RV` v1, V30-Ready, Offline-Verified on Real `RAWTEST.BIN`)

Implemented in `s5ii_os/include/lantern_raw.h`, `s5ii_os/kernel/kern_raw_codec.c`, `s5ii_os/kernel/kern_raw_rec.c`, `s5ii_os/kernel/kern_broker.c` (async 4 MiB OSAL write), `s5ii_os/modules/mod_workbench.c` (`4:RAW LAB`), and `s5ii_os/tools/raw_lab.py` (`unpack-clip`).

- **Expanded DMA Capture Ring (`lantern_mem.h`):** `LANTERN_FRAME_POOL` expanded from `36 MiB` → **`76 MiB`** (`0x1C8D60000..0x1CD960000`, strictly inside proven idle video ring `0x1C27E0000..0x1CDBE0000`, verified by `_Static_assert` + `verify_layout.py`).
  - Partitioned dynamically: `2 × 4 MiB` async ping-pong SD write staging buffers + single-frame encode scratch + `56–64 MiB` contiguous DMA Bayer banks.
- **Pure-Integer ARM64 Codecs (`0` FP/NEON, `0` LSE, `-mstrict-align` safe, C==Python bit-exact verified on real S5 II `RAWTEST.BIN`):**

| Raster (real `RAWTEST.BIN` pixels) | Codec | Frame Size | @ 24p | PSNR vs 12-bit | V30 (`39.6 MB/s`) |
|---|---|---:|---:|---:|---|
| **2K Open Gate (`2008×1344`)** | `LOG8_DPCM` (12→8b PWL) | `1.37 MB` | **`32.9 MB/s`** | `71.2 dB` | **YES (20% headroom)** |
| **2K Open Gate (`2008×1344`)** | `LOG9_DPCM` (1:1 shadows) | `1.68 MB` | `40.4 MB/s` | `76.8 dB` | Tight / 16:9 fits (`33.6 MB/s`) |
| **2K Open Gate (`2008×1344`)** | `LOSSLESS12` (bit-exact) | `2.01 MB` | `48.3 MB/s` | `∞ dB` | Burst / V60 |
| **2K 2.39:1 Scope (`2008×840`)** | `LOSSLESS12` (bit-exact) | `1.27 MB` | **`30.4 MB/s`** | `∞ dB` | **YES (30% headroom)** |
| **2K 2.39:1 Scope (`2008×840`)** | `LOG9_DPCM` (1:1 shadows) | `1.05 MB` | **`25.3 MB/s`** | `76.6 dB` | **YES (56% headroom)** |
| **2K 2.39:1 Scope (`2008×840`)** | `LOG8_DPCM` (12→8b PWL) | `0.86 MB` | **`20.6 MB/s`** | `70.9 dB` | **YES (92% headroom)** |
| **3K Open Gate (`2984×1992`)** | `LOG8_DPCM` / `LOSSLESS12` | `3.01 / 4.35 MB` | `72.2 / 104.4 MB/s` | `69.8 / ∞ dB` | **BURST mode (DDR ring)** |

- **Hardware Packing Probe (`RAWFMT.TXT`) — ALL 4/4 PASSED ON REAL S5 II SILICON (`2026-12-06`):**
  - `CAND 0 16B_BASE` (`P2MCTL=0x300, PBSFT=0, PWDW=1`): `6016 B/row`, `11.98 MB`, `bresp=0`, `29 ms`.
  - `CAND 1 12P_S4_DW1` (`P2MCTL=0x200, PBSFT=4, PWDW=1`): `4480 B/row`, `8.92 MB`, `bresp=0`, `61 ms`.
  - **`CAND 2 12P_S4_DW0` (`P2MCTL=0x200, PBSFT=4, PWDW=0`): `4480 B/row`, `8.92 MB`, `bresp=0`, `39 ms` — PROVEN standard LE 12-bit packed (`byte0=p0[7:0], byte1=p0[11:8]|(p1[3:0]<<4), byte2=p1[11:4]`)!** Unpacked `\DATA\RAW12P.BIN` verified clean full-color 12-bit Bayer frame with zero artifacts. Integrated as `S5RV_CODEC_HW12P` (0 ms CPU packing, 7× 3K OG or 15× 2K OG frames in DDR burst).
  - `CAND 3 8B_S8_DW0` (`P2MCTL=0x000, PBSFT=8, PWDW=0`): `3008 B/row`, `5.99 MB`, `bresp=0`, `35 ms`.
- **First Real Multi-Frame Direct Internal Bayer RAW Clips (`2026-12-06`, V30 SD card, `2984×1992` 3K Open Gate):**
  - **`RAW001.BIN` (`BURST`, `LOG8_DPCM`):** **5 consecutive 3K OG frames at exact `24.10 FPS`** (`dts = [40, 42, 42, 42] ms`), `DROPPED=0`, `15.75 MB`, `SD_WAIT_MS=89 ms`, `footer=OK`. Unpacked frames show clean motion, natural grain, zero banding/tearing.
  - **`RAW000.BIN` (`STREAM`, `LOG8_DPCM`):** **13 continuous 3K OG frames**, `41.23 MB`, `DROPPED=0`, `SD_WAIT_MS=95 ms` (SD card had huge headroom!), `footer=OK`, `AVG_ENCODE_US=159,732 µs` (scalar CPU encoder was the bottleneck at 5.94 MP).
  - **Follow-up optimizations:** Added `S5RV_CODEC_LOG8_RAW` (zero-DPCM PWL LUT-only, ~5–8 ms CPU at 2K / ~15 ms at 3K), `S5RV_CODEC_HW12P` (0 ms CPU hardware 12-bit packed), and ~2–2.5× faster `encode_block16` (hoisted bounds, prefetch, local register bitstream accumulator, specialized `z==16` loop).
- **Two Capture Modes + User-Friendly SD Speed Test in `Workbench -> 4:RAW LAB`:**
  1. **`STREAM` (Default):** Ping-pong `SRO0` DMA banks (`< 5 µs` re-arm on `PWF`) + pure-integer ARM64 encoding on Core A + non-blocking async `4 MiB` `dfs_write()` on OSAL Broker Core B → `\DATA\RAWnnn.BIN` + `\DATA\RAWnnn.TXT` until `SET`/`DISP`.
  2. **`BURST`:** Captures consecutive frames at max native FPS into the `56–64 MiB` DDR ring with zero SD/CPU overhead during capture, immediately restores `SRO0`, then encodes & flushes to `\DATA\RAWnnn.BIN` in `4 MiB` chunks.
  3. **Live On-Camera SD Speed Verdict Screen:** 4-pass (`64K`/`256K`/`1M`/`4M`) live progress bars followed by a plain-English card grade (`EXCELLENT V90+` / `GREAT V60+` / `GOOD V30 READY` / `FAIR BASIC` / `TOO SLOW`) and `[OK] / [BURST]` mode readiness checklist.
- **DaVinci Resolve-Ready CinemaDNG 1.4 Export (Python CLI + Native C++ Lightbulb Studio):**
  - Both `s5ii_os/tools/raw_lab.py unpack-clip` and **Lightbulb Studio (`studio/src/core/raw_dng.cpp`, SD Card tab)** decode all 7 codecs (`0..6`) and export full 34-tag Adobe CinemaDNG 1.1 / DNG 1.4 sequences (`<STEM>_000000.dng` ... + `manifest.json`) with `Make="Panasonic"`, `Model="DC-S5M2"`, `UniqueCameraModel="Panasonic DC-S5M2"`, dual-illuminant `ColorMatrix1/2` (StdA + D65), `ActiveArea`, `BlackLevelRepeatDim`, `CFALayout`, and **`FrameRate` tag `51044`** (snapped to cinema rates like `24/1` / `24000/1001`) so folders drag-and-drop directly into DaVinci Resolve as a single RAW video clip.
  - Lightbulb Studio's SD Card tab also reads `\DATA\SDBENCH.TXT` and renders a visual **SD Card Speed Test (RAW Video Readiness)** card with color-coded card grade, stall check, chunk speed bars, and per-mode compatibility badges.

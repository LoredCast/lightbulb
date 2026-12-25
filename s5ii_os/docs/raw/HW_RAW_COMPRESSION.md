# Hardware RAW compression and 10-bit packing on the S5 II (FW 3.7)

## Choosing a compression preset (December 25, 2026)

In **Direct RAW Video → SET**, choose **Stream**, the binned tap for internal SD or the 1×1 tap for SSD, then **Codec → HW RCM 12-Bit**. Use **Compression** to choose quality. Enable **Show experimental** for the four lossy presets. The separate 6K→3K oversampling path uses S5RAW2.

Lossless preserves the packed 12-bit input. Fine, Balanced, Compact and Economy use progressively coarser quantization before prediction. Their base-ISO curves begin with one-code steps up to the first knot at 128, 80, 48 and 48 respectively. Their coarsest highlight steps are 32, 32, 64 and 128 codes. Economy carries the greatest banding risk. When the selected noise model reaches ISO 2000, the curves start at two-code steps. The camera ISO and a manually selected model can differ. The sidecar records both. Use Auto unless testing a particular model.

V2 uses profiles 16–19 for live input and 20–23 for two stripes. The high-ISO equivalents are 24–27 and 28–31. The first three presets use GM9 and Economy uses GM-Tight. Studio also reads the earlier profile IDs. Rates vary with scene detail and noise.

### Offline rate and quality checks

For binned 3K, the Run 48 sensor frame gives the following 24p **payload estimates** in MB/s. These exclude audio, padding, card stalls and scheduling. Use the same diagnostic pair with `studio/build/release/rcm_lab --full RCMLIVE1.TXT RCMFULL1.BIN /tmp/rcm` to check the original bit count and re-encode each preset.

| Preset | 2976×1984 | 2976×1244 |
| --- | ---: | ---: |
| Lossless | 64.5 | 37.8 |
| Fine | 56.7 | 34.4 |
| Balanced | 55.1 | 33.6 |
| Compact | 52.4 | 31.9 |
| Economy | 42.5 | 25.7 |

For internal recording, check the card benchmark with room for stalls. Start with Economy on V60 or Balanced on V90, then test detailed scenes at high ISO. Full 1×1 uses SSD.

The verified two-stripe layout rounds the 16-bit input before prediction. Studio now reconstructs each code at the midpoint of the sensor values that actually map to it, including curve knots and clipped ends, preserving zero. The previous inverse added half a step and synthetic noise. The table compares RMS error in 12-bit codes on one lossless 5952×3968 frame from RAW419, using the same rounded forward transform and the same encoded samples for both decoders. Rate estimates use the two-stripe predictor with the split at 2992. This measures sample accuracy on a single scene. It does not establish a universal optimum.

| Base ISO | Bits per pixel | Previous RMS | Updated RMS |
| --- | ---: | ---: | ---: |
| Fine | 4.085 | 1.473 | 0.702 |
| Balanced | 3.848 | 1.770 | 1.014 |
| Compact | 3.382 | 3.939 | 1.900 |
| Economy | 2.861 | 7.297 | 3.852 |

### RAW429 and the next camera test

RAW429 stopped after 66 complete 6K open-gate Balanced frames. The right stripe returned 601 bits for 2960×3968 pixels despite both readers and the completion interrupt finishing. GM9 requires at least two bits per pixel. No SSD error or preceding dropped frame was logged. The cause of the impossible bit count is unknown. All 66 saved frames decoded in Studio.

Streaming now retries one invalid stripe from the same source bank after clean teardown and an idle check. A timeout, bus error, guard failure or second invalid result stops the take. An extra encode can exceed the frame interval. No partial frame should reach the SSD. The two-stripe startup comparison requires a rounded transfer matching Studio.

Repeat with 5952×3968, Balanced, 24p, ISO 1600, sustained motion and fine detail. Check `RCM_STRIPE_RETRIES`, `RCM_FAILED`, `DROPPED` and the final frame. Also check a flat dark scene, gradients and the stripe seam against Lossless. The live path checks the first 128 samples for valid codes. Confirm its rounding separately.

Studio repairs isolated hot and dead samples after decompression, with a higher threshold on the binned tap. The optional **Anti-alias → Low-pass** applies a separable [1, 6, 1]/8 filter to each Bayer colour independently after correction. Use paused preview or export other than 8-bit LOG. It softens fine detail and cannot reverse aliasing at capture. Neither operation alters the recording or lowers camera write rates.

## Earlier hardware investigation

December 20, 2026. **Both memory routes now produce bit-exact 12-bit tiles on the camera.** The experimental recorder uses SRO1 to encode a pair of full-height CinemaScope stripes. Full-frame fidelity, data rate and sustained 24p still need a camera run. See [Run 50](#run-50-camera-test-plan).

The goal is to reduce SSD traffic without moving compression onto the RTOS cores. The software Log10 path achieved 8 fps at full 6K on RAW344. RCM could offload entropy coding if the hardware can take the live stream, sustain the required pixel rate and coexist with live view.

## 1. RCM: the stills RAW encoder (best candidate)

**What it is.** `IO_PRO.STAT.RCM`, an encoder and decoder in the stills pipe (STAT). Driver: `iefw_isp_common_rcm.c` and `iefw_isp_front_rcm_worker_task.c`. Functions: `IM_STAT_RCM_Control_RcmMode`, `_Clock`, `_ClearIrq`, `_Get_Status`, callbacks `Isp_common_RcmEncEnd` and `Isp_common_RcmDecEnd`. Memory pool `eSMU_ATR_RAW_RCM`, buffer shrink `sfw_FrontStillIsp_ShrinkRcmBufferSize`. The stills driver runs one encoder over successive stripes and places later stripes using the earlier stripes' compressed sizes.

**Register map.** MMIO base `0x1728_4400`, from the register dump at `0x1_1D9E_F028`, which reads 67 consecutive words in the order of the name table at `0x1_1EC5_3D98`:

| Offset | Register | Offset | Register |
|---|---|---|---|
| `+0x00` | `RCM_ON` | `+0x60..+0xA0` | `HUFF_0..16` |
| `+0x04` | `RCM_MODE` | `+0xA4` | `HUFF_CLIP` |
| `+0x08` | `DEC_START` | `+0xA8 / +0xAC` | `HSTART` / `HSIZE` |
| `+0x0C` | `SOFTRESET` | `+0xB0 / +0xB4` | `VSTART` / `VSIZE` |
| `+0x10` | `ABORT` | `+0xB8` | `DEC_FMT8BIT` |
| `+0x14` | `STATUS` | `+0xBC / +0xC0` | `START_WADDR` low / high |
| `+0x18` | `IN_SFT` | `+0xC4 / +0xC8` | `LINE_OFFSET` low / high |
| `+0x1C` | `OFFSET` | `+0xCC / +0xD0` | `START_RADDR` low / high |
| `+0x20..+0x30` | `GM_1..5` (curve knots) | `+0xD4` | `ENC_TOTAL_SIZE` |
| `+0x34..+0x48` | `GM_SLOPE_0..5` | `+0xD8` | `DEC_TOTAL_SIZE` |
| `+0x4C` | `GM_CLIP` | `+0xDC..+0xF0` | AXI errors, IRQ status / raw / clear / enable |
| `+0x50..+0x5C` | `INIT_VAL_0..3` | `+0xF4..+0x108` | clock configs (AXI, RCM, ENC, DEC), SRAM sleep / CE |

**It produces the camera's RW2 compression.** The RW2 files on the card are Panasonic RAW "v8" (tag `0x2d = 8`), which LibRaw decodes. The v8 parameter tags match RCM's registers one to one:

| RW2 tag | Value in PS529367.RW2 | RCM register |
|---|---|---|
| `0x39` | 6 entries, all 65536 (1 in Q16.16) | `GM_SLOPE_0..5`: linear, lossless |
| `0x3A` | 6 entries, all 0 | `GM_1..5` |
| `0x3B` | 65535 | `GM_CLIP` |
| `0x3C..0x3F` | 0, 0, 0, 0 | `INIT_VAL_0..3` (predictor start per CFA colour) |
| `0x40` | 17 entries | `HUFF_0..16` |
| `0x42` | 2 | two stripes, encoded one after the other |
| `0x46` | 96,580,706 and 90,172,415 | `ENC_TOTAL_SIZE` per stripe, in bits (23.3 MB in total) |
| `0x47 / 0x48` | 3120 + 2888 wide, 4008 high | `HSIZE` / `VSIZE` per stripe |

**Size.** 24 MP stills, 14-bit: 23.1 to 24.1 MB of RAW data, so 7.7 to 8.0 bits per pixel, about 1.8:1, varying with the scene. The 96 MP High Resolution stills are 91.4 to 91.7 MB, so 7.6 bits per pixel.

### Bitstream and reproduction

From the `studio` directory with a desktop build configured with `LB_BUILD_TESTS=ON`, run the optional read-only lab tool.

```sh
cmake --build build/release --target rcm_lab
build/release/rcm_lab PS529367.RW2 RAW345.BIN
build/release/rcm_lab --trace RCMTRACE.TXT PS529367.RW2
```

The last command needs the matching photo and trace. The tool supports the observed linear two-stripe still variant and complete HW12P clips. It validates the RW2 curve, initial values, prefix table and zero dropped bits (tag `0x41`). The 14-to-12 simulation on stills discards the low two input bits before modeling. The video tests preserve all 12 bits of the original tap.

* Each stripe begins with four independent zero predictors. Process row pairs left to right, top then bottom at each column. Within a row predict from two columns left. For the first two columns predict from the same column two rows up, or zero at the top. Ignore the other stripe.
* Category `n = bit_width(abs(sample - predictor))`. Emit the category prefix, then n bits of the difference. For negative differences add `(1 << n) - 1` first. Codes are MSB first, with the earliest bit in bit 0 of each byte.
* Each observed stripe encodes **four extra zero rows** beyond tag `0x48`. Count these in the bitstream and exclude them from the image. Compare exactly the reported bits, excluding byte padding. An independent decode with installed LibRaw 0.22.3 matched both full-resolution stripe sample CRC32s for PS529367, `f65c212a` and `abbb3ed0` (little-endian uint16).
* Decoding and re-encoding both stripes of PS529361, PS529363, PS529365 and PS529367 reproduced **all eight compressed streams bit for bit**. The first frame of each video below round-tripped every visible sample using both candidate tables. The lab counts exact category frequencies on every frame.

### Rate model on recorded 12-bit samples

Decimal MB/s at a hypothetical 24 fps. HW12P uses actual payload lengths including native sensor padding. The model splits the visible mosaic near its midpoint on a 16-pixel boundary, includes four extra rows per stripe and rounds each stripe to 32 bytes. Audio, headers, storage stalls and any additional routing margins are excluded. Peak is the largest single frame times 24. Scene content and noise can change these numbers substantially.

| Clip | Image | Frames | HW12P | Stock table | Video12 | Bounded12 | Bounded12 peak |
|---|---|---:|---:|---:|---:|---:|---:|
| RAW345 | 5952×3968 | 73 | 877.8 | 538.1 | 276.3 | 288.0 | 288.2 |
| RAW347 | 5952×3348 | 112 | 740.6 | 454.3 | 231.5 | 241.3 | 245.8 |
| RAW330 | 5952×2496 | 166 | 552.2 | 335.8 | 157.8 | 163.1 | 171.5 |
| RAW329 | 5120×2144 | 75 | 395.2 | 248.5 | 117.3 | 121.3 | 127.3 |
| RAW309 | 4096×2160 | 71 | 318.5 | 200.5 | 96.4 | 100.2 | 105.6 |

The fixed tables in `studio/src/core/rcm_v8.h` require no per-frame training. Video12 favors small differences and can expand to 23 bits per pixel. **Bounded12 is the first hardware candidate** because even a difference of ±4095 fits in 16 bits including the prefix. This bound requires a verified 12-bit input and linear predictor behavior. Both custom tables still need hardware verification. No encoder output-limit register has been identified.

Two worst-case 5952×2496 destinations including extra rows need 56.76 MiB with Bounded12 or 81.60 MiB with Video12. The current frame pool is 71 MiB. Only the former fits with room for guards, staging and audio assuming direct input. Keeping the current separate sensor DMA banks would change that calculation. Open gate needs 90.18 MiB for two bounded destinations. Investigate recycling one stripe at a time after the SSD releases it, with a hard stop when no destination is free. Never size DMA buffers from typical compression ratios.

### Firmware evidence and unknowns

* The front-end path near `0x11D7A5654` checks context pointers at +0x318 and +0x320, the config enable byte at +0xc00 and source value 7 at +0xc08. The setup worker starts at `0x11D6F1F50`. The two front contexts are at `0x117CD48F8 + slot * 0xa18` per `0x11D7F2130`.
* Mode argument 1 to `0x11DADA9D0` means encode (ON=1, MODE=0), argument 2 means decode (MODE=1). `0x11DADAB50` uses DEC_START for decoding. Encode setup at `0x11DADABA0` supplies an input shift of 0–8 and a 32-byte-aligned 36-bit output address. It supplies no source address. The observed START_RADDR path is for decoding. A possible replay route through B2B remains unverified. Setup at `0x11D6F2214..0x11D6F229C` enables B2B FLR1 via `0x11DA61D20`.
* `0x11D71DF08` calls CE_STAT_TOP_Ctrl with selector 1 in the observed path. The setter near `0x11DAB2290` packs rcm_in_sel into bit 28 of STATTOPCTL2 at `0x16020058`. The getter reads it at `0x11DAB2364`. The mapping of 0 and 1 to sensor or replay inputs remains unknown.
* The stock profile at `0x11E8A6E88` has offset 0x800, GM_CLIP 0xffff, zero initial values and HUFF_CLIP 0x3fff. Codes from +0x26 match the RW2 table. `0x11DADAE60` packs each register as code in the low 16 bits, length in bits 16–23 and omitted bits in bits 24–31.
* `0x11D6F2050..0x11D6F214C` computes stripe boundaries at 16-pixel alignment for >8-bit samples and sets height + 4. `0x11D6F22E4..0x11D6F232C` rounds the preceding byte count up to 32 bytes for the next destination. The completion path at `0x11D7822D4` checks format +0x190 for raw_compress=3. `0x11D782EEC..0x11D782F54` records addresses and bit counts in the result pointed to by context +0x3a0 at offsets +0x198 and +0x298.
* At 24p including extra lines, CinemaScope needs 357.1 MP/s, 16:9 needs 478.8 MP/s, and open gate needs 567.4 MP/s. Total time for both stripes, setup and handoff must fit the 41.67 ms frame period with margin. The trace cannot benchmark sustained throughput.

## 2. Candidate 10-bit packing in P2M

`P2MCTL` fields (`research/DIRECT_RAW_SRO_SEN_MAP.md`): `[0]` dknen, `[5:4]` bit depth, `[10:8]` packing. Proven so far: packing 3 = 16-bit, 2 = 12-bit packed (`HW12P`), 0 = 8-bit (`RAWFMT.TXT`). Packing 1 is very likely 10-bit packed, with `PBSFT = 6`.

The SoC's format list names the 10-bit layouts it uses elsewhere: `RAW_10BIT_PACK_10_10_1` (dense), `RAW_10BIT_PACK_12_10_1_LSB/MSB` (10 bits in 12) and `RAW_10BIT_PACK_32_10_3` (3 pixels in 32 bits), each also with 128-byte alignment (`_A128`). The SDK logs `10bit Pack and 8bit pix alignment(1536pix)`, so widths may need to be multiples of 1536 or 768 pixels.

Rates at 24p: 5K about 330 MB/s, 6K CinemaScope about 445 MB/s, 6K open gate about 710 MB/s. On its own, 10-bit linear gives up two bits of shadow precision. With the P2M knee (`PKNECTL`) as a curve, those bits would come from the highlights instead. The knee is untested.

## 3. IM_COMP: the bus compressor (last resort)

`IM_COMP_*` with categories `COMP_BAYER`, `DECOMP_BAYER`, `COMP_YUV_*` and `DECOMP_YUV_*` compresses data on its way through the address converter (`iefw:[addrconv]`, `Sys_Addr_PVA_Initialize`). The PVA mode needs a lossy ratio (`E_SYS_COMP_LOSSY_RATIO_NONE cannot be set`), so it is a fixed-ratio lossy format for memory bandwidth. Its format is undocumented, so Studio could not decode it without the camera. This leaves RCM as the preferred candidate for lossless capture.

## 4. First on-camera observation, December 19

The card contained two new single-shot photos, PS529376 and PS529377. Both passed exact decode and re-encode on both stripes. Their split moved from the earlier 3120 + 2888 to **3168 + 2840**. Derive geometry from each result.

| Photo | Stripe 0 bits | Stripe 1 bits | Observed file offset difference |
|---|---:|---:|---:|
| PS529376 | 103,748,661 | 91,448,061 | 12,968,608 B |
| PS529377 | 103,703,374 | 91,423,087 | 12,962,944 B |

Both offsets match the 32-byte rounding model. The log shows two saves to the same trace file. The surviving v1 trace recorded 943 polls, 10 changes, no unstable reads and no overflow. STATTOPCTL2 stayed at `0x12e0222e` (selector 1), including before the shot. Live slot 0 changed source 6 → 0 → 6 over 132 ms. Neither live slot showed a compressed result. This cannot identify the input route or give an encode time.

### What the v2 observer adds

The completion handler at `0x11D782290` reads a descriptor through `0x117B79700`, published at `0x11D795ABC`. Only kind zero selects between the two live slots. For other kinds `0x11D78291C` loads a context pointer at descriptor +8. The observer compares that pointer to a fixed list and samples the list independently of the notification.

| Trace slots | First context | Firmware base literal |
|---|---|---|
| 0, 1 | `0x117CD48F8` | `0x11D7F2160` |
| 2 | `0x117CCF0E8` | `0x11D7AC2D0` |
| 3 | `0x117CCFB18` | `0x11D7B0FF0` |
| 4, 5 | `0x117CD0550` | `0x11D7C67C8` |
| 6, 7 | `0x117CD1998` | `0x11D7E3190` |

Paired contexts have stride 0xa18. The trace now reads the completed width from result +0x218 + 8×stripe and the size from +0x298 + 4×stripe even if the format pointer is already clear. The `owner` field is one plus the slot number, 0 when unavailable and 9 for an unknown or changing descriptor. It can describe an earlier completion. `pointers` records valid config, format and result references in bits 0, 1 and 2. `irq_enable` is bit 15 of `0x16020068`, set at `0x11D6F219C` and cleared at `0x11D795A74`. It is only an enable bit.

The original host regression used PS529377 as a synthetic slot 6 completion. The next camera run confirmed that slot independently.

## 5. Confirmed stock encoder completion on PS529378

The [v2 hardware trace](RCMTRACE_PS529378.txt) contains 1,942 polls and 25 changes with no skipped reads or overflow. Its longest hidden polling gap was 7 ms. The two compressed stripes reproduced the RW2 payload bit for bit. Their CRC32s over little-endian 16-bit decoded samples, excluding guard lines, were `9595900e` and `ce822b4d`. The two bit counts and the 12,700,544 byte spacing independently match the camera's result record and the file.

| Elapsed from arm | Slot 6 observation |
|---:|---|
| 3,844 ms | Source 7 enabled, output depth code 3 (14 bits), compression 3 |
| 3,846 ms | IRQ enabled, output widths 3168 + 2840, horizontal input trims 0 + 206 |
| 3,864 ms | First stripe complete at 101,604,229 bits, second stripe selected, owner 7 |
| 3,882 ms | Second stripe complete at 90,902,019 bits, done set, IRQ disabled |

The observed 18 + 18 ms intervals cover one 6008 × 4008 still. They exclude earlier preparation, show polling uncertainty and do not measure simultaneous sensor, encoder and SSD operation. The selector stayed at 1 in live view and during the shot. It cannot alone identify the source. The direct video tap has different boundaries. Do not copy the 206-pixel trim into a movie preset.

At `0x11D6F2358`, depth code 2 selects 12-bit output. The stock worker derives input depth from `0x1178B37DC` (zero selects 16, otherwise 14), then uses the input minus output depth for IN_SFT. Hardware testing must verify the tap's effective alignment to preserve all 12 bits. For this still the simulated bounded codebook used 4.317 bits per pixel after truncating 14 to 12 bits. This is a desktop simulation.

### Input trace v3

The worker at `0x11D6F1FC8` loads a plan from context +0x920. Bytes +0x138 and +0x139 select the count and index. Halfwords at +0xa8, +0xaa and +0xac give width, height and horizontal origin with 16-byte stride. For the second stripe the worker subtracts that origin from the first output width, then subtracts the resulting trim from the second input width. For this shot that predicts origin 2962 and width 3046. Verify these against the next trace.

The observer adds up to three short snapshots per stripe when the slot, source, IRQ, format, tile and progress checks agree. It records nonzero trigger fields on memory readers (PRCH) and unpackers (M2P). The driver maps the following registers at 0x100-byte channel spacing, with 0x8000-byte unit spacing for SRO and B2B.

| Bank | PRCH base | M2P base | Firmware sites |
|---|---|---|---|
| SEN | `0x1600F500` | `0x1600F200` | `0x11DAAC6C0`, `0x11DAAC570` |
| STAT | `0x16027300` | `0x16027100` | `0x11D9EBFE8`, `0x11D9EB8E8` |
| SRO | `0x16104800` | `0x16104000` | `0x11DAB0370`, `0x11DAACAA0` |
| B2B | `0x16203600` | `0x16202F00` | `0x11DA993B0`, `0x11DA99160` |

`INPUT` reports the tile and selected input depth. Each `CHANNEL` row contains stripe, register base (hex), trigger, control (hex), pitch or M2PBSFT (hex), PRVSIZE, PRHSIZE and the signed change in the first bank address. Zero change also represents unavailable comparisons. PRCH and M2P numbering is independent. The snapshot does not follow buffer addresses. Polls of zero mean the input checks did not pass in time. An unrelated reader may also be active. Seek a matching height and changes in origin or width between stripes before attributing a reader to RCM.

The updated host test pairs PS529378's real output sizes with a **synthetic** input plan and B2B reader. The actual input path remains to be measured.

## 6. PS529379 and the input probe correction

The [v3 trace](RCMTRACE_PS529379.txt) recorded 1,797 polls and 24 changes with no skipped reads or overflow. The longest gap between polls was 7 ms. Slot 6 again reported a 3168 + 2840 split and trims of 0 and 206. Both stripes re-encoded exactly and the RW2 confirmed the 12,777,024 byte spacing. The decoded sample CRC32s were `557e729e` and `707247b6`.

| Elapsed from arm | Slot 6 observation |
|---|---|
| 4,258 ms | Source 7, depth code 3, compression 3 |
| 4,260 ms | Stripe 0 active with IRQ enabled |
| 4,278 ms | 102,216,029 bits returned, stripe 1 active |
| 4,294 ms | 90,839,277 more bits returned, done set and IRQ disabled |

The observed 18 + 16 ms interval is a second example of a still completing in under 41.67 ms. The two measurements do not establish sustainable video throughput. The bounded 12-bit desktop simulation used 4.466 bits per pixel on this scene.

Both `INPUT` rows had **zero polls**. The output rows show that both active windows satisfied the slot checks. V3 skipped all reader observations if it could not validate the input plan or if the plan cursor differed from the current output stripe. It did not record which check failed.

### V4 firmware evidence and test interpretation

* The lookup at `0x11D4DFD80` indexes 0x2d0-byte entries starting at `0x11786FB38` through index 0x140. The context setup stores the current entry at +0x920 at `0x11D79C6A8`. V4 only reads plans aligned to this table after checking the firmware literals.
* The B2B reader start path uses the same table and selects its unit at +8. It starts PRCH and M2P channels 2/3 around `0x11D416C9C` and 0/1 around `0x11D416E40`. It can then rewrite +0x139 from the unit index, advance it modulo the stripe count, or step by two at `0x11D416F30`, `0x11D4170F0` and `0x11D417100`. The output stripe comes from the context at +0x0c. A cursor mismatch is plausible but unconfirmed on the camera.
* V4 uses the output stripe to select the tile. It samples the fixed reader registers independently of plan validity only during a verified active slot 6 two-stripe encode. On the third pass it also retains configured idle channels 0–3 for a recognized B2B unit. A zero trigger denotes idle settings, excluded from active reader matching. No data buffer addresses are followed or exported.
* Each `PLAN` row records the entry ID, type, unit, mode, tile count, observed cursor and a hexadecimal issues mask. Bits accumulate across retries. The `INPUT` poll count now measures register passes even when the tile is unavailable. A missing tile has height zero.
* The host regression uses the real PS529379 output counts with synthetic input data. It covers an out-of-table pointer, an advanced cursor on both stripes and a configured idle channel. The lab accepts the matching photo, rejects a different photo and reports changing active channels as candidates only. Use both height and changed span or bank offset to evaluate the route.

| Issue bit | Meaning |
|---|---|
| 01 | No plan pointer |
| 02 | Pointer outside the table or between entries |
| 04 | Plan or tile changed while being read |
| 08 | Tile count differed from two |
| 10 | Plan cursor differed from the output stripe |
| 20 | Input geometry failed validation |

## 7. PS529380 and the input seam

The [v4 trace](RCMTRACE_PS529380.txt) captured 2,064 polls, 25 changes, no unstable context reads and a maximum gap of 7 ms. The change log had room left. **Both input lists overflowed** independently of that log. The active slot was 6, with selector 1. Both plan observations had zero issue flags, including matching cursors. This shot gives no evidence that the earlier v3 failure came from an advanced cursor.

| Observation | First stripe | Second stripe |
|---|---:|---:|
| Start after arming | 3,614 ms | 3,632 ms |
| First result observed | 3,632 ms | 3,650 ms |
| Plan ID / kind / unit | 25 / 4 / 1 | 25 / 4 / 1 |
| Plan mode | 3 | 5 |
| Tile | 3182 × 4008 | 3046 × 4008 |
| Origin X | 0 | 2962 |
| Retained columns, inclusive | 0–3167 | 3168–6007 |
| Encoded bits | 101,956,103 | 90,344,964 |
| Decoded CFA CRC32 | `b909a1da` | `b3c401fc` |

The tiles overlap by 220 columns. The first ends 14 columns past its output. The second skips 206 columns, beginning its output at 2962 + 206 = 3168. The result is a continuous 6008 × 4008 frame. Both compressed stripes reproduced exactly, with 12,744,544 bytes between starts. The observed 36 ms covers a single still. The input depth selector indicated 16 bits and the RW2 contains 14-bit samples. Neither observation establishes the memory format upstream. In particular we still need to establish how a packed 12-bit video frame can enter this path without CPU conversion.

On this photo, reducing the samples to 12 bits offline gave 7.622 bits/pixel with the still table, 4.042 with the video table and 4.275 with the bounded table. These values depend on scene and noise. The camera has not encoded live video with any of these tables.

### What the next probe measures

The stop routine writes 2 and the wait at `0x11D41AC5C` checks for 2. Start writes 1 at `0x11DAA5100`. V4 retained every nonzero trigger. Sixteen B2B channels filled each input list before the probe could save the other banks. The active B2B channels it did capture had only 30 rows. The selected unit's main PRCH 0/1 were stopped with zero dimensions. This leaves both upstream memory replay and a direct pipeline connection open.

V5 uses a fixed slot per port for 60 PRCH and 47 M2P channels on each stripe. Each pass samples the same set of triggers. It skips configuration reads for zero triggers and retains stopped settings only on the last pass if no active sample was saved. The existing limit of three passes per stripe remains. The trace is padded to 48 KiB. No buffer addresses are followed or exported.

* `CHANNEL` appends trigger history in hex (two bits per poll, earliest in the low bits) and a valid flag for the retained configuration. For example, `3e 1` means 2, 3, 3 and a stable configuration. The lab filters out invalid observations and triggers 0 and 2, including legacy traces.
* `NODE` records stripe, ID, kind, unit, mode, feed, predecessor, flag, four raw link words at +0x54 through +0x60, size, tile size and tile X. The observer scans the plan's group of 20 entries in the fixed table. It uses no link as a pointer. Size fields are the low halfwords at +0x38 and +0x3c and may have other meanings for other node kinds.
* At `0x11D416E10..0x11D416E74` the local branch starts B2B PRCH and M2P 0/1 only if the node's +0x78 word is nonzero and the predecessor's +0x0c byte differs from 1. The predecessor index is at +0x52. The lab evaluates this condition when the nodes are present. An open condition alone cannot prove that the branch executed.
* The host regression simulates a late SRO start, a stopped reader with plausible dimensions, a predecessor flag that suppresses the B2B start and activity on the final unpacker. Only the simulated SRO reader qualified as a candidate. This is a test of the observer, with no inference about the camera's actual SRO routing.

## 8. PS529381: the input route, and dual-plane video without stitching

**The stills encoder is fed by memory replay.** In the [v5 trace](RCMTRACE_PS529381.txt), during both stripes of slot 6, SRO unit 1 PRCH channels 0 and 1 (`0x1610C800`, `0x1610C900`) were active with identical settings. Each read 2,004 rows (together the 4,008-row tile), with a pitch of `0x6400` = 2 × 12,800 bytes, so the two channels deliver alternate rows. Their spans were 6,364 bytes in stripe 0 and 6,092 bytes in stripe 1, which is 3,182 and 3,046 pixels at 2 bytes per pixel, the two input tiles. For stripe 1 both start addresses moved by 5,924 bytes, which is 2 × the 2,962-pixel origin. The encoder consumes row pairs (`(y,x)`, `(y+1,x)`, `(y,x+1)`, `(y+1,x+1)`), which fits two readers delivering even and odd rows side by side. The input is a 16-bit buffer with a 12,800-byte row stride. The lab now reports this pair (`rcm_lab --trace`). The stills encode took 18 + 16 ms for 6008 × 4008. As before, the B2B PRCH 0/1 start condition was closed.

PS529378 and PS529379 predate the channel list. PS529380 overflowed its list, so this is the first trace that names the readers.

**A dual-plane video frame encodes without stitching.** `rcm_lab --planes SENDUAL.TXT SENDUAL.BIN` takes a 6K Dual Tap capture (two 3072 × 3968 HW12P planes, seam 2988, crop 8) and encodes each plane as one stripe straight from its own buffer:

- The left plane repeats the right plane's first 84 columns bit for bit, which matches `MATCH=1`. The stripe boundary can therefore sit on the firmware's 16-pixel grid. Stripe 0 is left-plane columns 8 to 2999 (2,992 px), and stripe 1 is right-plane columns 12 to 2971 (2,960 px).
- Decoding both stripes reproduces **every sample** of the stitched 5952 × 3968 frame that Studio builds, with Video12 and with Bounded12.
- Video12 used 3.143 bits per pixel and Bounded12 3.207, or 223 and 227 MB/s at 24p against 850 MB/s for HW12P. This is one scene. The recorded open-gate clip RAW345 modelled at 288 MB/s with Bounded12 (section 1).

So the recorder would not need to stitch. Each stripe needs a start address, a row stride and a width, like the stills tiles.

**What the camera still has to show:**

1. Whether SRO1 PRCH and its unpacker can read HW12P (12-bit packed) rows. The stills buffer is 16-bit. The unpackers (`M2P*`) have `M2PCTL`, `M2PBSFT` and `M2PDKN`, mirroring the packer's `P2MCTL`, `PBSFT` and dknen, and the SDK names `RAW_12BIT_UNPACK` formats. The `M2PCTL` field layout is not decoded yet. If not, the planes can be captured as 16-bit (`P2MCTL 0x300`, proven): 48.8 MB per open-gate frame instead of 36.6 MB, in memory only. The SSD gets the compressed stripes.
2. Whether the replay path is free while the movie pipeline runs. SRO1 is the second readout unit, and the dual-tap capture already uses the SEN pairs.
3. Throughput under load. One still (24.1 MP) took 34 ms, about 0.7 Gpx/s. Open gate at 24p is 23.6 MP per 41.7 ms. CinemaScope (14.9 MP) would take about 21 ms. Live readout, PWCH writes and SSD DMA share the memory bus.
4. A first single-frame encode on the idle tap, compared bit for bit with an uncompressed frame of the same exposure, using the bounded destinations of section 1.

### Register snapshot for the replay test

The encoder test has to program the same replay chain on our own buffer. The trace therefore also saves `DATA/RCMREGS.TXT` (`rcmregs-v1`): for each stripe, at the offsets Panasonic's dump routines read (PRCH at `0x1_1D84_6E58`, M2P at `0x1_1D84_5140`):

- STAT top configuration words `+0x08..+0x10`, `+0x20..+0x4C`, `+0x58`, `+0x5C` and `+0x68`;
- every channel with a nonzero trigger among SRO1 PRCH 0 to 9, STAT PRCH 0 and 1 and B2B1 PRCH 0 and 1: trigger, control, `PRCHRS`, `PRAXCTL`, interrupt enable, bus response, `PRCHABCTL`, bank monitor, row pitch, rows, bytes per row and `PRCHPAEN`, with the eight bank addresses relative to the stripe's first running reader;
- the same for SRO1 M2P 0 to 7, STAT M2P 0 and 1 and B2B1 M2P 0 and 1: trigger, enable, `M2PCTL`, `M2PBSFT`, `M2POFS`, both clips and `M2PDKN`.

It never reads `_PRCHINTFLG` or the RCM block. The pass in which SRO1 PRCH 0 runs is kept. In PS529381 the unpackers ran with `M2PCTL = 3`, the value that means 16-bit in `P2MCTL`'s packing numbering, so 2 may select 12-bit packed input.

PRCH layout (`+0x00` trigger, `+0x04` control, `+0x08` `PRCHRS`, `+0x0C` `PRAXCTL`, `+0x10` interrupt enable, `+0x14` interrupt flag, `+0x18` bus response, `+0x1C` `PRCHABCTL`, `+0x20` bank monitor, `+0x40..+0x58` `PRSAA[0..3]`, `+0x60..+0x78` `PRSAB[0..3]`, `+0x80` pitch, `+0x84` rows, `+0x88` bytes per row, `+0x8C` `PRCHPAEN`) and M2P layout (`+0x00` trigger, `+0x04` enable, `+0x08` control, `+0x14` shift, `+0x18` offset, `+0x1C` / `+0x20` clips, `+0x24` `M2PDKN`) come from the B2B dump code, which reads them relative to the unit base.

### First snapshot: PS529382 (`RCMREGS_PS529382.txt`)

Both stripes of PS529382 decode exactly with `rcm_lab --trace` (106,213,342 + 93,185,614 bits; the 14 to 12 bit simulation gives 5.500 bpp for the video table on this frame), and the trace again finds SRO1 PRCH 0/1 as the input pair. The register snapshot adds:

- **The two row readers** (`0x1610C800`, `0x1610C900`): control 3, `PRAXCTL 0x203`, interrupt enable `0x110`, `PRCHPAEN 1`, pitch `0x6400`, 2004 rows, 6364 / 6092 bytes per row. Only `PRSAA[0]` is used; the second reader starts 12,800 bytes (one sensor row) after the first.
- **Two more SRO1 readers run during the encode**, from separate small buffers: PRCH 3 (pitch 36, 46 rows, 28 / 24 bytes per row for stripe 0 / 1) and PRCH 8 (pitch 68, 34 rows, 40 bytes). The PRCH 3 width follows the stripe: 14 and 12 16-bit values are one value per 256 pixels of a 3182 / 3046 pixel stripe. These look like correction grids. The replay is therefore not a plain copy into the encoder: SRO1's processing stages sit in the path. Panasonic's SRO dump (`0x1_1D99_DA1C`) names them: `SROTOP`, `DPC`, `FSHD0..2`, `PGAIN0/4`, `SDC0/1`, `CSG0/1`, `FFC`, `CAG`, `VRB`, `HRB`, `BRZ` and the `PZSFT` pairs, 737 words in all at unit base `0x1610_8000`.
- **Unpackers**: SRO1 M2P 0, 1, 3 and 6 run (the dump names the bank's seven units M2P0, 1, 2, 3, 7, 8 and 9, so the last one is M2P9). All four have `M2PCTL 3`, `M2PBSFT 0x0010_0000` and clip high `0xFFFF`. The idle unpackers hold `M2PCTL 0` and `M2PBSFT 0x0008_0000`. Bits 16 to 20 of `M2PBSFT` may be the sample width (16 when running, 8 at reset); that is a guess until a 12-bit packed run is seen.
- **Routing**: `STATTOPCTL2 = 0x12E0_222E` in both stripes (`rcm_in_sel` = 1).

Without the processing-stage settings the replay cannot be programmed: an active test would either apply Panasonic's corrections with unknown tables or feed the encoder through stages in an unknown state. `rcmregs-v2` therefore adds the 737 SRO1 processing words, read once while the row readers run, in their dump order and without the three interrupt flags (`SROTOP +0x30`, `SDC +0x1110` and `+0x1910`). Stripe 1 lists only the words that changed.

### Second snapshot: the SRO1 stages (PS529383, `RCMREGS_PS529383.txt`)

Trigger 3 marks a running stage, as on the readers. Between the readers and the encoder, the still replay runs these SRO1 stages, in register order:

| Stage | Settings | Reading |
|---|---|---|
| `PGAIN0` | all four gains `0x100` | unity gain |
| `FSHD1` | grid 46 × 14 (`FSSUBPR 0x002E_000E`), window 3182 × 4006, format 3 | lens shading from the PRCH 3 table (46 rows × 14 values) |
| `PGAIN4` | R `0x212`, Gr / Gb `0x100`, B `0x1A4`, read clip `0x3FFF` | white-balance-like gains of 2.07 and 1.64 |
| `CSG0` | eight knots, slopes halving from 8 to 0.25 | a compression curve |
| `FFC` | window 3182 × 4008, its own grid | flat-field correction from the PRCH 8 table (34 rows) |
| `CAG` | window 3182 × 4008, level and threshold tables | per-channel correction |
| `CSG1` | knots at the outputs of `CSG0` | the inverse curve |

Stopped (trigger 2): `FSHD0`, `FSHD2`, `SDC0/1`, `DPC`, `VRB`, `HRB`, `BRZ`. `SROTOPCTL1 = 0x0010_0011`, `SROTOPCTL2 = 0x300`, `SROTOPCTL3 = 1`. Stripe 1 differs only in the stage windows (3046 px), the grid start (`FSSUBST`, `FCSUBST`) and `FSHD2`'s dither seeds. In `STATTOP`, the two SRO1 and the two B2B1 input controls read `0x4`; every other input reads `0x0080_0004`, so bit 23 probably disables an input.

So Panasonic's RW2 data is corrected for shading and flat field on the way into the encoder, and `rcm_lab`'s exact decode confirms only the encoder, not that the readers' buffer equals the file. For an encoder test on our own frame, the plan is to program the same chain with every SRO1 stage stopped (trigger 2, as the unused stages are) and to start only readers 0 and 1, so the encoder sees our samples unchanged. The encoder settings themselves need no capture: the RW2 tags of the same photo carry them (section 1), including the Huffman registers `HUFF_0..16`, which are plain registers rather than table memory.

Still missing before an active run: the start order of the triggers and the encoder (from the firmware routines around `0x1_1D41_6E10` and `0x1_1DAD_ABA0`), and whether the SRO1, STAT and RCM clocks are on when the camera idles in video mode.

### The encoder start sequence, and the first active test

The firmware's still encode start (`0x1_1D6F_1F50`) runs once per stripe, before the plan starts the readers:

1. RCM clocks (`0x1_1DAD_A8D0`): `+0xF8 = 0`, `+0xFC = 1`, `+0x100 = 3`, `+0xF4 = 0`.
2. Window and destination (`0x1_1DAD_ABA0`): `IN_SFT` = input depth (16) minus output depth (14 for stills; the format code maps 0..4 to 8, 10, 12, 14, 16 bits, so 12-bit output is a supported setting), `HSTART`, `HSIZE` rounded down to 16 pixels, `VSTART = 0`, `VSIZE` = tile height + 4, and a 32-byte-aligned destination address.
3. Clear status (`+0xEC = 0x1F`), enable interrupts (`+0xF0 = 0x1C`), set `STATTOP +0x68` bit 15.
4. Encode mode (`0x1_1DAD_A9D0`): `+0x104 = 2`, `+0x108 = 1`, `RCM_MODE = 0`, `RCM_ON = 1`; then a soft reset pulse on `+0x0C`.
5. B2B FLR1 windows for the tile on `0x172A_3400` (nine helpers from `0x1_1DA6_1D20`).

There is no explicit start bit: the encoder consumes what the readers deliver. The stop path (`0x1_1D79_5A50`) clears `STATTOP +0x68` bit 15 and writes `RCM_ON = 0`, `RCM_MODE = 0`, `+0x108 = 0`, `+0x104 = 3`. The parameters (`0x1_1DAD_AE60`) come from a fixed block at `0x1_1E8A_6E88`: `OFFSET` 2048, a linear curve (all knots and slope codes 0), `GM_CLIP` 65535, zero initial predictors, the 17 codes of tag `0x40` written as `word | length << 16 | dropped_bits << 24` with no dropped bits, and `HUFF_CLIP` 16383. The SRO units gate their own clocks with `SROTOP CLKSTP` (`+0x04`, 0 = running, written by `IM_PRO_SROTOP_Clock_Enable`).

**RCM Encode Test** uses a 512 × 64 synthetic 12-bit tile with a full-range noise strip and four zero tail rows. The current build runs the direct B2B1 memory path once. The historical SRO1 sequence below explains the earlier traces. See [Run 48](#run-48-camera-test-plan) for current controls and outputs.

```sh
build/release/rcm_lab --enctest RCMTEST.TXT RCMTEST.BIN
```

re-encodes the source in software with the same shift and table, compares the hardware stream bit for bit, decodes it and compares every sample with the source.

**First camera run (video mode, Lightbulb visible), twice in one session:** no freeze and no refusal. The chain was idle, with the STAT clock running, `rcm_in_sel` already set (`STATTOPCTL2 0x12E0_222E`), both SRO1 inputs enabled (`0x4`) and `SROTOP CLKSTP` reading 0. The stock encode timed out after 250 ms: raw status, `STATUS`, bit count and AXI errors all 0, the destination untouched, and both readers and unpackers read trigger 0 afterwards, where a running channel reads 3 and a stopped one 2. A unit that ignores writes would read like this. The next build records the read-back of every register written, and the triggers straight after the start.

**Second run, video then photo mode (`RCMTEST_VIDEO_1.txt`, `RCMTEST_PHOTO_2.txt`):** the encoder keeps every value written, and `RCM_ON` reads 1 after the start. In photo mode it still held the previous photo's second stripe (`HSIZE 2840`, `VSIZE 4012`) and destination. Every SRO1 register, `SROTOP`, readers and unpackers, reads 0 before and after writing in both modes, `CLKSTP` included. SRO1 is therefore off outside a still job, not merely clock-stopped. The plan's job setup (`0x1_1D41_7AB0`) calls a system service with the unit's resource id before it programs the readers (`bl 0x1_1CA3_657C` at `0x1_1D41_82A0`, id `0x0100_00C0` for SRO1 from the table at `0x1_178A_B6E8`), the job release (`0x1_1D41_A910`) calls `0x1_1CA3_64CC` with the same id, and `0x1_1CA3_641C` queries the state (field `+0x0C`, 15 when the plan goes on to clear `SROTOP CLKSTP`). The test now calls enable before and release after, and logs the state and the SRO1 read-back between them.

**Third run (`RCMTEST_VIDEO_3.txt`):** enable and release both return 0 and move the state from 16 to 15 and back, but SRO1 still reads 0 and the encode times out the same way. The plan writes `SROTOP CLKSTP = 0` once the state is 15 (`0x1_1D41_D364`); the test had only cleared it when it read nonzero, and a unit with its clock stopped reads 0 everywhere. The test now writes `CLKSTP = 0` after the enable, waits up to 50 ms for a write to an unused reader's pitch register to read back, refuses if it never does, and writes `CLKSTP = 1` before the release.

**Fourth run (`RCMTEST_VIDEO_4.txt`):** the resource reads 15 after `657C`, but no write to SRO1 holds within 50 ms of `CLKSTP = 0`, so the test refused. The plan handles two resources per pipeline: the B2B unit (ids at `0x1_178A_B530`, `0x0100_00C4` for unit 1) as well as the SRO unit, and its clock routine (`0x1_1D41_CFA0`) clears both `B2BTOP` (`0x1620_8004` for unit 1, via `0x1_1DA9_66A0`) and `SROTOP` `CLKSTP` when the state reads 15. Which of `657C` and `64CC` acquires is not settled: `64CC` follows the clock-off call at `0x1_1D42_0288`, but `657C` sits next to job-state resets in `0x1_1D41_7AB0`. The test now tries `657C` on both resources, then `64CC`, each undone by the other, starts both clocks (B2B1's only if B2B1 did not already answer) and records which variant, if any, makes SRO1 hold a write.

**Fifth run (`RCMTEST_VIDEO_5.txt`):** `657C` on both resources returns 0 and moves both to state 15; `64CC` on a resource in state 16 returns −43. So `657C` acquires and `64CC` releases. With both acquired and both `CLKSTP` words cleared, SRO1 still holds no write for 50 ms. The plan's clock routine (`0x1_1D41_CFA0`) does nothing more than the query and the two `CLKSTP` writes (`0x1_1DA9_66A0` writes `0x1620_0000 + unit·0x8000 + 4`, `0x1_1DAA_CD20` writes `0x1610_0000 + unit·0x8000 + 4`), so something else holds the unit off outside a still job. A powered SRO1 is easy to recognise: during a still, its idle readers read `TRG 2` and `PRAXCTL 0x203` (`RCMREGS_PS529383.txt`), never 0.

The resource tables at `0x1_178A_B400` name 266 ids, `0x0100_0002`–`0x0100_007E` and `0x0100_00BB`–`0x0100_0147`. Both tools now record the query state of each one, as `RES=` lines of two hex digits per id: the encode test before and after acquiring, and the still trace when armed and once while the SRO1 reader runs (`RCMREGS.TXT`). The difference between `armed` and `replay` lists every resource the still job holds.

**Resource survey (`RCMREGS_RES_1.txt`, `RCMTRACE_RES_1.txt`, `RCMTEST_VIDEO_6.txt`):** between `armed` and `replay`, four resources go from 16 to 15: `0x0100_00C0` (SRO1), `0x0100_00C4` (B2B1), `0x0100_00C8` and `0x0100_011C`. The last two are unit 1 of the tables at `0x1_178A_B540` and `0x1_178A_B5B8`, acquired with `657C` by the plan jobs at `0x1_1D42_86FC` and `0x1_1D46_58AC`. They match the still plan's node kinds 3, 4, 5 and 9, all unit 1 (`NODE=` lines): the replay chain is SRO1 → B2B1 → kind 5 → kind 9. The kind 5 clock driver (`0x1_1DA6_55A0`) writes the block at `0x1622_0000 + unit·0x1000` (`+0xA44` key `0x331F3`, gate bits at `+0xA40` and `+0x804`), and the kind 9 driver (`0x1_1DA8_FA40`) writes `0x1624_0000 + unit·0x2000 + 0x80C`. Several live-view resources (`0xCB`, `0xDA`, `0xDE`, `0xDF`, `0xEF`, `0xF0`) go from 15 to 16 for the replay. In the video test, `657C` raised only SRO1 and B2B1. The test now acquires all four in plan order, waits up to 200 ms for SRO1, and logs the trigger words of all four blocks.

**Seventh run (`RCMTEST_VIDEO_7.txt`):** all four acquires return 0 and read 15, but SRO1, B2B1 and both later blocks still read 0 after 200 ms. Apart from a lock around the job (`0x1_1CA3_7734` / `0x1_1CA3_6714` with a handle and timeout −1), the plan does nothing else before programming the units, so outside a still job the resource state does not reflect power, or the units are held off by something the dump does not show.

STAT, which runs in live view, has its own memory readers (`PRCH[0..1]` at `0x1602_7300`, unpackers `M2P[0..1]` at `0x1602_7100`, same layout as SRO1's, stopped during a still) and a pattern generator (`STAT.PG`). The STATTOP setter (`0x1_1DAB_2200`) packs `STATTOPCTL2` from a structure: 4-bit fields at bits 0, 4, 8 (`+0x90`), 12 (`+0x94`), 16 (`+0x8C`), 20 (`+0x98`) and 24 (`+0x9C`), `rcm_in_sel` at bit 28 (`+0xA0`), and 3-bit fields at bits 32, 36 and 40 of the second word. When SRO1 does not wake, the test now feeds the tile through STAT reader 0 and unpacker 0 (one reader, all rows) with `rcm_in_sel = 0`, provided both are stopped, and restores everything afterwards. Either the tile arrives (a memory path to the encoder in video mode), the encoder compresses the live sensor stream (the other input), or nothing happens.

**Eighth run (`RCMTEST_VIDEO_8.txt`):** STAT reader 0 and unpacker 0 accept every write and start (trigger 3 straight after the start and still 3 after 250 ms). `RCM_STATUS` reads 1 for the first time, but the bit count stays 0 and the destination is untouched. The reader stalls, so nothing downstream takes its output, and the firmware never programs STAT's readers (only `dump_STAT_PRCH` touches them).

The STATTOP setter also gives the input-control layout: bits 0–2 a mode, bits 16–28 a 13-bit parameter. The live inputs read mode 4, parameter `0x80`; the still replay set mode 4, parameter 0 on the SRO1 and B2B1 inputs. `STATTOPCTL1` (`+0x08/+0x0C`) holds twelve 4-bit selectors, probably one per statistics block (`AEAWB[0..3]`, `AF[0..1]`, `FLCK[0..1]`, `HIST[0..3]`), then two 2-bit and two 1-bit fields. In video mode the resource survey shows the unit-0 chain on (`SRO0` `0xBF`, `B2B0` `0xC3`, kind 5 unit 0 `0xC7` all 15), while the still replay runs on unit 1 with `rcm_in_sel = 1`. So `rcm_in_sel = 0` probably selects the unit-0 output, the live stream. The test now follows the STAT-reader run with an encoder-only run (`live14`, stock parameters, no readers, `rcm_in_sel = 0`) and records every change of `STATUS`, bit count and raw status (`TL=` lines).

**Ninth run (`RCMTEST_VIDEO_9.txt`):** both runs time out with bit count 0 and the destination untouched, but `STATUS` goes from 0 to 1 at 5.6 ms in the STAT-reader run and at 31.2 ms in the encoder-only run, both within one frame period of the start. With `rcm_in_sel = 0` and no reader at all, something reaches the encoder on input 0, most likely the live frame start, and the encode then never finishes. The test now runs a batch on input 0 when SRO1 is off: the tile window for 400 ms, the same window on input 1 as a control, a 4-row window, a 64 × 4 window, and the STAT reader again. After each it records the whole encoder register block `+0x00..+0x10C` (`RCMR=` lines).

**Tenth run (`RCMTEST_VIDEO_10.txt`):** on input 1 (the unpowered SRO1 side) `STATUS` stays 0 for 100 ms. On input 0 it becomes 1 within 3–37 ms for every window (512 × 68 for 400 ms, 512 × 4, 64 × 4) and with or without the STAT reader running. No run finishes, writes or counts a bit, and the register block shows no progress counter (`+0xC4..+0xF0` read 0). `STATUS` is a state, not an error: after the stop the firmware logs `Result Not State Stop.` unless it reads 0 (`Isp_common_RcmEncEnd`, `0x1_1D6F_24C0`, file `iefw_isp_common_rcm.c`). A second end handler (`0x1_1D6F_2C5C`) clears `STATTOP+0x68` bit 16 instead of 15, so the firmware has a second encoder flow. So on input 0 the encoder starts on a live frame and then waits for input that never arrives. Our destination (`0x4_F082_5440`) is in the same range as the firmware's (`0x4_80B9_5240`). The still replay sets its unit-1 STAT inputs to mode 4 with parameter 0; the live unit-0 inputs carry parameter `0x80`. The next batch sets `SRO0IN0/1`, `B2B0IN0/1`, or both, to `0x4` for one run each (`INPUTS=` lines), restoring them after every run.

**Eleventh run (`RCMTEST_VIDEO_11.txt`):** no change. With the unit-0 input words at mode 4, parameter 0, singly or together, the encoder still enters state 1 about 31.5 ms after the start and stops nowhere, and live view darkens while the words are changed (live exposure uses them). The second end handler is `Isp_common_RcmDecEnd`, the decoder's (`STATTOP+0x68` bit 16), so it gives no second encode route. `SROTOP` has no reset function, but it has path control: `IM_PRO_SROTOP_Ctrl` (`0x1_1DAA_CDC0`) packs `+0x10` bits 0, 4, 12–13, 20–21, 24, 28 and `+0x14` bit 0, `+0x18` bits 0–1 and 8–9, and `+0x60`; the still replay sets SRO1 to `0x0010_0011`, 0, `0x300`, 1. SRO units also have memory writers (`PWCH`) and a pattern generator. The test now records the unit-0 tops read-only (`TOP0 sro0`, `TOP0 b2b0`, `+0x00..+0x64`) and keeps only the baseline live run.

### ISP power and the isolated SRO1 test

The [twelfth video run](RCMTEST_VIDEO_12.txt) reached state 1 at 35,531 µs and produced zero bits. SRO0 path control read `0x00100010` and `0x300`. The photo replay on SRO1 used `0x00100011` and `0x300`. This does not identify a live pixel route. The current diagnostic no longer tries the live-input path.

FW 3.7 has two separate mechanisms. The job resource `0x010000C0` changes ownership state. The ISP manager separately calls the reference-counted routines in `iefw_isp_power_gating.c`. The firmware dump contains the following evidence.

| FW 3.7 address | Observation |
|---|---|
| `0x11D83AA20`, `0x11D83ABB0`, `0x11D83AC8C` | The use-case loop ORs 4 for kind 3 unit 1, corresponding to node 24 in the still trace. |
| `0x11D83AD60`, `0x11D83CF20` | `Isp_PowerOn(mask)` and `Isp_PowerOff(mask)` both lock number 14. They operate on 27 reference counts at `0x117CD6480`. The stock manager calls them at `0x11D7A9750` and `0x11D7A96C8`. |
| `0x11D83ADC8`, `0x11D83BC78`, `0x11D83BCFC` | Mask `0x124` shares PD5. With counts 2, 5 and 8 zero, the firmware calls the domain-on routine with argument 5. |
| `0x11D83AE84`, `0x11D83BC5C`, `0x11D83BC70` | Bit 2 gates SRO1CK, writing field 9:8 of `0x0D1520B0` through the stock routine. The corresponding off path writes at `0x11D83DD2C` and checks shared PD5 at `0x11D83D1F8`. |

**Camera test for the SRO1 replay path.** Load the new BULB.TXT with Studio. Use idle video live view with recording, movie forwarding and traces off. Select **Direct RAW Video → SET → Diagnostics → RCM Encode Test → SET** once. Leave the shutter and REC alone until the result appears. No SSD is needed. Keep both `DATA/RCMTESTn.TXT` and the matching `.BIN` if written. A refusal writes only text, so an older BIN can remain.

The current test reserves SRO1 and B2B1, requests mask `0x64`, checks the count and verifies a reversible pitch change on an idle reader. It checks the chain again before starting DMA. It restores configuration and the original local clock setting, drops the power reference and releases the reservation. It checks the reference and job state after release. The firmware power calls use their own blocking lock. The 250 ms timeout covers encoder polling only. An idle check cannot guarantee exclusive ownership against a new stock camera job.

* The expected counts for `ISP=idle/on/off` are 0, 1, 0. Job state should go 16 → 15 → 16. Refusal 7 indicates a busy or unavailable resource or reference, 8 a reservation failure, 9 an unexpected power count and 10 failed pitch readback. Codes 11 and 12 indicate a cleanup mismatch. If needed, **Trace RCM Still** also saves `ISP_REFS=armed` and `ISP_REFS=replay` in RCMREGS.TXT, one count per bit starting at bit 0.
* A successful 512 × 64 synthetic tile should show **14 EXACT/12 EXACT**. After releasing the ISP, the test compares every encoded bit against the source, including the four zero tail rows and ignoring unused bits in the last byte. The software reference predicts 364,432 bits for Still14 and 359,812 for Bounded12. A difference, a timeout and a skipped second run are reported separately. Use `rcm_lab --enctest RCMTEST1.TXT RCMTEST1.BIN` to decode the result independently. It now exits with an error on empty or mismatched output.
* This tests one replay tile. Even two exact results leave full-width stripe delivery, sustained 24p timing, destination bounds under noise and simultaneous SSD writing to validate. No recording preset uses the experimental power path.

### Video run 13 and the SRO1 start sequence

The [card report](RCMTEST_VIDEO_13.txt) confirms that the firmware power request works in video mode. SRO1's reference count went 0 → 1 → 0, the clock word went `0x100` → `0` → `0x100`, and the reader pitch write held. Both main readers and both unpackers started at trigger 2 and reached 3. RCM stayed at state 0, with no AXI error, no changed output words and zero bits after 249 ms. The reservation returned to state 16. The session log reported a 7,476-byte write. The archived bytes match the BIN header exactly. The file on the card still held a previous report's tail after byte 7,476. New reports fill the rest of the 24 KiB text buffer with newlines before saving.

The firmware starts one more unit for a memory-fed SRO node. The [still plan](RCMTRACE_RES_1.txt) has node 24, kind 3, unit 1, feed 1. Its nonzero feed passes the branch at `0x11D4C26BC`. The branch at `0x11D4C2B84` starts PRCH0, M2P0, PRCH1 and M2P1 in that order. Then it reads the AKICK trigger and calls `0x11DAB09F0` at `0x11D4C2DD4` if the trigger is 2. That driver writes 1 to `0x1610F804` for unit 1. The stop wrapper is `0x11DAB0A30`.

The diagnostic checks the 480-byte initializer referenced at `0x11D4C3FB0` against FW 3.7. The setup path at `0x11D4C3B98` uses the packing routine at `0x11DAA5400`. The per-tile update at `0x11D4CC550..588` sets bit 4 for feed 2 only and divides the tile height by two for the linkage row count. The new test uses feed 1 and 32 row pairs. Interrupts stay off. The test refuses if AKICK is unavailable or has interrupts enabled (13), any bank address is populated (14), or the link settings fail readback (15). It leaves the address tables untouched. It records trigger states, link controls, queue, SRO monitors and both bus responses. The passive still observer also reports the linkage controls per stripe in `RCMREGS.TXT`.

**Next hardware check.** Repeat **RCM Encode Test** once in idle video mode. Check the two `VERIFY` lines and the `AKICK` lines. If the test stalls again, use the passive still trace below to compare the linkage registers. The revised sequence is untested on camera. A successful tile would still leave sustained full-frame compression and SSD recording to test.

### Video run 14 and the B2B1 input

[Video run 14](RCMTEST_VIDEO_14.txt) used BULB.TXT `6afb59b9…`. AKICK went 2 → 3 → 2 with 32 row pairs. Both SRO1 reader flags changed from zero in run 13 to one. Both bus responses were zero. SRO1's monitors ended at `0xc,0,0`. RCM stayed at state zero for 249 ms, reported zero bits and left the complete destination and guards unchanged. The diagnostic skipped Bounded12 because the first encode failed. This establishes reader progress only.

The still plan connects node 24 (SRO1) to 25 (B2B1, feed 0). The two primary B2B1 readers were stopped during the real photo. FW 3.7 builds the kind 4 unit 1 power contribution `0x60` at `0x11D83AC9C`. Combined with SRO1 the request is `0x64`. Bit 5 controls B2B1CK and bit 6 requests PD8. The diagnostic reserves both resources before requesting this mask. No B2B readers, writers or correction stages are started. It sets the two STAT B2B1 inputs to the observed still value 4 and records B2B1 and STAT monitors before and after the tile. The new path is experimental. The observations do not establish which stage supplies RCM pixels.

**Procedure used for run 15.** First save a fresh **Trace RCM Still** as described below. Keep Lightbulb running, switch back to idle video mode and run **RCM Encode Test** once. The passive observer reads B2B1 top registers during SRO1 activity on both stripes, excluding interrupt flags. A successful new slot 6 pair with matching, valid direct-path CTL1, CTL2 and CTL3 values appears as **B2B1 route ready**. Only these three words are retained for the diagnostic, in RAM for this session. The firmware setters at `0x11DA96740` and `0x11DA96800` define the field masks. With no valid pair, the diagnostic uses the control values measured on the live SRO0 to B2B0 pair in run 14. It never writes to those unit-0 controls.

Keep the RW2 and the files RCMTRACE.TXT, RCMREGS.TXT, RCMTESTn.TXT and matching RCMTESTn.BIN. Check `B2B_ROUTE=still` or `B2B_ROUTE=live-reference` and `LINK`. Refusal 16 indicates existing B2B1 or PD8 ownership, 17 failed reservation, 18 busy DMA or interrupts, 19 unavailable main readers and 20 a route readback mismatch. A refusal writes only text.

### Video run 15 and the padded input

[Run 15](RCMTEST_VIDEO_15.txt) used BULB.TXT `25def428…`. Studio matched [the photo trace](RCMTRACE_PS529386.txt) to PS529386.RW2. Both stripes decoded and re-encoded exactly (98,343,721 and 88,863,774 bits). [Both B2B1 snapshots](RCMREGS_PS529386.txt) gave `00200010,00000300,00000011`, identical to the existing fallback. The video test used the learned values. Both reader flags reached 1 and both bus responses stayed zero. The first observation of RCM state 1 was at 1,330 µs. State 1 persisted through the last poll at 249,320 µs. Bit count, interrupt status and changed words all stayed zero. The BIN header matched the report and every byte in both output slots and guards was still `0xA5`. Still14 timed out, so Bounded12 was skipped. Both reservations and the power counts returned to their starting values. The state transition alone does not establish pixel delivery.

The camera supplies 4,008 input rows for 4,012 coded rows in the photo. The synthetic path bypasses correction stages, so their contribution to the four trailing zero rows is unknown. The next test supplies a private 544 × 72 input with the original 512 × 64 samples in the upper left and zeros everywhere else. RCM still requests 512 × 68 from the origin. Both readers use a 2,176-byte pitch, 1,088-byte span and 36 row pairs. The output window, source saved to disk and both destination offsets are unchanged. Even a full feed at 26 bits/sample fits the destination. This tests whether giving the pipeline additional pixels and lines lets it finish.

**Procedure for run 16.** Run **RCM Encode Test** once in idle video mode. No still or SSD is required. Check `FEED=544x72`, `AKICK=1` with `rows=36` and `RUN=1 bounded12` first. The timeline includes both reader flags and the linkage trigger. It polls without sleeping for at most 128 iterations or 250 µs, then yields as before. If the video encode stalls, the second pass remains disabled. Save both RCMTEST files.

The nine calls after the encoder reset target B2B FLR1. The stock dump at `0x11D85A6CC` identifies base `0x172A3400` and the name table at `0x10FAB2470` identifies the windows and gating controls. The optional still trace logs these as `FLR1` during replay, skipping `FLIRQ` at +0x40. Runs through 17 made no FLR1 writes. Its role in pixel delivery remains unverified.

### Video run 16 and the reader fault

[Run 16](RCMTEST_VIDEO_16.txt) used BULB.TXT `a79c664b…`. Bounded12 ran first with the padded 544 × 72 input. The first poll at 2 µs already showed PRCH1 flag `0x100`. The final PRCH1 trigger was 2 and its bus response was 3. PRCH0 remained at trigger 3 with flag 0. RCM stayed at state 0, bit count 0. Both destinations and guards remained entirely `0xA5`. The BIN header matched the report. The diagnostic returned both power counts and job reservations to their starting values. This run cannot answer whether providing the extra rows solves the previous state-1 stall.

Two differences from the still reader setup deserve testing. The stock setter at `0x11DAA5214` writes the complete input address with one aligned 64-bit store, and `0x11DAA52A8..52B0` writes pitch, span, then count. The previous diagnostic wrote the address in halves and the count before the span. The revised build matches both sequences. RCM's destination continues to use the two word stores seen at `0x11DADACA4..ACA8`.

The transfer now starts on a 4 KiB boundary. A pair occupies one page, with the two 1,088-byte spans at offsets 0 and 2,048. Neither crosses a page. Pixel values, input dimensions, output window, 36 pairs and the saved BIN layout are unchanged. These changes test the reader setup together. A successful transfer alone cannot identify which one mattered.

**Procedure for run 17.** Run **RCM Encode Test** once in idle video mode. No earlier still or SSD is required. Expect `FEED=544x72 stride=2048`. Check the first `TL` sample, `READERS` bank and error mask, `AKICK` bus values and `VERIFY`. Mask bit 0 selects PRCH0 and bit 1 selects PRCH1. The test stops polling on a reader error even if RCM also claims completion. Refusals 21 and 22 indicate a reader setup failure and 23 a destination readback mismatch. Failure before the first trigger saves only text. A rejected second setup leaves the first result and its BIN available.

### Video run 17 and the path after RCM setup

[Run 17](RCMTEST_VIDEO_17.txt) used BULB.TXT `71a210cc…`. Bounded12 reached RCM state 1 at 4 µs. By 1,387 µs both reader flags were 1. Both bus responses and the error mask stayed clear. The reader fault from run 16 did not recur. AKICK remained at 3 and RCM at 1 through the last poll at 249,237 µs. Both output slots and guards were entirely `0xA5` and the BIN header matched the report. Studio correctly rejected zero bits. Neither the added lines nor clean reader flags established delivery of the image to the encoder.

The dispatcher calls RCM setup at `0x11D7A5794`. Its success branch at `0x11D7A59B8..59C4` returns to `0x11D7A5668` and calls `0x11D6EEE60`. That routine reads byte `+0xB7A` from the configuration at context `+0x318`. The zero branch sets the WNR memory sleep bits and passes {0,1} to `0x11DA63940`. The nonzero branch clears the sleep bits and passes {1,0}. The unit 1 setter at `0x11DA6397C..63998` packs these as 0x10 or 1 respectively in `WNR_PATH_SW` at `0x172A3030`. The new still trace logs that byte and the actual WNR1 registers for each stripe. The interpretation of 0x10 as bypass is inferred from the memory sleep sequence.

The diagnostic now sets only the unit 1 path switch to 0x10 and the four FLR1 window words. The window helper at `0x11DA61E80` uses four-column and two-line units. Its caller rounds width up to four and adds eight lines to even height. For the 544 × 72 input the two horizontal words are `00870000` and both vertical words are `00270000`. The diagnostic leaves function enables, SRAM power, gating, IRQ controls and unit 0 alone. Active or unrecognized controls cause refusal 24. Failed switch or window readback causes refusal 25 or 26 before triggering readers. The register log keeps the previous values for comparison and cleanup restores them.

There is also a timing test. The still snapshots showed AKICK at 2 during replay. If both reader flags are 1, RCM is still at state 1 with zero bits, and no errors or events are present after 8 ms, the test advances the existing stop of AKICK (stock stop call at `0x11D4C7324`). It leaves the readers armed and continues polling until the original timeout. `DRAIN` records when this happened and the trigger readback. A zero release time means this action did not run. No DMA retry is issued.

**Next camera check.** Run **RCM Encode Test** once in idle video mode, then capture a **Trace RCM Still** as below. Keep the matching TXT and BIN, the RW2 and both still trace files. Compare `IQ_IDLE`, the register writes and `DRAIN` with the two `WNR1` and `FLR1` snapshots. The video diagnostic does not depend on a prior photo. No SSD is needed.

### Video run 19 and the downstream power

[Run 19](RCMTEST_VIDEO_19.txt) used BULB.TXT `3647a6e9…`, with the WNR check accepting the captured bypass state. It ran without refusal before and [after a photo](RCMTEST_VIDEO_19_AFTER_STILL.txt). Both times SRO1 and B2B1 powered and reserved, both readers reached flag 1 by 1.9 ms with clean bus responses and error mask 0, AKICK drained at 9.9 and 9.4 ms, and every reference and reservation returned to its start. RCM entered state 1 within 6 µs and stayed there with zero bits; `LINK` showed no B2B1 or STAT monitor movement, and every output and guard byte stayed `0xA5`.

[The photo trace PS529388](RCMREGS_PS529388.txt) shows which ISP references the stock replay holds. Between `ISP_REFS=armed` and `ISP_REFS=replay`, references 2, 5, 6, 8 and 11 rise. The test requested only `0x64` (2, 5, 6). The mask builder at `0x11D83AA20` gives one contribution per plan node and unit: kind 3 unit 1 `0x4` (`0x11D83AC8C`), kind 4 unit 1 `0x60` (`0x11D83AC9C`), kind 5 unit 1 `0x100` (`0x11D83AC6C`) and kind 9 unit 1 `0x800` (`0x11D83ACBC`); unit 0 of the same kinds gives `0x2`, `0x18`, `0x80` and `0x400`, all set in idle video. The still plan's nodes 24–27 are exactly kinds 3, 4, 5 and 9 on unit 1, so the stock request is `0x964`. Kinds 5 and 9 are the blocks at `0x1622_1000` (clock driver `0x11DA655A0`, gates at `+0xA40`, `+0x804`, key `0x331F3` at `+0xA44`) and `0x1624_2000` (`0x11DA8FA40`, `+0x80C`).

The test now requests `0x964` through the same `Isp_PowerOn`/`Isp_PowerOff` calls, refuses with 16 if reference 8 or 11 is already held, with 9 unless both read 1 afterwards, and with 11 unless both return to 0. It records the two blocks' local gate words read-only (`DOWN=on`), and the still trace records the same words during the replay (`DOWN1=` in `RCMREGS.TXT`). It writes neither block. If the encode still stalls, the next comparison is `DOWN=on` against `DOWN1`.

### Video run 20 and the downstream clocks

[Run 20](RCMTEST_VIDEO_20.txt) used BULB.TXT `e5ab27c8…`. Mask `0x964` raised references 2, 5, 6, 8 and 11 to 1 and returned them to 0. The readers again reached flag 1 by 2.1 ms with clean bus responses, AKICK drained at 8.1 ms, and RCM stayed in state 1 with zero bits and untouched output. The two downstream blocks read `0` in all four local gate words. [The photo trace PS529389](RCMREGS_PS529389.txt) shows the stock replay with kind 5 unit 1 at `+0xA40 = 0x0001_1020`, `+0xA44 = 0x10`, `+0x804 = 0x11` and kind 9 unit 1 at `+0x80C = 1` on both stripes. Powered blocks with closed local clocks behave like SRO1 with `CLKSTP = 1`.

The test now writes the two clock drivers' sequence after the power references read 1: `0x331F3` to kind 5 `+0xA44`, `0x0001_1020` to `+0xA40`, `0x11` to `+0x804`, then 1 to kind 9 `+0x80C`. It refuses with 27 unless all three gate words read 0 first and with 28 unless they read back as written. Before `Isp_PowerOff` it writes kind 9 `+0x80C = 0`, the key again, then 0 to `+0xA40` and `+0x804`, and records the result (`DOWN=closed`). Neither block's readers, writers or processing controls are touched.

### Video run 21 and the kind 9 gate

[Run 21](RCMTEST_VIDEO_21.txt) used BULB.TXT `21e2f603…`. After `0x964` the kind 5 gates held as written (`+0xA40 = 0x0001_1020`, `+0x804 = 0x11`; the key register `+0xA44` reads 0), but kind 9 `+0x80C` read 0 after writing 1. The test refused with 28 before any reader trigger, closed both blocks and dropped every reference. The plan's kind 9 job (`0x1_1D46_C3C0`) queries the node's job resource (table `0x1_178A_B5B8`, `0x0100_011C` for unit 1) and only then calls the clock driver at `0x1_1D46_C3F8`; the other branch calls `0x1_1DA8_E850`, which polls `+0x808` bits 0–1 of each unit. The test now treats kind 9 as optional: if `+0x80C` does not hold, it reserves the kind 5 and kind 9 job resources (`0x0100_00C8`, `0x0100_011C`) when idle, writes again and records both attempts with `+0x808` of units 1 and 0 (`DOWN=retry`). Only a kind 5 readback failure still refuses. Reservations are released after the clocks close (`DOWN=released`).

### Video run 22 and where the data stops

[Run 22](RCMTEST_VIDEO_22.txt) used BULB.TXT `f7c0b16a…`. Kind 9 unit 1 answers (`+0x808 = 2`, unit 0 reads 3) but `+0x80C` still read 0 after writing 1, before and after reserving `0x0100_00C8` and `0x0100_011C` (both reservations taken from state 16 and released with rc 0). The encode ran with kind 5 open and kind 9 closed: readers at flag 1 by 1.9 ms, clean bus responses, AKICK drained at 9.9 ms, RCM state 1, zero bits, all references and reservations back to their start. The B2B1 and STAT input monitors never moved, so the samples do not leave SRO1.

`SROTOP` matches the stock replay word for word (`0x0010_0011`, 0, `0x300`, 0; `+0x2C` and `+0x60` as in `SROR=0`). The remaining difference is inside SRO1: the stock replay runs `PGAIN0`, `FSHD1`, `PGAIN4`, `CSG0`, `FFC`, `CAG` and `CSG1`, while the test leaves every stage stopped on the assumption that a stopped stage is bypassed. That assumption has never been checked. The test now reads SRO1's processing registers (the trace's 737-word run table, no interrupt flags) at the end of the poll, before stopping anything, and reports them as `SROT` lines in the same layout as `SROR`, for a stage-by-stage comparison with the stock replay.

### Video run 23 and the SRO1 stages

[Run 23](RCMTEST_VIDEO_23.txt) used BULB.TXT `8da54636…` and stalled like run 22 (readers at flag 1 by 1.6 ms, RCM state 1, zero bits, B2B1 and STAT monitors unmoved, kind 9 `+0x80C` still 0). Its `SROT` lines, read before anything was stopped, differ from the stock replay's `SROR=0` (PS529389) in 120 of 737 words. Apart from `SROTOP +0x2C` (VHD interrupt enable, 1 in the replay, deliberately 0 here) and the per-stage `+0x04` words, every difference belongs to the seven stages the replay runs:

| Offset | Stage | Replay | Test |
|---|---|---|---|
| `0x0B00` | `PGAIN0` | trigger 3, gains `0x100` | trigger 2, same gains |
| `0x2400` | `FSHD1` | 3, 46 × 14 grid | 2 |
| `0x2800` | `PGAIN4` | 3, `0x1A2`/`0x2EB` gains | 2, `0x100` |
| `0x2A00` | `CSG0` | 3, curve knots | 2, zeros |
| `0x2B00` | `FFC` | 3, grid | 2 |
| `0x2C00` | `CAG` | 3, 4008 × 3182 window | 2 |
| `0x2D00` | `CSG1` | 3, inverse knots | 2, zeros |

The stopped stages in the replay (`FSHD0`, `SDC`, `DPC`, `VRB`, `HRB`, `BRZ`) suggest a stopped stage is bypassed, but none of the seven has been tried. `PGAIN0` differs only in its trigger and has unity gains, so the test now starts it alone before the encode (trigger 1, after checking it is not running), keeps it out of the busy check while it runs, and stops it (trigger 2) before cleanup (`STAGE pgain0` lines). The samples should pass unchanged.

### Video run 24 and the STATTOP selectors

[Run 24](RCMTEST_VIDEO_24.txt) used BULB.TXT `3b41ad3f…`. `PGAIN0` started (trigger 3, gains `0x100`) and stopped again cleanly, but the encode stalled exactly as before: readers at flag 1 by 1.9 ms, RCM state 1, zero bits, B2B1 and STAT monitors unmoved. A running stage alone does not open the path.

The readers finish in about 2 ms, so something takes the tile; the samples are lost after SRO1, not held up in it. Comparing the test's `STATTOP` words with the replay's `TOP=` lines leaves one difference outside the interrupt enables: `STATTOPCTL1 +0x0C` reads `0x0005_0000` in both replay stripes and `0x0001_0000` in idle video. The STATTOP setter (`0x1_1DAB_2060`) packs twelve 4-bit selectors into `+0x08` and `+0x0C` bits 0–15, then two 2-bit fields from its structure's `+0x30` and `+0x34` (bits 16–17 and 18–19) and two 1-bit fields. The second 2-bit field is 1 in the replay and 0 in video. The test now sets it to 1 for the encode, through the same save-and-restore path as its other writes.

### Video run 25 and the kind 9 unit

[Run 25](RCMTEST_VIDEO_25.txt) used BULB.TXT `152666f7…`. `STATTOPCTL1 +0x0C` took `0x0005_0000` and was restored, with no other change: same stall, zero bits. The link monitors cited since run 22 (`B2B1 +0x14/+0x18/+0xA4`, STAT inputs) also read 0 in the stock replay's snapshots, so they never showed where the samples stop.

Kind 9 is a processing unit, not only a gate. `0x1_1DA8_E850(unit)` returns busy (`0x0B00_0005`) if `+0x808` bits 0–1 read 3 on any unit up to the requested one, and otherwise writes 1 to `+0x800` (a trigger) and clears an entry in a table at `0x1_17D1_A000`. The plan calls it instead of the gate driver when the node's resource already reads 15. Its drivers configure `+0x9FC`, `+0xA3C`, `+0xA84..+0xA8C` and `+0xB00..+0xBF4`. Live view's unit 0 reads `+0x808 = 3` (running), unit 1 reads 2. If the replay's chain feeds the encoder through kind 9, a stopped kind 9 would explain the stall. Nothing in the kind 9 block is written yet: the test now records unit 1 after power-on (`K9OPEN1`) and units 1 and 0 at the end of the poll (`K9END1`, `K9END0`), each as `+0x800..+0x80C` and `+0x9F0..+0xBFC`. The still trace records the same unit 1 words while the replay runs (`K9U1=` lines), so the next photo shows the configuration the replay uses.

### Video run 26, PS529390 and the kind 9 reset

[Run 26](RCMTEST_VIDEO_26.txt) used BULB.TXT `bd5e88ae…` and stalled as before; its kind 9 dumps and the still trace of PS529390 ([RCMREGS_PS529390.txt](RCMREGS_PS529390.txt), [RCMTRACE_PS529390.txt](RCMTRACE_PS529390.txt)) show the kind 9 control words:

| Unit | `+0x800` | `+0x804` | `+0x808` | `+0x80C` |
|---|---|---|---|---|
| Unit 1, replay (both stripes) | 0 | `0x21` | 3 | 1 |
| Unit 0, live view | 0 | `0xA801` | 3 | 1 |
| Unit 1, test after power-on and gate writes | 1 | 0 | 2 | 0 |

The configuration words agree in large part: the replay's unit 1 uses the same 32-entry rising table at `+0xAC0..+0xAFC` and gains of `0x400` at `+0xB30..+0xB54` as live unit 0, while the test's unit 1 has neither, so kind 9 looks like a tone stage on the developed (preview) side. The plan pulses `+0x800`: in the branch for a reserved resource it calls `0x1_1DA8_E850`, which writes 1 only if no unit up to this one reads state 3, then `0x1_1DA8_E790`, which clears the unit's 40-byte state and writes 0. So `+0x800` is a soft reset, and unit 1 has been sitting in reset; that is the likely reason `+0x80C` ignored every write. The test now releases it (`+0x800 = 0`) when it reads 1, the gate is still closed and the unit is not running, opens the gate again and records the result (`DOWN=reset`). Cleanup puts the unit back into reset before closing the gate (`DOWN=closed … 800:`). The configuration words stay untouched.

### Video run 27 and the B2B register map

[Run 27](RCMTEST_VIDEO_27.txt) used BULB.TXT `f16ef9ce…`. Releasing the kind 9 reset worked: `+0x800` went 1 → 0, `+0x80C` then held 1, and cleanup restored `+0x800 = 1` and `+0x80C = 0`. The unit stayed in state 2 (its mode word `+0x804` is still 0, against `0x21` in the replay), and the encode stalled exactly as before. With kind 9 on the preview side (tone table, unity gains), it is not the blocker.

The trace has only ever recorded B2B1's top words. The stock `dump_B2B_*` functions give the whole B2B layout, `0x1600_0000 + (unit << 15) + 0x20_0000 + offset` (unit 1 at `0x1620_8000`):

| Offset | Stage | Offset | Stage |
|---|---|---|---|
| `0x0004..0x00A4` | `B2BTOP` | `0x2004..0x22C0` | `LGM` |
| `0x0100` | `PG` | `0x2400` | `MTX` |
| `0x0200` | `PGAINP` | `0x2500..0x2800` | `P2M0..3` |
| `0x0300` | `PZSFTA1` | `0x2A00..0x2D00` | `PWCH0..3` (memory writers) |
| `0x0800..0x0CA0` | `ELF` | `0x2F00..0x3400` | `M2P0`, `M2P1`, `M2P2L`, `M2P3L`, `M2P5`, `M2P6` |
| `0x1004..0x1200` | `PZSFTA2`, `PZSFTA2L`, `PZSFTA2R` | `0x3600..0x3C00` | `PRCH0..6` |
| `0x1400..0x1520` | `FSHD` | `0x7800..0x7C18` | `AKICK` (B2B1's own line linkage) |
| `0x1800`, `0x1900` | `PGAIN2`, `PGAIN2R` | | |
| `0x1A00`, `0x1B00` | `FF0`, `FF1` | | |
| `0x1C00` | `PZSFTD` | | |

B2B1 has its own `AKICK` at `0x1620_F800`, which the test has never configured. The still trace now records all 953 words the stock dumps read, minus the `B2BTOP` and `PRCH` interrupt flags, while the replay runs (`B2BR=` lines), and the encode test records the same words at the end of its poll (`B2BT`). Comparing the two shows which B2B1 stages, readers, writers and linkage the replay runs.

### Video run 28, PS529392 and B2B1's linkage

[Run 28](RCMTEST_VIDEO_28.txt) used BULB.TXT `73c60fe7…` (no change in the encode: zero bits). Its `B2BT` lines against the replay's `B2BR=0` lines of PS529392 ([RCMREGS_PS529392.txt](RCMREGS_PS529392.txt), [RCMTRACE_PS529392.txt](RCMTRACE_PS529392.txt)) differ in 230 of 953 words. During the replay B2B1 runs `PZSFTA1`, `ELF`, `PZSFTA2R`, `FSHD`, `PGAIN2R` and `PZSFTD`, and its own readers `PRCH2`/`PRCH3` with `M2P2L`/`M2P3L`; those readers fetch 30 rows of 44 bytes, the size of `FSHD`'s 30 × 22 grid, so the image itself still arrives from SRO1. The test leaves all of B2B1 stopped. `B2BTOP +0x20` and `+0x80`, which the test requires to be 0, are `VHDINTENB` and `IPINTENB`, interrupt enables.

The register names in `dump_B2B_AKICK` correct one assumption: `AKICK +0x04` is `AKICKCNF`, not a trigger, `+0x10` is `AKICK_INTEN`, `+0xA0` `KICKPARAC`, `+0xA8` `KICKTRGA`, `+0xB0` `KICKTRGD`, `+0x400` `LKCNF`, `+0x404` `LKVSZ`, `+0x408` `DELAY_CONFIG`, `+0x414` `VD_QUEINT_CONF`. B2B1 has its own AKICK at `0x1620_F800`. In the replay it reads `AKICKCNF 0x12`, the same kick parameters the test writes into SRO1's AKICK, `LKCNF 0xC`, `LKVSZ 1`, `DELAY_CONFIG 0`, `VD_QUEINT_CONF 3`; in the test it sat at reset (`AKICKCNF 2`, `LKCNF 2`, `DELAY_CONFIG 2`). So SRO1's linkage pushed lines with nothing set up on B2B1's side. The test now copies the replay's B2B1 AKICK values, `AKICKCNF` last, only when the unit is idle with interrupts off and no bank addresses, and records them before and after (`B2B_AK_IDLE`, `B2B_AK_SET`; refusal 29 if busy, 30 on readback). Restoring in reverse order returns `AKICKCNF` first.

### Video run 29 and the reader banks

[Run 29](RCMTEST_VIDEO_29.txt) used BULB.TXT `a11c3ffe…`, the first run with B2B1's AKICK set up (`B2B_AK_SET busy=0 cnf=12 lkcnf=c lkvsz=1 delay=0`). The behaviour changed for the first time since run 15: SRO1 reader 1 stopped at once with bus response 3 and interrupt flag `0x100` (`READERS error_mask=2`), reader 0 did not raise its flag, and the test ended after one poll and restored everything, B2B1's AKICK included (`B2BT 7804 … 00000012` was read before the restore).

The shared AKICK control routine (`0x1_1DAA_5400`, reached from `IM_PRO_B2B_AKICK_Ctrl` and the SRO version) shows what the linkage drives. It sets `AKICKCNF` bit 4 only; `BANKCNF` (`+0x08`) bit 0 and bits 6–7; `KICKPARAC` bits 0, 4–6 and 8; `KICKTRGA` as three 16-bit fields (`0x0100`, `0x0100`, 0) with data words in `KICKTRGD`; four groups of six 64-bit kick addresses each for bank A (`+0x100`) and bank B (`+0x200`); `LKCNF` from four fields; `LKVSZ` 14 bits; `DELAY_CONFIG` 2 bits. The readers have two address banks (`PRSAA` at `+0x40`, `PRSAB` at `+0x60`), and the test only ever set bank A. With the linkage now active, a swap to bank B would send a reader to address 0, which matches the bus error. The trace prints a bank address relative to the stripe's first running reader and also prints 0 for an empty register, so the replay's `b0:0` does not tell whether bank B was set. The test now writes each reader's bank B to the same buffer as bank A (saved and restored like bank A), so a swap re-reads valid memory. If the bus error disappears, the swap is confirmed.

### Video run 30 and the encoder registers

[Run 30](RCMTEST_VIDEO_30.txt) used BULB.TXT `73623cf3…`. With bank B set to the same buffers as bank A, the bus error of run 29 is gone: both readers raise flag 1 by 2.0 ms with clean bus responses, AKICK drains at 10.0 ms and B2B1's AKICK stays at `AKICKCNF 0x12`. The encoder still reads state 1 with zero bits. B2B1's top matches the replay apart from the interrupt enables. Its running stages in the replay include three offset adders (`PZSFTA1`, `PZSFTA2R`, `PZSFTD`, register `PZOFST` = +2048, −2048, +512), which pass samples unchanged when stopped.

The encoder registers themselves have never been compared with a stock encode: the trace stayed away from the encoder block. The encode test reads it in idle video mode before its own clock writes without trouble, so the still trace now reads encoder `+0x00..+0x10C` once per stripe while the replay runs (`RCMR1=` lines, the layout of the test's `RCMR=`). It never writes there; the host checks now allow at most 136 encoder reads per shot and no writes.

### Video run 31, PS529393 and the encoder clock words

[Run 31](RCMTEST_VIDEO_31.txt) used BULB.TXT `f4e1b0f4…` and stalled like run 30. The still trace of PS529393 ([RCMREGS_PS529393.txt](RCMREGS_PS529393.txt), [RCMTRACE_PS529393.txt](RCMTRACE_PS529393.txt)) read the encoder once per stripe while the stock encode ran, with no problem. Both stripes read `STATUS 1`, `IN_SFT 2`, `OFFSET 0x800`, the 17 codes of the RW2's Huffman table, `HUFF_CLIP 0x3FFF`, the stripe window and destination, and interrupt enable `0x1C`. Against the test's `RCMR=1`, everything else that differs is the Bounded12 profile (shift 4, offset 0, its own codes, clip `0xFFF`), the 512 × 68 window and the destination, except one word: `+0xFC` reads 3 in both stripes and 1 in the test.

The clock routine `0x1_1DAD_A8D0` writes one of 0, 1 or 3 to each of `+0xF8`, `+0xFC`, `+0x100` and `+0xF4`, chosen by mode fields of its argument (mode 1 → 0, mode 2 → 1, anything else → 3). The values in section 9's start sequence (`+0xFC = 1`, `+0x100 = 3`) were one possible argument, not the one the still encode uses: it runs with `+0xF8 0`, `+0xFC 3`, `+0x100 1`, `+0xF4 0` (`+0x100` keeps one bit, so the test's 3 always read 1). The test now writes those values.

### Video run 32 and all reader banks

[Run 32](RCMTEST_VIDEO_32.txt) used BULB.TXT `e72e5a8f…`, with the encoder clock words as in the stock encode (`+0xFC` 3 and `+0x100` 1, both read back). The run ended after 3 µs: SRO1 reader 1 stopped with bus response 3 and flag `0x100` as in run 29, although bank B now held the buffer. Runs 29, 30 and 32 fit one explanation. Each reader has four addresses per bank (`PRSAA[0..3]` at `+0x40`, `PRSAB[0..3]` at `+0x60`, 64-bit each) and the test filled only slot 0 of each. In run 29 the linkage moved reader 1 to bank B (empty); in run 30, with bank B set but the encoder's input clock word still at 1, the link never advanced; in run 32 the encoder could take data, so the link advanced to the next slot, still empty. The replay's `PRCH` lines print every slot as 0, which is what the trace prints both for an empty slot and for one equal to the reference, so they are consistent with all eight addresses holding the same buffer. The test now points all eight of each reader at its buffer, saved and restored in 64-bit pairs.

### Video run 33 and the encoder register names

[Run 33](RCMTEST_VIDEO_33.txt) used BULB.TXT `541b2e88…`. With all eight bank addresses of each reader on its buffer there was no bus error: readers at flag 1 by 2.1 ms, AKICK drained at 8.1 ms, encoder state 1 with zero bits, as in run 30. Kind 5 is not on the RAW path: the block at `0x1622_0000` is B2R (Bayer to RGB, `dump_B2R_*`), the development side, so the replay chain SRO1 → B2B1 → B2R → kind 9 is the preview, and the encoder taps the RAW before B2R. The block at `0x1728_4000` in front of the encoder is PBLM, a block-matching unit.

The stock register dump names all 67 encoder words (`0x1728_4400 + offset`):

| Offset | Name | Offset | Name |
|---|---|---|---|
| `+0x00` | `RCM_ON` | `+0xBC/+0xC0` | `START_WADDL/H` |
| `+0x04` | `RCM_MODE` | `+0xC4/+0xC8` | `LINE_OFFSET_L/H` |
| `+0x08` | `DEC_START` | `+0xCC/+0xD0` | `START_RADDL/H` |
| `+0x0C` | `SOFTRESET` | `+0xD4` | `ENC_TOTAL_SIZE` |
| `+0x10` | `ABORT` | `+0xD8` | `DEC_TOTAL_SIZE` |
| `+0x14` | `STATUS` | `+0xDC`, `+0xE0` | `AXIW_ERR`, `AXIERR` |
| `+0x18`, `+0x1C` | `IN_SFT`, `OFFSET` | `+0xE4` | `IRQ_STATUS` |
| `+0x20..+0x48` | `GM_1..5`, `GM_SLOPE_0..5` | `+0xE8` | `IRQ_RAW` |
| `+0x4C` | `GM_CLIP` | `+0xEC`, `+0xF0` | `IRQ_CLR`, `IRQ_EN` |
| `+0x50..+0x5C` | `INIT_VAL_0..3` | `+0xF4`, `+0xF8` | `CLKCFG_AXI`, `CLKCFG_RCM` |
| `+0x60..+0xA0` | `HUFF_0..16` | `+0xFC`, `+0x100` | `CLKCFG_RCM_ENC`, `CLKCFG_RCM_DEC` |
| `+0xA4` | `HUFF_CLIP` | `+0x104`, `+0x108` | `SRAM_SLP`, `SRAM_CE` |
| `+0xA8..+0xB4` | `HSTART`, `HSIZE`, `VSTART`, `VSIZE` | | |
| `+0xB8` | `DEC_FMT8BIT` | | |

So the start sequence's "encode mode" words `+0x104 = 2`, `+0x108 = 1` are the SRAM sleep and chip-enable controls, and the "raw status" the test polled (`+0xE4`) is `IRQ_STATUS`, which is `IRQ_RAW` masked by `IRQ_EN`. With `IRQ_EN = 0` it could not show completion; the bit count and state show no earlier run completed, so no result was missed. Against the stock encode of PS529393, the test now differs only in its profile, window and destination, and in `IRQ_EN` (stock `0x1C`). The test now sets `IRQ_EN = 0x1C` (the interrupt reaches the CPU only through `STATTOP +0x68` bit 15, which must stay clear) and polls `IRQ_STATUS | IRQ_RAW`. It also starts B2B1's three offset stages that the replay runs (`PZSFTA1`, `PZSFTA2R`, `PZSFTD`, `+0` `PZSFTTRG`, `+4` `PZOFST`) with offset 0, and stops them before cleanup (`STAGE pzsft`).

### Video run 34

[Run 34](RCMTEST_VIDEO_34.txt) used BULB.TXT `033dd9e5…`: `IRQ_EN 0x1C`, both flag registers polled, B2B1's offset stages running with offset 0 (`STAGE pzsft a1=3 a2r=3 d=3`). Same stall: readers at flag 1, encoder state 1, zero bits. With that, every encoder, `STATTOP`, `SROTOP`, `B2BTOP`, WNR1 and AKICK word the test sets matches the stock still encode.

### Video run 35: the encoder compresses live view

[Run 35](RCMTEST_VIDEO_35.txt) added four probes before the SRO1 test. The decisive one, `LIVE_RCM`, programs the encoder with the stock still settings (`IN_SFT 2`, `OFFSET 2048`, the RW2 Huffman table, `HUFF_CLIP 0x3FFF`), the corrected clock words (`CLKCFG_RCM_ENC 3`, `CLKCFG_RCM_DEC 1`) and `IRQ_EN 0x1C`, a 512 × 68 window at 0,0 and a heap destination, then sets `rcm_in_sel = 0` so the encoder takes the running live-view chain (SRO0 → B2B0) and nothing else. Within one frame period it ran to completion on its own:

| Time | `STATUS` | `ENC_TOTAL_SIZE` | Flags |
|---|---|---|---|
| 0 | 0 | 0 | 0 |
| 39.6 ms | 1 | 0 | 0 |
| 41.6 ms | 0 | 208,896 bits | 1 |

6,528 destination words changed, exactly 208,896 bits; no AXI errors. This is the first hardware encode outside the stock still path, and it uses the input a video recorder needs: the live sensor stream. Runs 9 to 12 had tried input 0 with `CLKCFG_RCM_ENC 1` and stalled the same way as the SRO1 path, so the clock word was what blocked the encoder there.

The other probes: the firmware's address conversion for NoC bridge `0x54` (`0x1_1CA3_690C`) returned 1 with no address for both the heap and the frame pool (unused; the encoder wrote to the physical address as before). On the SRO1 path, `SROTOP _VHDINTFLG` went 0 → `0x1111` and SRO1's memory writer 0 (`PWCH0`) wrote 4,096 bytes of zeros while B2B1's writers 0 and 2 stayed untouched, so lines leave SRO1 but do not reach B2B1; that path stalled as before.

The test now runs the live probe on two windows, the corner (0,0) and one inside the frame (1024,512), each into half of the live buffer, records them as `LIVE_WIN` lines and saves the encoder output to `DATA/RCMLIVEn.BIN`.

```sh
build/release/rcm_lab --live RCMTEST1.TXT RCMLIVE1.BIN live
```

decodes each window with the still profile and writes `live_w0.pgm`, `live_w1.pgm` (16-bit, the decoded 14-bit values) with per-channel means.

### Video run 36: live encodes of zero samples

[Run 36](RCMTEST_VIDEO_36.txt) ([encoder output](RCMLIVE_VIDEO_36.bin)) used BULB.TXT `8996614c…`. Both live windows (0,0 and 1024,512, still profile) completed again, each in one frame (flag bit 0 at 20 ms and 23 ms, `STATUS` back to 0), each with exactly 208,896 bits. The streams are identical: the same 6-bit code repeated, three distinct byte values. `rcm_lab --live` decodes both windows without error to 34,816 samples of 0. So the encoder receives the full window of lines with their timing from the live chain, but every sample is zero after its input stage, either because the samples are zero or because live values below the still profile's `OFFSET` (2048) clamp to 0. The probe's own done test only accepted flags `0x1C` and so reported `done=0`; it now accepts bits 0 to 4. The next run encodes the inner window twice, once with the still profile and once with Bounded12 (`IN_SFT 4`, `OFFSET 0`), which cannot clamp low values; `rcm_lab --live` decodes either profile.

### Video run 37: the live tap carries zeros

[Run 37](RCMTEST_VIDEO_37.txt) ([encoder output](RCMLIVE_VIDEO_37.bin)) used BULB.TXT `79393e5d…` and encoded the inner window (1024,512) twice. Both finished (flag bit 0, `done=1`), each 48 ms after `STATUS` went to 1:

| Profile | `ENC_TOTAL_SIZE` | Bytes written | Decoded |
|---|---|---|---|
| still14 (`IN_SFT 2`, `OFFSET 2048`) | 208,896 bits (6 bpp) | 42,496 | prefix error |
| bounded12 (`IN_SFT 4`, `OFFSET 0`) | 69,632 bits (2 bpp) | 25,088, all zero | 34,816 samples of 0 |

Two bits per sample is the shortest code: every bounded12 sample is 0, so the input value is below 16 before the shift and no offset can be the cause. The encoder receives the window's line timing from live view but zero data. It also writes beyond `ENC_TOTAL_SIZE` (1.6 and 2.9 times as many bytes), so it does not stop after the window; the slots kept the extra within their halves.

The encoder's own words are not the cause: the stock still encode also has `GM_1..5` and `GM_SLOPE_0..5` at 0, `GM_CLIP 0xFFFF` and `MODE 0`.

`IM_PRO_STATTOP_Ctrl` (`0x1_1DAB_2060`) packs the control struct as follows (struct offset → register bits):

| Register | Fields |
|---|---|
| `+0x08` | 4-bit selectors from `+0x00..+0x1C` (bits 0–31) |
| `+0x0C` | 4-bit selectors `+0x20..+0x2C` (bits 0–15), `+0x30` bits 16–17, `+0x34` bits 18–19, `+0x38` bit 20, `+0x3C` bit 21 |
| `+0x10` | `+0x40` bits 0–1, `+0x44` bits 8–9 |
| `+0x20..+0x4C` | twelve windows, each 3 bits from a byte and 13 bits from a halfword at 16 |
| `+0x58` | `+0x84` bits 0–3, `+0x88` 4–7, `+0x90` 8–11, `+0x94` 12–15, `+0x8C` 16–19, `+0x98` 20–23, `+0x9C` 24–27, `+0xA0` bit 28 |
| `+0x5C` | `+0x48` bits 0–2, `+0x4C` 4–6, `+0x50` 8–10 |

The CE layer's log names follow the same order (af, flck, aeawb, hist, lbuf, `b2b0/1_in_sel`, `sro0/1_in_sel`, `first_pixel0/1`, fcs, moe, fbc, iwb0/1, zm0/1, `rcm_in_sel`), which places `sro0_in_sel` at `+0x0C` bits 16–17 and `sro1_in_sel` at bits 18–19 (1 and 0 in live idle; 1 and 1 in the stock still encode) and `rcm_in_sel` at `+0x58` bit 28. `CE_STAT_TOP_Ctrl` accepts only 0 and 1 for `rcm_in_sel`.

`IM_PRO_SROTOP_Ctrl` (`0x1_1DAA_CDC0`) writes `SROTOPCTL1` as one 64-bit word: bit 0, bit 4, bits 12–13, bits 20–21, bit 24, bit 28 and bit 32 from the struct's first seven words; `SROTOPCTL2` bits 0–1 and 8–9; and `SROTOPCTL3`. `IM_PRO_SROTOP_Ctrl_Path` (`0x1_1DAA_CEB0`) rewrites only bits 4 and 20–21. The stock still encode runs SRO1 with `SROTOPCTL1 0x00100011`; live SRO0 runs with `0x00100010`. Bit 0 is the one difference in the top words both captures cover. Its only direct caller (`0x1_1D41_4094`) passes 0, so the still path sets it elsewhere. The next run encodes the inner window twice with bounded12, the second time with SRO0's bit 0 set for the encode and restored after (`LIVE_SRO0` line).

### Video run 38: SROTOPCTL1 bit 0 selects the SRO input

[Run 38](RCMTEST_VIDEO_38.txt) used BULB.TXT `1a5e1f9a…`. The baseline window (bounded12 at 1024,512) again encoded 34,816 zero samples (69,632 bits, done in one frame, 8 ms after `STATUS` 1); this time the encoder wrote exactly 8,704 bytes, matching `ENC_TOTAL_SIZE`. With live SRO0's `SROTOPCTL1` bit 0 set (`0x00100010` → `0x00100011`, restored afterwards) the encoder never started in 120 ms: no `STATUS` change, no bits. Bit 0 switches the SRO's input (memory input for the still replay), so live SRO0 stops sending frames; it is not the encoder feed. Live view recovered after the restore.

The SROTOP output words match between live SRO0 and SRO1 in the stock encode (`SRODWCTL +0x1C`, `DDRRTCTL +0x4C`, `CHOUTCTL +0x50`, `CHOUTSTOP +0xA0` all 0). So the zeros come from inside the SRO. The next run reads all 737 words of live SRO0 (`SRO0L` lines, the same table as `SROR`, which leaves out the read-to-clear flags `_VHDINTFLG` and `_SDCINTFLG`) for a stage-by-stage comparison with SRO1 in the stock encode, and encodes a second window at 0,1024.

### Video run 39

[Run 39](RCMTEST_VIDEO_39.txt) used BULB.TXT `3c926a1d…`. Both bounded12 windows, at 1024,512 and at 0,1024, encoded 34,816 zero samples each (69,632 bits, `done=1`, no AXI errors), so the live tap is zero across the frame. The `SRO0L` lines are missing: the test cleared the "read taken" flag after the live probe instead of before it. The next build clears it first.

### Video run 40: live SRO0 against the still SRO1

[Run 40](RCMTEST_VIDEO_40.txt) used BULB.TXT `9612e521…`. Both windows again encoded zero samples. The `SRO0L` lines (all 737 words of live SRO0) compared with `SROR` (SRO1 in the stock still encode) by register name:

| Block | Words that differ | Live SRO0 |
|---|---|---|
| `SROTOP` | 1 | `SROTOPCTL1` bit 0 clear (input select, run 38) |
| `SDC[0]`, `SDC[1]` | 70 each | running (`SDCTRG 3`), interrupts on, 2984-pixel lines (`0x0BA8`) |
| `DPC` | 16 | running, window 2984 × 1992 |
| `FSHD1`, `FSHD2`, `FFC`, `CAG`, `PGAIN4` | 10, 14, 7, 3, 2 | frame geometry and gains for the 2984 × 1992 live frame |

Everything else, including every output-side word, is the same. Live SRO0 differs only in its input stages (sensor data capture, defect correction, shading), so the SRO is not what zeroes the encoder's samples. `IM_PRO_STATTOP_GetCtrl` reads back the same fields `IM_PRO_STATTOP_Ctrl` writes, so there is no hidden input select.

The next run encodes the inner window eight times. Window 0 is the baseline; each other window changes one STATTOP selector for its encode and restores it (`LIVE_VAR` lines): `sro0_in_sel` (`+0x0C` bits 16–17) to 0 and 2, `sro1_in_sel` (bits 18–19) to 1 and 2, and the unnamed 2-bit field at `+0x10` bits 0–1 (probably `pro_input_sel`) to 1, 2 and 3. The live buffer grows to 256 KiB, 32 KiB per window.

### Video run 41: no STATTOP selector brings live data

[Run 41](RCMTEST_VIDEO_41.txt) used BULB.TXT `6f1a33e2…`. All eight encodes of the inner window decoded to 34,816 zero samples (69,632 bits each, no AXI errors); every selector was restored:

| Window | Change for the encode | Result |
|---|---|---|
| 0 | none | done in 49 ms |
| 1 | `sro0_in_sel` 1 → 0 | done in 38 ms |
| 2 | `sro0_in_sel` 1 → 2 | bits written, no done flag in 120 ms |
| 3 | `sro1_in_sel` 0 → 1 (the still encode's value) | done in 38 ms |
| 4 | `sro1_in_sel` 0 → 2 | done in 40 ms |
| 5 | `+0x10` bits 0–1 0 → 1 | bits written, no done flag in 120 ms |
| 6 | `+0x10` bits 0–1 0 → 2 | done in 38 ms |
| 7 | `+0x10` bits 0–1 0 → 3 | done in 80 ms |

The selectors change the timing at most, never the data. With `rcm_in_sel = 0` the encoder takes SRO0's frame timing, but its sample input carries nothing in live view, whatever the STATTOP routing. Together with runs 38 and 40, this fits an encoder input taken from the SRO's memory-read side: in the stock still encode SRO1 runs with its memory input selected (`SROTOPCTL1` bit 0) and the readers feed the encoder, while live SRO0 takes the sensor and its readers are idle. The live tap is therefore not a route to compressed video; the encoder has to read frames from memory, the way the still encode does.

**Run 42 ([RCMTEST_VIDEO_42.txt](RCMTEST_VIDEO_42.txt)):**

FW 3.7 disassembly showed Run 41 changed `STATTOP +0x0C` bits 17:16 (`b2b0_in_sel`) and 19:18 (`b2b1_in_sel`) rather than `sro0_in_sel` (bit 20). Run 42 tested `FLR0` un-gated, `WNR0 +0x30 = 0x10`, `sro0_in_sel` (bit 20), `B2B0IN0/1 = 4`, and `SRO0IN0/1 = 4`, and dumped live `B2B0` (`B2B0L`) for the first time:

| Window | Change for the encode | Result |
|---|---|---|
| 0 | none | `done=1 bits=69632` (~8 ms encode, all zeros) |
| 1 | `FLR0` un-gated (`+0x44 = 0`, full H/V window) | `done=1 bits=69632` (~8 ms encode, all zeros) |
| 2 | `WNR0 +0x30 = 0x10` | timed out at 120 ms (`status=0 bits=0`), `SRO0 ctl1` stayed normal |
| 3 | `FLR0` + `WNR0 +0x30 = 0x10` | timed out at 120 ms (`status=0 bits=0`), `SRO0 ctl1` restored as `00000011` |
| 4–7 | `sro0_in_sel`, `B2B0IN0/1=4`, `SRO0IN0/1=4`, combined | skipped as `busy` |

FW 3.7 `0x11da63940` shows `WNR_PATH_SW (+0x30)` holds two independent 1-bit fields (bit 0 = live WNR, bit 4 = bypass/RCM), and `0x11d4c41dc` writes `0x11` (both bits set); clearing bit 0 stalled live view, proving `WNR0` is directly on the live path feeding `RCM`. Comparing `B2B0L` against working still `B2BR=0` (`RCMREGS_PS529393.txt`) also revealed a stopped gain block on live unit 0: `PGAIN2R` (`B2B +0x1900`) is stopped (`2`, `PGAINRDCTL +0x1940 = 0`) in live view whereas it is running (`3`, `PGAINRDCTL = 0x0080ffff`, gains `0x100`) in still encode, while `PGAIN2` (`+0x1800`) is stopped (`2`) in both. On `B2BTOP`, live view also sets `B2BDWCTL +0x10 = 0x10002000`, `DDRRTCTL +0x3c = 3`, `CHOUTCTL +0x40 = 0x00030000`, and `B2BTOPBNRCTL +0x88 = 1` (all `0` in still). Run 43 drops the destructive `WNR0 = 0x10` write and tests `PGAIN2R`, `sro0_in_sel` (bit 20), `B2B0IN0/1 = 4`, `SRO0IN0/1 = 4`, and non-destructive `WNR0 = 0x11` (last).

**Run 43 ([RCMTEST_VIDEO_43.txt](RCMTEST_VIDEO_43.txt), [RCMLIVE_VIDEO_43.bin](RCMLIVE_VIDEO_43.bin)) — Breakthrough: Live Hardware-Compressed Bayer Pixels:**

| Window | Change for the encode | Result |
|---|---|---|
| 0–5 | baseline, `PGAIN2R`, `sro0_in_sel` (bit 20), `B2B0IN0/1=4`, `SRO0IN0/1=4`, combined | `done=1 bits=69632` (all zeros, `2.000 bpp`) |
| **6** | **`WNR0 +0x30 = 0x11` ONLY** (keep bit 0 live, set bit 4) | **`done=1 bits=98211` (`2.821 bpp`, ~6.0 ms encode, `0` AXI errors)** |
| **7** | `PGAIN2R` + `WNR0 = 0x11` + `FLR0` + `B2B0IN0/1=4` | **`done=1 bits=98733` (`2.836 bpp`, ~8.0 ms encode, `0` AXI errors)** |

Decoding `RCMLIVE_VIDEO_43.bin` with `rcm_lab --live` confirmed real live Bayer pixels in windows 6 and 7:
- Window 6: `min 12 max 82`, 2×2 channel means `34.6 / 63.8 / 64.0 / 34.1`, row-to-row spatial correlation `0.9822`, smooth column gradient `59.4 → 38.3`.
- Window 7: `min 13 max 82`, 2×2 channel means `34.6 / 63.9 / 64.1 / 34.1` (virtually identical to Window 6, proving **only `WNR0 +0x30 = 0x11`** is needed).
- Live view stayed completely undisturbed during both encodes, and all registers restored cleanly.

Run 44 calibrates `in_sft` (`0..4`), `offset`, and `(0, 0)` origin with `WNR0 +0x30 = 0x11`, and adds a 4-frame back-to-back full-frame (`B2B0` active size, clamped to `≤ 3024×2016`, `10 MiB` per slot in `LANTERN_FRAME_POOL_BASE`) hardware RCM cadence test saving frame 0 to `\DATA\RCMFULL1.BIN`.

**Run 44 ([RCMTEST_VIDEO_44.txt](RCMTEST_VIDEO_44.txt)) — Full-Frame 23.98p Hardware RCM Confirmed:**

Four back-to-back full-frame `2976×1984` hardware RCM encodes (`WNR0 +0x30 = 0x11`, `in_sft = 2`, `bounded12`, `huff_clip = 0x0FFF`) completed at exact 23.98p cadence with zero CPU encoding and zero AXI errors:

| Frame | Bits | Bytes | bpp | `arm_to_busy` | `enc_us` | `frame_dt_us` | AXI |
|---|---:|---:|---:|---:|---:|---:|---|
| 0 | 33,042,023 | 4,130,272 | 5.59 | 33.3 ms | 26.0 ms | — | `0, 0` |
| 1 | 33,046,454 | 4,130,816 | 5.59 | 16.0 ms | 24.0 ms | 40.0 ms | `0, 0` |
| 2 | 33,047,438 | 4,130,944 | 5.59 | 18.0 ms | 24.0 ms | 42.0 ms | `0, 0` |
| 3 | 33,038,569 | 4,129,824 | 5.59 | 16.0 ms | 26.0 ms | 42.0 ms | `0, 0` |

Calibration window decode (`rcm_lab --live`):
- `w=3` (`in_sft=3`, `bounded12`): `205,741` bits (`5.909 bpp`), `min 81 max 1919`, `2×2` means `437.0 / 919.6 / 918.7 / 525.6`, `corr_h2=0.99671`, `corr_v2=0.99849`.
- `w=4` (`in_sft=4`, `bounded12`): `152,260` bits (`4.373 bpp`), `min 40 max 958`, `2×2` means `218.2 / 459.7 / 459.2 / 262.5`, `corr_h2=0.99672`, `corr_v2=0.99849`.
- `w=7` (`hstart=0, vstart=0, in_sft=2`): rows `0..43` are exact zeros; active Bayer begins cleanly on row `44` (`min 9 max 93`, `corr_h2=0.99415`, `corr_v2=0.99407`).
- Full-frame `RCMFULL1.BIN` (`f=0`, `33,042,023` bits) decoded **bit-for-bit** (`consumed = 33,042,023`, `diff = 0`) once clamping the decoder predictor to `RCM + 0xA4` (`4095`), revealing `rows 0..43 = 0`, `rows 44..1983` active (`1940×2976`, `min=0 max=9606`, `9,526` unique values, uniform `mod 4`, `2×2` means `258.6 / 544.6 / 544.1 / 309.5`, full-frame spatial correlation `h2=0.99793`, `v2=0.99782`, clean RGGB preview with zero seams/stripes/PDAF artifacts).

Key hardware calibration findings from Run 44:
1. **`RCM + 0xA4` clamps the encoder's predictor register** (not the pixel value). With `in_sft=2`, genuine 14-bit values exceed `4095` and produce categories up to 13 against a clamped predictor of `4095`; therefore 14-bit capture uses `in_sft = 2` + `huff_clip = 0x3FFF` + `still14` (`S5RV_CODEC_RCM14`), while 12-bit capture uses `in_sft = 4` + `huff_clip = 0x0FFF` + `bounded12` (`S5RV_CODEC_RCM12`).
2. **Active window origin:** `B2B0 + 0x1410` (`vstart = 44`), `+0x1414` (`hstart = 0`), `+0x1418` (`vsize = 1992`), `+0x141C` (`hsize = 2984`). Passing `(hstart, vstart)` into `RCM + 0xA8 / +0xB0` removes the 44 blank rows.
3. **`B2B0 → WNR0 → RCM` carries genuine optical-black-subtracted 14-bit linear Bayer** (`black_level = 0`, uniform `mod 4` and `mod 16` LSB distribution).

**Run 45 ([RCMTEST_VIDEO_45.txt](RCMTEST_VIDEO_45.txt)) — Clean Origin, 12-Bit/14-Bit Calibration & 6K Pipe Snapshot:**

- Setting `RCM + 0xA8/+0xB0` to `(0, 44)` eliminated all 44 blank rows (`first = 3ec4fff7`).
- `2976×1984` `bounded12` (`in_sft=4, clip=0x0FFF`, `f=0,1`): **`21,203,211` bits (`3.591 bpp`, `2.65 MB/frame`, `63.5 MB/s` @ 24p, `0` AXI errors)**; decoded bit-exact via `rcm_lab --live` (`min 0 max 3045`, `2×2` means `98.6 / 202.4 / 202.1 / 114.0`).
- `2976×1984` `still14` (`in_sft=2, clip=0x3FFF`, `f=2,3`): **`46,182,317` bits (`7.82 bpp`, `5.77 MB/frame`, `138 MB/s` @ 24p, `0` AXI errors)** at exact 23.98p cadence (`40.0 / 42.0 / 42.0 ms`, `26.0 ms` scanout).
- `PIPE6K`: `sen=1:6064x4040:bin=00010001 b2b0=0,44:2984x1992 b2b1(ref=0)=0,0:0x0 wnr0=00000001 wnr1=00000000 stat58=12e0222e` — confirming live `B2B0` stays 3K even in 6K 1x1 sensor mode while `B2B1` is completely idle.
- Run 46 tests direct `B2B1_PRCH0/1 → B2B1_M2P0/1` memory input (`B2B1TOPCTL1 +0x08 = 0x00200011`, bit 0 = 1) with `B2B_AK` (`0x1620F800`) master trigger, bypassing `SRO1` entirely so 6K `SEN 1x1` DRAM frames can be compressed in hardware to SSD.

**Run 46 ([RCMTEST_VIDEO_46.txt](RCMTEST_VIDEO_46.txt)) — Direct `B2B1` Memory Input Confirmed:**

- `B2B_MEM m=0(base)`: `done=0 bits=0 st=1 e4=0 prch_f=1,1 prch_b=0,0 ak=2 drn=1 bmon=0,0,0->3,0,0 smon=0,0->0,0 axi=0,0 chg=0` — both `B2B1_PRCH0` and `B2B1_PRCH1` finished reading all 72 rows (`prch_f=1,1`, `B2B1.INTMON1 +0x14 = 3`), `B2B_AK` drained cleanly (`ak=2`, `drn=1`), and `RCM` received VD and entered running state (`st=1`), completely bypassing `SRO1`.
- `B2B_MEM m=1..3` all stalled at `prch_f=0,0 ak=3 bmon=0,0,0->0,0,0` because enabling `B2B1_FSHD` with `FSHDCTL (+0x08) = 2` selected table-shading mode without `B2B1_PRCH2/3` shading-grid DMA. Consequently `STAT + 0x0C` (`0x00050000`), `WNR1 + 0x30 = 0x11`, `B2B1_PG2R`, `B2B1_FSHD` with `FSHDCTL = 0`, and the `B2B1_P2M0/PWCH0` tap were never exercised without that stall.
- Run 47 tested six `B2B_MEM` variants (`base+s0c+pwch`, `wnr11+pwch`, `pg2r+wnr10`, `pg2r+wnr11`, `fshd0+pg2r+pwch`, `fshd0+wnr11`) with `STAT + 0x0C = 0x00050000`, `FSHDCTL = 0` (no table DMA), `B2B1_P2M0/PWCH0` tap setup, sticky flag clearing, and extended `vhd`/`ip`/`wnr`/`s0c` telemetry.

### Video run 47: full live frames decode

[Run 47](RCMTEST_VIDEO_47.txt) used BULB.TXT `4f3128c5…`. With `WNR` switched for each encode (`LIVE_CFG wnr=1→0x11→1`), all eight live windows carry real samples, and `rcm_lab --live` decodes the bounded12 windows to a Bayer mosaic (2×2 means, inner window):

| `IN_SFT` | bpp | Max | R, G, G, B means |
|---|---|---|---|
| 0 | 7.27 | 3263 | 122.0, 230.9, 230.9, 123.5 |
| 1 | 5.56 | 1628 | 60.7, 115.2, 115.0, 61.5 |
| 2 | 4.25 | 817 | 30.1, 57.3, 57.4, 30.6 |
| 3 | 3.51 | 408 | 14.7, 28.5, 28.5, 15.1 |
| 4 | 3.05 | 204 | 7.1, 14.0, 14.0, 7.3 |

Each shift halves the values, and both greens agree. The corner window (0,0, `IN_SFT 2`) decodes too (2.47 bpp). The two still14 windows each exceeded the 32,768-byte slot. Window 5 required 33,212 bytes and window 6 required 35,345. The following windows overwrote the ends. The intact row pairs decode with the stock table in Studio. Window 5 has 66 complete rows (257,862 bits, range 511–1324), and window 6 has 62 (257,814 bits, range 0–3277). Both green means in window 6 are near 231. A complete unshifted still14 frame remains unverified.

The full-frame cadence test encoded four consecutive 2976 × 1984 frames (origin 0,44), each done with no AXI error:

| Frame | Profile | `IN_SFT` | bpp | Bytes | Encode | Since previous |
|---|---|---|---|---|---|---|
| 0 | bounded12 | 4 | 2.66 | 1,967,872 | 26.0 ms | — |
| 1 | bounded12 | 4 | 2.66 | 1,967,264 | 27.9 ms | 42.0 ms |
| 2 | still14 | 2 | 7.58 | 5,595,232 | 26.0 ms | 40.0 ms |
| 3 | still14 | 2 | 7.58 | 5,595,776 | 26.0 ms | 42.0 ms |

`RCMFULL1.BIN` holds frame 0. `rcm_lab --live` with a window line for it (`window=2976x1984 in_sft=4 offset=0 table=bounded12`, `bits=15742836`) decodes the whole frame without error: a recognisable scene, maximum 710 after the 4-bit shift, so the live samples exceed 12 bits (about 11,360 before the shift). The three frame intervals average 41.32 ms. No SSD streaming took place in this diagnostic. The sensor readout was 6064 × 4040 while the live encoder input was already 2984 × 1992. Full-width compression still requires a different route.

Only the first memory attempt completed both readers (`prch_f=1,1`, `bmon=3,0,0`, `st=1`, zero bits). Attempts 1–5 all stalled with `ak=3` and neither reader complete, including the attempt with WNR path 0x11 and no shading stage. This leaves the cause of the repeated stalls open. The old writer log was conditional on the requested variant, even when a busy P2M prevented arming. Its flags cannot confirm that any frame was written.

### Run 48 camera test plan

Use idle 6K open-gate video mode with no recording or traces running. In **Direct RAW Video → SET → Diagnostics**, run the following in order.

1. **RCM Encode Test** starts a single B2B1 memory feed before any other encoder probe. The route uses `0x00200011` with local AKICK, 36 row pairs, neutral shifts and no SRO1 reader, shading grid or auxiliary writer. WNR1 starts at the known idle state. Its valid window follows the inclusive ranges written at `0x11DA62A88` and `0x11DA62ABC` for the 544 × 72 feed. Path `0x11` is a hypothesis from live view. A failed window readback or stale interrupt refuses DMA. The test checks all reader banks, both completion flags, raw IRQ bit 0, encoder idle, bus errors and destination guards. Only `EXACT` confirms lossless encoding of this tile. The report and source/output are in `RCMTESTn.TXT` and `RCMTESTn.BIN`. A completed stream also produces `RCMB2Bn.BIN`. Use the latest report to distinguish stale files.
2. **RCM Live Test** runs separately. Each window has 128 KiB. Full frames use two 24 MiB slots, retaining the first and reusing the second only after completion. The test saves frame 0 (bounded12) and frame 3 (still14) after the timing loop. Use the sequence number from each test independently.

```sh
rcm_lab --enctest RCMTEST1.TXT RCMTEST1.BIN
rcm_lab --live RCMLIVE1.TXT RCMLIVE1.BIN windows
rcm_lab --full RCMLIVE1.TXT RCMFULL1.BIN live12
rcm_lab --full14 RCMLIVE1.TXT RCM141.BIN live14
```

Even a bit-exact tile leaves sustained throughput unmeasured. At 24p, 5952 × 2496 requires 356.5 million samples/s across the two stripes within 41.67 ms per frame, including any rearming gaps. Verify repeated full-width stripes, decoded seam continuity and SSD frame timestamps before enabling the mode.

### Run 48 results

The card matched build `2dfb2cdf…`. [The live report](RCMLIVE_VIDEO_48.txt) contains eight successful calibration windows and four completed 2976 × 1984 encodes. The decoder consumed exactly the reported bit count in all eight windows and the two saved frames. The 14-bit windows now fit. They used 274,647 and 292,320 bits. Both would have exceeded the old 262,144-bit slots.

| Frame | Profile | Bits | Bits/pixel | Encode time | Interval |
|---|---|---:|---:|---:|---:|
| 0 | bounded12 | 21,492,636 | 3.64 | 27.00 ms | — |
| 1 | bounded12 | 21,480,175 | 3.64 | 25.99 ms | 40.00 ms |
| 2 | still14 | 46,237,004 | 7.83 | 26.00 ms | 42.00 ms |
| 3 | still14 | 46,237,044 | 7.83 | 26.00 ms | 42.00 ms |

Frame 0 decodes to 0–2701, frame 3 to 0–10833. On the first Bayer plane excluding a 32-pixel border the correlation is 0.99938 and the median absolute difference after multiplying frame 0 by four is three codes. The frames came from different readouts. This checks scale and spatial agreement only. Only 2,686,592 bytes of the longer, reused `RCMFULL1.BIN` belong to this capture. The 6064 × 4040 sensor was feeding 2984 × 1992 into B2B0. This test never streamed to SSD.

[The direct memory report](RCMTEST_VIDEO_48.txt) shows WNR1 at 0x11 with the programmed window, both readers complete by 2.072 ms, no bus errors and a 0x1111 VHD event. The encoder stayed in state 1 for 248 ms without writing a bit. Its B2B1 timing generator was active (`B2BT 0100` trigger 3) with the reset 2 × 2 dimensions.

### Run 49 camera test plan

The firmware checks for a memory input (upstream node kind 1) before programming the timing generator on B2B1 at `0x11D4139AC` and SRO1 at `0x11D4C9980`. Both setters call the same driver at `0x11DAA0240`. The two-row mode at `0x11D6EEA7C` and `0x11D701CCC` gives 36 row pairs for a 544 × 72 input. The test selects PGCTL 0x11 and vertical/horizontal blanking 72/130 from the kind-4 timing cases at `0x11D725880`. The horizontal choice is the longest of the firmware alternatives. Its suitability for this synthetic tile needs a camera run.

Use idle 6K open-gate video mode. In Direct RAW Video → SET → Diagnostics, run **RCM Encode Test** once, then **RCM Replay Test** once. These are separate invocations with independent files. No live test or SSD is required. Each route checks for an idle PG before changing it, verifies the timing before DMA, and leaves trigger start to AKICK. Refusal 33 means the PG was outside the expected stopped state. Refusal 34 means the timing readback differed. Check `PG_SETUP`, `PG_RUN`, `TL`, `RUN` and `VERIFY` for each route.

```sh
rcm_lab --enctest RCMTEST1.TXT RCMTEST1.BIN
rcm_lab --enctest RCMRPLY1.TXT RCMRPLY1.BIN
```

The first route goes straight to B2B1 with WNR1 path 0x11. The second uses the earlier SRO1 → B2B1 replay setup, keeps WNR1 at the still setting 0x10 and attempts the 14-bit profile only if the 12-bit transfer completes cleanly. Only a matching source and bitstream establish lossless tile encoding. A successful route still needs repeated stripe and throughput tests.

### Run 49 results

Both [direct B2B1](RCMTEST_VIDEO_49.txt) and [SRO1 replay](RCMRPLY_VIDEO_49.txt) completed after programming the local timing generator. Each route encoded the same 512 × 64 test tile plus four tail rows in 64 µs. Both readers finished, IRQ raw bit 0 asserted, the timing generator returned to state 2 and neither transfer touched the guard. Studio reproduced all 359,812 bits and recovered all 32,768 source samples on each route. The synthetic pattern includes full-range noise. Its 10.98 bits per active pixel does not predict the rate on footage.

SRO1 also completed a second kick in 63 µs. The logged 14-bit mismatch came from the old verifier ignoring the 2,048 offset. Using `min(65535, sample + 2048) >> 2` on every sample, including the zero padding, reproduced all 364,366 bits. The offset clips highlights. The 12-bit profile uses offset zero.

### Run 50 camera test plan

1. Set the camera to 6K open gate at 24p or 23.98p. Enable Experimental in Lightbulb settings. Use a textured, steady subject for the initial overlap check.
2. Open Direct RAW Video → SET, mount a USB 3 SSD and choose Stream (USB SSD). Select 6K Full Readout first, then HW RCM 12-Bit (6K test). The crop locks to 2.39:1 Scope.
3. Press REC and allow time for the startup check. Capture a short clip with motion, stop normally and check that live view returns. Use the updated Studio for decoding. Preserve the SD card LBLOG and RAW sidecar together with the SSD clip. On a refusal, preserve LBLOG even if no clip opened.

The recorder measures the overlap in packed mode, then captures two 3072 × 2504 word planes with P2M shift zero. RCM uses the tested four-bit shift to preserve the top 12 bits. Eight extra input rows provide trailing timing margin. The output is 5952 × 2496, typically split at column 2992 with horizontal starts 8 and 12. The split uses the measured seam, rounded up to 16 columns within the overlap. Both stripes start with zero predictors. Before opening the file, the recorder compares each meaningful encoded bit against the actual input by software prediction. It logs the two bit counts, hardware times and comparison results under `RCMSCOPE`. Recording skips the software pass and checks the reader, encoder and guard on each stripe.

The S5RV codec 18 profile 2 header is `s5rv_rcm_pair_t` in `include/s5rv_planes.h`. The two bit counts exclude padding. The first stream starts at payload offset `skip`. Each stream rounds up independently to 4096 bytes. SSD DMA owns the submitted prefix and data until acknowledgement. The recorder can start a left stripe in a free region during that transfer. An oversized high-slot frame retries in the full arena. The sidecar reports `RCM_REENCODES` and `RCM_FAILED`.

At 24p the two reader passes must process 369.2 million input pixels per second including trailing rows. The active output is 356.6 million pixels per second. Eight bits per pixel would require about 357 MB/s before padding and audio. The menu uses this planning estimate. Check actual frame timestamps, both stripe decodes, the seam and right edge, SSD wait time and drops before claiming sustained recording.

### Open gate camera test plan

Run 50 (RAW389) recorded 530 frames at 23.976p with no drops. Both startup stripes matched bit for bit. Encoding averaged 23.8 ms per frame at 180.3 MB/s. Open gate uses the same recorder at full height.

1. Use the same camera setup as run 50: 6K open gate at 24p or 23.98p, Experimental on, Stream (USB SSD), 6K Full Readout, then HW RCM 12-Bit (6K test).
2. Set the crop row to Full. The status line reads "Experimental open gate". 2.39:1 Scope still works as before.
3. Press REC and wait for the startup check. Record about 20 seconds with motion, then stop normally. Keep the SD card LBLOG and RAW sidecar together with the SSD clip. On a refusal, keep LBLOG even if no clip opened.

Changes from run 50:

- **Capture:** both planes hold all 3968 rows (2 × 3072 × 3968 words, 46.5 MiB in the frame pool). The readers fetch 3976 rows. The 8 trailing rows run into the next plane or the pool tail; they are read but never encoded. The encoder window covers 3968 rows.
- **Output arena:** the two word banks leave no room in the frame pool for compressed output. Output goes to a 71 MiB arena at 0x1_F200_0000, directly above the resident block (`LANTERN_RCM_TOP_BASE`). No stock mode in the surveys wrote this region, and it stays below the firmware data at 0x1_FCF0_0400. The high slot starts at 24 MiB, and each slot holds a worst-case 16 bits per sample frame. The recorder registers the arena with `kern_ssd_set_rcm_arena` for the take and clears it afterwards. HDMI and Wi-Fi were never surveyed for writes there.
- **Sidecar:** it adds `RCM_HEIGHT=3968` and `RCM_ARENA=TOP`. The file is codec 18 profile 2 at 5952 × 3968, and Studio decodes both heights.

Timing estimate: 2 × 3072 × 3976 is 24.4 million reader pixels per frame. At the encode rate of run 50 (about 640 Mpx/s), that is about 38 ms of the 41.7 ms frame interval. At run 50's 4.05 bits per pixel, open gate writes about 287 MB/s. 8 bits per pixel would need about 567 MB/s. Before claiming sustained open gate, check `RCMSCOPE` encode times, drops, both stripe decodes, the seam and the bottom rows.

### Run 51 results: open gate refused at the startup check

The [log](RCMSCOPE_OG_51.txt) shows open gate (crop 0) refused before a file opened. The first left stripe ended after 3 µs with no bits. PRCH1 (odd rows) raised flag `0x100`, the reader-fault signature of runs 16, 29 and 32. A 2.39:1 take later in the same session (RAW390) recorded 439 frames with no drops. It took 23.8 ms per frame, wrote 161.7 MB/s and matched both stripes.

The height is an unlikely cause. The stock still replay programs 2004 row pairs (`0x7d4`) into the same readers and link (PRCH `+0x84`, AKICK `+0x404`). Open gate uses 1988. Both takes used the same source address and every other register value. The remaining difference is the destination. Open gate wrote to 0x1_F200_0000 in top memory, where no ISP transfer had written before. CPU writes there work.

Run 52 later showed that top memory works (see below). To tell the two causes apart in one take, the build used for run 52 did the following. Open gate first encodes the left stripe into a spare frame-pool region after the word banks. It then runs the normal check into the top arena. `RCMSCOPE: pool probe` gives the pool result. Error -14 means the pool accepted the stripe and top memory refused it. Every failed stripe also logs its source and destination addresses, encoder status, AXI error words, bus responses, banks, triggers, link and timing states, and guard. The probe takes the room the audio buffer used, so open gate records without audio in this build.

### Run 52 results: first open-gate clip

The pool-probe build recorded RAW391 at 5952 × 3968 ([log and sidecar](RCMSCOPE_OG_52.txt)). The pool probe and both top-arena stripes matched the sensor data bit for bit (47,634,449 and 47,189,052 bits). RCM therefore writes to top memory, and run 51's refusal was a one-off. The clip has 554 frames and 33 drops in 24.5 s. It averaged 261.6 MB/s, about 4.0 bits per pixel, or 3.0:1 against 12 bits. Studio with the 3968-row check decodes frames 0, 1, 277 and 553. Each takes about 285 ms on one CPU thread.

The stripes took 17.5 and 16.3 ms (about 680 million reader pixels per second), 33.8 ms in total. The encode average was 36.4 ms (maximum 50.1 ms), with 23 frames over budget and 33 stale captures. The 24 MiB low slot caused the gap. A low frame's right stripe could reach 0.25 + 5.7 + 23.3 MiB, into the high slot. The recorder therefore waited for the previous frame's SSD write (22.96 ms average) before every low right stripe. The arena is now 94 MiB, ending at 0x1_F7E0_0000. Each 47 MiB slot holds a worst-case frame, so encoding never waits for the SSD. The pool probe is removed and audio returns. Failed stripes still log the full register state.

Expect about 34.5 ms per frame, leaving about 7 ms of the 41.7 ms interval. If drops remain, the next steps are starting the left stripe before the capture completes and testing a faster encoder clock word.

### Run 53 results: drops follow HUD draws

With whole-frame slots, RAW393 ([log and sidecar](RCMSCOPE_OG_53.txt)) recorded 532 open-gate frames with 5 drops in 22.5 s, with audio. The SSD averaged 232 MB/s. Encoding averaged 35.8 ms (maximum 38.0 ms), with no frames over budget and no SSD waits. The preflight stripes took 17.4 and 17.9 ms. All five drops were stale captures right after a HUD draw (`SEN_RETRY_AFTER_HUD=5`). A draw costs up to 6.3 ms and does not fit beside 35.8 ms of encoding. Once encoding fills the frame, the HUD is still forced every 2 s, and each forced draw cost the next frame.

The CPU only polls while a stripe encodes. A 6K RCM take now registers its HUD draw with `kern_rcm_scope_idle`. The draw then runs once during the next frame's left stripe (about 17 ms) and adds nothing to the frame time. The display lags one frame. A stop requested from that draw ends the take on the next frame. The final HUD after REC still draws directly.

Studio decoded RAW393 at 5952 × 3968 but could not play it at 24p. A frame took about 285 ms to decode and 105 ms for the half-resolution preview, with four player workers. The RCM decoder now finds each prefix with one table lookup instead of a bit-by-bit search. For small differences the table entry also holds the decoded difference. A test compares it with the bit-serial reference on valid, flipped and truncated streams, including error messages. The two stripes decode on separate threads, and the half-resolution preview uses row bands on several threads. The player runs up to six workers. On an 8-core Ryzen 7 6800HS one frame now takes 56 ms to decode and 24 ms to preview, and six workers sustain 31 frames per second.

## 9. Rerunning the still trace

1. Load the test BULB.TXT through Studio. Use normal single-shot photo mode with RAW enabled. Leave Mirror, Direct Movie, Memory Survey and Trace Live Sensor off.
2. Open **Direct RAW Video → SET → Diagnostics → Trace RCM Still → SET**. Hold AF-ON to hide Lightbulb. The yellow dot is suppressed during this trace.
3. Within 15 seconds of hiding, take one RAW photo with the shutter. Wait for the card activity light to settle. Hold AF-ON to return.
4. Press SET to reopen settings, then SET on **Save RCM Trace**. Keep the matching RW2, `DATA/RCMTRACE.TXT` and `DATA/RCMREGS.TXT` before repeating. The next save replaces the trace. Save even if no new size was seen.
5. Run the lab comparison above. It checks for a new hidden result in the same slot with both widths, both bit counts and the expected 32-byte-aligned destination spacing. For PS529380 that spacing was 12,744,544 bytes. Check both channel counts, trigger histories and the upstream nodes before identifying a reader. The sample selector is evidence of routing at that instant only. Check earlier transitions too.

The passive observer checks firmware instructions and base literals before arming. It reads STATTOP configuration, range-checked front context fields and the input configuration described above. It never follows DMA addresses or accesses the potentially clock-gated RCM block. After a visible baseline for each slot, the loop requests 5 ms sleeps while hidden and 1 ms sleeps for 1.2 seconds after each shutter edge or rising IRQ enable. Actual scheduling gaps can be longer. Shared changes appear on slot 0. Returning to the UI, reaching 15 seconds or logging 48 entries freezes the buffer. Only an explicit visible save writes the trace. `MAX_GAP_MS` measures the longest observed interval between hidden polls. `UNSTABLE` counts skipped context reads and `FULL=1` means the buffer filled. A short-lived result may escape polling. A missing match does not establish that the hardware is unavailable.

Before any encoder writes, establish input routing, peripheral ownership, a bounded destination with guards and a recovery path. Then compare a single compressed stripe against the **same input samples** from an uncompressed capture. Verify all 12 bits before timing sustained two-stripe capture alongside live view and SSD writes. The separate 10-bit P2M idea remains untested.

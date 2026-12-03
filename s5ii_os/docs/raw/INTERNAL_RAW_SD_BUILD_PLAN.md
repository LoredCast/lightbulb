# Internal RAW to SD — build plan (working draft)

**Date:** 2026-11-28  
**Goal:** record internal RAW to a working SD card on the DC-S5 II, independent of the stock menu path. Custom encoder, custom recorder, and persistent writes are in scope for research/design.

**Status:** design synthesized; host-side container and T1 payload verified. Camera tests are pending because the body is absent (`04DA:2370`). The three remaining gates are Stage 0 (1080p RAW front-end), PWCH tap safety, and DFS throughput.

---

## 0.1 Final synthesis — the three viable paths

| Rank | Path | Target | Why | First gate |
|---:|---|---|---|---|
| **1** | **Table-patch stock ProRes RAW** | 1080p 23.98p 12-bit RAW **HQ**, ~250 Mbps / ~31 MB/s, MOV `aprh` | Uses live-proven ProRes encoder/muxer; fits SD with huge margin; six-location / seven-word RAM patch | Stage 0: does the RAW front-end feed a 1080p Bayer frame? |
| **2** | **Custom uncompressed RAW recorder** | 1080p 12-bit 24p 74.6 MB/s; 2K 12-bit 24p 79.6 MB/s | No encoder dependency; simple S5RAW container; fits V90; NEON packer | PWCH tap + DFS 80 MB/s |
| **3** | **3K 24p compressed RAW** | 2.8K-ish 2976-wide, 10/12-bit selectable, 47–76 MB/s compressed | S9 developer demo; higher resolution; codec/losslessness unverified | ~2.3–2.8:1 at 12-bit + 6K downsample |

**Path 1 is the best effort/reward.** The S5 II already contains the RAW encoder, profiles 8–11, MOV `aprn`/`aprh`, and FHD ProRes 422/HQ is live-proven. The main missing pieces are a 1080p RAW quality record, proof that the RAW front-end follows the FHD raster class, and recorder/profile acceptance. The table patch supplies the first; Stage 0 must prove the second; a short clip must prove the third. If Stage 0 shows the RAW front-end cannot feed 1080p, fall back to Path 2.

**Path 2 is the least stock-dependent fallback.** It does not depend on the stock recorder, encoder acceptance, or IIX code, but it still depends on the PWCH tap, a 1080p/2K sensor readout, and a measured ≥90 MB/s DFS path. Those are not yet proven. If Stage 0 shows the sensor/PWCH path cannot deliver 1080p, the fallback must use the nearest **native** readout (e.g. 4K/C4K crop) and a correspondingly higher SD rate or compression; a pure 1080p P2M crop does not create a 1080p sensor mode.

**Path 3 is the quality stretch.** It matches the S9 developer claim only if a codec can sustain ~2.3–2.8:1 at 12-bit and the S5 II can produce a full-frame 2.8K downsample (no crop). The S9 format is proprietary; “lossless” is a developer claim, not independently verified, and the 47–76 MB/s rates are from ~3 s clips with the bit depth unstated. It is not the first build.

### Tap architecture (from the PWCH audit)

```text
SEN → SENTOP/LDIV → P2M crop → PWCH[ch] (0x16007000 + ch*0x100)
  → DRAM raw buffer (16-bit containers, PWLSIZE = 2 × width)
  → PRCH[ch] (0x1600F500 + ch*0x100) → ISP/encoder
```

- Tap at PWCH after PWF; read `PWSAA[0]`; invalidate D-cache; copy. The PWCH buffer is **16-bit containers**, not packed 12-bit.
- Geometry from PRCH: `PRHSIZE`, `PRVSIZE`, `PRLSIZE`; confirm which heights (2008×1344 vs 2008×1376) drive the live stream.
- Stock SEN uses one active address per channel (`PWSAA[0]`), not the 4-bank ring.
- Live-view snapshot: 2008×1376 output/ROI with a 2008×1344 field, 16-bit containers, stride `0xFB0`; PWCH has no frame header (inferred from register layout).
- Pack 16-bit to 12-bit in the tap/writer; 1080p24 16-bit is 99.5 MB/s (borderline), 12-bit is 74.6.
- Safest proof order: **(1)** passive PWF copy with zero writes; **(2)** same-value `PWCHINTENB` write/read, then `PWSAA[0]` write/read/restore on a **confirmed-idle** channel with `PWCHTRG=0`; **(3)** only then a one-frame takeover on the smallest active stream. `ch7 = 251×168` is plausible but unproven (the descriptor id is 8, maybe a downstream thumbnail), and ch7 is probably active. Use ≥8 MiB DMA-safe scratch, not 251×168, and snapshot/restore every PWCH/PRCH register.
- Do not repoint the stock DMA for sustained capture; copy passively into a custom ring.

**Tap raster vs output raster.** The only live PWCH snapshot is 2008×1376 (or a 2008×1344 field), not 1920×1080. At 12-bit packed, 2008×1376×24 = **99.5 MB/s**, above a V90 floor; 2008×1344×24 = **97.2 MB/s**. A 1080p/2K tap requires a real 1080p/2K sensor mode or a P2M crop that produces it; a downstream SRO downscale does not reduce the PWCH tap rate. Do not call Tier A safe until the tap raster is measured.

| Tap raster | 12-bit 24p | Fit |
|---|---:|---|
| 1920×1080 | 74.65 MB/s | V90 with ~17% post-overhead margin |
| 2048×1080 | 79.63 MB/s | V90 with ~10–12% post-overhead margin |
| 2008×1344 | 97.2 MB/s | above V90; needs compression or a smaller tap |
| 2008×1376 | 99.5 MB/s | above V90; needs compression or a smaller tap |

### Persistence (if cold-boot autoload is required)

1. **T1 volatile** — op-0x66 payload; no flash/NAND; battery pull restores the RAM patch. The stock quality setter still writes `eep_ow`; dump/Reset. Build the recorder here first.
2. **T2 H2 warm-switch** — marker survival; no NAND; cheap de-risk.
3. **T5 hardware programmer** — prerequisite for any T3/T4 recovery; donor-body first.
4. **T3 stage-1 block-1** — replace the `usermain` entry (`0x32630`) with a **`B`** to a stub in the `0x2064D..0x301FF` zero run (or replace the `usermain` pointer at `0x322C8`). A `BL` is wrong: it clobbers `x30` before the prologue saves it. One 128 KiB erase block (inferred from code; ONFI must confirm; a 256 KiB erase block would swallow block 0), erase + 64-page rewrite. Address-feasible, but boot-critical and not install-proven.
5. **T4 loader1** — not required; highest risk; separate recovery/boot-menu project.

**Current state:** everything is volatile as of now. T3/T4/T5 are design options that have not been tried.

Before any **boot-critical** NAND write: E3 volatile DRAM rehearsal, E5 NAND read API, E6 full dump; then E7 first non-critical gap-block write/erase, and E8 donor block-1. No SD autoload exists; stage-1 has no SDHCI/FAT. A stage-1 stub must embed a small payload, load from the NAND gap, or patch app-start to wait for DFS.

---

## 0. Target ladder

Rates assume one Bayer sample per photosite, packed bits, active raster, no container overhead. Add ~1–3% for headers/index/filesystem. “Camera path” is the measured ~90–110 MB/s in-camera write rate, not the 312 MB/s UHS-II bus ceiling.

| Tier | Mode | Raw MB/s | 2:1 | 3:1 | Fit |
|---|---|---:|---:|---:|---|
| **A — first proof** | 1080p 12-bit 24p | **74.6** | 37.3 | 24.9 | V90 +20.6% payload-only, **only if the tap is 1920×1080** |
| **B — flagship** | 2K 12-bit 24p | **79.6** | 39.8 | 26.5 | V90 +13.0% pre-overhead; 2K is a P2M crop, not a stock raster; row 3,072 B, record 811×4 KiB |
| **B2 — PAL** | 2K 12-bit 25p | 82.9 | 41.5 | 27.6 | V90 +8.6% headroom |
| **B — compressed** | 1440p 12-bit 25p | 138.2 | **69.1** | 46.1 | V90 +30% if true 2:1 |
| **C — stretch** | 1440p 14-bit 24p | 154.8 | **77.4** | 51.6 | V90 +16% if ≥1.92:1; 14-bit is not in the v1 container |
| **D — UHS-II** | 1440p 12-bit 30p | 165.9 | **82.9** | 55.3 | 100 MB/s +20.6% |
| **S9-style 2.8K** | 2976×1984 24p 12-bit | 212.7 | 106.4 | **70.9** | custom codec; S9 76 MB/s claim unverified |
| **S9-style 2.8K 65:24** | 2976×1098 24p 12-bit | 117.7 | **58.9** | 39.2 | custom codec; S9 47 MB/s claim unverified |
| **E — 4K stretch** | 4K 10-bit 24p | 265.4 | 132.7 | **88.5** | only ~110 MB/s path, +24% at 3:1 |
| **F — not SD** | 4K 12-bit 24p | 318.5 | 159.3 | 106.2 | SSD/HDMI |
| **G — not SD** | `0x3E5` 1989 Mbps | 248.6 | — | — | 2.26× camera path; raster unresolved (C4K/UHD vs 5.7K), not a 1080p/2K proxy |
| **H — not SD** | 5.7K encoded 2215–2769 Mbps | 277–346 | — | — | 2.5–3.1× camera path; **encoded**, not sensor raw |

Rows G/H list **encoded ProRes** bitrates, not raw sensor rates. A 5.7K 12-bit 24p sensor stream is ~624 MB/s; 16-bit is ~831 MB/s. Do not apply 2:1/3:1 to the encoded numbers.

**Margins in the table are payload-only.** Add 1–3% for container/filesystem overhead: Tier A becomes 75.5–76.8 MB/s (~17% below a 90 MB/s floor, not 20.6%); 2K becomes ~10–12% headroom; 2K25 becomes ~5–7%, which is not a comfortable V90 margin. **Recommended first proof:** Tier A — 1080p 12-bit 24p, 74.6 MB/s payload, no compression assumptions; gate on a measured ≥90 MB/s path. It proves the whole chain: RAW tap → frame queue → container → DFS → SD. **Flagship target:** Tier B — 2K 12-bit 24p, 79.6 MB/s, only ~13% V90 headroom but a cleaner 3,072 B row and 811×4 KiB record; it needs a card/path measured ≥90 MB/s.

**Best image if a true 2:1 lossless codec is available:** Tier B — 1440p 12-bit 25p at 69.1 MB/s. This is 1.78× the pixels of Tier A with 30% margin, but only if the codec actually sustains ~2:1 on noisy Bayer.

**Highest-quality stretch:** Tier C or D. These need a measured 100+ MB/s card/path and a codec that hits ~1.9–2.0:1; they are not V90-guaranteed.

**4K:** only Tier E (4K 10-bit 24p 3:1 at 88.5 MB/s DCI) is close, and only on a measured 110 MB/s path. On a 90–92 MB/s card it has ~0–3% margin after overhead; not recommended. 4K 12/14-bit is SSD/HDMI-only.

---

## 1. Architecture

```text
Sensor -> SLVS-EC -> SEN/P2M/PWCH DMA ring
                               |
                               v
                    RAW frame tap (custom task)
                               |
                               v
                 Frame queue (double/triple buffer)
                               |
                               v
          Encoder/container (uncompressed or 2:1 lossless)
                               |
                               v
                 DFS writer (OSAL context, chunked)
                               |
                               v
                        SD card (V90 / UHS-II)
```

### 1.1 Encoder (NEON packer)

- 12-bit packed two pixels per three bytes; 2K row stride 3,072 B; 1080p row 2,880 B.
- 2K12-24 payload = 3,317,760 B; with 4 KiB header = 3,321,856 B (`0x32B000`), exactly 811 × 4 KiB. 1080p12-24 payload = 3,110,400 B; record = 3,117,056 B (`0x2F9000`).
- ARM NEON packer: target ~0.5–1 cycle/pixel; 2K24 is then roughly 2–4% of one A53 at 1.2 GHz, plus load/store and CRC. Measure; a 9–18% figure requires ~2–4 cycles/pixel.
- Scalar pack is 4–6 cycles/pixel; usable fallback.
- No compression in v1. Optional DPCM+Rice is v2 for 1440p.
- Buffer traffic at 2K24 ≈ 0.48 GB/s; inside LPDDR4, but cache/uncached aliases matter.
- Container is the custom `S5RAW`: 4 KiB superblocks + 4 KiB frame headers + payload + CRC-protected index. There is no footer. CinemaDNG is an export format, not the first writer.
- Stock ProRes RAW plugin at 2K is an opportunistic parallel track (~35 MB/s nominal), not the v1 dependency.

### 1.2 Components

1. **RAW tap** — copy Bayer frames from the PWCH ring without breaking the stock ISP/recorder. Needs ring ownership, frame-done interrupt, cache maintenance, overflow handling.
2. **Frame queue** — 2–3 frames in DRAM; backpressure when the writer stalls.
3. **Encoder/container** — Tier A can be a simple header + packed 12-bit frames + index; Tier B/C need a lossless codec (DPCM+Rice or fixed-rate block).
4. **DFS writer** — OSAL-context task; `DFS_Open/Write/Seek/Close`; 64 KiB writes are proven, 1–4 MB single calls are unproven. Use a short-write loop and a final index.
5. **Launch/persistence** — start with volatile op-0x66/H2; later H2 survival, then NAND/stage-1/boot-chain if persistent autoload is required.

---

## 0.5 Recommended path — table-patch the stock ProRes RAW encoder

This is the **lowest-effort candidate for a usable internal RAW file on SD**, but it is a byte-verified candidate, not an end-to-end result: the 1080p RAW front-end, recorder/profile acceptance, and `aprh` muxing remain gates. It does not write a new encoder and does not use `mov_test`. It repurposes the existing RAW record `0x0158` and descriptor `0x3B1` to a 1080p 23.98p 12-bit ProRes RAW **HQ** mode at ~250 Mbps (~31 MB/s), using the stock ProRes encoder, MOV muxer, and DFS sink. The pair is the class-4/profile-`0x42`/tag-`RDG` HQ tier; the adjacent class-3/profile-`0x43` family (`0x3B3`–`0x3B6`) is the likely standard tier, but its master mapping is unverified.

### Target

```text
1920×1080, 23.98p, 12-bit ProRes RAW HQ
~250 Mbps / ~31 MB/s
MOV, sample entry aprh
```

Why this fits: the S5 II already live-produces FHD ProRes 422 at 151 Mbps and FHD HQ at 227 Mbps on SD. 250 Mbps is 10% above the proven 227 Mbps FHD HQ clip and far below the 400 Mbps All-I path; it is a target, not a cap or a proven rate. The validator accepts 320–7280 × 240–4288 (16-aligned; 1080 special-cased); profiles 8–11 and Bayer 0–3 are present. The target `0x0158` row is intended/inferred 12-bit (`w9=2` is consistent, but the historical 16-bit label is contested); the full profile/bit-depth table is not enumerated. The MOV muxer knows `aprn`/`aprh`.

### Six locations, seven 32-bit words (volatile)

| # | Layer | VA | Stock | Proposed |
|---|---|---|---|---|
| 1 | Master record `0x0158` | `0x10FA52138` | `w2=0xA, w5=2215` | `w2=4 (FHD), w5=250` |
| 2 | Descriptor `0x3B1` | `0x11E6CA8D8` | `+0x18 = 0x840637C0` (2215 Mbps) | `+0x18 = 0x0EE6B280` (250 Mbps) |
| 3 | Four-ID reject predicate | `0x1_1D063FCC` | `mov x1,#0x243` | `mov x1,#0x241` (remove `0x0158` from the four-ID reject set) |
| 4 | NTSC whitelist P001 sentinel | `0x1_1E75722C` | `0x0000FFFF` (sentinel pair: `0xFFFF`, then its second u16 `0x0000`) | `0xFFFF0158` (u16 `0x0158`, then `0xFFFF`; P002 at `0x1_1E757230` untouched) |
| 5 | UI template hidden alternate | `0x1_0FA016D8` | `0x81EF / vis=1 / pad=1` | `0x0158 / vis=1 / pad=1` |
| 6 | ProRes format buffer | `0x1_0F9F_EF48` | bytes `0b 00 04 00` (fmt `0x000B`, vis `0x0004`) | bytes `09 00 04 00` (fmt `0x0009`, vis `0x0004`) |

All six locations are RAM writes (seven 32-bit words). The patch itself does not write flash/EEPROM/calibration/sensor/boot-chain, and the code write needs an I-cache invalidate. **However:** selecting and confirming ProRes + a quality calls the stock setter, which writes `eep_ow+0xF0C6` (format) and `eep_ow+0xFB80` (quality); Stage 3a proved this survives a battery pull. Dump `0x1_0F81_F0C6`/`0x1_0F81_FB80` before and after, and use stock Reset to restore. T1 is **lower-risk, not risk-free**: a runtime hang and persistent menu side effects are possible.

**User step after the payload:** the payload exposes ProRes (`fmt=9`) and the `0x0158` quality; it does **not** commit the active format. Select ProRes and the new quality in the menu, then confirm `active_fmt=9` and active quality `0x0158` before recording. This is the Stage 3a sequence, not an automatic switch.

**Ready-to-run T1 artifact:** [`patches/prores_raw_patch.S`](../../patches/prores_raw_patch.S) assembles to `build/prores_raw_patch.bin` (392 B, cave limit 720 B). It restores the stock op-0x66 handler, cleans its D-cache line, applies the seven words, cleans each D-cache line, invalidates I-cache twice, writes marker `0x50524150`, and returns through `0x1_1FCF02D4`. The gate word is written last. This is still **not** proof of cross-core synchronization: run only in quiescent Service Mode, no recording/playback, and treat runtime visibility as unproven. The verifier enforces exact store order, all 8 D-cache cleans, two `ic iallu`, no calls, and the return branch. Build and check it with:

```bash
make prores-patch verify-patch s5raw-test
python3 tools/preflight_prores_raw_patch.py   # live read-only check; camera absent today
```

**Byte-verification warning (must pass before any patch):**

- Master `0x0158` and descriptor `0x3B1` stock values are confirmed: `[0x158,9,0xA,0,1,0x8A7,1,2,3,2]` and `0x840637C0`.
- The gate immediate is at **`0x1_1D063FCC`**, not `0x1_1D063FD0`; `0x1_1D063FD0` is the `tst`. The predicate is `0x1_1D063FB0`: it returns true for IDs `0x0157/0x0158/0x015D/0x0160`; mask `0x243→0x241` removes only `0x0158`. It is a shared predicate with 12 callers, not a general allowlist.
- `0x1_0F9F_EF48` holds bytes `0b 00 04 00` in both the static dump and live Stage 3a. As a little-endian u32 that is `0x0004000B`, not `0x0B000400`; write bytes/u16 fields, not a byte-swapped word. The earlier `0x1F9FEF48` address was wrong (missing `0x0F`).
- **P001 is a flat u16 scan, not a fixed-pair array.** The parser at `0x1_1D001820` reads `ldrh` values and stops at the first `0xFFFF`. Writing u32 `0xFFFF0158` at `0x1_1E75722C` produces u16 values `0x0158` then `0xFFFF`; the next table at `0x1_1E757230` (`0x01F9`) is untouched. If the lookup is for another ID, it sees `0x0158`, then stops at the sentinel. This insertion is safe and preserves the stock duplicate at `pair[10]`. It adds the low ID only; Proxy must be OFF. **Alternative if proxy/bit15 support is required:** replace the zero-loss duplicate `pair[10]` at `0x1_1E757108` (`0x0038/0x8038`) with `0x0158/0x8158`. Do not do both.
- UI `0x1_0FA016D8` stock `0x81EF/1/1` is the hidden bit-15 alternate of the visible `0x01EF` slot at `0x1_0FA016C8`; replacing it with `0x0158/1/1` preserves the visible `0x01EF` entry and adds a new candidate.
- All addresses must be re-read from the exact FW 3.7 dump and backed up before a run. The dump's chunk 0 has an FNV mismatch; the master, UI, and `fmt` bytes are coherent with the CSV/template but must be re-read live. `tools/preflight_prores_raw_patch.py` does this read-only check, including the full 720-byte cave and its hash/nonzero count.

### Stage 0 live read (read-only, before the patch)

1. Stock FHD ProRes 422 (`0x01EF`) selected: read the candidate format block at `0x171500B0`/`0x171500B4` (low16 width/height), plus `active_fmt` and active quality.
2. Stock 5.7K MOV/RAW-class mode: read the same block. If the width/height fields track the raster, the block is a usable oracle; if both read the same or are unmapped, trace `0x1_1F524B90` (the 0x70-byte row builder) instead.
3. If the block tracks raster, apply the patch, select ProRes + `0x0158`, and read it again. Accept only if it reports 1920×1080.
4. If the block does not track raster, do not start a recording; the 1080p RAW front-end is unproven. Fall back to Path 2.

### Why this avoids the `mov_test` failures

- It uses the normal UI/recorder path, so `mode+0x90` is set from the quality/container record.
- `w2=4` is the FHD raster class (`0xA` = 5.7K), so it makes the `f2 > 4` USB gate return false and selects FHD mode codes downstream. That is not yet proof that the ProRes width/height producer follows it; Stage 0 must close that link.
- 250 Mbps is below the `>799` USB gate and below the proven 400 Mbps path.
- It keeps the stock recorder/muxer, so the 10 s reserve/buffer and `aprh` muxing are handled by the stock code.

### Staged proof

| Stage | Action | Pass |
|---|---|---|
| **0 — read-only** | Trace the ProRes init-param width/height source. The validator `0x1_1F5270C0` accepts width 320–7280, height 240–4288 (1080 special); caller A reads u16 at `[x24+0x14/+0x16]`, caller B at `[x4+4/+6]`. Does the producer derive from master `w2=4` / a 1080p raster, or a RAW-specific 5.7K/C4K table? | Actual encoder input is 1920×1080 Bayer: geometry, stride, packing, and buffer ownership all match. A block merely reporting 1080p is not enough; if not, stop |
| **1 — table patch, no recording** | Apply the six-location patch (seven 32-bit writes); verify validator accepts `0x0158`, menu entry appears, `fmt=9`/quality reads back; check the live UI buffer `0x1_0F9F_F098` entry has id `0x0158` and `vis=4`; dump `eep_ow` before/after | no recorder start; no NAND/flash write; note the stock quality setter writes `eep_ow` |
| **2 — short clip** | 3–5 s on V90. First lens cap for container validation; then a detailed scene for rate validation. Validate MOV/`aprh`, 1920×1080, 23.98p, 12-bit, actual bitrate, clean `moov` | no buffer-full stop; stock recorder unaffected |
| **3 — optional** | 1080p29.97 std (311 Mbps), 1080p HQ (373–466 Mbps), 2K if width override | V90 measured |

### Unknown / risk

- **1080p Bayer tap:** the encoder accepts 1080p, but the RAW front-end must feed it a 1080p Bayer frame. **Stage 0 is not closed.** The master `f2=4` class selects FHD mode codes downstream (`0x1_1D038000` and the `0x1_0FA6F930` raster table are positive evidence), but the ProRes init-param width/height are read from a separate message/format block, not directly from master `w2`; the candidate source is the low16 of `0x171500B0`/`0x171500B4`. Closing Stage 0 requires a read-only, live comparison of that block on a stock FHD ProRes mode vs a 5.7K RAW mode, or a trace of the message builder. Merely passing the validator does not prove the raster changed to 1080p. **Configured dimensions are not sufficient:** verify the actual encoder input geometry, stride, packing, and buffer ownership. A metadata-only 1080p report is a fail, not a pass.
- **`doBootActivate` infinite wait:** a failed RAW codec boot can hang; battery pull. Short clip, V90, clean stop.
- **UI label:** `0x0158` may be blank/cosmetic; use the hidden slot.
- **Persistence:** the table patch is volatile, but the stock menu **does** save `fmt=9`/quality in `eep_ow` (Stage 3a proved it survives a battery pull). After reboot the stock gate rejects `0x0158`, but the saved setting remains. Before any battery pull, return format/quality to stock or run stock Reset. A permanent unlock needs a boot hook + table patch; no working boot hook exists.

### S9 Magic Lumix — reference, not a port

The S9 precedent is real as a developer demo, but it is **not a released, open, independently measured, or portable implementation** (checked 2026-11-28):

- closed-source; base installer promised free, pro features Patreon early access; firmware-version-specific (2.1 target, 2.0 dev unit); no public installer/binary/source/samples and no independent RAW samples;
- install is a **one-time USB app activation** (Mac Apple Silicon first) then SD autoload; the developer says it is “not a firmware update,” but the exact persistent mechanism is undisclosed. Do not model it as a standard `.bin` flash;
- **2.8K-ish 2976-wide RAW** is developer-claimed: 10/12-bit selectable, 24p only, full-frame **6K downsample (no crop)**, proprietary format, converter pending; rates are **47.02–76.19 MB/s** from ~3 s clips, and the bit depth of those rates is unstated. At 12-bit that implies ~2.3–2.8:1; at 10-bit ~2.1–2.5:1;
- **3K 48p RAW is not claimed**; 48p is 6K XPAN video;
- **6K XPAN 48p** is ~6048×2240, 200 Mbps compressed video (HEVC 10-bit 4:2:0 inferred), not RAW; no sustained/thermal test. 6K RAW at 48p would be ~900 MB/s;
- no S5 II/IIX build; the developer does not own an S5 II; “very likely” for 6K XPAN 48p is an unscheduled possibility, not a roadmap. A user’s Doom demo is not Magic Lumix.

A port is an **independent reimplementation**, not a binary transplant: the S9 `program`/postboot/loader are encrypted and model-specific. Whether the PWCH tap sees a 6K stream (~850 MB/s at 12-bit) or a 2.8K stream depends on where binning/downsampling occurs. If it is after a 6K PWCH read, the tap is 6K; if the sensor bins before PWCH, the tap may be 2.8K. This is unmeasured. A P2M crop alone does not create the mode. The addresses/tables here come from disassembly, so this is not a documented clean-room design. The useful takeaway is the target ladder, not the code. A 2.8K RAW mode is a **custom-encoder fallback** if the 1080p table patch fails; it needs a ~2.3–2.8:1 codec (losslessness unverified) and a full-frame 6K downsample.

**Persistent autoload is a separate high-risk project.** Magic Lumix demonstrates a persistent S9 hook (mechanism undisclosed); it does not supply the S5 II NAND write primitive, recovery path, or boot SD loader.

### Why not IIX firmware or a custom encoder

- **IIX `.UPD` transplant:** the differing partitions include at least `program` and `compress_pr`; the full 10-partition count and the key derivation are not proven. The container is AES-CTR-class encrypted and ECDSA-signed, so static transplant is dead. A live IIX plaintext dump is reference-only; model/version/globals make drop-in impractical.
- **Custom encoder:** months of work and the same RAW-tap problem. The stock encoder already exists and is live-proven for ProRes 422/HQ. Patch the tables instead.

**This is now the primary path.** The custom 1080p/2K uncompressed encoder remains the fallback if the 1080p RAW tap or stock encoder path fails.

---

## 1.5 Risk-tier ladder (recommended)

| Tier | What it is | Brick risk | Role |
|---|---|---|---|
| **T0** | Read-only baseline, full dumps, recovery tree | None for read-only | Must precede any write |
| **T1** | Volatile Service Mode payload: RAW tap + packer + DFS writer | Low, not zero | **Build the working prototype here** |
| **T2** | Warm-switch survival (normal power switch, no flash) | Low | Convenience; tests app-region retention |
| **T3** | NAND stage-1 block-1 bootstrap (`usermain` **B** + stub in zero run, or pointer replacement); or a non-Service-Mode postboot module | High | **Best true boot-code path**; one 128 KiB block; erase/program primitive unproven |
| **T4** | `loader1`/boot-chain patch | Very high | Not recommended; separate recovery/boot-menu project |
| **T5** | Hardware NAND programmer (identical donor MC8223/FW 3.7; socket/clip; NAND chip ID/OOB/ECC; verified restore) | High (physical board damage) | Recovery prerequisite for T3/T4 |

**Recommended order:** T0 → T1 → (optional T2) → T5 → T3. T4 is a separate recovery/boot-menu project, not part of this ladder. The risk labels are qualitative, not measured failure rates.

**Status:** everything is volatile as of now. T3/T4/T5 are design proposals that have not been tried.

**Why T1 first:** it gives a lower-risk service-mode internal-RAW-to-SD prototype with no flash/NAND write and battery-pull recovery. Permanent damage is not ruled out (the stock menu can write `eep_ow`, and a runtime hang is possible). It forces the real problems — RAW tap, 12-bit packing, a measured ≥90 MB/s DFS path, thermal — before any NAND risk.

**Why T3, not T4:** T3 stage-1 block-1 gives cold-boot code execution with a `usermain` **B** + stub in the block-1 zero run (or the `usermain` pointer at `0x322C8`); no `program` recompression, no `loader1`. T4 adds EL3/pre-DRAM execution and an SD/FAT boot loader but risks block 0; it is not needed for RAW→SD. A postboot-module patch is a lower-blast-radius alternative if the app-region load map is known.

**Hard blockers before any NAND write:**

1. a proven NAND write primitive on a **verified** disposable block (do not assume `mbr_dummy_d` is free; prove it from a read-only dump), 10 cycles + power loss;
2. a full NAND dump/restore (two independent dumps with OOB; hardware programmer);
3. a proven stock-mode scratch memory region for the recorder (the 180 MiB video ring is idle in Service Mode but active in stock recording).

If these are not closed, stop at T1/T2.

---

## 1.6 Persistence — the real boot-code path

### H2 (no NAND)

H2 `TSK4302` + a normal switch is the only no-NAND persistence candidate. It survives a normal switch only if the app region is retained; battery pull clears it. Survival into stock mode is **unproven**. It is the cheapest de-risk, not a guaranteed boot hook.

### Stage-1 block-1 bootstrap (best true boot-code path)

NAND block 1 (`0x20000..0x3FFFF`, 128 KiB) contains the 512-byte boot header plus stage-1 bytes 0..0x1FDFF. `usermain()` is at stage-1 offset `0x12430` = NAND `0x32630`; there is a 64,435-byte zero run at stage-1 `0x44D..0x10000` = NAND `0x2064D..0x30200`, usable as `0x20650..0x301FF` (64,432 B) for a stub. The zero run is proven zero in the DRAM dump, not in a NAND dump, and has no direct xrefs but may be text-mapped, BSS, or stack; prove it is unreferenced before use.

A one-block patch can:

1. replace the `usermain` entry with a **`B`** to a stub in the zero run, or replace the `usermain` pointer at NAND `0x322C8` with the stub address;
2. have the stub replicate the `stp x19,x30,[sp,#-0x40]!` prologue, install the RAW-recorder hooks / patch the app-start path;
3. branch to `usermain+4` (or the real `usermain`), preserving `x30`.

This avoids `program` recompression and `loader1`. It runs at EL1 before the app starts.

**Risk:** block 1 is boot-critical. A bad write or power loss can leave no boot. Official `.UPD` only helps if the boot still runs; otherwise hardware programmer. The erase block is inferred as 128 KiB; no A/B in block 1.

**Warm-resume caveat:** `loader1` copies only the tail `0x72B` sectors on resume, skipping the first `0xBFC00` bytes. `usermain`/block 1 are in the skipped region; on a warm resume the existing DRAM copy is used. A patched block-1 `usermain` is a **cold-boot** path; the warm path needs a separate test.

### NAND access gates

`loader1` contains NAND read/write APIs (`0x08205E08`, `0x08205ED8`, `0x0820A978`, `0x0820AA20`, `0x08201EC0`) and the Cadence NAND controller at `0x19800000`. Whether EL1 RTOS code can call them and access the controller is **unproven**. The first gates are:

- E3: volatile DRAM rehearsal of the `usermain` patch; normal switch; marker. No NAND write.
- E5: call the loader1 NAND read API from an H1 payload; read `loader1`/header/stage-1; compare to the RAM dumps.
- E6: full NAND dump to SD; two independent copies; hashes.
- E7: write/readback/erase a disposable gap block (not block 1); power-loss test.
- E8: block-1 patch on a donor body with a verified restore.

**Block 1 comes after E5–E8.** E7 must use a block proven free by read-only dump, not an assumed gap. The stage-1 block-1 path is the lowest-risk *true boot-code* path, but it is still a boot-critical NAND write. The backup gate is: full NAND + OOB, two independent media (not two copies on one card), per-block SHA-256, bad-block table, ECC/OOB layout, NAND chip/ONFI ID, and a restore-to-stock-boot test on the donor. A programmer model/connection method and a `verified restore` definition are prerequisites.

**Critical corrections from the persistence audit (must be carried into any test):**

- The load table is at `0x0840_C990`, not `0x0840_C974`; `0xC974` is the boot-mode struct pointer.
- `loader1`'s main path copies **entry 0** (stage-1) and the app manifest, not all partitions. A new slot 7 is not a proven load mechanism.
- `usermain` starts with `stp x19,x30,[sp,#-0x40]!`. A `BL` at the entry destroys the caller's `x30`; use a `B`, or replace the `usermain` pointer at `0x322C8`.
- The zero run is `0x2064D..0x30200`; usable `0x20650..0x301FF`. It is proven zero only in the DRAM dump. It may be text-mapped; test a benign 4-byte write/readback before trusting it.
- The loader1 NAND API exists (`0x08205E08` read, `0x08205ED8` write, `0x0820A978` raw read, `0x0820AA20` raw write, `0x08201EC0` verify), but EL1 callability, EL3/TZASC ownership, controller ownership, erase semantics, and partial-page writes are **unproven**. The write path does not obviously erase; block 1 needs erase + 64-page rewrite.
- Block 1 is a single point of failure with no A/B. A power loss during erase/program can leave no boot. Official `.UPD` recovery only works if the camera still boots, and an update removes the patch.
- The 720-byte service cave is **not** a guaranteed zero page: clean `SVCWIN.BIN` is zero, but `s5ii_svc_dispatch_8k.bin` contains code there and `SVCWIN_raw.BIN` is partially nonzero. Back up and restore all 720 bytes; do not treat it as disposable.
- The candidate gap ends at `0x2CBFFFF`, not `0x2CDFFFF`; the latter overlaps the inferred `program` manifest at `0x2CC0000`.
- H2 survival across a normal switch is unproven; the current `rtdump.bin` is a patched Service Mode image, and the site-A cave contents are inconsistent with a clean stock dump.

### No SD autoload

Stage-1 has no SDHCI/FAT code. A stage-1 stub cannot read the SD card without a new SDHCI block driver. The practical options are:

1. embed a small payload in the 64 KiB zero run;
2. store a larger payload in the **candidate** NAND gap (`0x1D4EC00..0x2CBFFFF`, ~15.4 MiB; **not** `0x2CDFFFF`). This region is not proven free, is not 128 KiB aligned, and may be inside the `program` partition; prove it with a read-only dump before any use;
3. patch an app-start/recording function to a loader that waits for Linux DFS and reads `\RAW.BIN` from SD after DFS is up.

Option 3 is the least boot-critical and the most practical for a multi-MiB recorder payload, but it runs later.

---

## 2. Path ranking

| Rank | Path | What it needs | Risk | Payoff |
|---:|---|---|---|---|
| 1 | **Custom 1080p 12-bit 24p uncompressed** | RAW tap + simple container + DFS writer + volatile launch | Medium | Proves internal RAW to SD at V90-safe rate |
| 2 | **Custom 1440p 12-bit 25p 2:1** | Same + true 2:1 lossless codec | Medium-high | Better image, 30% margin if codec holds |
| 3 | **Stock ProRes RAW encoder at 1080p/2K** | Lower-res mode record + recorder integration; `0x42`→8–11 mapping | Medium | Reuses hardware encoder; 1080p24 ≈46.7 MB/s, 2K24 ≈49.8, 2K30 ≈62.2 (V90-safe) |
| 4 | **Persistent H2/NAND/stage-1 autoload** | Survival proof, NAND/boot-chain write, recovery | High | Boot-time custom recorder |
| 5 | **IIX firmware/model port** | Decrypted IIX code, model/partition port | Very high | Stock-like RAW path, but still SD-limited |
| 6 | **4K 10-bit 24p 3:1** | 110 MB/s path + fixed-rate 3:1 codec | High | 4K RAW, marginal SD |
| 7 | **External HDMI RAW** | External recorder | Low | Stock, not internal |

---

## 2.5 Recorder/DFS design (concrete)

### DFS ABI

| Function | Call | Notes |
|---|---|---|
| `DFS_Open` | `x0=vol_handle`, `x1=&file_handle`, `x2=path`, `w3=1`, `w4=3`, `x5=NULL` | create/write; path is backslash root-relative ASCII |
| `DFS_Write` | `x0=fh`, `x1=buf`, `w2=len`, `x3=&actual`, `w4=0`, `x5=NULL` | `x3` is a **pointer to actual count**, not an offset |
| `DFS_Seek` | `x0=fh`, `x1=offset`, `w2=0`, `w3=0`, `x4=NULL` | SET |
| `DFS_Close` | `x0=fh`, `x1=NULL` | the proven commit point |

- Must run in OSAL context (`TSK1155` op-0x66 or a registered child). A raw `tk_cre_tsk` task hangs because DFS embeds the caller OSAL TID.
- 64 KiB single `DFS_Write` calls are proven; 1 MiB and 4 MiB single calls are **not** proven (the 4 MiB RTDMP chunks were split into 64 KiB calls). Measure 64 KiB → 256 KiB → 1 MiB → 4 MiB.
- Buffer must be physically contiguous, 64 B aligned; use the 180 MiB video ring in Service Mode.
- `.TXT` is the safe v1 extension; host-copied `.RAW`/`.BIN` had visibility anomalies.

### Frame pool and container

- A 128 MiB pool is **not supported** by current evidence: bulk ring access is reliable only to ~28 MiB, and the upper ring covers the keyring page. Use ≤24–28 MiB (8–9 packed slots, ~0.33–0.38 s) or gate high-ring access first. A 28 MiB pool is 9 slots × 3,117,056 B = 28,053,504 B.
- Tap task copies PWCH buffer → pool slot; writer task does DFS; tap never calls DFS.
- Container: 4 KiB superblock A/B + 4 KiB per-frame header + packed 12-bit payload + 32 B index entry.
- Segment at ~2 GiB (≈28.7 s) is **design-only** in v1; the host tool writes a single file with A/B superblocks, per-frame CRC, and an index.
- Frame record for 1080p12: 4 KiB header + 3,110,400 B payload + 2,560 B zero pad = 3,117,056 B (`0x2F9000`).
- Expected file size: 24 frames ≈ 74.8 MB; 240 frames ≈ 748 MB.

### Prototype gates

| Gate | Test | Pass |
|---|---|---|
| P0 | op-0x66 `TSK1155` opens/writes 64 KiB to `\S5GATE.BIN`, then reads it back | status 0, file visible, exact 64 KiB readback, no hang |
| P0b | `osal_cre_tsk` child does the same 64 KiB write/readback | only if P0 passes; abandon child if it hangs |
| P1 | Synthetic 24-frame/1 s writer | ≥90 MB/s measured (≥1.2× 74.65), all CRCs valid, host parser accepts |
| P2 | 240-frame/10 s writer; 64 KiB/256 KiB/1 MiB/4 MiB chunks | no short writes; measure throughput and max latency; 64 KiB first; 4 MiB is unproven |
| P3 | Power-pull at 1 s/5 s/finalize | complete frames recover, tail identified |
| P4 | Real PWCH 1 frame | geometry/bit depth/Bayer match, no torn frame, no ISP error, stock preview/recorder recovers |
| P5 | Real 24/240-frame sequence | no gaps, ≥90 MB/s measured, 10 s continuous, stock recorder unaffected |
| P6 | Production hardening | 60 s run with thermal/rate log, clean stop, card-removal recovery; 2 GiB rollover is design-only |

The first camera-side prototype is **P0/P1** — no sensor, no camera write beyond a disposable SD file. P0 proves the 64 KiB DFS path in the only proven OSAL context; P1 proves the synthetic container rate. The host container is already validated.

**One-page patch status:** [`PRORES_RAW_PATCH_STATUS.md`](../status/PRORES_RAW_PATCH_STATUS.md). **Format contract:** [`S5RAW_FORMAT.md`](S5RAW_FORMAT.md). **Host prototype status:** [`tools/s5raw_container.py`](../../tools/s5raw_container.py) generates, validates, extracts, recovers, and repairs the container on the host. A 24-frame 1080p12 24p file is **74,818,304 B (74.82 MB / 71.35 MiB)**, with 3,110,400 B payload per frame, 4 KiB frame headers, a 4 KiB-aligned record stride, A/B superblocks, per-frame CRC, and a CRC-protected index. `--preset 2k12-24` produces **79,733,504 B** for 24 frames. Timestamps are nanoseconds (`timebase=1e9`), not milliseconds. `--selftest` covers exact 23.98p/24p/2K, PGM big-endian extraction, corruption detection, corrupt-A recovery from B, mid-file gap recovery, both-superblock header-scan recovery, and repair. This is the format the camera writer should produce; it does not touch the camera.

---

## 3. Key constraints

- **SD is the ceiling.** V90 floor 90 MB/s; good cards 88–92 MB/s in-camera; best external ~110 MB/s. 1080p12-24 payload is 74.65 MB/s; with 1–3% container/filesystem overhead it is 75.5–76.8 MB/s, only ~17% below a 90 MB/s floor. Design/gate at a measured ≥90 MB/s (or ≥1.2× target); 75 MB/s is not enough margin.
- **1989 Mbps is not usable.** 248.6 MB/s; 2.26× the best camera path. The stock `mov_test` path is also blocked by shell transport and a zero codec-type field.
- **No stock internal RAW-to-SD.** All stock RAW IDs are USB-gated or above SD.
- **The S5 II has real ProRes RAW encode code** (profiles 8–11, Bayer 0–3), but the `0x42`→8–11 mapping and recorder acceptance are unproven.
- **The sensor RAW tap is the hard part.** The PWCH ring exists, but safe ownership/copy is unproven.
- **A boot hook is a platform, not a shortcut.** It gives code execution; it does not create the RAW tap, encoder, or DFS sink.

---

## 4. Experiment ladder (design)

### Stage 0 — read-only
- Confirm PWCH ring format/ownership and frame layout.
- Confirm DFS ABI and write throughput with synthetic data.
- Confirm the exact 1080p/2K sensor readout mode and whether PWCH delivers the expected Bayer frame.

### Stage 1 — volatile proof
- Op-0x66 payload: capture N frames from a synthetic buffer, write a valid raw file to SD.
- Then capture N frames from the PWCH tap, write, validate.
- Volatile: a battery pull restores the RAM patch. Selecting/confirming the quality writes `eep_ow` (format/quality), so dump it and use stock Reset.

### Stage 2 — volatile recorder
- Continuous 1080p 12-bit 23.98p (74.6 MB/s payload) for 5–10 s.
- Validate file size, frame count, bit depth, raster, no dropped frames.
- Measure card/path sustained rate.

### Stage 3 — H2 survival
- Install a benign H2 marker; normal switch; read back.
- If it survives, test a minimal recorder launch from H2.
- Battery pull restores; no flash.

### Stage 4 — persistent autoload (only if needed)
- NAND app-region patch or stage-1/loader1 patch; full backup/restore; recovery plan.
- This is high risk and must be staged separately. Not tried so far; everything is volatile as of now.

---

## 5. Open questions (tracking)

- Exact PWCH frame format/stride/bit depth and safe copy method.
- Whether 1080p/2K sensor readout exists and how to select it without the stock menu.
- Whether the stock ProRes RAW encoder can be driven at 1080p/2K and muxed as `aprh` (HQ) or `aprn` (standard).
- Whether a simple DPCM+Rice codec can sustain 2:1 at 1440p on one A53 core.
- Whether H2 survives a normal switch and app-region reload.
- Whether a NAND/stage-1 patch can autoload a payload from SD without a full FAT driver.
- Recovery path for a failed boot-chain/NAND write.

---

## 5.5 Side effects

- **EEPROM side effect:** selecting/confirming a quality writes `eep_ow`; that
  is a persistent setting even though the patch is RAM-only. Dump and Reset.

## 6. Status

No camera action has been taken. The service interface is absent (`04DA:2370` not found); the camera may be present in stock mode. No live stage has been run. A write stage would include:

- full backup of the affected region and a verified restore;
- one logical patch set per run (the seven words), with per-word readback and a single rollback;
- a stop condition and battery-pull recovery;

The lowest-risk stock choice remains external HDMI RAW or an S5 II X SSD workflow. This plan is for a custom internal-RAW-to-SD build, not a stock feature.

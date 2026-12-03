# B12 — Encoder Initialization, Mode-Row Join, and the Corrected ProRes Family

**Date:** 2026-11-29  
**Target:** Panasonic DC-S5M2 (`MC8223`, FW 3.7)  
**Scope:** Offline encoder-init trace, quality/master/descriptor join to the
`0x60`-byte encoder mode table, corrected profile mapping, and the revised
volatile RAW experiment. No camera write; no RAW clip.

Evidence tags: **[PROVEN]**, **[INFERRED]**, **[UNKNOWN]**.

---

## 1. Main result — the B11 "ten RAW descriptors" are not ten RAW tiers

The `0x60`-byte encoder mode table at `0x1_1DC2_xxxx`/`0x1_1DC3_xxxx` carries a
per-mode profile byte at `+0x3C` (`f3c`). Joining every ProRes master record to
its exact-bitrate mode row gives a clean four-way split:

| `f3c` | Meaning | 5.7K bitrate examples | 4K bitrate examples | FHD bitrate examples |
| ---: | :--- | ---: | ---: | ---: |
| `7` | ProRes 422 | 1015, 1058, 1268 Mbps | 519, 541, 648 Mbps | 121, 151 Mbps |
| `8` | ProRes 422 HQ | 1522, 1587, 1903 Mbps | 778, 972, 1622, 1944 Mbps | 182, 227 Mbps |
| `9` | ProRes RAW | 2215, 2217, 2309 Mbps | 1081, 1131, 1296, 2212 Mbps | — |
| `10` | ProRes RAW HQ | 3322, 3325, 3464 Mbps | 1697, 1769, 3538 Mbps | — |

The live FHD references confirm the low end of the mapping:

- `0x01EF` → descriptor `0x40F` → 1920×1080 mode row `0x1_1DC28BC0`,
  `f3c=7`, 151.2 Mbps = **ProRes 422**. **[PROVEN]** (live 151 Mbps clip)
- `0x0167` → descriptor `0x409` → 1920×1080 mode row `0x1_1DC28C20`,
  `f3c=8`, 226.9 Mbps = **ProRes 422 HQ**. **[PROVEN]** (227 Mbps)

Therefore the descriptor profiles are:

| Descriptor profile | Tags | Master `f8/f9` | Mode `f3c` | Correct meaning |
| ---: | :--- | ---: | ---: | :--- |
| `0x42` | `RDG`, `RDH` | `3/2` | `9` | **ProRes RAW** |
| `0x43` | `RDI`–`RDL` | `2/1` | `8` | ProRes 422 HQ |
| `0x44` | `RDM`–`RDP` | `1/1` | `7` | ProRes 422 |
| `0x4C` | `RFM`–`RIG` | `2/1` | `8` | 4K/FHD ProRes 422 HQ |
| `0x4D` | `RFS`–`RIL` | `1/1` | `7` | 4K/FHD ProRes 422 |

**This retracts B11's central family claim.** Quality IDs `0x0158`–`0x0162` are
the complete 5.7K ProRes family, not ten RAW tiers:

- RAW: `0x0158`, `0x015D`, `0x0160` (profile `0x42`).
- 422 HQ: `0x0159`, `0x015A`, `0x015E`, `0x0161` (profile `0x43`).
- 422: `0x015B`, `0x015C`, `0x015F`, `0x0162` (profile `0x44`).

The review's "profile `0x44` lower-bitrate RAW" hypothesis is therefore wrong:
`0x44` is ProRes 422. The lowest *stock* 5.7K RAW entry is `0x0158` at
2215 Mbps. There is no stock 600 Mbps RAW tier.

---

## 2. The authoritative mode row for quality `0x0158`

| Field | Address | Value |
| :--- | ---: | ---: |
| master `0x0158` `f2` (raster class) | `0x1_0FA5_2140` | `0x0A` (5.7K) |
| master `0x0158` `f5` (Mbps) | `0x1_0FA5_214C` | `2215` |
| master `0x0158` `f8/f9` | `0x1_0FA5_2158/5C` | `3/2` |
| descriptor `0x3B1` bitrate | `0x1_1E6C_A8F0` | `0x840637C0` (2215.0M) |
| descriptor `0x3B1` profile | `0x1_1E6C_A910` | `0x42` (RAW) |
| **mode row** | **`0x1_1DC3_D1A0`** | **5728×3024, `f3c=9`, `0x840533EB` (2214.9M)** |

The exact-bitrate join is unique for `0x0158`: only the 5728×3024 `f3c=9`
2214.9 Mbps row matches. `0x0160` (2217 Mbps) joins the adjacent 5728×3024
`f3c=9` 2217.1 Mbps row. **[PROVEN for the table values; INFERRED for the
runtime selection of that row]**

**Consequence for the old seven-word patch:** changing master `f2` `0x0A→4`
and the master/descriptor bitrate `2215→250` does **not** change
`0x1_1DC3_D1A0`. The encoder row remains 5728×3024 `f3c=9` at 2215 Mbps. The
old patch was therefore not an FHD/250 Mbps patch. Its only correct target is
the exposure gate and the `0x42` RAW profile; its raster/rate changes are
ineffective and were not applied.

---

## 3. Encoder initialization and the frame-input structure

### 3.1 Format is copied from `VCL_INIT_PARAM+0x4`

`0x1_1F579350` (`Prores::SetInitParamEncode`) does:

```
11f5793b0: ldr  w0, [x21, #0x4]     ; VCL_INIT_PARAM.format
11f5793b4: str  w0, [x19, #0x1d0]   ; Prores object format
```

`0x1_1F500450` (`Prores` config method, vtable slot `0x1_1F9B5780`) then copies
it into the encoder config:

```
11f5004b4: str  w2, [x19, #0x2c0]   ; config+0x00 = format
11f5004b8..: ldr  w1,[x19,#0x1d0]
11f50056c: str  w1, [x0, #0x18]     ; config+0x18 = CFA
```

The format dump at `0x1_1F526C10` reads `[x1]` as the codec format and
`[x1+0x18]` as the Bayer pattern for formats 8–11. The four patterns are
`/RGrGbB`, `/GrRBGb`, `/GbBRGr`, `/BGbGrR`. **[PROVEN for the copy path;
INFERRED that the RAW plug-in reaches this config]**

### 3.2 Frame planes come from the init-param plane array

`0x1_1F579350` also:

- copies `[x21+0x8]` (plane count) and compares it with 3;
- loops over `x21+0x20` plane descriptors and calls `0x1_1F58F750` for each;
- stores the plane objects at `x19+0x168 + 8*i`;
- copies width/height from the plane/init data into the config at `+0x4/+0x6`.

So the required frame input is **not** a raw pointer plus a size. It is a
`VCL_INIT_PARAM` with:

| Offset | Meaning | RAW expectation |
| ---: | :--- | :--- |
| `+0x04` | codec format | `9` (RAW) or `8` (RAW HQ) |
| `+0x08` | plane count | `1` for Bayer |
| `+0x20` | plane descriptor array | one Bayer plane (address/stride/geometry) |
| `+0x20C` | byte flag | TBD |
| CFA setter | `Prores+0x1D8` | `0` for RGGB |

### 3.3 MOV sample entry

The MOV builder at `0x1_1F78B8E0` switches on the codec type:

- `0x408` → sample entry fourcc `aprh` ("Apple ProRes RAW HQ");
- `0x407` → `aprn` ("Apple ProRes RAW").

This confirms the mux side of the RAW path. **[PROVEN]**

---

## 4. The `0x0163` discrepancy is now explained

`0x0163` has master bitrate 2215 Mbps but descriptor `0x3D7` bitrate
1944 Mbps. The two values point at different codecs:

- master 2215 → 3840×2160 `f3c=9` 2212 Mbps = **ProRes RAW**;
- descriptor `0x3D7` 1944 → 4096×2160 `f3c=8` 1944 Mbps = **ProRes 422 HQ**.

So `0x0163` is an inconsistent quality row: its master and descriptor disagree
on both raster and codec. Do not use it as a reference; the live behavior must
decide which field wins. **[PROVEN for the table values; runtime winner
UNKNOWN]**

---

## 5. Revised volatile experiment

### T1a — exposure-only, stock 5.7K RAW (first encoder-boot proof)

Four words, all stock values preserved:

| Address | Stock | Patch | Purpose |
| ---: | ---: | ---: | :--- |
| `0x1_1D063FCC` | `0xD2804861` | `0xD2804821` | remove `0x0158` from reject predicate |
| `0x1_1E75722C` | `0x0000FFFF` | `0xFFFF0158` | P001 sentinel entry |
| `0x1_0FA016D8` | `0x010181EF` | `0x01010158` | UI hidden alternate |
| `0x1_0F9FEF48` | `0x0004000B` | `0x00040009` | ProRes format buffer |

No master, descriptor, mode-row, profile, or geometry change. The selected
quality is the stock 5728×3024 `f3c=9` 2215 Mbps RAW mode. Record 0.25–0.5 s
(about 6–12 frames at 24p) to stay inside the 180 MiB ring before the SD card
stalls.

Payload: `s5ii_os/patches/prores_raw_expose.S` →
`build/prores_raw_expose.bin`, **296 bytes**, SHA-256
`0eadb294328bdbecd4aa1ae1354d15573fa2ccb654aa3ec6b98443a0d206f0d6`.

### T1b — 5.7K RAW at 600 Mbps

Add three words to T1a:

| Address | Stock | Patch |
| ---: | ---: | ---: |
| `0x1_0FA5214C` (master `0x0158` `f5`) | `0x000008A7` (2215) | `0x00000258` (600) |
| `0x1_1E6CA8F0` (descriptor `0x3B1` bps) | `0x840637C0` | `0x23C34600` (600,000,000) |
| `0x1_1DC3D1F4` (mode row bps) | `0x840533EB` | `0x23C34600` (600,000,000) |

Keep the 5728×3024 geometry and `f3c=9`. This is the first card-sustainable
RAW target. It is a new rate for an existing RAW encoder row, not a stock tier.

### T1c — 3840×2560 open gate

Do not attempt until T1a/T1b show that the Bayer input accepts a non-stock
raster. T1c would change the mode-row `+0x2C/+0x30` to 3840×2560 and keep
`f3c=9`; the sensor/ISP path for 3840×2560 Bayer is **[UNKNOWN]**.

---

## 6. Verifier

`scripts/verify_b12.py` performs **29 checks**, all passing:

- selector table pointer and the five key quality→descriptor mappings;
- master `0x0158` `f2/f5/f8/f9`;
- descriptor `0x3B1` bitrate/profile;
- mode row `0x1DC3D1A0` geometry/`f3c`/bitrate;
- `0x0159`→`f3c=8`, `0x015B`→`f3c=7`;
- live FHD `0x01EF`→`f3c=7` 151.2M, `0x0167`→`f3c=8` 226.9M;
- no S5 II ProRes master above 3000 Mbps;
- the four stock patch words;
- payload size/hash.

Actual output: `evidence/verifier_output.json` (29 PASS, 0 FAIL).

## 7. Evidence

| File | Contents |
| :--- | :--- |
| `evidence/quality_mode_join.txt` | quality → master → descriptor → mode-row join |
| `evidence/verifier_output.json` | 29-check output |
| `evidence/prores_init_param.dis` | `0x1_1F579350` format/plane copy |
| `evidence/prores_config.dis` | `0x1_1F500450` config `+0/+0x18` |
| `evidence/mov_fourcc_raw.dis` | `0x1_1F78B8E0` `aprh`/`aprn` |
| `patches/prores_raw_expose.S` | T1a four-word payload source |
| `patches/prores_raw_expose.bin` | 296-byte payload |

## 8. Limits

- No camera write was made for B12; the camera was on the normal PTP interface
  (`04DA:2382`), not Service Mode (`04DA:2370`).
- The exact-bitrate join is strong but the runtime row selection is inferred.
- The RAW CFA value and the plane stride are not yet observed live.
- No RAW clip exists. A MOV labelled `aprh`/`aprn` with processed data is a
  fail; the first clip must contain multiple independently decodable RAW frames,
  a correct CFA, and a recognizable image.

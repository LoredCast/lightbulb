# Stage B9 — Native RAW Backend, Descriptor Families, and the 4K 3:2 Correction

**Date:** 2026-11-29  
**Target:** Panasonic DC-S5M2 (`MC8223`, FW 3.7)  
**Scope:** Offline correction of B8 and a focused trace of the native ProRes
RAW format/mux path, the descriptor families, and the stock 3840×2560 mode.
No camera writes, no hook installation, no persistent patch.

Evidence tags: **[PROVEN]**, **[INFERRED]**, **[UNKNOWN]**.

---

## 1. Verdict

B9 does **not** produce a RAW clip. The camera is not enumerating on USB
(`04DA:2370` absent), the card is not mounted, and no live test was possible.
The first independently decodable native RAW recording therefore remains
**PENDING**.

B9 does close three important offline questions:

1. **The B8 master-table interpretation was wrong.** Master `w2` is a
   readout/class selector, not the final recording raster. FHD ProRes 422 and
   422 HQ both use `w2=4` (the 5376×3584 readout class), yet produce
   1920×1080. The absence of `w2=0x0E` does not mean FHD is absent, and the
   absence of `w2=0x1A` does not rule out a 4K 3:2 path.
2. **3840×2560 is a real stock mode, not just a dormant raster.** The firmware
   contains `RCP_MODE_3840x2560_HEVC_420_IBBP_50M_23p/24p/25p/29p` and four
   matching 0x60-byte mode-table records with width 3840, height 2560, HEVC
   fields, and a 48 Mbps target. This is strong evidence of an internal 4K 3:2
   HEVC recording mode.
3. **The native ProRes RAW format and mux path are proven.** Codec format
   8 = `RAWHQ`, 9 = `RAW`, 10 = `RAWHQ1pass`, 11 = `RAW1pass`, and the MOV
   sample-entry builder maps RAW quality 3 → `aprn` and RAW HQ 4 → `aprh`.
   The remaining gap is the continuous internal Bayer producer and the
   recorder/profile acceptance, not the existence of the RAW codec or mux.

The immediate live objective is unchanged: **first FHD ProRes RAW HQ clip**,
then 4K 3:2, then 600 Mbps. Do not skip the FHD proof.

---

## 2. B8 Correction — `w2` Is a Readout/Class, Not the Output Raster

The B8 report said “the 459-entry master quality table uses these raster IDs”
and concluded that 5.4K `0x04` was “the real 3:2 recording raster.” That
interpretation is withdrawn.

The known FHD ProRes records are:

| Master ID | `f1` | `w2` | `f3` | `w5` | Output proven live |
| ---: | ---: | ---: | ---: | ---: | :--- |
| `0x0167` | 9 | **4** | 3 | 227 Mbps | FHD ProRes 422 HQ, 226.4 Mbps |
| `0x01EF` | 9 | **4** | 3 | 151 Mbps | FHD ProRes 422, 150.9 Mbps |
| `0x01EE` | 9 | **4** | 6 | 252 Mbps | FHD ProRes family |

Both live-proven FHD records use `w2=4`, which is the 5376×3584 readout class
in the raster table. They do not use `w2=0x0E` (1920×1080). Therefore `w2`
cannot be the final output raster; it is a sensor/readout or processing class
from which the ISP produces the recording raster.

The master-table counts are still useful, but they count **class usage**, not
recording resolutions:

| `w2` | Raster at that ID | Master records |
| ---: | :--- | ---: |
| `0x01` | 5952×3968 | 3 |
| `0x04` | 5376×3584 | **141** |
| `0x09` | 3328×2496 | 11 |
| `0x0E` | 1920×1080 | **0** |
| `0x1A` | 3840×2560 | **0** |

The table also contains rasters larger than the S5 II sensor (e.g. 5824×4368,
8064×5376, 8128×5418). The raster namespace is therefore shared across models
or includes photo/pixel-shift surfaces. Treating every entry as an S5 II video
raster is not justified.

**Correct statement:** `w2=4` is the 5.4K readout/class used by 141 quality
records, including FHD ProRes. It is not evidence that all 141 records record
at 5.4K. The absence of `w2=0x1A` does not rule out a 3840×2560 mode; the mode
table proves one exists.

---

## 3. The Stock 3840×2560 Mode

### 3.1 RCP names

At `0x1_1DC1B458`–`0x1_1DC1B4E8`:

```
RCP_MODE_3840x2560_HEVC_420_IBBP_50M_29p
RCP_MODE_3840x2560_HEVC_420_IBBP_50M_25p
RCP_MODE_3840x2560_HEVC_420_IBBP_50M_23p
RCP_MODE_3840x2560_HEVC_420_IBBP_50M_24p
```

There is no `RCP_MODE_3840x2560_PRORES_RAW` name. The ProRes RAW names cover
3840×2160, 4096×2160, 5728×3024, 5376×3024, 5376×4032, 4800×3600, and
3392×2544, but not 3840×2560. That is consistent with the RAW names being
HDMI/output modes rather than an internal 4K 3:2 RAW mode.

### 3.2 Mode-table records

The 0x60-byte mode table around `0x1_1DC30000` has four 3840×2560 records:

| VA | Width | Height | `f34` | `f3c` | `f40` | `f44` | `f48` | Bitrate |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `0x11DC37740` | 3840 | 2560 | `0x16` | 4 | `0x3C` | 4 | `0x0C` | 48 Mbps |
| `0x11DC377A0` | 3840 | 2560 | `0x15` | 4 | `0x3C` | 4 | `0x0C` | 48 Mbps |
| `0x11DC37800` | 3840 | 2560 | `0x14` | 4 | `0x3C` | 4 | `0x0C` | 48 Mbps |
| `0x11DC37860` | 3840 | 2560 | `0x13` | 4 | `0x3C` | 4 | `0x0F` | 48 Mbps |

The four `f34` values (`0x16`, `0x15`, `0x14`, `0x13`) correspond one-to-one
with the four RCP names; the exact name-to-code order is not yet proven. The `f3c=4` field is also used by the 5952×3968
and 5376×3584 HEVC records at 192 Mbps, so `f3c=4` is strongly associated with
HEVC in this table. `f44=4` and `f40=0x3C` distinguish the 3840×2560 record
from the 6K/5.4K records (`f44=1`); the exact meaning of `f40`/`f44` is still
**[INFERRED]**.

This is a real stock 4K 3:2 **HEVC** mode. It does not prove that the encoder
accepts a 3840×2560 **Bayer** frame or that a RAW descriptor can be paired with
it. It does prove that the raster path and the 4K 3:2 geometry exist.

### 3.3 What this means for the 4K target

The 3840×2560 HEVC mode is the best available geometry reference for a future
4K 3:2 RAW attempt. The correct next step is to identify the master/mode ID
and the sensor readout used by this mode, then determine whether the RAW
descriptor family can be paired with the same geometry. Changing only an
encoder width/height field is not sufficient; the Bayer producer and stride
must match.

---

## 4. Descriptor Families — B8 Saw Only the Beginning

B8 reported “10 RD descriptors.” The table at `0x1_1E6CA8D8` actually contains
**65** records, IDs `0x3B1`–`0x3F1`, 0x3C bytes each. A second, adjacent
ProRes 422 family starts at `0x1_1E6CB800`, IDs `0x3F2`–`0x413`, also 0x3C
bytes. The B8 subset was the first ten RAW records only.

### 4.1 RAW family highlights

| ID | Tag | Profile | Bitrate | Note |
| ---: | :--- | ---: | ---: | :--- |
| `0x3B1` | RDG | `0x42` | 2215 Mbps | RAW HQ target of the seven-word patch |
| `0x3B3` | RDI | `0x43` | 1903 Mbps | 0x43 tier |
| `0x3B7` | RDM | `0x44` | 1268 Mbps | 0x44 tier, 2/3 of 0x3B3 |
| `0x3DF` | RFU | `0x4D` | 648 Mbps | low-tier candidate |
| `0x3E0` | RFV | `0x4D` | 541 Mbps | low-tier candidate |
| `0x3E1` | RFW | `0x4D` | 519 Mbps | low-tier candidate |
| `0x3E5` | RGC | `0x42` | 1989 Mbps | 4K/5.7K-class HQ candidate |

The four 0x43/0x44 pairs have the exact two-thirds relation the review found:

| 0x43 | 0x44 | Ratio |
| ---: | ---: | ---: |
| 1903 | 1268 | 0.6663 |
| 1587 | 1058 | 0.6667 |
| 1522 | 1015 | 0.6669 |
| 1524 | 1016 | 0.6667 |

This is a real quality-tier relation, but it is not proof of a hard encoder
cap. The bitrate field is a target; VBR rate control can overshoot or
undershoot it.

### 4.2 ProRes 422 family and the live FHD proof

The ProRes family is more informative because two of its tiers match the
live-proven clips:

| ID | Tag | Profile | Bitrate | Match |
| ---: | :--- | ---: | ---: | :--- |
| `0x3FF` | RHD | `0x43` | 226 Mbps | FHD ProRes 422 HQ live 226.4 Mbps |
| `0x405` | RHJ | `0x44` | 151 Mbps | FHD ProRes 422 live 150.9 Mbps |
| `0x409` | RIB | `0x4C` | 227 Mbps | FHD ProRes 422 HQ tier |
| `0x40F` | RIH | `0x4D` | 151 Mbps | FHD ProRes 422 tier |

The 0x4C/0x4D pairs also have the two-thirds relation:

| 0x4C | 0x4D | Ratio |
| ---: | ---: | ---: |
| 227 | 151 | 0.6652 |
| 189 | 126 | 0.6667 |
| 181 | 121 | 0.6685 |
| 182 | 121 | 0.6648 |

The 226/227 Mbps and 151 Mbps tiers matching the live clips is strong evidence
that the descriptor table is the real quality table, not a decorative table.
The exact profile family used by the stock recorder (`0x43/0x44` vs
`0x4C/0x4D`) is not yet proven; both contain the matching 226/151 Mbps tiers.

### 4.3 The 600 Mbps question

The lowest RAW descriptors are `0x3DF` 648 Mbps, `0x3E0` 541 Mbps, and `0x3E1`
519 Mbps. The lowest ProRes tiers include `0x3F8` 553 Mbps, `0x3F9`/`0x3FA`
530 Mbps, and `0x3FB` 566 Mbps. These are the best existing candidates for a
600 Mbps target, but:

- their target resolution/frame rate is not decoded;
- a 519–648 Mbps descriptor may be a low-quality tier for a smaller raster;
- no descriptor is proven to be a hard cap;
- 600 Mbps is 75 MB/s, leaving only ~15 MB/s below a 90 MB/s V90 floor.

Do not claim 600 Mbps from a table value. Measure the actual clip bitrate.

---

## 5. Native ProRes RAW Format and Mux — Now Proven

### 5.1 Codec format enum 8–11

The format dump function at `0x1_1F526C10` reads `w3 = [x1]` and branches:

| Format | String | Meaning |
| ---: | :--- | :--- |
| 0 | `422HQ` | ProRes 422 HQ |
| 1 | `422` | ProRes 422 |
| 2 | `422LT` | ProRes 422 LT |
| 3 | `422PROXY` | ProRes 422 Proxy |
| 4 | `4444XQ` | ProRes 4444 XQ |
| 5 | `4444` | ProRes 4444 |
| 8 | `RAWHQ` | ProRes RAW HQ |
| 9 | `RAW` | ProRes RAW |
| 10 | `RAWHQ1pass` | RAW HQ one-pass |
| 11 | `RAW1pass` | RAW one-pass |

For formats 8–11, the same function reads `[x1+0x18]` and prints one of the
Bayer patterns `/RGrGbB`, `/GrRBGb`, `/GbBRGr`, `/BGbGrR`. This is direct
evidence that the plug-in format namespace includes RAW and a CFA pattern.

### 5.2 MOV sample entry

The MOV builder at `0x1_1F75D7A0` maps:

| Quality | Fourcc | Meaning |
| ---: | :--- | :--- |
| 1 | `apcn` | ProRes 422 |
| 2 | `apch` | ProRes 422 HQ |
| 3 | `aprn` | ProRes RAW |
| 4 | `aprh` | ProRes RAW HQ |

The fourcc table is at `0x1_1F9EEDC0`. The `aprn`/`aprh` mux path is therefore
real, not inferred from a string table.

### 5.3 What is still missing

- A continuous internal Bayer frame producer that feeds the ProRes encoder.
- The exact per-frame hardware submission behind the opaque `[x19+0x208]`
  interface.
- The recorder/profile acceptance for a RAW master row.
- A live RAW clip.

The ProRes task at `0x1_1F5272A0` dispatches frame/control messages; the
frame-validation path at `0x1_1F527D74` checks pointer alignment and calls the
format/CFA dump, then the state query. That proves a frame path exists, not
that the internal recorder can feed it a Bayer frame.

The ProRes configuration method at `0x1_1F500450` is initialization: it reads
width/height from `x19+0x1ac`/`x19+0x1b0`, fills the config struct, and submits
the control object. It is not per-frame Bayer submission.

---

## 6. `raw_compress` 1 and 2

The documented values remain:

| Value | Meaning | Status |
| ---: | :--- | :--- |
| 0 | uncompressed | documented by string |
| 1 | unknown | unresolved |
| 2 | unknown | unresolved |
| 3 | RCM block path | selected by `raw_compress == 3` |
| 4 | DNG | documented by string |

No new evidence resolves 1 or 2. The RCM block still has no proven continuous
video, lossy, or fixed-rate behavior. Do not use it as a 600 Mbps cap.

---

## 7. B9 Verifier

`scripts/verify_b9.py` performs **69 checks**, all passing:

- full raster table through sentinel `0x32`, including ID `0x1A`;
- exact ID→dimension checks for `0x01`, `0x04`, `0x09`, `0x0E`, `0x1A`;
- master-table count 459, `w2` counts (`0x04=141`, `0x1A=0`, `0x0E=0`);
- FHD ProRes records `0x0167`, `0x01EF`, `0x01EE` with `w2=4`;
- RAW family 65 records, all IDs sequential, all tags/profiles in the known
  family, 0x43/0x44 ratios, low tiers;
- ProRes family 34 records, all IDs sequential, all tags/profiles in the known
  family, FHD 151/226–227 Mbps matches;
- four 3840×2560 mode records and the four RCP names;
- ProRes format 8–11 strings and the `aprn`/`aprh` fourcc mapping;
- a whole-image search proving 2976×1984 is absent.

Actual output: `evidence/verifier_output.json` (69 PASS, 0 FAIL).

This fixes the B8 verifier defects: the full raster table is scanned through
the documented sentinel, dimensions are checked together with their IDs, the
`0x04` count is exact, the whole image is searched for 2976×1984, and the
actual execution output is included.

---

## 8. Live Status and Test Plan

### 8.1 Current state

- `lsusb` does not show `04DA:2370`; the camera is not enumerating.
- The card is not mounted.
- No camera test was run in B9.
- No RAW clip exists.

### 8.2 B9.0 — read-only, when the camera returns

1. Run the existing read-only preflight; confirm model/FW/anchors.
2. Record a stock FHD ProRes 422 clip and a stock 3840×2560 HEVC clip.
3. Read `active_fmt`, active quality, and the candidate format block
   `0x171500B0/B4` on both. Determine whether the block tracks the encoder
   input geometry or only a message/metadata field.
4. If the block does not track geometry, trace `0x1_1F524B90` and the
   `SAvpiVen_Init_Prores` width/height source before any patch.

### 8.3 B9.1 — first FHD RAW clip

Use the existing seven-word patch only after B9.0 closes the 1080p front-end:

- master `0x0158`: `w2=0x0A→0x04`, `w5=0x8A7→0xFA` (250 Mbps);
- descriptor `0x3B1`: `2215→250 Mbps`;
- gate predicate, P001 sentinel, UI hidden alternate, and `fmt=9` as already
  byte-verified.

Acceptance:

- `active_fmt=9`, quality `0x0158`, Proxy OFF;
- MOV sample entry `aprh`, 1920×1080, the mode’s actual frame rate (target 23.98p), 12-bit;
- clean `moov`, no buffer-full stop;
- an independently decodable frame.

This is the milestone. If it fails, stop and diagnose the front-end; do not
jump to 4K.

### 8.4 B9.2 — 4K 3:2

Only after B9.1 passes:

1. Identify the master/mode ID and readout class of the stock 3840×2560 HEVC
   mode.
2. Determine whether the RAW descriptor family can be paired with that
   geometry without changing the sensor readout.
3. Verify the actual encoder input is a 3840×2560 Bayer frame with the correct
   stride and CFA pattern. A metadata-only 3840×2560 report is a fail.
4. Do not simply change width/height in the encoder.

### 8.5 B9.3 — 600 Mbps

After a valid 4K 3:2 RAW clip:

- start from the low-tier descriptors (519–648 Mbps) as candidates;
- measure actual bitrate, image quality, dropped frames, and thermals;
- do not assume the descriptor is a hard cap;
- use a measured V90 card and keep the first 600 Mbps test short.

---

## 9. Evidence

| File | Contents |
| :--- | :--- |
| `evidence/raster_full.txt` | Complete raster table through sentinel `0x32` |
| `evidence/master_fhd.txt` | 459 master records, `w2` counts, FHD ProRes rows |
| `evidence/fhd_w2_profile44.txt` | FHD ProRes rows with `w2=4` and the 0x43/0x44 pairs |
| `evidence/raw_descriptor_family.txt` | 65 RAW descriptors `0x3B1`–`0x3F1` |
| `evidence/prores_descriptor_family.txt` | 34 ProRes descriptors `0x3F2`–`0x413` |
| `evidence/mode_table_4k32.txt` | 3840×2560 and 4K/6K mode records |
| `evidence/rcp_names_4k32.txt` | 3840×2560 and ProRes RAW name strings |
| `evidence/aspect_branches.dis` | ProRes config aspect-ratio branches (1:1, 4:3, 16:9, default) |
| `evidence/prores_format_enum.dis` | Format 8–11 → RAWHQ/RAW and CFA strings |
| `evidence/prores_mov_fourcc.dis` | MOV `apcn`/`apch`/`aprn`/`aprh` mapping |
| `evidence/prores_task_dispatch.dis` | ProRes task dispatch and frame-validation path |
| `evidence/prores_config_method.dis` | ProRes configuration method (not per-frame) |
| `evidence/verifier_output.json` | 69-check verifier output |
| `scripts/verify_b9.py` | Host-only verifier |
| `scripts/build_b9_evidence.py` | Regenerates the evidence text files |
| `scripts/dump_b9_disasm.py` | Regenerates the disassembly excerpts |

## 10. Limits

- The camera is absent; no live RAW test was run.
- The 3840×2560 HEVC mode is a stock **HEVC** mode, not a proven RAW mode.
- The RAW profile-to-plugin-format mapping for `0x42/0x43/0x44` is still
  inferred; only the plug-in format 8–11 strings and the `aprn`/`aprh` mux are
  proven.
- The 600 Mbps descriptors are targets, not caps.
- RCM continuous/lossy/fixed-rate behavior remains unproven.
- No NAND, boot-chain, EEPROM, calibration, sensor, P2M, or PWCH write was
  performed.

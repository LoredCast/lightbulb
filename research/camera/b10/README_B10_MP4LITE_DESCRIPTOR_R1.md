# Stage B10 — Descriptor Alignment Correction and the Stock 3.8K MP4 Lite Mode

**Date:** 2026-11-29  
**Target:** Panasonic DC-S5M2 (`MC8223`, FW 3.7)  
**Scope:** Correct the B9 descriptor-parser misalignment, reparse the contiguous
descriptor table, confirm the stock 3840×2560 MP4 Lite mode against the live
camera, and define the first controlled RAW test. No firmware write, no patch,
no mode change, no recording.

Evidence tags: **[PROVEN]**, **[INFERRED]**, **[UNKNOWN]**.

---

## 1. Verdict

B10 corrects a real B9 defect: **the descriptor table is one contiguous
98-record table, not two tables with different layouts.** The B9 “ProRes”
parser started 20 bytes early and associated the previous record’s tag/profile
with the current record’s ID/bitrate. The corrected table runs from `0x3B1`
to `0x412` with a single 0x3C stride and one field layout.

B10 also confirms the review’s best news:

- The stock 3840×2560 mode is **MP4 Lite, 3.8K/10-bit/50M, 25p or 30p,
  full image area** (Panasonic operating instructions).
- The live camera is currently in **`0x0347` =
  `mp4lite_30p_50mbps_3_8k_10bit`**, verified read-only over PTP.
- The firmware mode records at `0x11DC37740`–`0x11DC37860` match that mode:
  3840×2560, HEVC fields, 48 Mbps target, four frame-rate variants.

The first native RAW clip is still **PENDING**. The camera was live in normal
PTP (`04DA:2382`) and was then placed in Service Mode (`04DA:2370`). The first
Service Mode read succeeded and confirmed the stock patch anchors; later
op-0x75 reads timed out. No firmware patch, mode change, or recording was
performed.

---

## 2. Descriptor Alignment Correction

### 2.1 The error

B9 parsed:

| Parser | Start | Records | IDs |
| :--- | ---: | ---: | :--- |
| “RAW” | `0x1_1E6CA8D8` | 65 | `0x3B1`–`0x3F1` |
| “ProRes” | `0x1_1E6CB800` | 34 | `0x3F2`–`0x413` |

The next 0x3C record after `0x3F1` is at `0x1_1E6CB814`, not `0x1E6CB800`.
The second parser was 20 bytes early. For its first record it read:

- tag/profile from the tail of record `0x3F1` (RGO/0x43),
- ID/bitrate from record `0x3F2` (0x3F2/829 Mbps).

Every subsequent tag/profile was shifted by one record.

### 2.2 The corrected table

- Base: `0x1_1E6CA8D8`
- Record: **0x3C bytes**
- Field layout: ID `+0x00`, `w1 +0x04`, `w2 +0x08`, `w3 +0x0C`,
  `w4 +0x10`, `w5 +0x14`, bitrate `+0x18`, `w7 +0x1C`, `w8 +0x20`,
  `w9 +0x24`, `w10 +0x28`, `w11 +0x2C`, `w12 +0x30`, tag `+0x34`,
  profile `+0x38`.
- Records: **98**
- IDs: **`0x3B1`–`0x412`**
- Last record: `0x412` `RIL`, profile `0x4D`, 121 Mbps.
- Next 0x3C slot: `0x1_1E6CBFD0`, ID `0x413`, tag `PIG`, profile `0x48` —
  **not** an R* descriptor. B9’s `0x413` record was a phantom.

Profile counts:

| Profile | Records |
| ---: | ---: |
| `0x42` | 34 |
| `0x43` | 20 |
| `0x44` | 20 |
| `0x4C` | 12 |
| `0x4D` | 12 |

The codec boundary is **not** a table boundary. Profiles `0x42/0x43/0x44`
and `0x4C/0x4D` occur in the same contiguous table. Whether `0x4C/0x4D` is
ProRes 422 or a different RAW tier is still **[UNKNOWN]**. The FHD ProRes
226/151 Mbps matches are suggestive, not proof.

---

## 3. The 0x4C/0x4D Pairs

There are **12** pairs, in two clusters. All have the same `w1/w2/w3/w4`,
approximately two-thirds bitrate, and `w5` changing from 3 to 2.

### 3.1 High-bitrate cluster

| 0x4C | Tag | Bitrate | 0x4D | Tag | Bitrate | Ratio |
| ---: | :--- | ---: | ---: | :--- | ---: | ---: |
| `0x3D7` | RFM | 1944 | `0x3DD` | RFS | 1296 | 0.6667 |
| `0x3D8` | RFN | 1622 | `0x3DE` | RFT | 1081 | 0.6665 |
| `0x3D9` | RFO | 972 | `0x3DF` | RFU | 648 | 0.6667 |
| `0x3DA` | RFP | 811 | `0x3E0` | RFV | 541 | 0.6671 |
| `0x3DB` | RFQ | 778 | `0x3E1` | RFW | 519 | 0.6671 |
| `0x3DC` | RFR | 779 | `0x3E2` | RFX | 519 | 0.6662 |

### 3.2 Low-bitrate cluster

| 0x4C | Tag | Bitrate | 0x4D | Tag | Bitrate | Ratio |
| ---: | :--- | ---: | ---: | :--- | ---: | ---: |
| `0x407` | RIA | 454 | `0x40D` | RIG | 302 | 0.6652 |
| `0x408` | RIB | 378 | `0x40E` | RIH | 252 | 0.6667 |
| `0x409` | RIC | 227 | `0x40F` | RII | 151 | 0.6652 |
| `0x40A` | RID | 189 | `0x410` | RIJ | 126 | 0.6667 |
| `0x40B` | RIE | 181 | `0x411` | RIK | 121 | 0.6685 |
| `0x40C` | RIF | 182 | `0x412` | RIL | 121 | 0.6648 |

B9 reported only the `0x409`/`0x40F` pair and missed the high cluster and the
other low pairs. The two-thirds relation is consistent, but it is still a
descriptor-tier relation, not a proven hard encoder cap.

---

## 4. The 16 × 1000 Mbps Group

IDs `0x3BB`–`0x3CA` are **16** records, all exactly **1000 Mbps**:

- profiles `0x42` (8 records), `0x43` (4), `0x44` (4);
- `w8 = 0x18` for all 16;
- `w5` follows the profile tier (`0x42` 4/5, `0x43` 3, `0x44` 2).

This is a distinct cluster. It may be a transport/recording-bandwidth
specification rather than an encoder compression target. That distinction is
**[UNKNOWN]**; do not use 1000 Mbps as an encoder setting.

---

## 5. Stock 3.8K MP4 Lite — Official and Live

### 5.1 Panasonic documentation

The S5 II operating instructions list:

| Property | Value |
| :--- | :--- |
| File format | MP4(Lite) |
| Resolution | 3840 × 2560 |
| Aspect ratio | 3:2 |
| Frame rate | 25p (PAL) or 29.97p (NTSC) |
| Bitrate | 50 Mbps |
| Codec | H.265 |
| Bit depth | 10-bit |
| Chroma | 4:2:0 |
| Image area | Full-frame |

Reference: Panasonic DC-S5M2 operating instructions, MP4(Lite) recording
modes:
<https://eww.pavc.panasonic.co.jp/dscoi/DC-S5M2/html/DC-S5M2_DVQP2839_eng/0191.html>

### 5.2 Firmware records

At `0x1_1DC1B458`–`0x1_1DC1B4E8`:

```
RCP_MODE_3840x2560_HEVC_420_IBBP_50M_29p
RCP_MODE_3840x2560_HEVC_420_IBBP_50M_25p
RCP_MODE_3840x2560_HEVC_420_IBBP_50M_23p
RCP_MODE_3840x2560_HEVC_420_IBBP_50M_24p
```

The four 0x60-byte mode records at `0x1_1DC37740`, `0x1_1DC377A0`,
`0x1_1DC37800`, and `0x1_1DC37860` are 3840×2560, `f3c=4`, `f40=0x3C`,
`f44=4`, 48 Mbps. The four `f34` codes (`0x16`, `0x15`, `0x14`, `0x13`)
correspond one-to-one with the four names; the exact order is not proven.

### 5.3 Live read-only confirmation

The camera enumerated as `04DA:2382` (`DC-S5M2`), FW 3.7, and answered a
read-only PTP snapshot:

```
GetDeviceInfo: 0x2001, strings "ddP0Panasonic3.7"
OpenSession: 0x2001 via standard 0x1002
Current quality: 0x0347 mp4lite_30p_50mbps_3_8k_10bit
```

The PSM table maps `0x0347` to
`mp4lite_30p_50mbps_3_8k_10bit`, i.e. the 3.8K MP4 Lite 30p 50M 10-bit mode.
No Set opcode, movie start/stop, or firmware write was sent.

This confirms the stock 3840×2560 geometry reference **live**, not just in the
firmware table. It does **not** prove that the sensor produces 3840×2560 Bayer
before debayering, nor that the ProRes RAW encoder accepts that geometry.

### 5.4 Service Mode read-only snapshot

The camera was also placed in Service Mode (`04DA:2370`). The first op-0x75
read succeeded and confirmed the seven patch anchors are stock:

| Anchor | Value |
| :--- | :--- |
| Model | `0x0157` |
| Firmware | `0x0374` (3.7) |
| `active_fmt` | `0x0B` (MP4 Lite family) |
| Proxy | 0 |
| Handler `0x1_1FCF_02D0` | `0xAA0003E4` |
| Master `0x0158` | stock |
| Descriptor `0x3B1` | stock |
| Gate `0x1_1D063FCC` | `0xD2804861` |
| P001 | `38 00 38 80` |
| UI | `EF 81 01 01` |
| Format buffer | `0B 00 04 00` |

The candidate geometry block `0x1_1715_0000`–`0x1_1715_00DF` is **all zero**
in the current 3.8K MP4 Lite mode. The `0x1_0FA6F930` raster table contains
1920×1080, 1280×720, 3840×2160, and 7680×4320 entries, but **no 3840×2560**
entry. So neither block closes Stage 0 in MP4 Lite mode.

Subsequent op-0x75 reads timed out; the camera still enumerates as
`04DA:2370`, but the service interface stopped responding. No write opcode was
sent. The camera needs a power-cycle / Service Mode re-entry before more
reads. The first successful read is preserved in
`evidence/live_service_mode/`.

---

## 6. Native RAW Status

Unchanged from B9, and still the critical gap:

| Item | Status |
| :--- | :--- |
| ProRes RAW format 8 = RAWHQ, 9 = RAW, 10 = RAWHQ1pass, 11 = RAW1pass | **PROVEN** |
| MOV sample entry `aprn`/`aprh` for RAW/RAW HQ | **PROVEN** |
| RAW-specific CFA handling | **PROVEN** |
| ProRes RAW mode names at 3840×2160, 4096×2160, 5728×3024, etc. | **PROVEN** |
| 3840×2560 ProRes RAW name | **ABSENT** |
| Continuous internal Bayer producer | **UNKNOWN** |
| Bayer frame delivery to the ProRes encoder | **UNKNOWN** |
| RAW-specific encoder configuration from the recording profile | **UNKNOWN** |
| Actual RAW compression backend | **UNKNOWN** |
| First valid RAW clip | **PENDING** |

The encoder and mux enumerations are separate. B10 does not establish their
complete connection, and it does not establish that the seven-word patch’s
input-frame assumptions hold.

---

## 7. First Controlled RAW Test

The review’s direction is adopted: **do not proceed with the existing patch
until the format namespace and input-frame geometry are resolved.**

### 7.1 Read-only comparison

When the camera can be switched between stock modes, compare with the same
lens, image area, and frame rate where possible:

| Mode | Purpose |
| :--- | :--- |
| FHD ProRes 422 (`0x01EF`) | known working encoder reference |
| 3.8K MP4 Lite (`0x0347`/`0x0348`) | desired full-frame 3:2 geometry reference |
| 6K open-gate HEVC (`0x01` class) | full-resolution sensor reference |

For each, establish:

- actual recording configuration and frame rate;
- encoder input geometry and buffer format;
- whether the ISP path is Bayer before debayer;
- whether the ProRes encoder receives a RAW/CFA frame or processed YC.

The camera is currently in `0x0347`. Switching to FHD ProRes or 6K HEVC is a
stock mode change, not a firmware write, but it was **not performed** in B10;
it needs a restore plan.

### 7.2 Probe order

1. **B10.0 read-only** — capture the three modes’ configuration and buffer
   geometry. Do not patch.
2. **B10.1 format namespace** — trace the descriptor/profile → plug-in format
   8–11 mapping and the input-frame geometry. Do not patch until this is
   resolved.
3. **B10.2 FHD RAW** — apply the seven-word patch only after B10.1; record
   3–5 s on V90; require multiple distinct, independently decodable RAW
   frames with a correct CFA pattern and a recognizable image.
4. **B10.3 3.8K RAW** — only after B10.2 passes.
5. **B10.4 600 Mbps** — measure actual bitrate/quality/thermals; do not assume
   a descriptor cap.

### 7.3 Acceptance criteria

A RAW-labelled MOV header is not enough. The first clip must have:

- multiple frames, not a single frame or a still;
- correct CFA interpretation;
- a recognizable image;
- independent decode by a standard ProRes RAW reader;
- no buffer-full stop, no dropped-frame pattern, clean `moov`.

If the samples contain processed/YC data or an invalid CFA, the test fails
even if the sample entry says `aprh`.

---

## 8. Verifier and Evidence

`scripts/verify_b10.py` performs **50 checks**, all passing:

- one contiguous 98-record table, IDs `0x3B1`–`0x412`, single 0x3C stride;
- profile counts and all R* tags;
- 12 `0x4C/0x4D` pairs, both clusters, ~2/3;
- the 16 × 1000 Mbps group;
- last record `0x412`, next slot is `PIG`, not a descriptor;
- four 3840×2560 mode records and RCP names;
- the live quality `0x0347` = `mp4lite_30p_50mbps_3_8k_10bit`;
- ProRes format 8–11 and `aprn`/`aprh`;
- no 2976×1984 anywhere.

Actual output: `evidence/verifier_output.json` (50 PASS, 0 FAIL).

| File | Contents |
| :--- | :--- |
| `evidence/descriptor_table_full.txt` | all 98 corrected descriptor records |
| `evidence/descriptor_4c4d_pairs.txt` | 12 pairs, both clusters |
| `evidence/descriptor_1000m_group.txt` | the 16 × 1000 Mbps records |
| `evidence/descriptor_end.txt` | last record and non-descriptor next slot |
| `evidence/mode_table_3_8k.txt` | four 3840×2560 mode records |
| `evidence/rcp_names_3_8k.txt` | four MP4 Lite HEVC names |
| `evidence/lsusb_04da_2382.txt` | live USB descriptor: 04DA:2382, PTP Still Image |
| `evidence/live_ptp_snapshot.txt` | live read-only PTP snapshot |
| `evidence/live_service_mode/anchors_success.txt` | Service Mode stock-anchor read |
| `evidence/live_service_mode/anchors_success.json` | machine-readable stock anchors |
| `evidence/live_service_mode/geometry_success.txt` | MP4 Lite geometry/raster reads |
| `evidence/live_service_mode/timeout_note.txt` | later op-0x75 timeout note |
| `evidence/live_ptp_snapshot.json` | machine-readable snapshot |
| `evidence/live_ptp_descriptors/` | raw PTP descriptor dumps |
| `evidence/prores_format_enum.dis` | format 8–11 and CFA strings |
| `evidence/prores_mov_fourcc.dis` | `apcn`/`apch`/`aprn`/`aprh` mapping |
| `evidence/verifier_output.json` | 50-check output |

## 9. Limits

- The camera was in normal PTP (`04DA:2382`) and briefly in Service Mode
  (`04DA:2370`). The first Service Mode read succeeded; later op-0x75 reads
  timed out, so a power-cycle / re-entry is needed for more reads.
- No internal Bayer buffer, CFA pattern, or encoder input was read in Service
  Mode; the candidate format block was zero in MP4 Lite.
- No mode change, recording, or patch was performed.
- The 3.8K MP4 Lite mode is a stock **HEVC 4:2:0** mode, not a RAW mode.
- The descriptor codec boundary is still unresolved.
- The 1000 Mbps group’s transport-vs-encoder meaning is unresolved.
- The first valid RAW clip remains pending.

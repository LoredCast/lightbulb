# Codec Evidence — First Stock Stream Validation

**Date:** 2026-11-28  
**Body:** Panasonic DC-S5M2 (`MC8223`, FW 3.7)  
**Source:** disposable SD clips recorded through the stock camera menu  
**Read-only validation:** `stream_validator.py` (`stream-validator-v0.4`, ffprobe + ISO BMFF fallback)  
**Evidence taxonomy:** `codec_inventory.py` C1.1/C1.2 (declared / accepted / produced)

## Clips

| Clip | Mode ID | Declared mode | Role | Size | SHA-256 |
|---|---|---|---|---:|---|
| `PS528798.MOV` | `0x01F4` | `mov_30p_150mbps_4k_420_10bit` | primary | 124,231,496 B | `1c6919346b1fae8098a059383bb693b484ac5a407be45a03155764556513ec1a` |
| `PS528799.MOV` | `0x01F0` | `mov_60p_200mbps_4k_422_10bit` | primary | 168,303,540 B | `795c80a1de79f0e1a2f5edefdbba778193ded3f3b2b78204d7783e6650ba7873` |
| `PS528800.MOV` | `0x01F4` | `mov_30p_150mbps_4k_420_10bit` | control repeat | 97,923,029 B | `705851c958dce757b28c98bca81a475c9cd6616773213e5cc1a2ce2bfaf10dd3` |

## Validator results

| Clip | Codec / profile | Pixel format | Raster | Frames | Bitrate | Frame type | Timestamps | Clean stop | Valid |
|---|---|---|---|---:|---:|---|---|---|---|
| `PS528798` | HEVC Main 10 | `yuv420p10le` | 3840×2160 | 195 | 145.08 Mbps | Long-GOP (13/195 I) | continuous | yes | yes |
| `PS528799` | H.264 High 4:2:2 | `yuv422p10le` | 3840×2160 | 360 | 202.29 Mbps | Long-GOP (12/360 I) | continuous | yes | yes |
| `PS528800` | HEVC Main 10 | `yuv420p10le` | 3840×2160 | 150 | 147.93 Mbps | Long-GOP (10/150 I) | continuous | yes | yes |

## Mapping correction

Clip 2 was initially mapped to `0x01E6` (`mov_60p_200mbps_c4k_422_10bit`). The
mode-matching check rejected that mapping: `C4K` in the S5 II menu XML is
**4096×2160** (`title_v_quality_mov_60p_200mbps_c4k_422_10bit`), while the
recorded clip is **3840×2160**.

The correct mode is **`0x01F0`** (`mov_60p_200mbps_4k_422_10bit`), declared in
the XML as `3840x2160,59.94p,422/10-L 200Mbps`. The APS-C crop changes the
sensor readout, not the output raster.

`0x01E6` is accepted by the body (see the PTP section below) but has not been
produced; no 4096×2160 C4K clip has been recorded.

## PTP stock acceptance — MOV and MP4 (2026-11-28)

Read-only USB PTP `04DA:2382` probes:

### MOV — 4K filter state

- `0x9108 GetDevicePropDesc`, property `0x06000013`
- Current: `0x01F4` `mov_30p_150mbps_4k_420_10bit`
- Supported values: **30** MOV modes
- Descriptor: 154 bytes, SHA-256 `ad66957da9e12424e60194bd7e478b0b6dc04d55c55c8cce583142fe48fc8b8e`

The 30-mode list includes `0x01F0` and `0x01E6` (C4K 60p 200 Mbps 4:2:2), but
**not** 6K/5.9K or FHD 120p/100p. This is a subset of the expanded capture below.

### MOV — expanded filter state

- Same opcode/property, after changing the Rec Quality filter
- Current: `0x02DE` `mov_30p_200mbps_6k_420_10bit`
- Supported values: **38** MOV modes
- Descriptor: 170 bytes, SHA-256 `9b7928e532040d8eac8b50065b8419ad2ac56f8b0e96df85f7cee1e9dfbc5d2a`

This is a superset of the 30-mode list and adds:

- 6K 3:2 30p/24p
- 6K 17:9 30p/24p
- 5.9K 30p/24p
- FHD 120p 150 Mbps (`0x01FA`, `0x01FB`)

It is still an NTSC capture; PAL 25p/50p/100p modes are absent. The expanded
MOV list is the one used for the inventory below.

### MP4

- Same opcode/property, after a manual camera video-format switch to MP4
- Current: `0x016F` `mp4_24p_72mbps_4k_10bit`
- Supported values: **8** MP4 modes
- Descriptor: 110 bytes, SHA-256 `8f2c72f125d3874e19ed3bce68d303d0bf8fb238163836bcadb551ac5b2ab746`

Both captures opened and closed a PTP session; no camera writes.

Artifacts:

- `ptp_quality_mov_2026-11-28.json` / `.bin` (4K filter, 30 modes)
- `ptp_quality_mov_any_2026-11-28.json` / `.bin` (expanded, 38 modes)
- `ptp_quality_mp4_2026-11-28.json` / `.bin` (8 modes)
- `accepted_evidence_mov_2026-11-28.json`
- `accepted_evidence_mov_any_2026-11-28.json`
- `accepted_evidence_mp4_2026-11-28.json`
- `accepted_evidence_mov_any_mp4_2026-11-28.json`
- `codecs_with_ptp_mov_any_mp4_2026-11-28.json` / `.csv`

## Evidence state and classification

| Mode | Declared | Accepted | Produced | Classification |
|---|---|---|---|---|
| `0x01F4` | yes | yes (stock menu + PTP) | yes (`PS528798`, `PS528800`) | `available-stock` |
| `0x01F0` | yes | yes (stock menu + PTP) | yes (`PS528799`) | `available-stock` |
| `0x01E6` | yes | yes (PTP MOV list) | no | `accepted-not-produced` |
| 36 other MOV modes | yes | yes (PTP expanded MOV list) | no | `accepted-not-produced` |
| 8 MP4 modes | yes | yes (PTP MP4 list) | no | `accepted-not-produced` |
| 47 remaining S5 II modes | yes | no | no | `declared-stock` |
| 86 S5 IIX-only modes | yes (S5 IIX) | no | no | `declared-gated` |

Inventory with clips and expanded MOV+MP4 accepted evidence attached:

- **2 `available-stock`**
- **44 `accepted-not-produced`**
- **47 `declared-stock`**
- **86 `declared-gated`**
- 0 `backend-absent`, 0 `hardware-limited`

## Findings

1. Both tested stock modes are **Long-GOP**, not All-Intra.
2. The 30p 150 Mbps 4:2:0 10-bit path is **HEVC Main 10**.
3. The 60p 200 Mbps 4:2:2 10-bit path is **H.264 High 4:2:2 10-bit**.
4. The repeat clip matches the primary clip's codec/profile/pixel format and
   remains Long-GOP; this is a valid control.
5. Both clips have continuous timestamps and clean container termination by
   the validator.
6. Raster matching correctly caught the C4K/4K mapping error before it could
   enter the evidence matrix.
7. The PTP MOV list confirms `0x01E6` is accepted by the body, but it is not
   produced; `0x01F0` is the produced 3840×2160 mode.
8. The PTP lists are context-filtered: MOV returned 30 modes in the 4K filter
   state and 38 in the expanded state; MP4 returned 8. The expanded MOV list
   includes 6K/5.9K and FHD 120p/100p; PAL 25p/50p/100p modes remain absent.
9. Combined PTP acceptance covers 46 modes; only 2 have validated produced clips.

## Evidence files

- `research/evidence/codec_evidence_2026-11-28.json` — validator outputs,
  SHA-256, provenance, accepted evidence.
- `research/evidence/codecs_with_clips_2026-11-28.json` — full inventory
  with clips attached.
- `research/evidence/codecs_with_clips_2026-11-28.csv` — 18-column
  inventory export.

## Boundaries

This report does **not** establish:

- any All-Intra or ProRes behavior;
- any mode not present in these clips;
- any service-mode-only behavior;
- any sensor/P2M/PWCH behavior;
- stock-mode PTP acceptance (the planned read-only USB PTP baseline remains
  pending).

No camera writes. No network access. Clips remain on the SD card; only hashes
and validator outputs are in the repo.

# DC-S5 (Mark I) vs DC-S5 II — Dormant RAM-Table Method Comparative Analysis

**Date:** 2026-11-28  
**Targets Compared:**
- **DC-S5 (Mark I, `MC801`, stock FW 2.9)** — public `s5-unlocker` volatile RAM-table method
- **DC-S5 II (`MC8223`, stock FW 3.7)** — L² dual-world RTOS + Linux coprocessor architecture

**Scope:**  
This document is a **read-only, documentation-only comparative analysis**.
- **No camera or USB access** was performed.
- **No device, RAM, flash, EEPROM, calibration, or boot-chain writes** were performed.
- **No patch design and no feature-enablement proposal** is included or implied.
- **No raw firmware images** were read or decrypted.

**Inputs used:**
1. S5-unlocker documentation and source:
   - `s5-unlocker/README.md`
   - `s5-unlocker/UNLOCKABLE_FEATURES.md`
   - `s5-unlocker/docs/index.html`
   - `s5-unlocker/mac-cli/s5_59k_branch.c`
2. [`s5ii_os/RTOS_CODEC_GATE_REPORT.md`](../codec/RTOS_CODEC_GATE_REPORT.md)
3. [`psm_mode_send.md`](../../../research/notes/ipc/psm_mode_send.md)
4. [`psm_mode_table.tsv`](../../../research/tables/psm_mode_table.tsv)
5. `MC8223_allmenu.xml` and `MC8223X_allmenu.xml`
6. [`s5ii_os/RECOVERY.md`](../status/RECOVERY.md)

**Confidence Tags Used Throughout:**
- **`[PROVEN]`** — Directly observed in one of the input files above (with file/section/address citation).
- **`[INFERRED]`** — Logically follows from cited `[PROVEN]` facts, but not directly observed at a verified address/binary read.
- **`[UNKNOWN]`** — Not established by the attached evidence; requires separate, undumped observation and must not be assumed.

---

## 0. Executive Summary

1. **Why the S5-unlocker RAM-table method worked on S5 Mark I (`MC801`, FW 2.9) `[PROVEN]`:**  
   The S5 Mark I runs a 32-bit ARM Thumb RTOS image whose live movie-quality table (`0x08AA45E0`) already contains complete dormant entries (codec, raster, fps, bitrate, glyphs, strings) for `6K 3:2 23.98p` (`0x00ED`), `5.9K 16:9` (`0x00F1`/`0x00F4`), and 400 Mbps All-I modes (`s5-unlocker/README.md` L40; `UNLOCKABLE_FEATURES.md` §1–§2). Its Service Mode (`04DA:2370`) exposes 16-bit read/write primitives `op 0x9B` / `op 0x9C` across 32-bit RW RAM (`0x08xxxxxx`) and ROM-in-RAM (`0x86xxxxxx`/`0x87xxxxxx`), and normal Power-Switch OFF/ON preserves DRAM via self-refresh (`README.md` L7, L42–L48; `UNLOCKABLE_FEATURES.md` L4–L9).

2. **S5 II (`MC8223`, FW 3.7) structural equivalents of the S5-unlocker RTOS tables `[PROVEN]` / `[UNKNOWN]`:**  
   - **Architecture & transport `[PROVEN]`:** S5 II is a 64-bit AArch64 dual-world (RTOS + Linux coprocessor) camera. **Zero S5 Mark I addresses apply to S5 II**, `op 0x9C` is not used (`RECOVERY.md` §1), and even numeric quality IDs (`QID` / `id_hex`) were renumbered between `MC801` and `MC8223` (e.g., `0x00ED` is `6K 3:2 23.98p` on S5 I vs stock `mov_30p_150mbps_a4k_10bit` on S5 II; `psm_mode_table.tsv`).
   - **RTOS table mapping `[UNKNOWN]`:** **None** of the six S5-unlocker RTOS table/code structures (live movie-quality table, validator whitelist, master ROM-in-RAM template, active MOV source template, live UI menu buffer, recording-limit getter) has a located RTOS virtual address on S5 II (`RTOS_CODEC_GATE_REPORT.md` §0, §3.3, §7.1). Only the **Linux-side** `psm` tables (`0x475200` 179-mode table; `0x47B7D0` 264-entry master setting table; `psm_mode_send.md` §2), the **Linux menu XMLs** (`MC8223_allmenu.xml` / `MC8223X_allmenu.xml`), the **Core 2 `nwa` transport/router** (`0x1CB67180` / `0x1CB697C0`), and the **compiled model header** (`0x1_0F93_601C = 0x0157`; `RTOS_CODEC_GATE_REPORT.md` §8.4) are mapped.

3. **Do the 86 S5 IIX-only mode IDs exist in S5 II RTOS tables? `[PROVEN]` (Linux) vs `[UNKNOWN]` (RTOS):**  
   - **In Linux `psm` (`0x475200` and `0x47B7D0`) and `MC8223X_allmenu.xml`:** **`[PROVEN]`** — all **86** S5 IIX-only recording modes (**44 All-Intra MOV** `id_hex` `0x00E0..0x032E`, `NetType 0x0A1`; **42 ProRes** `id_hex` `0x029B..0x030F`, `NetType 0x0EE`) are present (`psm_mode_send.md` §2; `psm_mode_table.tsv`; XML diff).
   - **In S5 II RTOS tables (`program` / `compress_pr` / `postboot*_r`):** **`[UNKNOWN]`** (`RTOS_CODEC_GATE_REPORT.md` §0 item 5, §4.1, §4.5). Unlike S5 I (where dormant rows in `0x08AA45E0` were directly inspected in RAM), no S5 II RTOS dump contains a decoded table of the 86 IDs, All-Intra/ProRes codec strings, or a video-encoder task, and the S5 II vs S5 IIX `program` and `compress_pr` partitions differ as encrypted ciphertext (`RTOS_CODEC_GATE_REPORT.md` §4.2–§4.3). Live S5 II PTP `0x06000013` descriptors exclude all 86 IDs and reject three tested All-I IDs (`0x01E4`, `0x00E5`, `0x017A`) with `0x201D` (`InvalidParameter`), proving a **mode-selection/property allowlist gate** without proving whether the underlying RTOS mode table or encoder configuration path is present or absent (`RTOS_CODEC_GATE_REPORT.md` §0 items 2, 5, 6).

4. **Power-switch vs battery-pull DRAM persistence evidence `[PROVEN]` / `[UNKNOWN]`:**  
   - **S5 Mark I:** Power-Switch OFF/ON preserves volatile RAM via DRAM self-refresh until battery door open / battery removal forces cold boot (`s5-unlocker/README.md` L7, L54; `UNLOCKABLE_FEATURES.md` L8–L9) **`[PROVEN]`**.
   - **S5 II battery removal (≥5 s):** Drains standby rails (`PWRCNT` cold latch reset) and clears volatile camera DRAM, while SD/USB-SSD exports (`\DATA\*`) remain persistent by design (`RECOVERY.md` §2 L39–L41, §4 L61–L66) **`[PROVEN]`**.
   - **S5 II normal Power-Switch OFF/ON DRAM retention:** **`[UNKNOWN]`** — none of the attached S5 II documents records a power-switch-only suspend-to-RAM retention observation on `MC8223` FW 3.7.

---

## 1. Public S5-Unlocker RAM-Table Method (`MC801`, FW 2.9)

All facts in this section are **`[PROVEN]`** from `s5-unlocker/README.md`, `s5-unlocker/UNLOCKABLE_FEATURES.md`, `s5-unlocker/docs/index.html`, and `s5-unlocker/mac-cli/s5_59k_branch.c`.

### 1.1 Transport and Safety Preconditions on S5 Mark I

- **Entry & USB identity:** Hold `PLAYBACK + AF/AE LOCK` + Power ON → temporary Service Mode `04DA:2370` (`README.md` L21; `docs/index.html` L299–L300).
- **Primitives:** 16-byte framed vendor USB transfers using **`op 0x9B`** (16-bit halfword read) and **`op 0x9C`** (16-bit halfword write) with 32-bit little-endian target addresses (`UNLOCKABLE_FEATURES.md` L4; `mac-cli/s5_59k_branch.c` L90–L137).
- **13-anchor signature check (`docs/index.html` L370–L384):** Before any write, `SIG_CHECKS` reads 13 fixed halfwords across `0x866B493A..0x866B4956` (code anchors), `0x86F15E8C` / `0x86F15E98` (whitelist anchor `0x00CE` and sentinel `0xFFFF`), `0x87089604` / `0x87089634` (master ROM-in-RAM template anchor/sentinel), `0x08A68C4C` (active template anchor), `0x08A6844C` (live UI anchor), and `0x868261B4..0x868261B8` (recording-limit getter prologue/epilogue).

### 1.2 Coupled RTOS Structures Used on S5 Mark I

The S5-unlocker workflow relies on a **five-structure RTOS chain** (plus an alternate branch-override path in `s5_59k_branch.c`):

| # | Structure (S5 Mark I `MC801` FW 2.9) | Base / Slot VA | Role & Mechanism | Citation | Status |
|---|---|---|---|---|---|
| 1 | **Live Movie-Quality Table** | `0x08AA45E0` | Holds complete per-QID records (codec, resolution, aspect, fps, target bitrate field `w5`, UI glyphs, string IDs) for both stock and dormant modes (`0x00ED` 6K 3:2, `0x00F1`/`0x00F4` 5.9K, `0x0098`/`0x00B8`/`0x0090`/`0x00A9`/`0x00D0` All-I). Not modified by the standard 19-word menu injection; read natively once a QID is selected. | `README.md` L40; `UNLOCKABLE_FEATURES.md` §1–§3 | `[PROVEN]` |
| 2 | **NTSC Validator Whitelist** | Base `0x86F15E30`; slots `0x86F15E90..0x86F15E96`; sentinel `0xFFFF` at `0x86F15E98` | Array of `[qid, 0x8000\|qid]` 16-bit pairs checked by validator `0x864629B2`. Standard tool swaps tail FHD slots `0x00D1`/`0x00D2` for `0x00F1`/`0x00ED`. (PAL list at `0x86F15E9A`.) | `README.md` L44; `UNLOCKABLE_FEATURES.md` L28, L46; `docs/index.html` L388–L392 | `[PROVEN]` |
| 3 | **Master ROM-in-RAM MOV Template** | Base `0x87089524`; slots `0x87089614..0x8708962C` (8-byte stride) | Writable ROM-in-RAM copy copied into `0x08A68B6C` on soft Power-Switch wake-up; updating it allows table swaps to survive suspend-to-RAM. | `README.md` L45; `UNLOCKABLE_FEATURES.md` L8, L22, L29; `docs/index.html` L394–L398 | `[PROVEN]` |
| 4 | **Active NTSC MOV Source Template** | Base `0x08A68B6C`; slots `0x08A68C5C..0x08A68C74` (PAL at `0x08A68C84`) | Active RAM template copied into the live UI menu buffer `0x08A6836C` by `0x866930B6` whenever the Rec Quality menu opens. | `README.md` L46; `UNLOCKABLE_FEATURES.md` L30, L69; `docs/index.html` L400–L404 | `[PROVEN]` |
| 5 | **Live UI Menu Buffer** | Base `0x08A6836C`; slots `0x08A6845C..0x08A68474` | Live Rec Quality UI entries validated by `0x86693126`, with visibility flag halfword `0x0104` (`VISIBLE`, vs hidden `0x0101`/`0x0102`) at `+0x02` (`0x08A6845E`, `0x08A6846E`). | `README.md` L47; `UNLOCKABLE_FEATURES.md` L31, L68; `docs/index.html` L406–L412 | `[PROVEN]` |
| 6 | **Recording-Limit Getter** | Function `0x86826102`; instruction `0x868261B6` | Thumb-1 return instruction `0x4628` (`mov r0, r5`) replaced with `0x2000` (`movs r0, #0`), bypassing 30-min (`0x708` s) and 15-min (`0x384` s) recording limits. | `README.md` L48; `UNLOCKABLE_FEATURES.md` L21; `docs/index.html` L414–L415 | `[PROVEN]` |
| 7 | **Alternate Active-QID Branch Override** | `0x866B492A` (`0x866B493C`, `0x866B4954`); state `0x08CC5538` (`ACTIVE_QID`), `0x08CC59E6` (`HDMI_RAW_FLAG`), `0x08CC5A06` (`HDMI_RAW_QID`) | Two Thumb-1 halfwords in `s5_59k_branch.c` (`beq`→`b`, `ldrh r0,[r0]`→`movs r0, #qid`) forcing a preset QID without full menu injection. | `mac-cli/s5_59k_branch.c` L4–L6, L29–L37, L51–L57 | `[PROVEN]` |

### 1.3 Necessary Conditions That Made S5-Unlocker Work on S5 Mark I

All four preconditions held simultaneously on `MC801` FW 2.9 **`[PROVEN]`**:
1. **Dormant entries already populated in RTOS RAM (`0x08AA45E0`):** Codec/raster/UI metadata for `0x00ED` and `0x00F1` already existed in the single shared `MC801` RTOS image (`README.md` L40; `UNLOCKABLE_FEATURES.md` §2).
2. **Encoder hardware/pipeline already present:** The S5 I Venus Engine already implemented the 2-core HEVC tile-split encoder (`3072+2880` for 6K, `2944+2944` for 5.9K; `README.md` L40). Notably, even on S5 I, `UNLOCKABLE_FEATURES.md` §4 L76 explicitly records **internal ProRes and internal RAW as hardware-absent** and non-unlockable by RAM-table swaps.
3. **Single-world RTOS menu/validator ownership:** The Rec Quality UI buffer (`0x08A6836C`), active template (`0x08A68B6C`), master ROM-in-RAM template (`0x87089524`), and validator whitelist (`0x86F15E30`) all lived in directly addressable 32-bit RTOS RAM reachable via `op 0x9B`/`op 0x9C`.
4. **Suspend-to-RAM persistence:** Normal Power-Switch OFF/ON retained DRAM self-refresh across shoots (`README.md` L7, L54; `UNLOCKABLE_FEATURES.md` L8).

---

## 2. Architecture & Table Mapping: S5 Mark I vs S5 II (`MC8223`, FW 3.7)

### 2.1 Platform & Transport Comparison

| Dimension | DC-S5 Mark I (`MC801`, FW 2.9) | DC-S5 II (`MC8223`, FW 3.7) | Status |
|---|---|---|---|
| **ISA & Address Space** | 32-bit ARM Thumb (`0x08xxxxxx` RW RAM, `0x86xxxxxx`/`0x87xxxxxx` ROM-in-RAM) (`s5-unlocker/README.md` L42–L48; `mac-cli/s5_59k_branch.c` L4–L6) | 64-bit AArch64 dual-world: RTOS `program` (`0x1_0F92_6000..0x1_1464_E280`, header `0x1_0F93_6000`), cached app region (`0x1_1CA3_9000..0x1_1DB1_9000`), idle video ring (`0x1_C27E_0000..0x1_CDBE_0000`), plus Linux coprocessor (`psm`, `nwa`, `usbd`, `ptpip`) (`RTOS_CODEC_GATE_REPORT.md` §2, §6.5, §8; `RECOVERY.md` §1) | `[PROVEN]` |
| **Address / QID Compatibility** | S5 I addresses & QIDs (`0x00ED` = 6K 3:2 23.98p; `0x00F1` = 5.9K 16:9 23.98p) (`UNLOCKABLE_FEATURES.md` L18–L19) | **Zero S5 I addresses apply** (see `RECOVERY.md` §1). **Numeric QIDs were also renumbered:** in `psm_mode_table.tsv`, `0x00ED` is stock `mov_30p_150mbps_a4k_10bit`, `0x00F1` is S5 IIX-only `mov_24p_400mbps_a4k_10bit`, and `mov_30p_200mbps_6k_420_10bit` is `0x02DE`. | `[PROVEN]` |
| **Service Mode Entry & PID** | `PLAYBACK + AF/AE LOCK` + Power ON → `04DA:2370` (`README.md` L21) | `PLAYBACK + AF-ON` + Power ON → `04DA:2370` (`RECOVERY.md` §4 L67); stock USB PTP uses `04DA:2382` (`RTOS_CODEC_GATE_REPORT.md` §2.6 L260) | `[PROVEN]` |
| **Service Mode USB Transport** | `op 0x9B` (16-bit read) / `op 0x9C` (16-bit write) (`UNLOCKABLE_FEATURES.md` L4; `mac-cli/s5_59k_branch.c` L95, L117) | **`op 0x9C` is not used** (`RECOVERY.md` §1). Read-only access uses `op 0x48` (anchors / bit-31-clear VAs only; banned on `>= 0x1_C000_0000`) and `op 0x75` (high ring / fallback); volatile scratch staging in documented windows uses `op 0x76` (`RECOVERY.md` §1 L9–L20; `RTOS_CODEC_GATE_REPORT.md` §6.1 L617–L619) | `[PROVEN]` |
| **Control-Plane Split** | Single RTOS owns UI menu, validation, and recording setup (`README.md` L40–L48) | **Split across two worlds and two paths:** (A) Linux `psm` (`0x427010`/`0x40E100`) → `0x42BFA8` `(NetType, NetValue)` → `nwa` (`/tmp/unix_sockstream_nwa`, 512 B `cmd=0x0002`) → ICC `0xC001→0x8001` (ICSM Pool 1 `PA 0x4_0010_4000`) → Core 2 RTOS (`0x1CB697C0` → `0x1CB69CC0` → `0x1CB67180` → `[[0x1_150C_D500]]`/`0x1_142B_8DA0`); (B) Stock USB PTP (`04DA:2382`) → `usbd` (raw ICC `0xC002→0x0001` bridge) → Core 0 RTOS PTP stack (`0x9108`/`0x9409`, property `0x06000013`) (`psm_mode_send.md` §3–§4; `RTOS_CODEC_GATE_REPORT.md` §2.1–§2.7) | `[PROVEN]` (`usbd`→Core 0 PTP parser location `[INFERRED]` high confidence) |
| **Firmware Packaging Diff (Sibling Tiers)** | Single `MC801` FW 2.9 binary ships dormant 6K/5.9K/All-I entries in `0x08AA45E0` (`UNLOCKABLE_FEATURES.md` §2) | S5 II (`S5m2_V37.bin`) and S5 IIX (`S5m2XV27.bin`) share 48/58 partitions (including DSP/ISP `dsp_kizu_*`, `raw_kizu_*`, `hm_*`, `hr_*`, and 18.6 MB `osddata`), but **differ in all 10 model/RTOS partitions**: `program` (46,923,776 B, AES-CTR ciphertext), `compress_pr` (16,777,216 B, AES-CTR ciphertext), `postboot1_r` (×2), `postboot3_r` (×2), `postboot5_r` (×2), `eep_fix`, and `osdover` (`RTOS_CODEC_GATE_REPORT.md` §4.2–§4.3, §8.4) | `[PROVEN]` (from `RTOS_CODEC_GATE_REPORT.md`) |

### 2.2 Structure-by-Structure Mapping (S5-Unlocker → S5 II)

| S5-Unlocker Structure (`MC801` FW 2.9) | S5 II Linux / XML Counterpart (if any) | S5 II RTOS Equivalent | Mapping Status & Evidence |
|---|---|---|---|
| **1. Live Movie-Quality Table** (`0x08AA45E0`) | Linux `psm` `.rodata` **179-entry JSON mode-ID table** at `VA 0x475200..0x475D2F` (`16 B` stride, `{u64 id, const char *name}`, IDs `0x0012..0x0348`, no flags/codec params) + **264-entry master setting table** at `VA 0x47B7D0..0x47D08F` (`24 B` stride, mapping names → `(NetType, NetValue)`) (`psm_mode_send.md` §2.1–§2.2). These are string/enum lookup tables only — they carry **no** encoder/bitrate/raster/GOP descriptors. | **Undumped RTOS quality/encoder descriptor table** (plausibly in `program` `0x1_0F92_6000..0x1_1464_E280` or app region `0x1_1CA3_9000..0x1_1DB1_9000`). | Linux tables **`[PROVEN]`**; S5 II RTOS equivalent **`[UNKNOWN]`** (`RTOS_CODEC_GATE_REPORT.md` §0 item 5, §4.1, §7.1). |
| **2. Validator Whitelist** (`0x86F15E30` / `0x864629B2`) | Linux `psm` videoquality set handlers (`0x427010` JSON, `0x40C7F0`/`0x40E100` CGI) perform **no** model check (`NETUTIL_GetConfigModelNumber` `0x4038B0`/`0x40A040` is not called on the set path; `RTOS_CODEC_GATE_REPORT.md` §2.1 L159–L169). | **Two distinct RTOS validation surfaces:** (a) **USB PTP `0x06000013` allowlist** — exposes 30 MOV IDs (4K filter) / 38 MOV IDs (expanded) + 8 MP4 IDs, excludes all 86 S5 IIX IDs, accepts `0x01E6`→`0x2001`, rejects `0x01E4`/`0x00E5`/`0x017A`→`0x201D` (`InvalidParameter`); handler & source array VA not dumped (`RTOS_CODEC_GATE_REPORT.md` §2.6, §3.1–§3.3). (b) **Core 2 `nwa` `cmd=0x0002` stock subscriber** — absent from service-mode list `0x1_142B_8DA0` (3 entries: `0x1_1CB6_9D70`, `0x1_1CF3_11F0`, `0x1_1D1F_2850`), outside covered window `0x1CB67000..0x1CB6FFFF`; validation table unknown (`RTOS_CODEC_GATE_REPORT.md` §2.3–§2.5, §3.3). | Gate behavior on PTP **`[PROVEN]`**; RTOS location **`[INFERRED]`** (high confidence); exact RTOS handler/table VAs & `cmd=2` gate **`[UNKNOWN]`**. |
| **3. Master ROM-in-RAM Template** (`0x87089524`) | No single Linux ROM-in-RAM menu template. Remote/CGI menu schemas are static XML files (`MC8223_allmenu.xml` vs `MC8223X_allmenu.xml`) selected via model identity; `psm` calls `NETUTIL_GetConfigModelNumber` at `0x4047E8`, `0x461D64`, `0x46267C` (`RTOS_CODEC_GATE_REPORT.md` §2.1 L161–L169). | Compiled model number in `program` header: `*(u16*)0x1_0F93_601C = 0x0157` (`MC8223`, vs `0x0160` `MC8223X`), exported to Linux by `NwabTaskMain` `0x5004` builder (`0x1CB67D30..0x1CB67D6C`); `eep_fix` mirror at `0x1_0F87_0000` (128 KiB, opaque) (`RTOS_CODEC_GATE_REPORT.md` §3.4, §8.2, §8.4). Whether RTOS OSD menus copy from a ROM-in-RAM master template like S5 I is unverified. | Model header `0x1_0F93_601C` & `0x5004` export **`[PROVEN]`**; RTOS master menu template equivalent **`[UNKNOWN]`** (`RTOS_CODEC_GATE_REPORT.md` §3.4). |
| **4. Active MOV Source Template** (`0x08A68B6C` / `0x866930B6`) | None on Linux (`psm` translates strings from `.rodata`/`.data` `0x47B7D0` / `0x4B5738` for `NetType 0x0A1` MOV and `0x4B51E0` for `NetType 0x0EE` ProRes; `psm_mode_send.md` §2.2). | Undumped in RTOS (`osddata` 18.6 MB is shared across S5 II/IIX; `osdover` differs; `RTOS_CODEC_GATE_REPORT.md` §4.2). | **`[UNKNOWN]`**. |
| **5. Live UI Menu Buffer** (`0x08A6836C` / `0x86693126`) | Remote/app menu declaration: `MC8223_allmenu.xml` (105 `v_quality` nodes) vs `MC8223X_allmenu.xml` (191 `v_quality` nodes) — UI/model evidence only (`RTOS_CODEC_GATE_REPORT.md` §5.1 L538–L539). | In-camera RTOS OSD Rec Quality menu buffer VA and visibility-flag format are undumped (`RTOS_CODEC_GATE_REPORT.md` §4.1). | XML menus **`[PROVEN]`** (UI/model only); RTOS live OSD menu buffer **`[UNKNOWN]`**. |
| **6. Recording-Limit Getter** (`0x86826102` / `0x868261B6`) | Not mapped in attached Linux docs. | Not mapped in attached S5 II RTOS docs (no recording-limit getter VA is identified in `RTOS_CODEC_GATE_REPORT.md`). | **`[UNKNOWN]`**. |
| **7. Active-QID State / Override** (`0x08CC5538` / `0x866B492A`) | `psm` does not store persistent camera active quality locally; it forwards `cmd=0x0002` (`NetType`, `NetValue`) to `nwa` and reads RTOS reply status at `wire+0x0C` (`psm_mode_send.md` §4.3). | PTP descriptor exposes current quality `u16` at payload offset `+0x58` (e.g., `0x01F4` MOV 4K, `0x02DE` MOV expanded, `0x016F` MP4; `RTOS_CODEC_GATE_REPORT.md` §2.6, §5.3). Backing RTOS active-QID global VA is undumped. | Serialized PTP current-QID field **`[PROVEN]`**; RTOS backing VA **`[UNKNOWN]`**. |

---

## 3. Do the 86 S5 IIX-Only Mode IDs Exist in S5 II RTOS Tables?

### 3.1 Exact Reconciliation of Linux `psm` vs Menu XMLs (`[PROVEN]`)

Direct cross-verification of [`psm_mode_table.tsv`](../../../research/tables/psm_mode_table.tsv), [`psm_mode_send.md`](../../../research/notes/ipc/psm_mode_send.md), `MC8223_allmenu.xml`, and `MC8223X_allmenu.xml` establishes the exact Linux-side counts:

| Artifact | Total Modes / Nodes | Breakdown | Status |
|---|---|---|---|
| `psm` `0x475200` (`psm_mode_table.tsv`) | **179** recording mode IDs (`0x0012..0x0348`) | **122** `mov` (`NetType 0x0A1`), **42** `prores` (`NetType 0x0EE`), **13** `mp4` (`NetType 0x05F`), **2** `mp4lite` (`NetType 0x101`) (`psm_mode_send.md` §2.1–§2.2) | `[PROVEN]` |
| `MC8223_allmenu.xml` (S5 II) | **1,597** total XML `id`s; **105** `menu_item_id_v_quality_*` | **93** recording modes present in `psm_mode_table.tsv` + **12** `hdmi_raw_mov_*` output modes (CGI-only `NetType 0x0F6`, absent from `0x475200`) | `[PROVEN]` |
| `MC8223X_allmenu.xml` (S5 IIX) | **1,865** total XML `id`s; **191** `menu_item_id_v_quality_*` | All **179** recording modes in `psm_mode_table.tsv` (`0` TSV modes missing) + same **12** `hdmi_raw_mov_*` modes | `[PROVEN]` |
| **Exact Delta (`MC8223X` − `MC8223`)** | **+268** XML `id`s (`0` unique to `MC8223`) | **86** `menu_item_id_v_quality_*` + **172** `title_v_quality_*` (`86 × 2`, normal + `_q`) + **5** non-`v_quality` menu items (`menu_item_id_videoformat_prores`, `menu_item_id_videoquality_filter_compression_422`, `..._422_10i`, `..._422_hq`, `..._pictsize_5_8k_17_9`) + **5** matching `title_*` entries | `[PROVEN]` |

The **86 S5 IIX-only recording modes** partition cleanly into two codec families (matching `RTOS_CODEC_GATE_REPORT.md` §5.1):

| Family | Count | `psm` `NetType` | `id_hex` Range (`psm_mode_table.tsv`) | `NetValue` Range (`RTOS_CODEC_GATE_REPORT.md` §5.1) | Direct Live PTP Write Test on S5 II |
|---|---:|---|---|---|---|
| **All-Intra MOV 200 Mbps (FHD)** | 8 | `0x0A1` | within `0x00E0..0x032E` | `0x28..0x4B`, `0xC9`, `0xDE` | None directly; absent from `0x06000013` enum |
| **All-Intra MOV 400 Mbps (4K/C4K/A4K/FHD)** | 14 | `0x0A1` | within `0x00E0..0x032E` | `0x2E..0x61`, `0xC7`, `0xD2` | `0x017A`, `0x00E5` → `0x201D` (`InvalidParameter`) |
| **All-Intra MOV 600 Mbps (4K/C4K/A4K)** | 11 | `0x0A1` | within `0x00E0..0x032E` | `0x9C..0xBF`, `0xF9..0xFD` | None directly; absent from `0x06000013` enum |
| **All-Intra MOV 800 Mbps (4K/C4K/A4K)** | 11 | `0x0A1` | within `0x00E0..0x032E` | `0x9A..0xBE`, `0xF8..0xFC` | `0x01E4` → `0x201D` (`InvalidParameter`) |
| **ProRes 5.8K 17:9 (422 / 422 HQ)** | 8 | `0x0EE` | within `0x029B..0x030F` | `0x29..0x30` | None directly; absent from `0x06000013` enum |
| **ProRes 3.3K (422 / 422 HQ)** | 10 | `0x0EE` | within `0x029B..0x030F` | `0x31..0x3A` | None directly; absent from `0x06000013` enum |
| **ProRes C4K (422 / 422 HQ)** | 12 | `0x0EE` | within `0x029B..0x030F` | `0x11..0x1C` | None directly; absent from `0x06000013` enum |
| **ProRes FHD (422 / 422 HQ)** | 12 | `0x0EE` | within `0x029B..0x030F` | `0x1D..0x28` | None directly; absent from `0x06000013` enum |
| **Total S5 IIX-Only Modes** | **86** | `0x0A1` (44) + `0x0EE` (42) | `0x00E0..0x032E` | — | **3** tested (`0x201D`), **83** enum-absent only |

### 3.2 Status Inside S5 II RTOS Tables (`[UNKNOWN]`)

Separating **Linux declarations** from **RTOS tables** is the critical contrast with S5 Mark I:

1. **In S5 II Linux `psm` (`0x475200` / `0x47B7D0`):** All 86 IDs exist verbatim **`[PROVEN]`** (`psm_mode_send.md` §2; `psm_mode_table.tsv`).
2. **In S5 II RTOS live PTP `0x06000013` output:** **0 of the 86 IDs** appear in the S5 II MOV descriptor (30 IDs in 4K filter state; 38 IDs in expanded state) or MP4 descriptor (8 IDs) **`[PROVEN]`** (`RTOS_CODEC_GATE_REPORT.md` §0 item 2, §5.2–§5.3). An external user-reported read-only probe on an S5 IIX showed all 86 IDs present in its `0x06000013` MOV list, confirming the property descriptor is model-filtered (`RTOS_CODEC_GATE_REPORT.md` §0.1 — noted as external report, not a locally captured artifact).
3. **In S5 II RTOS binary/RAM tables (`program` / `compress_pr` / `postboot*_r`):** **`[UNKNOWN]`** (`RTOS_CODEC_GATE_REPORT.md` §0 item 5, §4.1–§4.5):
   - **Negative findings in covered dumps (`[PROVEN]` for covered dumps only):** No existing RTOS dump contains an identified/decoded table of the 86 mode IDs (raw 16-bit scans yield only sparse coincidental hits, not a decoded table), no literal `0x06000013` constant or `0x201D` immediate, no 30-ID source array, no `ProRes` / `All-Intra` / `ALL-I` / `apcn` / `apch` / `AVCI` strings, and no `ENC` / `CODEC` / `MOVIE` / `REC` / `ProRes` task among the 127 static T-Kernel tasks (`RTOS_CODEC_GATE_REPORT.md` §4.1).
   - **Why presence is NOT proven:** Unlike S5 Mark I (where `0x08AA45E0` was directly read in RAM and confirmed to contain complete dormant entries), S5 II and S5 IIX ship **different encrypted `program` and `compress_pr` partitions** (`RTOS_CODEC_GATE_REPORT.md` §4.3). Shared Linux `psm` strings, identical DSP/ISP partitions (`48/58`), identical `osddata` (18.6 MB), and `0x201D` (`InvalidParameter` vs `OperationNotSupported`) are consistent with a shared backend behind a model gate **`[INFERRED]`**, but do **not** prove the 86 entries or ProRes/All-I encoder configs exist in S5 II RTOS RAM (`RTOS_CODEC_GATE_REPORT.md` §4.2–§4.5).
   - **Why absence is NOT proven:** The covered RTOS dumps exclude most of `program` (`46.9 MB` partition) and the 308 opaque `TSKxxxx` dynamic OSAL tasks (`RTOS_CODEC_GATE_REPORT.md` §4.1, §4.4). XML absence and PTP `0x201D` prove only a **mode-selection/property allowlist gate**, not absence of RTOS table rows or encoder paths (`RTOS_CODEC_GATE_REPORT.md` §4.5).

---

## 4. Power-Switch vs Battery-Pull DRAM Persistence Evidence

| Platform & Power Event | Observed / Documented DRAM Behavior | Persistent-Media / Side-Effect Caveats | Citation | Status |
|---|---|---|---|---|
| **S5 Mark I (`MC801`, FW 2.9) — Normal Power-Switch OFF/ON** | **Retains volatile RAM via DRAM self-refresh (suspend-to-RAM).** Updates to the master ROM-in-RAM template (`0x87089524`) plus `0x86F15E30`, `0x08A68B6C`, `0x08A6836C`, and `0x868261B6` survive Power-Switch OFF/ON, USB-C in-body charging (with battery door closed), and hot-swapping through the DMW-BGS5 battery grip. | Soft wake-up copies `0x87089524` → `0x08A68B6C` → `0x08A6836C`; if only `0x08A6xxxx` were changed without `0x87089524`, soft wake-up would overwrite the active menu tables. | `s5-unlocker/README.md` L7, L45, L54; `UNLOCKABLE_FEATURES.md` L8, L22, L29 | `[PROVEN]` |
| **S5 Mark I (`MC801`, FW 2.9) — Battery Door Open / Battery Pull** | **Forces cold boot and clears all volatile RAM**, restoring factory stock FW 2.9. | If battery is pulled while a non-stock QID (`0x00ED`/`0x00F1`) is selected in user settings, stock FW 2.9 falls back to `4K 60p 10-bit` (`0x008B`) until Q-menu refreshes the stock quality list. | `s5-unlocker/README.md` L8, L54–L55; `UNLOCKABLE_FEATURES.md` L9 | `[PROVEN]` |
| **S5 II (`MC8223`, FW 3.7) — Battery Removal (≥5 s Cold Power-Cycle)** | **Drains standby rails (`PWRCNT` cold latch reset) and clears all volatile camera DRAM**, returning the camera to stock FW 3.7 boot. | **Replaces blanket "battery pull = 100% stock" claim:** (1) SD card / USB-SSD artifacts (`\DATA\PWCHnn.TXT`, `\DATA\RUNnn\*`) are **persistent by design** (`verified_restoration.sd_artifacts_persistent = true`) and are **not** erased by removing the battery. (2) Software restoration (`verified_restoration.verified == true`) is only claimed when all 7 enumerated conditions are explicitly re-verified (stock `0x1_1FCF_02D0 == 0xAA0003E4`, trampoline `0x1_1FCF_0270..027F == 0`, `TSK4302` sites `0x1_1D0A_BA10 == 0x97FFFCAC` & `0x1_1D0A_BB80 == 0x97F09EBC`, GR1 restored, Port-2 transparent `0xFA`, audio stopped/restored, `CLEAN_EXIT` `0x4C424F02`). | `s5ii_os/RECOVERY.md` §2 L25–L41, §4 L61–L68 | `[PROVEN]` |
| **S5 II (`MC8223`, FW 3.7) — Normal Power-Switch OFF/ON (Battery Retained)** | **No DRAM retention evidence in attached documents.** Neither `RECOVERY.md` nor `RTOS_CODEC_GATE_REPORT.md` establishes whether S5 II keeps RTOS DRAM in self-refresh across a normal Power-Switch OFF/ON cycle, nor whether `program` / `compress_pr` or any menu templates survive soft power cycling without battery removal. | Note that `RECOVERY.md` §4 specifically requires **≥5 seconds** of battery disconnect to drain standby rails (`PWRCNT` cold latch reset), which implies standby power rails remain energized briefly or while the battery is fitted **`[INFERRED]`**, but that does **not** prove DRAM self-refresh retention of RTOS code/tables across Power-Switch OFF/ON. | `s5ii_os/RECOVERY.md` §4 L64–L66 (absence of power-switch retention test across all attached docs) | **`[UNKNOWN]`** |

---

## 5. Summary of Proven, Inferred, and Unknown Claims

| Claim | Classification | Exact Basis / Gap |
|---|---|---|
| S5-unlocker uses `op 0x9B`/`op 0x9C` on `MC801` FW 2.9 to read 13 anchors and swap 19 volatile halfwords across 4 coupled menu/validator tables (`0x86F15E30`, `0x87089524`, `0x08A68B6C`, `0x08A6836C`) + `0x868261B6`, backed by dormant rows already in `0x08AA45E0`. | **`[PROVEN]`** | `s5-unlocker/README.md` L40–L48; `UNLOCKABLE_FEATURES.md` §1–§2; `docs/index.html` L370–L416; `mac-cli/s5_59k_branch.c` L90–L137 |
| Zero S5 Mark I addresses apply to S5 II; `op 0x9C` is not used on S5 II; even numeric QIDs were renumbered (`0x00ED`, `0x00F1`). | **`[PROVEN]`** | `s5ii_os/RECOVERY.md` §1 L17–L18; `psm_mode_table.tsv`; `s5-unlocker/UNLOCKABLE_FEATURES.md` L18–L19 |
| All 86 S5 IIX-only recording modes (44 All-I MOV `0x00E0..0x032E`, `NetType 0x0A1`; 42 ProRes `0x029B..0x030F`, `NetType 0x0EE`) exist in S5 II Linux `psm` (`0x475200` / `0x47B7D0`) and `MC8223X_allmenu.xml`, and are absent from `MC8223_allmenu.xml`. | **`[PROVEN]`** | `psm_mode_send.md` §2; `psm_mode_table.tsv`; `MC8223_allmenu.xml` vs `MC8223X_allmenu.xml` |
| S5 II USB PTP `0x06000013` exposes 30 (4K) / 38 (expanded) MOV IDs and 8 MP4 IDs, omits all 86 S5 IIX IDs, accepts `0x01E6`→`0x2001`, and rejects `0x01E4`/`0x00E5`/`0x017A`→`0x201D`. | **`[PROVEN]`** | `s5ii_os/RTOS_CODEC_GATE_REPORT.md` §0 item 2, §2.6, §5.1–§5.3 |
| The PTP `0x06000013` parser and allowlist gate live in the Core 0 RTOS USB/PTP stack (not Linux `usbd`/`psm`/`ptpip`), and the stock-mode `cmd=0x0002` subscriber lives outside the Core 2 `nwa` window `0x1CB67000..0x1CB6FFFF`. | **`[INFERRED]`** | `s5ii_os/RTOS_CODEC_GATE_REPORT.md` §2.5, §2.6, §3.2, §7 |
| S5 II battery pull (≥5 s) clears volatile camera DRAM (`PWRCNT` cold latch reset), whereas SD/USB-SSD exports (`\DATA\*`) remain persistent by design. | **`[PROVEN]`** | `s5ii_os/RECOVERY.md` §2 L39–L41, §4 L64–L66 |
| Exact S5 II RTOS virtual addresses for: (1) live movie-quality descriptor table, (2) PTP `0x06000013` allowlist & handler, (3) stock `cmd=0x0002` subscriber & validator, (4) RTOS OSD menu template/buffer, (5) recording-limit getter, (6) active-QID backing global. | **`[UNKNOWN]`** | `s5ii_os/RTOS_CODEC_GATE_REPORT.md` §0 items 3–5, §3.3, §4.1, §7.1 |
| Whether the 86 S5 IIX-only mode IDs, All-Intra GOP=1 / rate-control configs, or ProRes encoder configs exist inside S5 II RTOS `program`/`compress_pr` RAM tables. | **`[UNKNOWN]`** | `s5ii_os/RTOS_CODEC_GATE_REPORT.md` §0 item 5, §4.1–§4.5 (`program` & `compress_pr` differ between S5 II and S5 IIX as AES-CTR ciphertext; no encoder task or decoded 86-ID table in covered dumps) |
| Whether S5 II preserves volatile RTOS DRAM across a normal Power-Switch OFF/ON cycle (battery retained) like S5 Mark I's suspend-to-RAM behavior. | **`[UNKNOWN]`** | No power-switch DRAM retention test is recorded in the attached S5 II documents (`RECOVERY.md`, `RTOS_CODEC_GATE_REPORT.md`). |

### Explicit Non-Claims
- This analysis does **not** claim that the S5-unlocker RAM-table method is portable to S5 II.
- This analysis does **not** claim that the 86 S5 IIX-only modes or an All-Intra/ProRes encoder backend are present in S5 II RTOS, nor does it claim they are absent.
- This analysis does **not** propose any camera memory write, volatile patch, slot swap, model-number change, or feature-enablement procedure.

## 6. Live addendum — normal power-switch retention (2026-11-28)

A read-only `op 0x75` A/B test was run after this analysis:

- Baseline in Service Mode: `0x1_C8C0_F000` (96 B) and `0x1_C8C0_0000` (256 B).
- Normal power switch OFF/ON, re-enter Service Mode: **0 / 0 bytes differed**;
  both pages byte-identical.
- Battery pull ≥5 s, re-enter Service Mode: status 92/96 and log 256/256 bytes
  differed; both all `0xFF`.

This **proves normal-switch DRAM retention** on the S5 II for these pages and
**proves battery pull clears them**. It supersedes the “normal power-switch
retention unknown” row above. It does not prove code-region/hook survival
across the stock boot reload.

Evidence: [`evidence/power_switch_retention_2026-11-28.md`](../../../research/evidence/power_switch_retention_2026-11-28.md).

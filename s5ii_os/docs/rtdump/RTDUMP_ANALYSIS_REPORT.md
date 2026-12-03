# S5 II Full RTOS Dump — Static Architecture & Evidence Report

**Date:** 2026-11-28  
**Target Firmware:** Panasonic DC-S5M2 (`MC8223`, ModelNumber `0x0157`), Firmware `3.7` (`0x0374`)  
**Scope:** Host-side, read-only static analysis of the 261 MB RTOS memory image
`dumps/full_ram_dump_261MB_2026-11-28/rtdump.bin`.
No camera, USB, PTP, rig/rigctl execution, no device writes, and no modification
of `rtdump.bin`. This is strictly an architecture and evidence report — no patch
design or feature-enablement proposal is included.

**Evidence tags used throughout:**
- **`[PROVEN]`** — directly verified from raw bytes, disassembly, or deterministic
  tool output on `rtdump.bin` and repo evidence files.
- **`[INFERRED]`** — strongly supported by disassembly/data correlation, but a
  field name, runtime trigger, or full call-chain condition is not yet confirmed
  by a direct symbol or live trace.
- **`[UNKNOWN]`** — not located or not resolvable from the dumped ranges alone.

> **Follow-up:** the master-table decode, 86-mode mapping, whitelist/UI path, and
> backend matrix are in [`RTDUMP_GATE_REPORT.md`](RTDUMP_GATE_REPORT.md); the
> PTP/remote setter and `fmt==9` gate are in
> [`RTDUMP_PTP_REPORT.md`](RTDUMP_PTP_REPORT.md); the verification and staged
> experiment ladder are in [`RTDUMP_GATE_REVIEW.md`](RTDUMP_GATE_REVIEW.md).
> The Stage 2b live gate test and validated 400 Mbps All-I clip are in
> [`STAGE2B_RESULT.md`](../stages/STAGE2B_RESULT.md).

---

## Executive Summary

1. **Offset ↔ VA Index Verified (`[PROVEN]`):**
   [`tools/instruments/rtdump_index.py`](../../tools/instruments/rtdump_index.py) maps all
   261,100,784 bytes across four non-overlapping ranges (`program`, `bss`, `heap`,
   `app`) with 4/4 anchor checks passing (`all_ok: true`). One offset typo in an
   earlier preliminary note is corrected: VA `0x1_1E75_7050` maps to file offset
   `0x0E38_8540` (and the first pair table `P000` starts at VA `0x1_1E75_7060`,
   file offset `0x0E38_8550`).
2. **All Pair Tables in the Full 261 MB Image Located (`[PROVEN]`):**
   [`tools/instruments/rtdump_tables.py`](../../tools/instruments/rtdump_tables.py)
   scanned every byte of all four spans and found **exactly 5** packed 4-byte
   `(u16 v, u16 v|0x8000)` groups (`P000`–`P004`, all in `app` at
   `0x1_1E75_7060..0x1_1E75_7344`, all `0xFFFF`-terminated), **0** strided-8B
   groups (S5 Mark I layout), and **17** strided-16B groups (`S000`–`S016`, all in
   `program` at `0x1_0F9F_F098..0x1_0FA0_1A78`).
3. **Major ID-Space Correction (`[PROVEN]`):**
   The values in `P000`–`P004` (`0x001C..0x01F9`) are **Internal RTOS
   Movie-Quality IDs**, **not** `psm_mode_table.tsv` `NetValue`s (`0x00..0xFD`)
   and **not** external `psm`/PTP QIDs (`0x0012..0x0348`). Prior partial overlaps
   against `psm_mode_table.tsv` were coincidental numeric collisions. Every single
   value in `P000`–`P004` (**179/179 pairs, 147/147 unique IDs, 0 misses**) and
   every single value in `S000`–`S016` keys directly into the **Master RTOS
   Movie-Quality Table** discovered at VA `0x1_0FA4_ECE0` (`off 0x0012_8CE0`,
   `program`).
4. **Master RTOS Table & Dormant Mode Inventory (`[PROVEN]`):**
   The master table at `0x1_0FA4_ECE0..0x1_0FA5_3498` (`off 0x0012_8CE0..0x0012_D498`)
   contains **459 × 40-byte entries** terminated by sentinel `0x81FA`. Exactly
   **147** unique entries appear in the active S5 II whitelists `P000`–`P004`,
   while **312** entries are excluded — including **all 55 ProRes entries
   (`f1=9`, 0/55 whitelisted)** and **all 61 high-bitrate `f1=6` MOV entries at
   ≥300 Mbps** (20×300M, 16×400M, 11×600M, 14×800M). Separate **ProRes UI menu
   templates** (`0x1_0FA0_13F8`, `0x1_0FA0_14E8`, `0x1_0FA0_1738` in `program`),
   an 818-row **encoder bitrate descriptor table** (`0x1_1E6C_47FC..0x1_1E6D_07B4`
   in `app`, containing bitrates up to 800 Mbps All-I and 1,944 Mbps ProRes), and
   `ProResBootManager` / `ProRes_*` runtime strings are all present in the S5 II
   firmware image.
5. **Validator & UI Menu Architecture Mapped (`[PROVEN]`):**
   Five core functions form the movie-quality gating and UI pipeline: master
   lookup `0x1_1D06_1880` (`evm_recmovr.c`, 88 callers), whitelist validator
   `0x1_1D00_1820` (selects `P000`–`P004` by system frequency and HDMI-RAW flag),
   container+whitelist validator `0x1_1D00_1B20` (21 callers), fallback selector
   `0x1_1D00_1C40` (9 callers), and UI menu builder `0x1_1CB4_A120`
   (`MenuDispSet.c`), which copies a 16-byte-stride source template from `program`
   into the **live UI menu buffer at `0x1_0F9F_F098`** (`off 0x000D_9098`) and
   stamps visibility bytes (`4` visible / `2` hidden).
6. **No Dynamic Model-Number Gate in Quality Validators (`[PROVEN]`):**
   All four references to `ModelNumber` (`0x1_0F93_601C` = `0x0157`) in the image
   are metadata/version/file-header serializers. Quality exclusion on S5 II is
   encoded statically in `P000`–`P004` and the MOV UI templates (`max 200 Mbps`),
   not via a runtime branch on `*(u16*)0x1_0F93_601C`.
7. **PTP `0x06000013` / `0x201D` False Positives Separated (`[PROVEN]` / `[UNKNOWN]`):**
   The previously flagged `0x201D` hit at VA `0x1_1E6C_6C54` (`off 0x0E2F_8144`)
   is a **`[PROVEN]` false positive** (a sequential ID inside the 60-byte bitrate
   descriptor table). Both `0x06000013` `movz+movk` sites (`0x1_1DA7_4CA0`,
   `0x1_1DA7_E2DC`) are **`[PROVEN]` false positives** (`IM_DISP_Wait_Stop`
   timeout return codes in `im_disp.c`). A real `PTP_RC_InvalidParameter`
   (`0x201D`) store exists at VA `0x1_1F8B_E9D0` (`off 0x0F4E_FEC0`,
   `ptp_command_p.c`), but belongs to an ObjectHandle/file read handler, not the
   `0x06000013`/`0x9409` property setter. The exact `0x06000013`/`0x9409`
   setter and external QID↔internal-ID map remain **`[UNKNOWN]`**.

---

## 1. Image & Index Verification

### 1.1 Input Image & Span Table (`[PROVEN]`)

- **File:** `dumps/full_ram_dump_261MB_2026-11-28/rtdump.bin`
- **Size:** `261,100,784` bytes (`0x0F90_14F0` B)
- **SHA-256:** `b38ad07a5566b1ac523efb3ba98084da14d4e12da4cabe015d27d03acf1e44d2`
- **Metadata:** [`s5ii_rtdump_full_ranges.json`](../../../research/tables/rtdump/s5ii_rtdump_full_ranges.json),
  `RTDMP.TXT`
- **Index Tool:** [`tools/instruments/rtdump_index.py`](../../tools/instruments/rtdump_index.py)

| Range | File Offset Start | File Offset End | Length (Bytes) | VA Start | VA End | VA Gap Before Span |
| :--- | :--- | :--- | ---: | :--- | :--- | :--- |
| `program` | `0x0000_0000` | `0x04D2_8280` | `80,904,832` | `0x1_0F92_6000` | `0x1_1464_E280` | — |
| `bss` | `0x04D2_8280` | `0x0840_E7F0` | `57,566,576` | `0x1_1464_E280` | `0x1_17D3_47F0` | `0x0` |
| `heap` | `0x0840_E7F0` | `0x0C66_A4F0` | `69,582,080` | `0x1_17D3_4800` | `0x1_1BF9_0500` | `0x10` B (`0x1_17D3_47F0..0x1_17D3_4800`) |
| `app` | `0x0C66_A4F0` | `0x0F90_14F0` | `53,047,296` | `0x1_1CA3_9000` | `0x1_1FCD_0000` | `0xAA8B00` B (`0x1_1BF9_0500..0x1_1CA3_9000`) |
| **Total** | `0x0000_0000` | `0x0F90_14F0` | **`261,100,784`** | — | — | — |

### 1.2 Known-Point Verification (`[PROVEN]`)

Verified via `python3 s5ii_os/tools/instruments/rtdump_index.py verify` (`all_ok: true`):

| Check | VA | File Offset | Range | Observed Value | Status |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `program` header (`ModelNumber` + FW) | `0x1_0F93_601C` / `0x1_0F93_6008` | `0x0001_001C` / `0x0001_0008` | `program` | `u16 0x0157` (`MC8223`), `u16 0x0374` (FW 3.7) | `[PROVEN]` Match |
| `netvalue_table_1e757000.bin` window | `0x1_1E75_7000` (16 KiB) | `0x0E38_84F0` | `app` | Byte-for-byte identical (16,384/16,384 B) | `[PROVEN]` Match |
| Table cluster start (`P000`) | `0x1_1E75_7060` | `0x0E38_8550` | `app` | `0x001C, 0x801C, 0x001E, 0x801E, ...` | `[PROVEN]` Match (note: `0x1_1E75_7050` is `off 0x0E38_8540`, `0x10` B before `P000`) |
| Aligned `0x201D` hit in `app` | `0x1_1E6C_6C54` | `0x0E2F_8144` | `app` | `u32 0x0000_201D` | `[PROVEN]` Match |
| `TSK4302` site B (`bl` intact) | `0x1_1D0A_BB80` | `0x0CCD_D070` | `app` | `0x97F0_9EBC` (stock instruction) | `[PROVEN]` Match |
| `TSK4302` site A (live dump capture) | `0x1_1D0A_BA10` | `0x0CCD_CF00` | `app` | `0x94B1_1218` (`bl 0x1_1FCF_0270`, Lightbulb hook active during dump) | `[PROVEN]` Expected live state |

> **Correction to prior preliminary note (`evidence/rtdump_full_2026-11-28.md`):**
> VA `0x1_1E75_7050` corresponds to file offset `0x0E38_8540` (zero padding /
> table prologue), and the first `(v, v|0x8000)` pair of `P000` begins at VA
> `0x1_1E75_7060` (file offset `0x0E38_8550`).

---

## 2. Full-Image Table Discovery & Mode Mapping

Generated by [`tools/instruments/rtdump_tables.py`](../../tools/instruments/rtdump_tables.py)
into [`dumps/full_ram_dump_261MB_2026-11-28/tables.json`](../../../research/tables/rtdump/tables.json)
and [`dumps/full_ram_dump_261MB_2026-11-28/tables.csv`](../../../research/tables/rtdump/tables.csv).

### 2.1 Complete Packed 4-Byte Pair Group Inventory (`P000`–`P004`, `[PROVEN]`)

Scanning all 261,100,784 bytes for contiguous aligned `(u16 v, u16 v|0x8000)`
pairs (`0 < v < 0x8000`, `min_pairs=4`, both phases `va % 4 ∈ {0, 2}`) produces
**exactly 5 groups** across the entire image, all located in `app` and all
terminated by `u16 0xFFFF`:

| Group | VA Range | File Offset | Pairs (`Unique`) | Duplicate ID | Sentinel (`next_u16`) | Runtime Selection (`0x1_1D00_1820`) | Master Table (`0x1_0FA4_ECE0`) Match | Container Breakdown (`f1`) | ProRes (`f1=9`) | Max Mbps | Coincidental `psm` QID / `NetValue` Overlap |
| :--- | :--- | :--- | ---: | :--- | :--- | :--- | ---: | :--- | ---: | ---: | :--- |
| **`P000`** | `0x1_1E75_7060..0x1_1E75_70DC` | `0x0E38_8550` | `31` (`31`) | — | `0xFFFF` | `sys_freq == 2` (**CINEMA 24.00 Hz**) | **31 / 31 (100%)** | `f1=5`: 12, `f1=6`: 19 | **0** | 400M (`f1=5` only) | QID: 2 (II:1, IIX86:1); NV mov: 13 (IIX86:6) |
| **`P001`** | `0x1_1E75_70E0..0x1_1E75_722C` | `0x0E38_85D0` | `83` (`82`) | `0x0038` (×2) | `0xFFFF` | `sys_freq == 0`, `hdmi_raw != 1` (**NTSC 59.94 Hz**) | **82 / 82 (100%)** | `f1=5`: 32, `f1=6`: 49, `f1=11`: 1 | **0** | 400M (`f1=5` only) | QID: 8 (II:5, IIX86:3); NV mov: 32 (IIX86:12) |
| **`P002`** | `0x1_1E75_7230..0x1_1E75_7304` | `0x0E38_8720` | `53` (`52`) | `0x0038` (×2) | `0xFFFF` | `sys_freq == 1`, `hdmi_raw != 1` (**PAL 50.00 Hz**) | **52 / 52 (100%)** | `f1=5`: 27, `f1=6`: 24, `f1=11`: 1 | **0** | 400M (`f1=5` only) | QID: 6 (II:4, IIX86:2); NV mov: 14 (IIX86:5) |
| **`P003`** | `0x1_1E75_7310..0x1_1E75_732C` | `0x0E38_8800` | `7` (`7`) | — | `0xFFFF` | `sys_freq == 0`, `hdmi_raw == 1` (**NTSC HDMI RAW**) | **7 / 7 (100%)** | `f1=6`: 7 | **0** | 200M | QID: 1 (IIX86:1); NV mov: 4 |
| **`P004`** | `0x1_1E75_7330..0x1_1E75_7344` | `0x0E38_8820` | `5` (`5`) | — | `0xFFFF` | `sys_freq == 1`, `hdmi_raw == 1` (**PAL HDMI RAW**) | **5 / 5 (100%)** | `f1=6`: 5 | **0** | 200M | QID: 1 (II:1); NV mov: 1 |
| **Total** | `0x1_1E75_7060..0x1_1E75_7344` | `0x0E38_8550` | **`179`** (**`147` unique**) | — | All `0xFFFF` | All 5 active S5 II validator whitelists | **147 / 147 (100%)** | `f1=5`: 51, `f1=6`: 94, `f1=11`: 2 | **0** | — | Coincidental numeric collisions only |

**Why `P000`–`P004` are NOT `psm` `NetValue`s or PTP QIDs (`[PROVEN]`):**
- `P000`–`P004` contain IDs up to `0x01F9` (exceeding the `0x00..0xFD` `NetValue`
  range) and only 18/147 unique values collide numerically with `psm_mode_table.tsv`
  QIDs (`0x0012..0x0348`).
- Conversely, **100% (147/147 unique, 179/179 pairs)** resolve to valid entries
  in the master RTOS table `0x1_0FA4_ECE0`, and `0x1_1D00_1820` passes the exact
  same `id` to `0x1_1D06_1880(id & 0x7FFF)` (master table lookup) immediately
  before scanning `P000`–`P004` for `id`.
- Note also that the 7 modes in `P003` and 5 modes in `P004` match the exact
  count of 7 NTSC and 5 PAL `hdmi_raw_mov_*` modes in `MC8223_allmenu.xml`.

### 2.2 Master Live RTOS Movie-Quality Table (`0x1_0FA4_ECE0`, `[PROVEN]`)

- **VA:** `0x1_0FA4_ECE0..0x1_0FA5_3498` (`program`)
- **File Offset:** `0x0012_8CE0..0x0012_D498`
- **Layout:** **459 records × 40 bytes (`0x28`, `10 × u32`)**, terminated by
  sentinel `w[0] == 0x0000_81FA` at VA `0x1_0FA5_3498` (`off 0x0012_D498`).
- **Ownership:** Indexed via `0x1_1D06_1880(u16 id)` (`evm_recmovr.c`, string at
  VA `0x1_1E75_90A0`, `off 0x0E38_A590`; **88 `BL` callers** across `app`).
- **Record Schema (`10 × u32`, `[PROVEN]` for `w[0], w[1], w[3], w[5]`; `[INFERRED]` for `w[2], w[4], w[6..9]`):**
  - `+0x00` (`w[0]`): Internal RTOS movie-quality ID (`0x0000..0x01FA`; bit 15 stripped before lookup).
  - `+0x04` (`w[1]`): Container/format class (`f1`): `0` = AVCHD (12), `1` = special (10), `5` = MP4/H.264 (91), `6` = MOV (289), **`9` = ProRes (55)**, **`11` = MP4 Lite (2)**.
  - `+0x08` (`w[2]`): Raster/resolution enum (`[INFERRED]`).
  - `+0x0C` (`w[3]`): Frame-rate code (`fps_code`; `P000` CINEMA modes use exclusively `{1, 5}`).
  - `+0x14` (`w[5]`): **Target bitrate in Mbps** (exact match with Panasonic spec bitrates: `20, 24, 28, 50, 72, 100, 150, 200, 300, 400, 600, 800`, and ProRes bitrates `121..2769` / `7361`).
  - `+0x18..+0x24` (`w[6..9]`): Codec/chroma/bit-depth/profile flags (`[INFERRED]`).

**Whitelisted vs. Excluded Breakdown of the 459 Master Entries (`[PROVEN]`):**

| Container Class (`f1`) | Total in `0x1_0FA4_ECE0` | In `P000`–`P004` (Whitelisted) | Excluded from `P000`–`P004` | Notable Excluded Entries |
| :--- | ---: | ---: | ---: | :--- |
| `0` (`avchd`) | 12 | 0 | 12 | Legacy AVCHD modes |
| `1` (`special`) | 10 | 0 | 10 | Special/legacy modes |
| `5` (`mp4_or_h264`) | 91 | 51 | 40 | Includes 6 whitelisted 400M entries (`0x31, 0x35, 0x37, 0x3D, 0x40, 0x43`) |
| `6` (`mov`) | 289 | 94 | 195 | **All 61 high-bitrate MOV entries ≥300M excluded:** `20×300M`, `16×400M`, `11×600M`, `14×800M` |
| **`9` (`prores`)** | **55** | **0** | **55** | **100% of ProRes entries (`121..2769 Mbps`) present in master table, 0 in `P000`–`P004`** |
| `11` (`mp4_lite`) | 2 | 2 | 0 | `0x01F8` (NTSC), `0x01F9` (PAL) |
| **Total** | **459** | **147** | **312** | **Every S5 IIX codec family exists in `0x1_0FA4_ECE0` and is absent from `P000`–`P004`** |

### 2.3 Strided-16B UI Menu Templates & Live UI Buffer (`program`, `[PROVEN]`)

Unlike S5 Mark I (8-byte stride), **S5 II uses a 16-byte (`0x10`) entry stride**
for all movie-quality UI menu templates (`[+0x00] u16 mode_id`, `[+0x02] u8 visibility`,
`[+0x03] u8 pad=1`, `[+0x04..+0x0F]` 12 zero bytes, terminated by `u16 0xFFFF`).
Full-image scanning finds **0** strided-8B groups and **17** strided-16B pair
groups (`S000`–`S016`, all in `program`, 100% matching `0x1_0FA4_ECE0`).

Walking the full template block in `program` (`0x1_0F9F_F098..0x1_0FA0_1BF8`,
`off 0x000D_9098..0x000D_BBF8`) reveals:

| Structure | VA | File Offset | Entries (`0xFFFF`-term) | `f1` Class | Max Mbps | Role in `MenuDispSet.c` (`0x1_1CB4_A120`) |
| :--- | :--- | :--- | ---: | :--- | ---: | :--- |
| **Live UI Menu Buffer** (`S000`) | `0x1_0F9F_F098` | `0x000D_9098` | `76` (38 pairs) | `6` (MOV) | 200M | `[PROVEN]` Active mutable UI menu buffer (`vis`: **30×`4` VISIBLE**, **8×`2` HIDDEN**, **38×`1`** high-bit counterparts — matching 30 active / 38 total NTSC MOV modes in PTP captures) |
| Auxiliary/tail UI buffers (`S001`, `S002`) | `0x1_0F9F_F698`, `0x1_0F9F_FB08` | `0x000D_9698`, `0x000D_9B08` | 4+ / 24 pairs | `6` (MOV) | 200M | `[INFERRED]` Secondary/retained UI buffer entries in `program` |
| Source MOV — CINEMA 24 Hz (`S003`) | `0x1_0FA0_00C8` | `0x000D_A0C8` | `38` | `6` (MOV) | **200M** | `[PROVEN]` `x27` for `sys_freq==2, fmt==6` (no 400/600/800M entries) |
| Source MOV — NTSC 59.94 Hz (`S004`) | `0x1_0FA0_0338` | `0x000D_A338` | `76` | `6` (MOV) | **200M** | `[PROVEN]` `x27` for `sys_freq==0, fmt==6` (no 400/600/800M entries) |
| Source MOV — PAL 50.00 Hz (`S005`) | `0x1_0FA0_0808` | `0x000D_A808` | `42` | `6` (MOV) | **200M** | `[PROVEN]` `x27` for `sys_freq==1, fmt==6` (no 400/600/800M entries) |
| Source MP4 Lite — NTSC / PAL | `0x1_0FA0_0AB8` / `0x1_0FA0_0AE8` | `0x000D_AAB8` / `0x000D_AAE8` | `2` / `2` | `11` | 50M | `[PROVEN]` `x22` for `fmt==0xB` |
| Source MP4/H.264 (`S006`–`S011` + `0x1_0FA0_0B18`, `0x1_0FA0_0B48`) | `0x1_0FA0_0B18..0x1_0FA0_13E8` | `0x000D_AB18..0x000D_B3E8` | `2..46` | `5` | 400M | `[PROVEN]` `x24`/`x25`/`x26` for `fmt==5/8/other` |
| **Source ProRes — CINEMA 24 Hz** (`S012` at `+0x20`) | **`0x1_0FA0_13F8`** | **`0x000D_B3F8`** | **`14`** | **`9` (ProRes)** | **1553M** | `[PROVEN]` `x20` for `sys_freq==2, fmt==9` (compiled in S5 II `program`) |
| **Source ProRes — NTSC 59.94 Hz** (`S013` at `+0x40`) | **`0x1_0FA0_14E8`** | **`0x000D_B4E8`** | **`36`** | **`9` (ProRes)** | **1944M** | `[PROVEN]` `x20` for `sys_freq==0, fmt==9` (compiled in S5 II `program`) |
| **Source ProRes — PAL 50.00 Hz** (`S014` at `+0x20`) | **`0x1_0FA0_1738`** | **`0x000D_B738`** | **`26`** | **`9` (ProRes)** | **7361M** | `[PROVEN]` `x20` for `sys_freq==1, fmt==9` (compiled in S5 II `program`) |
| Source HDMI RAW — NTSC / PAL (`S015`, `S016`) | `0x1_0FA0_18E8` / `0x1_0FA0_19D8` | `0x000D_B8E8` / `0x000D_B9D8` | `14` / `10` | `6` (MOV) | 200M | `[PROVEN]` `x1` when `hdmi_raw==1` |
| Source AVCHD — NTSC / PAL + legacy | `0x1_0F9F_FE18..0x1_0FA0_00B8` | `0x000D_9E18..0x000D_A0B8` | `6..13` | `0, 1` | 28M | `[PROVEN]` `x23` for AVCHD |

> **Architectural Observation (`[PROVEN]`):** S5 II `program` ships **complete
> ProRes UI menu templates** (`0x1_0FA0_13F8`, `0x1_0FA0_14E8`, `0x1_0FA0_1738`)
> wired directly into `MenuDispSet.c`, whereas the S5 II **MOV (`f1=6`) UI menu
> templates** (`0x1_0FA0_00C8`, `0x1_0FA0_0338`, `0x1_0FA0_0808`) are capped at
> **200 Mbps** and omit all 400/600/800 Mbps All-I entries even though those
> entries exist in the master table `0x1_0FA4_ECE0`.

### 2.4 Secondary Encoder Bitrate Descriptor Table & ProRes Strings (`app`, `[PROVEN]`)

- **Bitrate Descriptor Table:** VA `0x1_1E6C_47FC..0x1_1E6D_07B4`
  (`off 0x0E2F_5CEC..0x0E30_1CA4`, `app`) — **818 records × 60 bytes (`0x3C`)**
  containing 3-character profile tags (`"FHD"`, `"OCB"`, `"OCC"`, `"OEK"`,
  `"PEK"`, `"PDM"`, etc.) and exact bitrates in bps spanning `24,000,000` through
  `200,000,000`, `400,000,000`, `600,000,000`, `800,000,000`, and exact ProRes
  bitrates (`121,000,000..1,944,000,000` bps). Referenced by code in
  `0x1_1CE5_6xxx..0x1_1CE5_9xxx` (`[PROVEN]`).
- **ProRes Runtime Strings in S5 II `app` (`[PROVEN]`):**
  - 36 `ProRes` string hits, including `ProRes_422Proxy`..`ProRes_4444XQ` at VA
    `0x1_1EC8_6710..0x1_1EC8_6788` (`off 0x0E8B_7C00..0x0E8B_7C78`) and
    `ProResBootManager::callbackProResCodec(T_PRORESCDC_CBPARAM*)` /
    `ProResBootManager::doBootActivate()` at VA `0x1_1F95_272F..0x1_1F95_27AA`
    (`off 0x0F58_3C1F..0x0F58_3C9A`).
  - 150 `PRORES_*` string hits starting at VA `0x1_1DC1_E413` (`off 0x0D84_F903`).
  - Presence of strings/tables proves firmware build inclusion, not hardware/DSP
    codec activation (`[PROVEN]` vs `[UNKNOWN]` for codec-DSP runtime path).

---

## 3. Code Xrefs & Reader Map

Generated and verified via [`tools/instruments/rtdump_xrefs.py`](../../tools/instruments/rtdump_xrefs.py)
and AArch64 disassembly (`llvm-objcopy` + `llvm-objdump` via `rtdump_index.py`).

### 3.1 Literal Pool Pointers to `P000`–`P004` (`[PROVEN]`)

Every 64-bit little-endian pointer to `P000`–`P004` across the full 261 MB image
lies in **two literal pools** inside `app` (zero `ADRP+ADD` direct hits):

| Literal Pool VA | File Offset | Target VA | Target Group | Consuming Function |
| :--- | :--- | :--- | :--- | :--- |
| `0x1_1D00_1AF0` | `0x0CC3_2FE0` | `0x1_1E75_7330` | `P004` (PAL HDMI RAW) | `0x1_1D00_1820` (whitelist validator) |
| `0x1_1D00_1AF8` | `0x0CC3_2FE8` | `0x1_1E75_7230` | `P002` (PAL 50 Hz) | `0x1_1D00_1820` |
| `0x1_1D00_1B00` | `0x0CC3_2FF0` | `0x1_1E75_7060` | `P000` (CINEMA 24 Hz) | `0x1_1D00_1820` |
| `0x1_1D00_1B08` | `0x0CC3_2FF8` | `0x1_1E75_7310` | `P003` (NTSC HDMI RAW) | `0x1_1D00_1820` |
| `0x1_1D00_1B10` | `0x0CC3_3000` | `0x1_1E75_70E0` | `P001` (NTSC 59.94 Hz) | `0x1_1D00_1820` |
| `0x1_1D00_1D40` | `0x0CC3_3230` | `0x1_1E75_7230` | `P002` (PAL 50 Hz) | `0x1_1D00_1C40` (first-valid selector) |
| `0x1_1D00_1D48` | `0x0CC3_3238` | `0x1_1E75_7060` | `P000` (CINEMA 24 Hz) | `0x1_1D00_1C40` |
| `0x1_1D00_1D50` | `0x0CC3_3240` | `0x1_1E75_70E0` | `P001` (NTSC 59.94 Hz) | `0x1_1D00_1C40` |

### 3.2 Core Function Map (`[PROVEN]`)

| Function VA | File Offset | Source File String | Direct `BL` Callers (`app`) | Behavior Verified by Disassembly |
| :--- | :--- | :--- | ---: | :--- |
| **`0x1_1D06_1880`** | `0x0CC9_2D70` | `evm_recmovr.c` (`0x1_1E75_90A0`) | **88** | Strips bit 15 (`id & 0x7FFF`) and linearly scans `0x1_0FA4_ECE0` (`+0x28` B stride) until `w[0] == 0x81FA`; returns pointer to 40-byte record or `NULL`. |
| **`0x1_1D00_1820`** | `0x0CC3_2D10` | `evm_recmovr.c` region | **3** | **Master Whitelist Validator:** calls `0x1_1D06_1880(id)` and sub-checks (`0x1_1D06_1E60`, `0x1_1D03_5170`, `0x1_1D00_1780`, `0x1_1D00_17E0`, `0x1_1D03_F8E0`, `0x1_1D06_3FB0`), queries `sys_freq = 0x1_1D1E_CCB0()` (`*(u32*)0x1_16D2_DBB4`) and HDMI-RAW flag `*(u8*)(0x1_1608_CBE0 + 0x5E0C)`, selects `P000`–`P004` via `0x1_1D00_1AF0..0x1_1D00_1B10`, and loops `ldrh w1, [x0]` by `+2` B up to sentinel `0xFFFF` (max `0x1FE` B). Returns `1` iff found. |
| **`0x1_1D00_1B20`** | `0x0CC3_3010` | `evm_recmovr.c` region | **21** | **Container + Whitelist Validator:** looks up `0x1_1D06_1880(id)`, compares record `f1` (`[x20 + 0x04]`) against current container from `0x1_1D03_0020(0)` (`*(u8*)(0x1_1608_CBE0 + 0x4EFA)`, explicitly handling `5, 6, 7, 8, 9 (ProRes), 0xB (MP4 Lite)`), then tail-calls `0x1_1D00_1820`. |
| **`0x1_1D00_1C40`** | `0x0CC3_3130` | `evm_recmovr.c` region | **9** | **First-Valid Mode Selector:** selects `P000`/`P001`/`P002` by `sys_freq`, walks `ldrh` up to `0xFFFF`, optionally ORs `0x8000` based on `*(u8*)(0x1_1608_CBE0 + 0x58FA)`, and returns the first ID accepted by `0x1_1D00_1B20`. |
| **`0x1_1D06_3FB0`** | `0x0CC9_54A0` | `evm_recmovr.c` region | Called by `0x1_1D00_1820` | Checks `(id - 0x157) <= 9` and `(1 << (id - 0x157)) & 0x243` (matches internal IDs `0x0157, 0x0158, 0x015D, 0x0160` — specific ProRes/5.8K/RAW IDs in `0x1_0FA4_ECE0`, **not** `ModelNumber`). |
| **`0x1_1CB4_A120`** | `0x0C77_B610` | `MenuDispSet.c` (`0x1_1DB7_D370`) | UI menu refresh | **UI Menu Builder:** selects a 16-byte-stride source template from literal pool `0x1_1CB4_A9E8..0x1_1CB4_AA80` by `(sys_freq, hdmi_raw, container)` (including `fmt==9` ProRes), copies it into the **live UI menu buffer `0x1_0F9F_F098`** (`[0x1_1CB4_AA88]`) via `0x1_1CCD_07C0`, then iterates `+0x10` B until `0xFFFF`, calling `0x1_1D00_1B20(id)` and stamping visibility `4` (VISIBLE) or `2` (HIDDEN) via `0x1_1CCD_0540`. |
| **`0x1_1CCD_07C0`** | `0x0C90_1CB0` | Menu helper | Called by `0x1_1CB4_A120` | Copies 16-byte entries (`ldr x0, [x19]; str x0, [x20]; ldr x0, [x19,#8]; str x0, [x20,#8]`) from source template `x1` into live UI buffer `x0` (`0x1_0F9F_F098`) until `ldrh w0, [x19] == 0xFFFF`. |
| **`0x1_1CCD_0540`** | `0x0C90_1A30` | Menu helper | Called by `0x1_1CB4_A120` | Locates `id` in live UI buffer `x2` (`0x1_0F9F_F098`) and writes visibility byte `w1` (`4` visible / `2` hidden / `5` special) to `*(u8*)(entry + 0x02)` when existing visibility is non-zero. |

**State Globals Referenced (`bss`, `[PROVEN]`):**
- `0x1_16D2_DBB4` (`off 0x0740_7BB4`): System frequency (`0` = NTSC 59.94 Hz, `1` = PAL 50.00 Hz, `2` = CINEMA 24.00 Hz), read by `0x1_1D1E_CCB0`.
- `0x1_1608_CBE0 + 0x4EFA` = `0x1_1609_1ADA` (`off 0x0676_BADA`): Current recording container format (`5, 6, 7, 8, 9, 0xB`), read by `0x1_1D03_0020`.
- `0x1_1608_CBE0 + 0x58FA` = `0x1_1609_24DA` (`off 0x0676_C4DA`): Bit-15 (`0x8000`) partner selector flag (`[INFERRED]` proxy/secondary mode flag; `== 1` selects `id | 0x8000` in both `0x1_1CB4_A120` and `0x1_1D00_1C40`).
- `0x1_1608_CBE0 + 0x5E0C` = `0x1_1609_29EC` (`off 0x0676_C9EC`): HDMI RAW output active flag (`== 1` selects `P003`/`P004` and HDMI RAW UI templates).

---

## 4. Model & Feature Gate Findings

### 4.1 Exhaustive Audit of `ModelNumber` (`0x1_0F93_601C` = `0x0157`) Readers (`[PROVEN]`)

Scanning the full 261 MB image for 64-bit pointers to `0x1_0F93_601C` (`off 0x0001_001C`)
returns **4** literal-pool references in `app`. Disassembling each reader confirms
**0 of 4** perform movie-quality or codec gating:

| Literal Pool VA | File Offset | Loading Instruction VA | File Offset | Observed Behavior | Codec Gate? |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `0x1_1CB6_7EF0` | `0x0C79_93E0` | `0x1_1CB6_7E18` | `0x0C79_9308` | Reads version/model header fields for system/version reporting | **No** (`[PROVEN]`) |
| `0x1_1CF2_E550` | `0x0CB5_FA40` | `0x1_1CF2_E1FC` | `0x0CB5_F6EC` | `ldrh w3, [x1]` passed as format argument to string formatter (`0x1_1CA3_6F14`) | **No** (`[PROVEN]`) |
| `0x1_1D03_F460` | `0x0CC7_0950` | `0x1_1D03_F2F8` | `0x0CC7_07E8` | Copies `*(u16*)0x1_0F93_601C` into metadata struct field `[x0 + 0xD5E]` alongside sibling header bytes | **No** (`[PROVEN]`) |
| `0x1_1D1E_0788` | `0x0CE1_1C78` | `0x1_1D1E_04EC` | `0x0CE1_19DC` | `memcpy(sp+0xAC, 0x1_0F93_601C, 2)` into a 66-byte (`0x42`) header written via `DFS_Write` (`0x1_1CF3_2A40`) | **No** (`[PROVEN]`) |

### 4.2 Disambiguation of `0x0157` in `0x1_1D06_3FB0` (`[PROVEN]`)

`0x1_1D06_3FB0` (`off 0x0CC9_54A0`) executes `sub w0, w0, #0x157; cmp w0, #0x9; b.hi ...; tst (1<<w0), #0x243`.
Despite `0x0157` matching `ModelNumber` numerically, the input `w0` is an
**internal RTOS movie-quality ID** passed from `0x1_1D00_1820` — testing
membership in `{0x0157, 0x0158, 0x015D, 0x0160}` (specific internal quality IDs
in `0x1_0FA4_ECE0`). It is **not** a `ModelNumber` comparison.

### 4.3 Where S5 II vs. S5 IIX Differentiation Actually Resides (`[PROVEN]` / `[INFERRED]`)

- **`[PROVEN]` Static Whitelist Exclusion:** `0x1_1D00_1820` enforces mode
  eligibility by scanning `P000`–`P004` (`0x1_1E75_7060..0x1_1E75_7344`). All 55
  ProRes internal IDs and all 61 `f1=6` MOV internal IDs ≥300 Mbps are present in
  the master table `0x1_0FA4_ECE0` and absent from `P000`–`P004`.
- **`[PROVEN]` Static MOV UI Template Capping:** Even before `0x1_1D00_1B20`
  filtering runs, the S5 II MOV (`f1=6`) UI source templates (`0x1_0FA0_00C8`,
  `0x1_0FA0_0338`, `0x1_0FA0_0808`) contain no entries above 200 Mbps, whereas
  the ProRes (`f1=9`) UI source templates (`0x1_0FA0_13F8`, `0x1_0FA0_14E8`,
  `0x1_0FA0_1738`) *are* compiled into `program` and only fail the downstream
  `0x1_1D00_1B20` whitelist check (plus container menu visibility).
- **`[INFERRED]` Build-Time Table Selection:** Because neither `0x1_1D00_1820`
  nor `0x1_1CB4_A120` branches on `ModelNumber` (`0x1_0F93_601C`), the S5 II
  firmware image appears to ship model-specific compiled `P000`–`P004` tables and
  MOV UI templates alongside shared master/ProRes tables (`0x1_0FA4_ECE0`,
  `0x1_0FA0_13F8..0x1_0FA0_18D8`, `0x1_1E6C_47FC`). Whether any additional
  hardware/DSP or Core-0 check exists for ProRes/All-I execution remains **`[UNKNOWN]`**.

---

## 5. PTP `0x06000013` / `0x201D` Path Findings

Exhaustive constant and instruction scans performed with
[`tools/instruments/rtdump_xrefs.py`](../../tools/instruments/rtdump_xrefs.py).

### 5.1 Search for `0x06000013` (`[PROVEN]`)

| Search Type | Total Hits | Location(s) | Classification |
| :--- | ---: | :--- | :--- |
| Aligned 32-bit literal (`va % 4 == 0`) | **0** | — | `[PROVEN]` Absent from all 4 dumped ranges |
| Unaligned 32-bit bytes (`va % 4 != 0`) | 7 | Straddling unrelated fields/instructions | `[PROVEN]` False positives |
| AArch64 `movz` + `movk` (`0x0600 << 16 \| 0x0013`) | **2** | VA `0x1_1DA7_4CA0` (`off 0x0D6A_6190`), VA `0x1_1DA7_E2DC` (`off 0x0D6A_F7CC`) | **`[PROVEN]` False positives:** both are `IM_DISP_Wait_Stop` hardware-timeout error return codes in `im_disp.c` (`0x1_1EC6_9EC8`) polling DISP MMIO `0x16480000` |
| `movz #0x0600, lsl #16` in `ptp_command_p.c` | 5 | VA `0x1_1F8B_DD40..0x1_1F8C_02D4` (`off 0x0F4E_F230..0x0F4F_17C4`) | **`[PROVEN]` False positives:** tests `(ObjectHandle & 0x0F000000) == 0x06000000` (handle type mask, followed by `0x3001` `PTP_OF_Association`), not property `0x06000013` |

### 5.2 Search for `0x201D` (`PTP_RC_InvalidParameter`) & Analysis of `0x1_1E6C_6C54` (`[PROVEN]`)

| Hit Type | VA | File Offset | Span | Classification & Disassembly/Data Proof |
| :--- | :--- | :--- | :--- | :--- |
| Aligned `u32 0x201D` (**previously flagged**) | **`0x1_1E6C_6C54`** | **`0x0E2F_8144`** | `app` | **`[PROVEN]` False positive:** sequential entry ID (`0x201C`, `0x201D`, ...) inside the 60-byte bitrate descriptor table `0x1_1E6C_47FC..0x1_1E6D_07B4` (record tag `"OCC"`, `100,000,000` bps). Same for sibling hits `0x1_1E6C_7A28`, `0x1_1E6C_97EC`, `0x1_1E6C_C780`. |
| Aligned `u32 0x201D` (other 3 hits) | `0x1_0FE6_C4E4`, `0x1_10A3_B610`, `0x1_1F06_8DD8` | `0x0054_64E4`, `0x0111_5610`, `0x0EC9_A2C8` | `program`, `app` | `[INFERRED]` Data/LUT entries (not code or PTP response-code tables) |
| `movz w2, #0x201d` | `0x1_1EE3_40E8` | `0x0EA6_55D8` | `app` | **`[PROVEN]` False positive:** decimal line number `8221` (`0x201D`) passed to assert `0x1_1D3B_3A20(0, "avs_edt_top.c", 8221)` |
| **`movz w0, #0x201d`** | **`0x1_1F8B_E9D0`** | **`0x0F4E_FEC0`** | `app` | **`[PROVEN]` Real PTP `InvalidParameter` (`0x201D`)** in `ptp_command_p.c` (`0x1_1F9F_5628`): stores `0x201D` into `[x19 + 0x28]` alongside `0x2001` (`OK`) and `0x2009` (`InvalidObjectHandle`). However, function `0x1_1F8B_E560..0x1_1F8B_E9E8` is an **ObjectHandle / `.MP4` file-read handler** (calls `DFS_Close 0x1_1CF3_2750`), **not** the `0x06000013` movie-quality property setter. |

### 5.3 Vendor PTP Stack (`SMC_ptp.c`, `0x9108`, `0x9409`) (`[PROVEN]` / `[UNKNOWN]`)

- `SMC_ptp.c` (`0x1_1F9F_2EBF`, `off 0x0F62_43AF`) and `0x1_1F81_0160..0x1_1F81_0440`
  (`off 0x0F44_1650..0x0F44_1930`) implement a vendor-code switch covering
  `0x9100..0x912C` (including `0x1_1F81_0354: mov w0, #0x9108`) and
  `0xA000..0xA01E` calling `0x1_1CE5_83F0` (`[PROVEN]`).
- **Zero** `movz` instructions loading `0x9409` exist in the dumped ranges (the
  aligned `u32 0x9409` at VA `0x1_1E9B_6B6C`, `off 0x0E5E_805C` is a monotonic
  numeric LUT entry, `[PROVEN]` false positive).
- Therefore, both the **`0x9409` / `0x06000013` movie-quality property setter**
  and the **translation table mapping external `psm`/PTP QIDs (`0x0012..0x0348`)
  to internal RTOS IDs (`0x0000..0x01FA`)** remain **`[UNKNOWN]`** (potentially
  residing in an undumped Core 0 / Linux / `compress_pr` region, or assembled via
  indirect table dispatch not yet traced).

---

## 6. S5-Unlocker 6-Structure Side-by-Side Comparison

| # | S5 Mark I (S5-Unlocker) Structure | S5 Mark I Address | S5 II Candidate VA | S5 II File Offset (`Span`) | Size / Layout | Confidence | Evidence Summary |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| 1 | **Live movie-quality table** | `0x08AA45E0` | **`0x1_0FA4_ECE0`** (master) + `0x1_1E6C_47FC` (bitrate desc) | `0x0012_8CE0` (`program`) + `0x0E2F_5CEC` (`app`) | 459 × `0x28` B (`0x81FA` sentinel) + 818 × `0x3C` B | **`[PROVEN]`** | Looked up by `0x1_1D06_1880` (`evm_recmovr.c`, 88 callers); holds all 459 internal modes incl. 55 ProRes & 61 MOV ≥300M |
| 2 | **Validator whitelist** | `0x86F15E30` / validator `0x864629B2` | **`0x1_1E75_7060..0x1_1E75_7344`** (`P000`–`P004`) / validator **`0x1_1D00_1820`** | `0x0E38_8550..0x0E38_8834` (`app`) / `0x0CC3_2D10` (`app`) | 5 packed `(u16 v, v\|0x8000)` tables, `0xFFFF` sentinel | **`[PROVEN]`** | Loaded via literal pools `0x1_1D00_1AF0..0x1_1D00_1B10` & `0x1_1D00_1D40..0x1_1D00_1D50`; 100% match to `0x1_0FA4_ECE0`; 0 ProRes, 0 MOV ≥300M |
| 3 | **Master ROM-in-RAM menu templates** | `0x87089524` (8B stride) | **`0x1_0F9F_FE18..0x1_0FA0_1BF8`** (incl. ProRes `0x1_0FA0_13F8`, `0x1_0FA0_14E8`, `0x1_0FA0_1738`) | `0x000D_9E18..0x000D_BBF8` (`program`) | 16 B (`0x10`) stride, `u16 id, u8 vis=1`, `0xFFFF` sentinel | **`[PROVEN]`** | Dispatched by `MenuDispSet.c` (`0x1_1CB4_A120`) per `(sys_freq, hdmi_raw, container)` via literal pool `0x1_1CB4_A9E8..0x1_1CB4_AA80` |
| 4 | **Active MOV source template** | `0x08A68B6C` | **`0x1_0FA0_0338`** (NTSC, 76), **`0x1_0FA0_0808`** (PAL, 42), **`0x1_0FA0_00C8`** (CINEMA, 38) | `0x000D_A338`, `0x000D_A808`, `0x000D_A0C8` (`program`) | 16 B (`0x10`) stride, `0xFFFF` sentinel, max 200M | **`[PROVEN]`** | Copied by `0x1_1CCD_07C0` into `0x1_0F9F_F098` when `fmt==6` (MOV) |
| 5 | **Live UI menu buffer** | `0x08A6836C` / filter `0x86693126` | **`0x1_0F9F_F098`** / builder **`0x1_1CB4_A120`** + setter **`0x1_1CCD_0540`** | `0x000D_9098` (`program`) / `0x0C77_B610`, `0x0C90_1A30` (`app`) | 16 B (`0x10`) stride, `*(u8*)(+0x02)` = `4` VISIBLE / `2` HIDDEN | **`[PROVEN]`** | Captured live in `rtdump.bin` with 76 NTSC MOV entries (`30×vis=4`, `8×vis=2`, `38×vis=1`) |
| 6 | **Recording-limit getter** | `0x868261B6` | **`[UNKNOWN]`** | **`[UNKNOWN]`** | Not yet located | **`[UNKNOWN]`** | Not found in current pass; candidate callers of `0x1_1D06_1880` (88 sites) not yet exhausted |

---

## 7. Explicit Unknowns & Recommended Read-Only Next Steps

### Explicit `[UNKNOWN]` Items
1. **External QID (`psm_mode_table.tsv`, `0x0012..0x0348`) ↔ Internal RTOS ID (`0x1_0FA4_ECE0`, `0x0000..0x01FA`) Translation Table:** Not yet located in `rtdump.bin` (may reside in the Linux/Core-0 `psm` daemon or an indirect lookup table in `app`/`program`).
2. **PTP `0x9409` / `0x06000013` Property Setter:** Not present as a literal `0x06000013` or `movz #0x9409` in the four dumped RTOS spans; likely handled on the Linux/PTP-daemon side (`psm`/`nwa`) or via table-driven property descriptors.
3. **Recording-Limit Getter (S5 I `0x868261B6` equivalent):** Not yet located among the 88 callers of `0x1_1D06_1880`.
4. **Exact Semantics of Master Table Fields `w[2], w[4], w[6..9]` and Bitrate Table `0x1_1E6C_47FC` Link:** Exact field mapping to codec/chroma/bit-depth/GOP-type and encoder pipeline setup requires disassembling the remaining callers of `0x1_1D06_1880` and `0x1_1CE5_6xxx..0x1_1CE5_9xxx`.
5. **Codec/DSP Runtime Readiness for Dormant Modes:** Presence of 55 ProRes and 61 MOV ≥300M records in `0x1_0FA4_ECE0`, ProRes UI templates in `program`, and `ProResBootManager` strings in `app` does **not** prove whether the codec DSP firmware / hardware path is present or initialized on S5 II.

### Next Read-Only Static Analysis Steps (Host-Side Only)
1. **Catalog all 88 callers of `0x1_1D06_1880` (`evm_recmovr.c`)** in `rtdump.bin` to decode `w[2], w[4], w[6..9]`, locate any recording-duration/thermal limit getter, and trace how `0x1_0FA4_ECE0` connects to the 60-byte bitrate table `0x1_1E6C_47FC`.
2. **Inspect `0x1_1CE5_83F0` and `SMC_ptp.c` (`0x1_1F80_E648..0x1_1F81_0440`)** to document the RTOS side of PTP vendor commands (`0x9100..0x912C`) and see how RTOS receives movie-quality change requests from Core 0 (`psm`/IPC).
3. **Trace `ProResBootManager` (`0x1_1F95_272F+`)** xrefs in `rtdump.bin` to determine whether ProRes codec initialization code is compiled and stubbed, gated, or complete in the S5 II `app` binary.

---

## 8. Reusable Analysis Tools Delivered

All tools operate strictly read-only on host files using `mmap` (zero modification of `rtdump.bin`, zero device I/O):

- [`tools/instruments/rtdump_index.py`](../../tools/instruments/rtdump_index.py) — Range/offset↔VA index, `verify` anchor checks, chunked `find_u32` / `find_u16_pair` / `find_ptr64`, and `disassemble_va` (`llvm-objcopy` + `llvm-objdump`).
- [`tools/instruments/rtdump_tables.py`](../../tools/instruments/rtdump_tables.py) — Full-image packed-4B and strided-8B/16B pair scanner + master table `0x1_0FA4_ECE0` + `psm_mode_table.tsv` / 86-mode CSV / PTP joiner (`tables.json`, `tables.csv`).
- [`tools/instruments/rtdump_xrefs.py`](../../tools/instruments/rtdump_xrefs.py) — 64-bit pointer xref finder, AArch64 `ADRP+ADD` resolver, `MOVZ/MOVK` 32-bit constant scanner, and `0x06000013` / `0x201D` audit helper.

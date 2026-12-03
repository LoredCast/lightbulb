# S5 II RTOS Whitelist/UI Gate & Codec Backend Characterization Report

**Date:** 2026-11-28  
**Target Firmware:** Panasonic DC-S5M2 (`MC8223`, `0x0157`), Firmware `3.7` (`0x0374`)  
**Source Image:** `dumps/full_ram_dump_261MB_2026-11-28/rtdump.bin`
(`261,100,784` B, SHA-256 `b38ad07a5566b1ac523efb3ba98084da14d4e12da4cabe015d27d03acf1e44d2`)  
**Scope:** Host-side, read-only static analysis only. No camera, USB, PTP,
rig/rigctl execution, no device writes, no modification of `rtdump.bin`, and no
patch bytes or install design.

**Generated Machine-Readable Artifacts:**
- [`dumps/full_ram_dump_261MB_2026-11-28/master_459.csv`](../../../research/tables/rtdump/master_459.csv) — all 459 decoded master records
- [`dumps/full_ram_dump_261MB_2026-11-28/iix_mode_map.csv`](../../../research/tables/rtdump/iix_mode_map.csv) — all 86 S5 IIX-only modes mapped 1-to-1
- [`dumps/full_ram_dump_261MB_2026-11-28/gate_map.json`](../../../research/tables/rtdump/gate_map.json) — exact table/function/global VA & file-offset index
- [`tools/instruments/rtdump_gate.py`](../../tools/instruments/rtdump_gate.py) — reproducible read-only host generator

> **Live update (2026-11-28):** Stage 2b was executed.
> A three-region volatile substitution exposed `0x00A2`; the S5 II produced a
> validated C4K 29.97p 400 Mbps All-I clip (195/195 I-frames, H.264 High 4:2:2
> Intra, 10-bit). The regions were restored. See
> [`STAGE2B_RESULT.md`](../stages/STAGE2B_RESULT.md).
>
> Stage 3a/3b then exposed ProRes: ProRes became selectable, committed
> `active_fmt=9`/quality `0x01EF`, booted the codec, and produced a validated
> FHD ProRes 422 151 Mbps clip (480/480 I-frames). The ProRes IP block is
> present/enabled for FHD. See
> [`STAGE3B_RESULT.md`](../stages/STAGE3B_RESULT.md).

**Evidence Tags:**
- **`[PROVEN]`** — directly verified from raw bytes, disassembly, or deterministic cross-table joins on `rtdump.bin`.
- **`[INFERRED]`** — strongly supported by disassembly/data correlation, pending direct symbol or runtime confirmation.
- **`[UNKNOWN]`** — not determinable from static analysis of the four dumped RTOS spans alone.

---

## 1. Master 40-Byte Record Decode (`0x1_0FA4_ECE0`, 459 Entries)

- **Location:** VA `0x1_0FA4_ECE0..0x1_0FA5_3498` (`program`, file offset `0x0012_8CE0..0x0012_D498`), terminated by `w[0] == 0x0000_81FA` at VA `0x1_0FA5_3498` (`off 0x0012_D498`) **`[PROVEN]`**.
- **Owner & Lookup:** `evm_recmovr.c` (`0x1_1E75_90A0`, `off 0x0E38_A590`), indexed via `0x1_1D06_1880(id & 0x7FFF)` (**88 `BL` callers** in `app`) **`[PROVEN]`**.
- **Coverage Summary (`master_459.csv`):** **459** total entries → **147** whitelisted in `P000`–`P004`, **312** excluded; **86** mapped 1-to-1 to S5 IIX-only CSV modes, **88** mapped to S5 II stock XML modes (`[INFERRED]` multi-candidate attribute match), **285** legacy/unused/internal-only entries **`[PROVEN]`**.

### 1.1 Record Schema (`10 × u32`, 40 Bytes / `0x28` Stride)

| Offset | Field | Unique Values | Decoded Semantics | Proof Basis & Getter Xrefs | Status |
| :--- | :--- | ---: | :--- | :--- | :--- |
| `+0x00` | `w[0]` | 459 (`0x0000..0x01FA`) | Internal RTOS movie-quality ID (bit 15 stripped) | Compared in `0x1_1D06_1880` (`off 0x0CC9_2D70`) up to sentinel `0x81FA` | **`[PROVEN]`** |
| `+0x04` | `w[1]` (`f1`) | 6 (`0,1,5,6,9,11`) | Container class: `0`=AVCHD (12), `1`=special (10), `5`=MP4/H.264 (91), `6`=MOV (289), **`9`=ProRes (55)**, `11`=MP4 Lite (2) | Checked against `0x1_1D03_0020(0)` in `0x1_1D00_1B20` (`off 0x0CC3_3010`) | **`[PROVEN]`** |
| `+0x08` | `w[2]` | 13 (`0..11, 15`) | Raster/resolution enum: `4`=FHD (`1920×1080`), `5`=4K (`3840×2160`), `6`=C4K (`4096×2160`), `8`=3.3K/A4K (`3328×2496`), `10`=6K/5.9K, `11`=5.8K 17:9 / MP4 Lite, `15`=invalid sentinel (asserts in `0x1_1D06_1E90`) | 42 callers of `0x1_1D06_1880` (`0x1_1D06_1E20..0x1_1D06_1F70`) + exact ProRes/MOV bitrate cross-check (`0..3, 7, 9` `[INFERRED]`) | **`[PROVEN]`** (`4,5,6,8,10,11,15`) / **`[INFERRED]`** (`0..3,7,9`) |
| `+0x0C` | `w[3]` | 16 (`0..7,9..12,14..16,19`) | Frame-rate enum: `0`=23.98p, `1`=24.00p (`c24p`), `2`=25p, `3`=29.97p, `4`=47.95p, `5`=48.00p (`c48p`), `6`=50p, `7`=59.94p, **`10`=100p (PAL)**, **`11`=119.88p/120p (NTSC)**, `19`=invalid sentinel (`0x1_1D06_2400`) | 28 callers + `P000` (`{1,5}`), `P002` (`w3=10` `0x00FB/0x0111`), `P001` (`w3=11` `0x016E/0x016F`); `9,12,14..16` `[INFERRED]` | **`[PROVEN]`** (`0..7,10,11,19`) / **`[INFERRED]`** (`9,12,14..16`) |
| `+0x10` | `w[4]` | 3 (`0, 1, 2`) | Scan mode: `0`=interlaced (7), `1`=progressive (442), `2`=invalid sentinel (`0x1_1D06_2360` asserts on `==2`) | Getter `0x1_1D06_2360` (`off 0x0CC9_3850`) | **`[PROVEN]`** (`1,2`) / **`[INFERRED]`** (`0`) |
| `+0x14` | `w[5]` | 74 (`0..2769`, `7361`) | Target bitrate in Mbps (`20, 24, 50, 72, 100, 150, 200, 300, 400, 600, 800`, and exact ProRes Mbps `121..2769`; `0x01D6` has firmware typo `7361` for `761`) | Exact numeric match to all 85/86 IIX CSV bitrates & `0x1_1E6C_47FC` bps rows | **`[PROVEN]`** |
| `+0x18` | `w[6]` | 4 (`0, 1, 2, 3`) | GOP / compression mode: **`0`=ALL-I** (78), `1`=LongGOP / ProRes std (318), `2`=LongGOP alt / HEVC-200M/150M (53), `3`=invalid sentinel (`0x1_1D06_23B0` asserts on `==3`) | Getter `0x1_1D06_23B0` (`off 0x0CC9_38A0`) + `0x1_1D00_1B20` (`fmt==8` checks `w6==2`) | **`[PROVEN]`** (`0,1,3`) / **`[INFERRED]`** (`2`) |
| `+0x1C` | `w[7]` | 4 (`0, 1, 2, 3`) | Codec/container sub-class: `0`=AVCHD (12), `1`=MP4/MP4-Lite/legacy (70), `2`=MOV/H.264/HEVC/ProRes (367), `3`=invalid (10) | `0x1_1D00_1B20` (`fmt==7` checks `w7==2`, `fmt==8` checks `w7==1`) & `0x1_1CF7_FC70` | **`[PROVEN]`** (`0`) / **`[INFERRED]`** (`1,2,3`) |
| `+0x20` | `w[8]` | 4 (`0, 1, 2, 3`) | Chroma / ProRes sub-profile: for MP4/MOV `0`=4:2:0, `1`=4:2:2; for ProRes (`f1=9`) **`1`=ProRes 422**, **`2`=ProRes 422 HQ**, **`3`=ProRes RAW HQ**; `4` asserts in `0x1_1D06_22C0` | Getter `0x1_1D06_22C0` (`off 0x0CC9_37B0`) + exact ProRes 422 vs HQ bitrate pairing | **`[PROVEN]`** |
| `+0x24` | `w[9]` | 3 (`0, 1, 2`) | Bit depth: `0`=8-bit (186), **`1`=10-bit** (269), **`2`=12-bit RAW** (4: `0x0157, 0x0158, 0x015D, 0x0160`); `3` asserts in `0x1_1D06_2310` | Checked at `0x1_1D00_1838` (`cmp w0, #1`) and getter `0x1_1D06_2310` (`off 0x0CC9_3800`) | **`[PROVEN]`** |

---

## 2. Complete Mapping of All 86 S5 IIX-Only Modes (`iix_mode_map.csv`)

Every single one of the **86 S5 IIX-only modes** in
[`codec_parity_modes_2026-11-28.csv`](../../../research/evidence/codec_parity_modes_2026-11-28.csv)
maps **1-to-1** to an exact internal RTOS ID in `0x1_0FA4_ECE0` (**86 / 86 mapped,
0 unknown, 0 ambiguous**) **`[PROVEN]`**:

| Family | Count | Master Table (`0x1_0FA4_ECE0`) | Whitelisted (`P000`–`P004`) | Compiled UI Templates (`program`) | Bitrate Table (`0x1_1E6C_47FC`) | `RCP_MODE_*` Strings (`app`) | Notes |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | :--- |
| **All-I 200 Mbps** (FHD 60/50/48/c48/30/25/24/c24p) | 8 | **8 / 8** | **1 / 8** (`0x0116` FHD 25p in `P002`!) | **0 / 8** (`MOV` templates omit All-I) | **8 / 8** (`w5=5`, 42×200M rows) | **8 / 8** | `0x0116` (`mov_25p_200mbps_10bit`) is already in `P002` (PAL) but absent from `0x1_0FA0_0808`; the stock PTP setter path is still unknown |
| **All-I 400 Mbps** (C4K/4K/A4K 30/25/24/c24p + FHD 120p/100p) | 14 | **14 / 14** | **0 / 14** | **0 / 14** | **14 / 14** (`w5=5`, 29×400M rows) | **14 / 14** | 6 parallel `f1=5` 400M All-I IDs (`0x0031,0x0035,0x0037,0x003D,0x0040,0x0043`) are in `P000`–`P002` (static; runtime menu visibility unverified) |
| **All-I 600 Mbps** (C4K/4K 60/50/48/c48p + A4K 50/48/c48p) | 11 | **11 / 11** | **0 / 11** | **0 / 11** | **11 / 11** (`w5=5`, 11×600M rows) | **11 / 11** | Exact 11 rows at `600,000,000` bps in `0x1_1E6C_47FC` |
| **All-I 800 Mbps** (C4K/4K 60/50/48/c48p + A4K 50/48/c48p) | 11 | **11 / 11** | **0 / 11** | **0 / 11** | **11 / 11** (`w5=5`, 13×800M rows) | **11 / 11** | 13 rows at `800,000,000` bps in `0x1_1E6C_47FC` |
| **ProRes 422 / 422 HQ** (5.8K 17:9, C4K, 3.3K, FHD) | 42 | **42 / 42** | **0 / 42** | **42 / 42 (100%!)** (`0x1_0FA0_13F8`, `0x1_0FA0_14E8`, `0x1_0FA0_1738`) | **41 / 42** (`w5=9`, 95 rows) | **42 / 42** | `0x01D6` has firmware typo `w5_mbps=7361` for `761M` (`RKB`=`761M` bps); `0x01D4` (`1523M`) sits 1 Mbps from `1522M`/`1524M` rows |
| **Total S5 IIX-Only Modes** | **86** | **86 / 86** | **1 / 86** (`85` excluded) | **42 / 86** (100% ProRes, 0% All-I) | **85 / 86** | **86 / 86** | Full per-mode rows in [`iix_mode_map.csv`](../../../research/tables/rtdump/iix_mode_map.csv) |

> **Notable finding (`0x0116`, `[PROVEN]`):** Exactly **1** of the 86 S5 IIX-only modes — `0x0296` (`mov_25p_200mbps_10bit`, internal ID `0x0116`, `f1=6, w2=4 FHD, w3=2 25p, 200M, w6=0 All-I, w8=1 422, w9=1 10-bit`) — is **already whitelisted in `P002` (PAL 50 Hz)** on S5 II and is absent from the PAL MOV UI template (`0x1_0FA0_0808`). Whether the stock PTP setter accepts it is `[UNKNOWN]`; the remaining **85 / 86** IIX-only modes are excluded from `P000`–`P004`.

### 2.1 Representative Mapped Modes Across Families (`[PROVEN]`, from `iix_mode_map.csv`)

| `psm` QID | `psm` Mode Name | Internal ID | Master VA (`File Off`) | `f1 / w2 / w3 / Mbps` | UI Template Presence | Bitrate Table Tags | `RCP_MODE_*` String VA |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| `0x017a` | `mov_30p_400mbps_c4k_10bit` | **`0x00A2`** | `0x1_0FA4_FDC0` (`0x0012_9DC0`) | `6 / 6(C4K) / 3(30p) / 400M` | `NONE` (omitted from `0x1_0FA0_0338`) | `PDC;PDF;PDI;PDM;PDP;PDS` (29 rows) | `0x1_1DC1_CA10` (`...4096x2160_FMT70_H264_422_Intra_400M_29p`) |
| `0x01e4` | `mov_60p_800mbps_c4k_422_10bit` | **`0x009A`** | `0x1_0FA4_FC80` (`0x0012_9C80`) | `6 / 6(C4K) / 7(60p) / 800M` | `NONE` | `FAK;FAL;MHT;PJF;PJI;PKA` (13 rows) | `0x1_1DC1_D8B8` (`...4096x2160_..._Intra_800M_59p`) |
| `0x01e5` | `mov_60p_600mbps_c4k_422_10bit` | **`0x009E`** | `0x1_0FA4_FD20` (`0x0012_9D20`) | `6 / 6(C4K) / 7(60p) / 600M` | `NONE` | `FAM;FAN;FAO;PKC;PKD;PKE` (11 rows) | `0x1_1DC1_D880` (`...4096x2160_..._Intra_600M_59p`) |
| `0x016d` | `mov_120p_400mbps_422_10bit` | **`0x016D`** | `0x1_0FA5_14C8` (`0x0012_B4C8`) | `6 / 4(FHD) / 11(120p) / 400M` | `NONE` | 29×400M (`w5=5`) | `RCP_MODE_1920x1080_..._Intra_400M_119p` |
| `0x01e6` | `prores_30p_648mbps_c4k_422_10bit` | **`0x01E6`** | `0x1_0FA5_2700` (`0x0012_C700`) | `9 / 6(C4K) / 3(30p) / 648M` | **`prores_ntsc@0x1_0FA0_14E8[18]`** | `RFT` (1 row, `648M` bps) | `0x1_1DC1_EBD0` (`RCP_MODE_4096x2160_PRORES_422_29p`) |
| `0x01e0` | `prores_30p_972mbps_c4k_422_hq_10bit` | **`0x01E0`** | `0x1_0FA5_2610` (`0x0012_C610`) | `9 / 6(C4K) / 3(30p) / 972M` | **`prores_ntsc@0x1_0FA0_14E8[16]`** | `RFN` (1 row, `972M` bps) | `0x1_1DC1_EAE0` (`RCP_MODE_4096x2160_PRORES_422_HQ_29p`) |
| `0x01cc` | `prores_30p_1939mbps_5_8k_17_9_hq` | **`0x01CC`** | `0x1_0FA5_22F0` (`0x0012_C2F0`) | `9 / 11(5.8K) / 3(30p) / 1939M` | **`prores_ntsc@0x1_0FA0_14E8[0]`** | `FAP` (1 row, `1939M` bps) | `RCP_MODE_5728x3024_PRORES_422_HQ_29p` |

---

## 3. Gate & UI Path Disassembly & Pseudocode (`[PROVEN]`)

### 3.1 `0x1_1D06_1880` (`off 0x0CC9_2D70`) — Master Table Lookup (`evm_recmovr.c`)
```c
// Literal pool: [0x1_1D06_18E8] = 0x1_0FA4_ECE0 (master table), [0x1_1D06_18F0] = "evm_recmovr.c"
const MasterRec* lookup_master_quality(uint16_t raw_id) {
    uint32_t id = raw_id & 0x7FFF;
    const MasterRec *p = (const MasterRec *)0x1_0FA4_ECE0;
    while (p->id != 0x81FA) {
        if (p->id == id) return p;
        p++; // +0x28 bytes
    }
    rtos_assert_fmt(0, id, "evm_recmovr.c", 4162); // 0x1_1D3B_3A40
    return p; // sentinel entry
}
```

### 3.2 `0x1_1D00_1820` (`off 0x0CC3_2D10`) — System-Frequency Whitelist Validator
```c
// Literal pool: [0x1_1D00_1AF0..0x1_1D00_1B18] = {P002, P000, P001, P004, P003, 0x1_1608_CBE0}
bool is_quality_whitelisted(uint16_t raw_id) {
    const MasterRec *rec = lookup_master_quality(raw_id & 0x7FFF);
    // Pre-checks: 10-bit mode restriction (w[9]==1), 4K/C4K/A4K check (0x1_1D06_1E60),
    // HDMI/crop/S&Q/proxy/recording-state filters (0x1_1D03_5170, 0x1_1D00_1780, 0x1_1D00_17E0,
    // 0x1_1D03_0D00, 0x1_1D02_FB30, 0x1_1D06_0350, 0x1_1D03_4CC0, 0x1_1D03_F8E0).
    if (is_prores_raw_12bit_id(raw_id)) return false; // 0x1_1D06_3FB0 rejects {0x157,0x158,0x15D,0x160}

    uint32_t sys_freq = get_sys_freq();               // 0x1_1D1E_CCB0 -> *(u32*)0x1_16D2_DBB4
    uint8_t  hdmi_raw = *(uint8_t *)(0x1_1608_CBE0 + 0x5E0C);
    const uint16_t *tbl = NULL;
    if (sys_freq == 2)      tbl = (const uint16_t *)0x1_1E75_7060; // P000 (CINEMA 24 Hz)
    else if (sys_freq == 1) tbl = (hdmi_raw == 1) ? (uint16_t*)0x1_1E75_7330  // P004 (PAL HDMI RAW)
                                                  : (uint16_t*)0x1_1E75_7230; // P002 (PAL 50 Hz)
    else                    tbl = (hdmi_raw == 1) ? (uint16_t*)0x1_1E75_7310  // P003 (NTSC HDMI RAW)
                                                  : (uint16_t*)0x1_1E75_70E0; // P001 (NTSC 59.94 Hz)
    if (!tbl) return false;

    // Exact membership scan: u16 step (+2 B), stops at sentinel 0xFFFF OR +0x1FE (255 u16 cap)
    for (const uint16_t *p = tbl; p < (const uint16_t *)((uintptr_t)tbl + 0x1FE); p++) {
        if (*p == 0xFFFF) return false;
        if (*p == raw_id) return true; // Note: matches exact raw_id including bit 15 (0x8000)!
    }
    return false;
}
```

### 3.3 `0x1_1D00_1B20` (`off 0x0CC3_3010`) — Container + Whitelist Validator (21 Callers)
```c
bool is_quality_valid_for_container(uint16_t raw_id) {
    const MasterRec *rec = lookup_master_quality(raw_id & 0x7FFF);
    uint8_t fmt = get_active_container(0); // 0x1_1D03_0020 -> *(u8*)(0x1_1608_CBE0 + 0x4EFA)
    switch (fmt) {
      case 0x9:  if (rec->f1 != 9) return false; break;                                   // ProRes
      case 0xB:  if (rec->f1 != 11) return false; break;                                  // MP4 Lite
      case 0x5:  if (rec->f1 != 5) return false; break;                                   // MP4
      case 0x8:  if (rec->f1 != 5 || rec->w7 != 1 || rec->w6 != 2) return false; break;   // MP4 sub-variant
      case 0x7:  if (rec->f1 != 5 || rec->w7 != 2) return false; break;                   // MP4/H.264 sub-variant
      case 0x0:                                                                           // AVCHD
      case 0x6:  if (rec->f1 != get_active_container(0)) return false;                    // MOV
                 if (!check_1780() && check_17e0(raw_id)) return false; break;
      default:   return false;
    }
    return is_quality_whitelisted(raw_id); // tail-call 0x1_1D00_1820
}
```

### 3.4 `0x1_1D00_1C40` (`off 0x0CC3_3130`) — First-Valid Fallback Selector (9 Callers)
```c
// Literal pool: [0x1_1D00_1D40..0x1_1D00_1D58] = {P002, P000, P001, 0x1_1608_CBE0}
uint16_t select_first_valid_quality(uint16_t fallback_id) {
    uint32_t sys_freq = get_sys_freq();
    const uint16_t *tbl = (sys_freq == 1) ? (uint16_t*)0x1_1E75_7230  // P002
                        : (sys_freq == 2) ? (uint16_t*)0x1_1E75_7060  // P000
                                          : (uint16_t*)0x1_1E75_70E0; // P001
    for (const uint16_t *p = tbl; p < (const uint16_t *)((uintptr_t)tbl + 0x1FE); p++) {
        uint16_t v = *p;
        if (v == 0xFFFF) break;
        uint8_t flag = *(uint8_t *)(0x1_1608_CBE0 + 0x58FA);
        if (flag & 0xFD) v |= 0x8000;
        if (is_quality_valid_for_container(v)) return v;
    }
    return fallback_id;
}
```

### 3.5 `0x1_1CB4_A120` (`off 0x0C77_B610`, `MenuDispSet.c`) & `0x1_1CCD_0540` (`off 0x0C90_1A30`) — UI Menu Builder & Visibility Stamp
```c
// Live UI buffer: [0x1_1CB4_AA88] = 0x1_0F9F_F098 (16-byte stride: u16 id, u8 vis, u8 pad, u32[3] zero)
void rebuild_movie_quality_ui_menu(void) {
    UiMenuEntry *live = (UiMenuEntry *)0x1_0F9F_F098;
    ui_fill_vis(1, live);                                    // 0x1_1CCD_05D0
    ui_set_vis(0x81FB, 5, live); ui_set_vis(0x81FC, 5, live);// 0x1_1CCD_0540

    // Select 16-byte source template from program (0x1_0F9F_FE18..0x1_0FA0_19D8) by (sys_freq, hdmi_raw, fmt):
    //   fmt==6 (MOV)    -> 0x1_0FA0_0338 (NTSC, 76), 0x1_0FA0_0808 (PAL, 42), 0x1_0FA0_00C8 (CINEMA, 38)
    //   fmt==9 (ProRes) -> 0x1_0FA0_14E8 (NTSC, 36), 0x1_0FA0_1738 (PAL, 26), 0x1_0FA0_13F8 (CINEMA, 14)
    //   hdmi_raw==1     -> 0x1_0FA0_18E8 (NTSC, 14), 0x1_0FA0_19D8 (PAL, 10)
    const UiMenuEntry *src = select_template(get_sys_freq(), hdmi_raw, get_active_container(0));
    ui_copy_template(live, src);                             // 0x1_1CCD_07C0 (16 B/entry until 0xFFFF)
    ui_fill_vis(1, live);                                    // 0x1_1CCD_05D0 resets all non-zero vis to 1

    uint16_t bit15 = (*(uint8_t *)(0x1_1608_CBE0 + 0x58FA) == 1) ? 0x8000 : 0;
    for (UiMenuEntry *e = live; e->id != 0xFFFF; e++) {
        uint16_t qid = (e->id & 0x7FFF) | bit15;
        if (!check_bit15_allowed(qid) || check_30450(e->id)) qid &= 0x7FFF;
        uint8_t vis = is_quality_valid_for_container(qid) ? 4 /*VISIBLE*/ : 2 /*HIDDEN*/;
        ui_set_vis(qid, vis, live);                          // 0x1_1CCD_0540: if (e->vis != 0) e->vis = vis
    }
}
```

### 3.6 Authoritative Layer: RTOS On-Camera UI vs. Linux Menu XML (`[PROVEN]`)

- Searching the entire 261 MB RTOS dump for `allmenu`, `menu_item_id_v_quality`, `mov_60p_800mbps`, and `prores_60p` returns **0 hits across all 4 spans** (`program`, `bss`, `heap`, `app`) **`[PROVEN]`**.
- **On-camera LCD/EVF menu authority:** **100% RTOS** (`MenuDispSet.c` `0x1_1CB4_A120` → `program` templates `0x1_0F9F_FE18..0x1_0FA0_1BF8` → live buffer `0x1_0F9F_F098`, gated by `0x1_1D00_1B20` / `0x1_1D00_1820` / `P000`–`P004`). Proof: `0x1_0F9F_F098` in `rtdump.bin` holds the live NTSC MOV menu with exactly **30 `vis=4` (VISIBLE)** and **8 `vis=2` (HIDDEN)** entries (`30 + 8 = 38`, matching the live PTP enumeration counts `30` / `38`).
- **Linux-side `MC8223_allmenu.xml` / `MC8223X_allmenu.xml`:** governs the Core-0 Linux `cam.cgi` / Wi-Fi / Lumix Sync API presentation layer, **not** the RTOS on-camera UI menu **`[PROVEN]`**.

---

## 4. All-I & ProRes Encoder/Backend Evidence Matrix

| Codec Family | Master Table (`0x1_0FA4_ECE0`) | Whitelist (`P000`–`P004`) | UI Templates (`program`) | Bitrate Table (`0x1_1E6C_47FC`, 650 rows, `avs_mov_util.c`) | `RCP_MODE_*` Profiles (`0x1_1DC0_E378+`) | Compiled Driver / Task / MMIO Evidence (`app`) | Classification |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **All-I 200M** (FHD) | 8 IIX (`[PROVEN]`) | `1/8` IIX (`0x0116` in `P002`, 7 excluded) | Absent from MOV templates | `w5=5`: 42×200M rows (`[PROVEN]`) | 8/8 `...1920x1080...Intra_200M...` (`[PROVEN]`) | Shared H.264 encoder: `avs_avc_api.c`/`avs_avc_main.c` (`0x1_1E6C_45C0`), `VclDirectorEncMov.c` (`0x1_1F57_D088+`) (`[PROVEN]`) | **`present-but-gated` + `config-delta`** (MOV UI template lacks entry; `0x0116` already in `P002`) |
| **All-I 400M** (C4K/4K/A4K/FHD-HFR) | 14 IIX + 6 `f1=5` stock (`0x0031..0x0043`) (`[PROVEN]`) | `0/14` IIX (`6/6` `f1=5` are in `P000`–`P002`; static, runtime visibility unverified) | Absent from MOV templates (`0x1_0FA0_0338` max 200M) | `w5=5`: **29×400M** rows (`PDC..PDS`, `PEF..PEK`) + `w5=3`: 9×400M (`[PROVEN]`) | 14/14 `...Intra_400M...` (`[PROVEN]`) | Same active H.264 encoder stack (`avs_avc_main.c`, `avs_mov_util.c` `0x1_1CE5_8D20`, `VclDirectorEncMov.c`); 400M `f1=5` entries even appear in S5 II `P000`–`P002` (`[PROVEN]`) | **`present-but-gated` + `config-delta`** (strongest static backend evidence; absent from `P000`–`P004` `f1=6` & MOV UI template; runtime production unverified) |
| **All-I 600M / 800M** (C4K/4K/A4K 48–60p) | 22 IIX (`11×600M`, `11×800M`) (`[PROVEN]`) | `0/22` | Absent from MOV templates | `w5=5`: **11×600M** (`FAM..PLD`) + **13×800M** (`FAK..PKY`) (`[PROVEN]`) | 22/22 `...Intra_600M/800M...` (`[PROVEN]`) | Same H.264 encoder stack + ISP pipes (`iefw_isp_back_mov_convert_worker_task.c` `0x1_1EBA_3335`) (`[PROVEN]`); real-time SD/SSD sustained bandwidth (`75–100 MB/s`) untested (`[UNKNOWN]`) | **`present-but-gated` + `config-delta`** (bandwidth/thermal margin `[UNKNOWN]`) |
| **ProRes 422 / 422 HQ** (5.8K/C4K/3.3K/FHD) | 42 IIX (+ 9 unused `f1=9`) (`[PROVEN]`) | `0/42` | **42/42 PRESENT** (`0x1_0FA0_13F8`, `0x1_0FA0_14E8`, `0x1_0FA0_1738`) | `w5=9`: **95 rows** (`121M..1988M`, 41/42 exact; `0x01D4` 1523M vs 1522/1524M) (`[PROVEN]`) | 42/42 `...PRORES_422[_HQ]...` (`[PROVEN]`) | **Full compiled ProRes codec stack:** `VclProResBootManager.c` (`0x1_1F59_3700..0x1_1F59_3C20`), clock/reset MMIO `0x0D15_4248`/`4348`/`20E8` (`0x1_1CE2_4150`/`0x1_1CE2_3240`), codec init `0x1_1F52_1970`, AXI encode handler `0x1_1F52_3F70` (`ProRes Encode Error`), QuickTime tags `0x1_1CA7_B4BC+` (`[PROVEN]`). **SoC silicon enablement/fusing for ProRes IP block: `[UNKNOWN]`** | **`present-but-gated`** in firmware; **silicon IP status `[UNKNOWN]`** |
| **ProRes RAW / RAW HQ** (intended 12-bit; `w9=2` consistent, 16-bit label contested) | 4 (`0x0157, 0x0158, 0x015D, 0x0160`, `w9=2`) (`[INFERRED]`) | `0/4` + explicitly rejected by `0x1_1D06_3FB0` | Absent | `w5=10`: **52 rows** (`1000M..4242M`) (`[PROVEN]`) | `...PRORES_RAW[_HQ]...` (`0x1_1DC1_E413+`) (`[PROVEN]`) | `sfw_front_module_prores_raw.c` (`0x1_1EAC_0C10`, `ptr64` at `off 0x0CF0_05D0`) (`[PROVEN]`); explicit `0x1_1D06_3FB0` gate + silicon status `[UNKNOWN]` | **`present-but-gated`** (secondary hard gate in `0x1_1D06_3FB0`; silicon `[UNKNOWN]`) |

---

## 5. Minimal Volatile One-Mode Characterization Test Plan (Plan Only)

> This section is an experiment design. It was not executed here.

### 5.1 Selected Target Mode & Rationale

- **Primary Candidate:** **`0x00A2` — `mov_30p_400mbps_c4k_10bit`** (C4K `4096×2160`, 29.97p, 400 Mbps, H.264 4:2:2 10-bit ALL-I, `f1=6`, master record VA `0x1_0FA4_FDC0`, `off 0x0012_9DC0`) **`[PROVEN]`**.
- **Why `0x00A2` over ProRes C4K (`0x01E6`) for a first characterization test:**
  1. **Zero silicon-boot uncertainty:** Reuses the stock H.264 encoder pipeline already running on S5 II (and 6 parallel `f1=5` 400 Mbps All-I entries `0x0031..0x0043` are already whitelisted in `P000`–`P002`; static only, runtime menu visibility unverified). ProRes (`0x01E6`) requires booting the separate ProRes IP block (`0x0D15_4248` / `0x1_1F52_1970`, silicon state `[UNKNOWN]`) and activating container `fmt==9` (ProRes container gate not yet mapped).
  2. **Stock container (`fmt==6` MOV) & SD card headroom:** 400 Mbps (`50 MB/s`) fits within a single V60/V90 SD card without requiring USB-SSD plumbing.
  3. **Clean two-surface characterization:** Tests the exact interaction between the `P001` whitelist (`0x1_1E75_70E0`) and the NTSC MOV UI menu template/buffer (`0x1_0FA0_0338` / `0x1_0F9F_F098`). *(Secondary alternative if testing UI-template-already-present behavior later: `0x01E6` ProRes C4K 30p 648M, once the container-menu gate for `fmt==9` is statically mapped.)*

### 5.2 Preconditions
1. **Write class:** rung 4 (volatile live-structure test); Rungs 1–3 baseline already green (`make -C s5ii_os audit test hil` PASS, FW 3.7 `0x0374` / `MC8223` `0x0157` verified).
2. **Camera & Media State:** Camera on fresh battery (>70%), disposable V90 (≥90 MB/s sustained write) SD card formatted in-camera, NTSC `59.94 Hz` (`*(u32*)0x1_16D2_DBB4 == 0`), recording format `MOV` (`*(u8*)0x1_1609_1ADA == 6`), HDMI RAW OFF (`*(u8*)0x1_1609_29EC == 0`).
3. **Pre-Test Snapshot (Read-Only):** Capture baseline read-only state via `rigctl` / Lightbulb: `P001` bytes (`0x1_1E75_70E0..0x1_1E75_7230`), live UI menu buffer `0x1_0F9F_F098`, active quality ID, and stock PTP `0x06000013` enumeration.
4. **Volatile:** this test uses DRAM only.

### 5.3 Expected Validator & Menu State Changes (Hypothesis)
- **Before test (stock baseline):** `0x1_1D00_1820(0x00A2)` returns `0` (`0x00A2` absent from `P001`); `0x1_1D00_1B20(0x00A2)` returns `0`; `0x1_0F9F_F098` contains no `0x00A2` entry.
- **Hypothesis under test (volatile DRAM only):**
  1. If `0x00A2` is present in the `P001` scan window (respecting the `0x1FE` byte / 255-`u16` limit and `0xFFFF` sentinel), `0x1_1D00_1820(0x00A2)` and `0x1_1D00_1B20(0x00A2)` are expected to return `1` **`[INFERRED]`**.
  2. Because `0x00A2` is absent from the NTSC MOV source template `0x1_0FA0_0338`, `MenuDispSet.c` (`0x1_1CB4_A120`) will only stamp `vis=4` (`VISIBLE`) for `0x00A2` in the live UI buffer `0x1_0F9F_F098` if an entry for `0x00A2` exists in the template copied into `0x1_0F9F_F098` **`[PROVEN]`** (this cleanly distinguishes validator acceptance from UI template visibility).

### 5.4 Read-Only Verification Protocol
1. **Validator & Buffer Readback:** Read back `0x1_0F9F_F098` (verify `vis == 4` for `0x00A2` and `0xFFFF` sentinel intact) and verify RTOS active quality state matches `0x00A2`.
2. **Short Disposable-SD Recording Check (if menu selection succeeds):** Record a short 3–5 second clip on the disposable V90 SD card and stop cleanly.
3. **Host-Side Stream Validation (Mandatory):** Pull the clip off the SD card and run the host-side `Stream Validator` (`ffprobe` / container & elementary-stream parser) to verify:
   - Actual raster = `4096×2160`, frame rate = `29.97` fps, codec = H.264/AVC, chroma = `4:2:2`, bit depth = `10-bit`, **frame type = All-I (every frame IDR/I, zero P/B frames)**, sustained bitrate ≈ `400 Mbps`, clean container finalization and timestamp continuity.
   - *(An on-screen menu label or accepted setting is never treated as proof of actual bitstream production.)*

### 5.5 Auto-Restore Requirements
- **Session-Owner Auto-Restore:** Every modified volatile DRAM word must be snapshotted before the test and automatically restored byte-for-byte by the session owner on **pass, fail, timeout, or cancel**, followed by an independent readback verification (`verified_restoration == true`) and clean UI menu refresh (`MenuDispSet.c`).
- **Power-Cycle Fallback:** Because all state under test resides exclusively in volatile DRAM (`program` / `app` RAM copies), a cold battery pull guarantees full restoration to stock FW 3.7 state if communication is lost.

### 5.6 Hard Stop Conditions
Abort immediately and trigger auto-restore (or battery pull if unresponsive) if ANY of the following occur:
1. **Anchor / State Mismatch:** Pre-test readback does not match FW 3.7 `P001` / `0x1_0F9F_F098` expected bytes or `sys_freq`/`fmt` preconditions.
2. **RTOS Assertion or Error Log:** Any trigger of `rtos_assert` (`0x1_1D3B_3A20` / `0x1_1D3B_3A40`), `avs_mov_util.c` error, or encoder/AXI fault in camera logs.
3. **Recording / Media Anomaly:** Black/corrupted preview, failure to start or cleanly stop recording within 5 s, SD write-speed drop error, or thermal warning.
4. **Bitstream Mismatch:** Produced clip decodes as Long-GOP or ≤200 Mbps instead of 400 Mbps All-I (classified as `indeterminate` / fallback, not a pass).
5. **Scope:** this test is volatile, so a need for persistent changes ends it.

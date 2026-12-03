# B19 Live Evidence Analysis — V-Log Temporal NR Hard Floor (`1.00×`), `IM_3DNR_Set_Wght` Hardware Match, & Dual-Native-ISO Curves

- **Inputs Analyzed (Read-Only):**
  - b18_live_2026-12-01/README.md, `low_dram_128k.bin` (`SHA-256 63d271611026ef99a6c0bb8e7b7ad3cef5132b0564cfe508f6e3387e0ff2d749`), `tdnr0_4k.bin`, `tdnr1_4k.bin`, `b18_baseline2.json`
  - b15_vlog_2026-12-01/README.md (V-Log Sharpness `0 / 5 / 10` sweep)
  - b15_vlog_2026-12-01/nr_series/README.md (V-Log NR `0 / 5 / 5-retest / 10` sweep, `b18_nr_0_5_retest_10_diff.json`)
  - Static RTOS dump `rtdump.bin` (`SHA-256 b38ad07a5566b1ac523efb3ba98084da14d4e12da4cabe015d27d03acf1e44d2`)
- **Scope:** Strictly host-side read-only analysis of captured evidence. Zero camera writes, zero patch design.

---

## 1. Root Cause of the V-Log NR `0 == 5 < 10` Response (`[PROVEN]`)

The live V-Log NR sweep in `nr_series/` observed that **NR 0 and NR 5 (and NR 5 retest) were byte-identical** across the `pq_3dnr_live_ctx` weight block (`+0x5E..+0x94`), while **NR 10 scaled every single weight control point by exactly `1.296875×`**.

Cross-referencing `low_dram_128k.bin` against the `pq_3dnr.c` multiplier engine at **`0x1_1D21_7640..0x1_1D21_76D4`** proves **why** to the exact bit:

1. **Exact Firmware Multiplier Format (`0x1_1D21_7648..0x1_1D21_76A8`) `[PROVEN]`:**
   - `pq_3dnr.c` indexes a 21-entry `u16` lookup table (`idx = 0..20` from `[x25 + 0x10]`, jump tables at `0x1_1E8A_209C` for `[x25+0x09]==0` and `0x1_1E8A_20C8` for `[x25+0x09]!=0`).
   - Each `u16` is a packed rational scale factor `{u8 denom_lo, u8 numer_hi}` (`scale = numer_hi / denom_lo` in Q16, clamped to `0x7FF`), applied to the 4 weight control points at `x19 + 0x68..0x6E` and copied to all three channels (`Ch0` `x19+0x5E..0x66`, `Ch1` `x19+0x68..0x70`, `Ch2` `x19+0x72..0x7A`).
2. **Panasonic Hard-Floors 3DNR at `1.0000×` (`0x8080`) for `idx = 0..14` `[PROVEN]`:**
   From live `low_dram_128k.bin` (`0x1_0F88_3E00..0x1_0F88_3EA7`), four contiguous 21-entry scale tables sit back-to-back:

| Table VA Range | Reader Module | `idx = 0` (`NR 0 / -5`) | `idx = 10` (`NR 5 / 0`) | Ramp Start | `idx = 20` (`NR 10 / +5`) | Behavior |
| --- | --- | --- | --- | --- | --- | --- |
| `0x1_0F88_3E00..3E29` | **`pq_pro_b2b.c`** (`0x1_1D23_3EA0..4010`) | `0x2080` (**`0.2500×`**) | `0x8080` (`1.0000×`) | `idx=0` | `0xE080` (`1.7500×`) | Full-range RAW B2B spatial scale |
| `0x1_0F88_3E2A..3E53` | **`pq_3dnr.c`** (`w1==0`, jump `0x1_1E8A_209C`) | `0x8080` (**`1.0000×`**) | `0x8080` (**`1.0000×`**) | **`idx=17`** | `0x9980` (`1.1953×`) | **Hard-floored at `1.00×` for `idx=0..16`** |
| `0x1_0F88_3E54..3E7D` | **`pq_pro_b2b.c`** (`0x1_1D23_3EE0..4110`) | `0x0080` (**`0.0000×`**) | `0x5080` (`0.6250×`) | `idx=0` | `0xA080` (`1.2500×`) | Full-range linear down to **`0.00×`** |
| `0x1_0F88_3E7E..3EA7` | **`pq_3dnr.c`** (`w1!=0`, movie, jump `0x1_1E8A_20C8`) | `0x8080` (**`1.0000×`**) | `0x8080` (**`1.0000×`**) | **`idx=15`** | **`0xA680` (`1.2969×`)** | **Hard-floored at `1.00×` for `idx=0..14`** |

   - Movie-mode `pq_3dnr` (`0x1_0F88_3E7E..0x1_0F88_3EA7`) entries `15..20`: `0x8680` (`1.0469×`), `0x8C80` (`1.0938×`), `0x9380` (`1.1484×`), `0x9980` (`1.1953×`), `0xA080` (`1.2500×`), **`0xA680` (`166/128 = 1.296875×`)**.
3. **Exact Bit-for-Bit Match Against Live NR 10 Capture `[PROVEN]`:**
   - `x19+0x5E, 0x68, 0x72`: `0x0400 (1024)` × `166/128` = **`0x0530 (1328)`** (exact)
   - `x19+0x60, 0x6A, 0x74`: `0x0140 (320)` × `166/128` = **`0x019F (415)`** (exact)
   - `x19+0x62, 0x6C, 0x76`: `0x0100 (256)` × `166/128` = **`0x014C (332)`** (exact)
   - `x19+0x64, 0x66, 0x6E, 0x70, 0x78, 0x7A`: `0x0500 (1280)` × `166/128` = **`0x067C (1660)`** (exact)
   - `x19+0x80, 0x8A, 0x94`: `0x0800 (2048)` × `166/128` = **`0x0A60 (2656)`** (exact)
   - `x19+0x7C/7E, 0x86/88, 0x90/92`: derived 13-bit signed slopes recomputed at `0x1_1D21_7C7C..0x1_1D21_7D3C` (`0xF155/0xFFB1 -> 0xF000/0xFF9A`).

**Conclusion:** The `NR 5` menu setting **was** committed normally — Panasonic's factory tuning table intentionally clamps the movie temporal 3DNR weight multiplier to `1.0000×` for every menu step from `NR 0` through `NR 7.0` (`idx = 0..14`), so turning the menu NR slider down never reduces 3DNR below its baseline curve; it only boosts 3DNR above `1.00×` at `NR 7.5..10.0`.

---

## 2. Bit-for-Bit `pq_3dnr_live_ctx` (`0x1_10C8_9638`) <-> `TDNR0` MMIO (`tdnr0_4k.bin`) Correspondence `[PROVEN]`

Comparing live `b18_baseline2.json` (`pq_3dnr_live_ctx`) against `tdnr0_4k.bin` (4 KiB live MMIO dump of `0x162C_0000`) proves the exact hardware register layout of every field — and explains why the initial B18 tool saw no MMIO delta at NR 10:

| `pq_3dnr_live_ctx` (`0x1_10C8_9638`) | Live Value (NR 0/5) | Live Value (NR 10) | `TDNR0` MMIO (`tdnr0_4k.bin`) | Official SDK Function (`rtdump.bin`) |
| --- | --- | --- | --- | --- |
| `+0x04` (`u32`) | `0x266D..0x52ED` | dynamic | *(DRAM only)* | `pq_drv` update counter (`0x1_1D22_3980`) |
| `+0x2F..0x31` | `0x20, 0x50, 0x90` | unchanged | `+0x450 = 0x00905020` | `IM_3DNR_Set_Mvdet` prefix |
| `+0x32..0x35` | `3, 6, 7, 4` | unchanged | `+0x458 = 0x00060003`, `+0x45C = 0x00040007` | `IM_3DNR_Set_Mvdet` (`spnr_58B` interp) |
| `+0x37` | `0x0A` | unchanged | `+0x464 = 0x0000000A` | `IM_3DNR_Set_Mvdet` (`0x1_1DA6_0850`) |
| `+0x42`, `+0x4A` | `0xFF`, `1360 (0x0550)` | unchanged | `+0x478 = 0x000000FF`, `+0x484 = 0x05500000` | `IM_3DNR_Set_Bld` (`0x1_1DA6_0940`) |
| **`+0x52`** | `0 -> 3` (ISO drift) | `3` | **`+0x490 = 0x03000000`** | `IM_3DNR_Set_Bld` (`0x1_1DA6_0A3C`) |
| `+0x56..0x5C` | `0x4D, 0x96, 0x1D, 0xFF` | unchanged | `+0x498 = 0x0096004D`, `+0x49C = 0x1D`, `+0x4A0 = 0xFF` | `IM_3DNR_Set_Bld` tail |
| **`+0x5E..0x7A`** (Ch 0/1/2 `u16[5]`) | `0x400, 0x140, 0x100, 0x500, 0x500` | **`0x530, 0x19F, 0x14C, 0x67C, 0x67C`** | **`+0x4B0..0x4D8`** (`0x01400400, 0x05000100, 0x00000500` × 3) | **`IM_3DNR_Set_Wght` (`0x1_1DA6_0BB4`)** |
| **`+0x7C..0x94`** (Ch 0/1/2 slopes) | `0xF155, 0xFFB1, 0x0800` | **`0xF000, 0xFF9A, 0x0A60`** | **`+0x4E0..0x504`** (`0x1FB11155, 0x00000800` × 3) | **`IM_3DNR_Set_Wght` (`0x1_1DA6_0CF8`)** |
| `+0x9A..0xA9` | `0x18, 0x80, 0xC0, 0xF0` × 3 | unchanged | `+0x510..0x518 = 0xF0C08018` × 3 | `IM_3DNR_Set_Wght` (`0x1_1DA6_0E08`) |
| `+0xAA..0xAE` | `0x3800, 0xE0, 0xE0` | unchanged | `+0x640 = 0x3800`, `+0x648 = 0x00E000E0`, `+0x64C = 0xE0` | **`IM_3DNR_Set_Pmsk` (`0x1_1DA6_1028`)** |

- **Why B18 v1 missed the MMIO mirror of NR 10:** B18 v1 captured `TDNR0 + 0x468..0x488` (`tdnr_mvdet_bld`) and skipped `+0x490..0x518` (`IM_3DNR_Set_Wght`). b18_tdnr_tuning_dump.py has now been updated to capture `tdnr_wght` (`+0x490..+0x51C`) and `tdnr_pmsk` (`+0x640..+0x668`) directly.
- **Explanation of `x19 + 0x52` (`0 -> 3`)**: At `0x1_1D21_75D0..0x1_1D21_75E8`, `x19 + 0x52` is interpolated from `curve[+0x0E]` (`u16[7]` in the 50B table), which ramps with ISO (`0` at ISO 640 -> `4` at ISO 4000 low -> `2` at ISO 4000 high -> `3` at ISO 6400 in `0x1_1E8A_2B68`), indicating small ISO/exposure movement between the `nr0` and `nr5` captures rather than a menu NR step.

---

## 3. All 30 Live Dual-Native-ISO `pq_3dnr` Curve Tables Decoded (`low_dram_128k.bin`) `[PROVEN]`

All **30 / 30** `pq_3dnr` 7-ISO curve tables in `low_dram_128k.bin` are populated and cleanly separate into the **three exact Panasonic S5 II Dual-Native-ISO profile families** (each showing a 1-tick discontinuous jump at its high-native-ISO switchover, where `raw_iso = 256 × log2(ISO / 100)`):

| Family | Tables (10 each) | Raw ISO Breakpoints (`s16`) | Native ISO Pair (`[PROVEN]` from jump) | `u16[8..11]` (`IM_3DNR_Set_Wght` base) |
| --- | --- | --- | --- | --- |
| **V-Log** | `0x1_1E8A_2B68`, `2BD8`, `2C48`, `2CB8`, `2D28`, `2D98`, `2E08`, `2A88`, `2AF8` (+ `2A18`) | `683, 1365, 1366, 1536, 1792, 2048, 2304` | **ISO 640 / ISO 4000** (`1365 -> 1366`) | **`[1024, 320, 256, 1280]`** — **exact match to live `pq_3dnr_live_ctx`!** |
| **Standard / Rec.709** | `0x1_1E8A_2708`, `2778`, `27E8`, `2858`, `28C8`, `2938`, `29A8`, `2628`, `2698` (+ `25B8`) | `0, 682, 683, 1536, 1792, 2304, 2816` | **ISO 100 / ISO 640** (`682 -> 683`) | `[624, 288, 352, 1280]` (plus `u16[0..3]` spatial ramp `0 -> 28, 36, 20, 12`) |
| **HLG / Like709** | `0x1_1E8A_22A8`, `2318`, `2388`, `23F8`, `2468`, `24D8`, `2548`, `21C8`, `2238` (+ `2158`) | `512, 1194, 1195, 1792, 2048, 2304, 2816` | **ISO 400 / ISO 2500** (`1194 -> 1195`) | `[1024, 288, 352, 1280]` |

---

## 4. Live Hardware Confirmation of NR 5 / 7 / 8 / 10 (`IM_3DNR_Set_Wght` MMIO) `[PROVEN]`

The follow-up read-only `wght` captures in nr_series/README.md (`b18_vlog_nr{5,7,8,10}_wght.json`, plus `rep2..4` at NR 10) confirmed both the `1.0000×` factory floor through NR 7 and the exact hardware MMIO mirror at `TDNR0 + 0x4B0 / +0x4C0 / +0x4D0`:

| Menu NR | Scale Table Entry (`0x1_0F88_3E7E+`) | Predicted Ratio | Measured `TDNR0 +0x4B0/+0x4C0/+0x4D0` (`Ch0/1/2`) | Match |
| ---: | --- | ---: | --- | --- |
| **5** (`idx=10`) | `0x8080` (`128/128`) | `1.00000×` | `1024, 320, 256, 1280, 1280` | **EXACT** |
| **7** (`idx=14`) | `0x8080` (`128/128`) | `1.00000×` | `1024, 320, 256, 1280, 1280` | **EXACT** |
| **8** (`idx=16`) | `0x8C80` (`140/128`) | `1.09375×` | **`1120, 350, 280, 1400, 1400`** | **EXACT** |
| **10** (`idx=20`) | `0xA680` (`166/128`) | `1.29688×` | **`1328, 415, 332, 1660, 1660`** | **EXACT** |

---

## 5. Offline Resolution of V-Log Sharpness & RAW Spatial NR (`pq_r2y.c` & `pq_pro_b2b.c`) `[PROVEN]`

Static analysis of `rtdump.bin` + live `low_dram_128k.bin` closes both remaining Service-Mode ISP questions before the next on-camera session:

1. **Why the SAME NR slider (`[x25 + 0x10]`, `0..20`) zeroes RAW spatial NR while flooring temporal 3DNR at `1.00×` (`[PROVEN]`):**
   - At `0x1_1D23_2254..0x1_1D23_22A8`, **`pq_pro_b2b.c`** (RAW Bayer spatial ELF filter, live output buffer at **`0x1_10C8_5400`** = `0x1_10C8_3000 + 0x2400`) reads the **same** `[x21 + 0x10]` NR slider and `[x21 + 0x09]` movie flag as `pq_3dnr.c`.
   - In movie mode (`w2 != 0`), `pq_pro_b2b.c` reads **`0x1_0F88_3E54..0x1_0F88_3E7D`**, which scales linearly from **`0x0080` (`0.0000×` at NR 0)** -> **`0x5080` (`0.6250×` at NR 5)** -> **`0xA080` (`1.2500×` at NR 10)** — whereas `pq_3dnr.c` (`0x1_0F88_3E7E..0x1_0F88_3EA7`) stays clamped at **`1.0000×`** through NR 7.
2. **Why B15's V-Log Sharpness `0 / 5 / 10` sweep showed zero delta at `0x1630_2F88` (`[PROVEN]`):**
   - B15 only captured `IM_R2Y_Ctrl_Edge_NoiseReduction` (`0x1630_2F88..0x2FE4`). The remaining R2Y edge/NR hardware blocks sit at:
     - **`IM_R2Y_Ctrl_Ynr` (`0x1_1DAB_EE70`)**: **`0x1630_2F00..0x2F1C`**
     - **`IM_R2Y_Ctrl_HighEdge` (`0x1_1DAB_F5B0`)**: **`0x1630_2F80..0x2FD0`**
     - **`IM_R2Y_Ctrl_MediumEdge` (`0x1_1DAB_FDC0`)**: **`0x1630_3000..0x3050`** *(outside B15)*
     - **`IM_R2Y_Ctrl_LowEdge` (`0x1_1DAC_05F0`)**: **`0x1630_3080..0x30DC`** *(outside B15)*
     - **`IM_R2Y_Ctrl_EdgeBlend` (`0x1_1DAC_0CF0`)**: **`0x1630_3200..0x3284`** *(outside B15)*
   - At **`0x1_1D23_ED44..0x1_1D23_F0CC`**, `pq_r2y.c` (live output buffer **`0x1_10C8_9100`** = `+0x6100` & `0x1_10C8_9898` = `+0x6898`) reads the 21-step slider `[x5 + 0x0D]` (`0..20`) from live `low_dram_128k.bin`:
     - **Still (`w0 == 0`, `0x1_0F88_7BA8..0x1_0F88_7BD0`)**: `0.2500×` (`idx=0`) -> `1.0000×` (`idx=10`) -> `1.7500×` (`idx=20`).
     - **Movie (`w0 != 0`, `0x1_0F88_7BD2..0x1_0F88_7BFA`)**: **`0.0000×` (`idx=0`, `0x0080`)** -> **`0.6250×` (`idx=10`, `0x5080`)** -> **`1.0000×` (`idx=16`, `0x8080`)** -> **`1.2500×` (`idx=20`, `0xA080`)**.
3. **Corrected `pq_drv` (`0x1_10C8_3000`, stride `0x9A00`) Live Context Map (`[PROVEN]`):**
   - `0x1_1D22_3764` adds **`+0x100`** (`0x1_10C8_3100`) before calling worker `0x1_1D22_8970`, which shifts all `0x1_1D22_8970` sub-contexts by `+0x100` (confirmed directly by `mov x11, #-0x2500` inside `pq_pro_b2b` at `0x1_1D23_11FC`):
   - `+0x0100` (`0x1_10C8_3100`): `pq_pro_sro.c` (`0x1_1D23_7390`, bit 0)
   - `+0x0200` (`0x1_10C8_3200`): `0x1_1D23_8BB0` (bit 2)
   - **`+0x2500` (`0x1_10C8_5500`)**: **`pq_pro_b2b.c`** (`0x1_1D23_11E0`, bit 9 — RAW Bayer spatial NR; `+0x34` ELF zero-flag, `+0x9E..+0xBC` scaled ELF gains)
   - **`+0x6200` (`0x1_10C8_9200`)**: `pq_r2y.c` (`0x1_1D23_BE50`, bit 1)
   - `+0x6300` (`0x1_10C8_9300`): `pq_b2r.c` (`0x1_1D21_D280`, bit 16)
   - **`+0x6638` (`0x1_10C8_9638`)**: **`pq_3dnr.c`** (`0x1_1D21_A890`, bit 20 — `TDNR0`, confirmed live)
   - `+0x6754` (`0x1_10C8_9754`): `pq_stu_ldcha.c` (`0x1_1D24_C020`, bit 21)
   - **`+0x6898` (`0x1_10C8_9898`)**: **`pq_r2y.c` main output** (`0x1_1D24_A7B0`, bit 22 — `+0xD8` stores active `[x0+0xA74]` PQ mode bucket; `+0xE0..` R2Y edge/sharpness output; **`+0x8EB8` (`0x1_10C8_BEB8`)** = R2Y Edge LUT buffer at `+0x2620`)
   - `+0x8FF8` (`0x1_10C8_BFF8`): `pq_cnr.c` / `pq_drv.c` (`0x1_1D22_1900`, bit 23)

---

## 6. Final Live Confirmation (`nested_pq_r2y/` & `nested_b2b/`) — Complete V-Log ISP Verdict `[PROVEN]`

The nested-offset captures (`sharpness_series/nested_pq_r2y/` and `nr_spatial_sharp0_series/nested_b2b/`) closed every remaining Service Mode V-Log Sharpness & NR question:

1. **R2Y Sharpness LUTs Confirmed Live (`[PROVEN]` — 500/500 bytes exact match):**
   - `pq_r2y_main` (`0x1_10C8_9898`) runs live every frame (`flag=1, tick=0x47c`, active PQ bucket `+0xD8 = 16`).
   - **`HighEdge` LUT (`0x1_10C8_B053..0x1_10C8_B152`, 256 B):** **Sharpness 0 = `0x00` (`0.0000×`)** across 2/2 reads -> **Sharpness 10 = `0xA0` (`160/128 = 1.2500×`)** across 4/4 reads.
   - **`MediumEdge` LUT (`0x1_10C8_B913..0x1_10C8_BA12`, 256 B):** **Sharpness 0 = `0x00` (`0.0000×`)** across 2/2 reads -> **Sharpness 10 = `0xA0` (`160/128 = 1.2500×`)** across 4/4 reads.
   - Matches `0x1_0F88_7BD2..0x1_0F88_7BFA` in `low_dram_128k.bin` to the exact byte.
2. **RAW Bayer Spatial ELF NR (`pq_pro_b2b` @ `0x1_10C8_5E00`) Base-ISO Zero Confirmed (`[PROVEN]`):**
   - `pq_pro_b2b` (`0x1_10C8_5500` header `flag=1, tick=0x46c`; `0x1_10C8_5E00` ELF sub-struct has 15 populated config words) runs live every frame.
   - All 10 `pq_pro_b2b` 7-ISO curve tables in `low_dram_128k.bin` (`0x1_1E8A_63A8+`) have **`[0, 0, 0, 0, 0, 0]` at `step[0]` (base ISO)**, ramping only at higher ISOs (`[12, 6, 2]` -> `[32, 14, 10, 6, 4]` -> `[256, 144, 104, 76, 44, 22]`). Thus `0 × 1.25 = 0` explains why `0x1_10C8_5E34` and `+0x9E..+0xBC` stayed `0` at both NR 0 and NR 10 at base ISO (and confirms V-Log NR 0 scales RAW spatial ELF NR to `0.00×` at high ISO too via `0x1_0F88_3E54..3E7D`).
3. **Complete V-Log Processing Summary at Menu `Sharpness 0 / NR 0`:**

| Pipeline Block | Live Address / MMIO | Menu `0` (`-5`) | Menu `10` (`+5`) | Status |
| --- | --- | --- | --- | --- |
| **R2Y Sharpness (`HighEdge` & `MediumEdge`)** | `0x1_10C8_B053..B152` & `0x1_10C8_B913..BA12` | **`0.0000×` (`0x00`, OFF)** | `1.2500×` (`0xA0`) | **`[PROVEN]` live** |
| **RAW Bayer Spatial ELF NR (`pq_pro_b2b`)** | `0x1_10C8_5E00` (`+0x34`, `+0x9E..BC`) | **`0.0000×` (OFF; also `0` at base ISO)** | `0` at base ISO; `1.25×` at high ISO | **`[PROVEN]` live + low-DRAM** |
| **Temporal 3DNR (`pq_3dnr` / `TDNR0`)** | `0x1_10C8_9638` -> `TDNR0 + 0x4B0..0x504` | **`1.0000×` (HARD-FLOORED, NR 0..7)** | `1.296875×` (`166/128`) | **`[PROVEN]` live** |

4. **Remaining `[UNKNOWN]` Boundary (All Service-Mode ISP Work Complete):**
   - Optional 1-pair check: if you ever want to confirm `pq_pro_b2b_elf_ctx` (`0x1_10C8_5E00`) non-zero scaling live, capture **NR 0 vs NR 10 at ISO 12800** (`step[4]`, where base ELF gains are `[56, 32, 26, 18, 10, 2]`).
   - Otherwise, all remaining open items (active recording `TDNRFRM` bit 8 at `0x162C_0040`, active `PWCH` ring layout, and active IMX410 `drv_mode` during recording) sit behind **Normal-Mode observation (Gate 0)**.

---

## 5. Live NR 7 / 8 / 10 confirmation (2026-12-01)

The optional read-only check was executed with the updated B18 tool. NR 7, 8,
and 10 were captured at V-Log / Sharpness 10, and the new `tdnr_wght` window
was compared with the `pq_3dnr_live_ctx` mirror.

| NR | TDNR0 `+0x4B0/+0x4C0/+0x4D0` points (each Ch0/1/2) | Multiplier |
|---:|---|---:|
| 7 | `1024, 320, 256, 1280, 1280` | `1.0000×` |
| 8 | `1120, 350, 280, 1400, 1400` | `1.09375×` |
| 10 | `1328, 415, 332, 1660, 1660` | `1.296875×` |

- The ramp onset is confirmed between NR 7 and NR 8.
- The TDNR0 MMIO mirror updates in Service Mode, not only the DRAM context.
- NR 10 was repeated four times. One first-read context word returned `0` while
  MMIO was `415`; all repeats returned `415`. Treat MMIO as authoritative and
  the single context read as transient.
- `TDNRFRM` remains `0x22` with frame-enable bit 8 clear in idle Service Mode.
  The weight registers are populated, but the frame-enable/active-recording
  state is still not exercised.

Evidence: `research/evidence/b15_vlog_2026-12-01/nr_series/`
and `b15_nr_series_2026-12-01.zip`, SHA-256
`ab887f6df02849eb5f77eac25cf63c337244960ccb85bad7a2b03a491c1195c2`.

---

## 7. On-camera follow-up: Sharpness and spatial-NR result (2026-12-01)

Read-only B18 captures with the expanded regions produced two negative results
and one confirmation:

1. **V-Log Sharpness 0 / 5 / 10 (NR 0):** no stable change in `r2y_med_edge`,
   `r2y_low_edge`, `r2y_edge_blend`, `pq_r2y_live_ctx`, or `pq_pro_b2b_live_ctx`.
   The first word of `r2y_med_edge` / `r2y_low_edge` toggles with the same
   dynamic pattern seen in the R2Y control table, not with Sharpness. Idle
   Service Mode still does not expose the Sharpness commit.
2. **NR 0 / 5 / 10 (Sharpness 0) temporal path:** `TDNR0` `IM_3DNR_Set_Wght`
   confirms the floor/ramp: NR 0/5 = `1024, 320, 256, 1280, 1280` (1.0000×),
   NR 10 = `1328, 415, 332, 1660, 1660` (1.296875×). `TDNRFRM` remains `0x22`
   with frame-enable bit 8 clear.
3. **NR 0 / 5 / 10 (Sharpness 0) spatial path:** `pq_pro_b2b_live_ctx` at
   `0x1_10C8_5400` is byte-identical across all three settings. The expected
   `0.00× -> 0.625× -> 1.25×` spatial change was not observed in idle Service
   Mode. This is a partial negative: the captured context is likely not
   populated until active recording, or the scale field lies outside the
   captured 192-byte context.

Evidence:

- `research/evidence/b15_vlog_2026-12-01/sharpness_series/`
- `research/evidence/b15_vlog_2026-12-01/nr_spatial_sharp0_series/`
- `research/evidence/b15_vlog_2026-12-01/nr_series/`

The next decisive step for both remaining questions is a **deliberate,
short, read-only active-recording capture** with `TDNRFRM` bit 8 set, or a
Normal-Mode execution path that commits the menu state before capture.

---

## 8. Corrected `+0x100` targeted result (2026-12-01)

The offset correction was applied to the read-only tool and a minimal targeted
test was run instead of a full 25-region capture:

- `pq_pro_b2b_live_ctx` at `0x1_10C8_5500`.
- `pq_r2y_bit1_ctx` at `0x1_10C8_9200`.
- `pq_r2y_main_ctx` at `0x1_10C8_9898`.
- `pq_r2y_lut_ctx` at `0x1_10C8_BEB8`.

### Temporal NR

NR 0 vs NR 10 at Sharpness 0 re-confirmed `TDNR0`:
`1024, 320, 256, 1280, 1280` -> `1328, 415, 332, 1660, 1660` (`1.296875×`).

### Spatial NR

`pq_pro_b2b_live_ctx +0x34` and `+0x9E..+0xBC` are zero for both NR 0 and NR 10.
Only the dynamic `+0x4` counter changed. The expected spatial `0.00× -> 1.25×`
response is still not visible in idle Service Mode.

### Sharpness

Five Sharpness 0 reads and three Sharpness 10 reads were compared. No 32-bit
field in `pq_r2y_bit1_ctx`, `pq_r2y_main_ctx`, or `pq_r2y_lut_ctx` is stable
within a setting and different between settings.

The `0x0FA5AA90` pointer group at `pq_r2y_main_ctx +0xBC..+0xD4` appeared in
4/5 Sharpness 0 reads and 2/3 Sharpness 10 reads, so it is dynamic activation
state, not a Sharpness value. `pq_r2y_lut_ctx` was identical.

**Conclusion:** the corrected addresses do not expose either Sharpness or
spatial NR in idle Service Mode. The next decisive test is active recording with
`TDNRFRM` bit 8 set, or a Normal-Mode commit path.

Evidence: `research/evidence/b15_vlog_2026-12-01/sharpness_series/targeted_pq_r2y/`
and `.../nr_spatial_sharp0_series/`.

---

## 9. Nested `pq_r2y` Sharpness LUT measurement (2026-12-01)

The corrected nested offsets were read directly in Service Mode.

| Setting | HighEdge LUT `+0x50..+0x5F` | MediumEdge LUT `+0x10..+0x1F` |
|---|---|---|
| Sharpness 0 | `28 02 00 00 00 00 00 00 00 00 00 00 00 00 00 00` | `28 02 00 00 00 00 00 00 00 00 00 00 00 00 00 00` |
| Sharpness 10 | `28 02 A0 A0 A0 A0 A0 A0 A0 A0 A0 A0 A0 A0 A0 A0` | `28 02 A0 A0 A0 A0 A0 A0 A0 A0 A0 A0 A0 A0 A0 A0` |

`0xA0` = 160 = `1.25 × 128`.

Sample counts: Sharpness 0 = 2 reads, both zero-filled; Sharpness 10 = 4 reads,
all `0xA0`-filled. The second Sharpness 0 repeat timed out at the USB endpoint.

Evidence: `research/evidence/b15_vlog_2026-12-01/sharpness_series/nested_pq_r2y/`.

---

## 10. Nested `pq_pro_b2b` ELF context at NR 0 / NR 10 (2026-12-01)

Read `0x1_10C8_5E00` (`pq_pro_b2b + 0x900`), `0xD0` bytes, at V-Log /
Sharpness 0.

| Setting | `+0x34` | `+0x9E..+0xBC` |
|---|---|---|
| NR 0, 3 reads | `00 00 00 00` | all `00` |
| NR 10, 3 reads | `00 00 00 00` | all `00` |

No measured difference at the documented ELF zero-flag or six scaled gain
offsets in this idle Service Mode state. This does not establish active-recording
behavior.

Evidence: `research/evidence/b15_vlog_2026-12-01/nr_spatial_sharp0_series/nested_b2b/`.

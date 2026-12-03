# B18 Offline Static Analysis — IMX410 Mode Selector, `pq_3dnr.c` Temporal NR Layout, & ProRes RAW Architectural Audit

- **Scope:** Strictly host-side, read-only static analysis against `rtdump.bin` (SHA-256 `b38ad07a5566b1ac523efb3ba98084da14d4e12da4cabe015d27d03acf1e44d2`). Zero camera, USB, PTP, rig, or device writes; no patch or feature-unlock recipes.
- **Verification Script:** rtdump_b18_offline.py
- **Generated Evidence Maps:**
  - imx410_mode_selector_map.json
  - pq_3dnr_layout.json
  - prores_raw_gates.json
- **Day-1 Read-Only Capture & Offline Decoder Tool:** b18_tdnr_tuning_dump.py + host unit tests test_b18_tdnr_tuning_dump.py

---

## 1. IMX410 Sensor Mode Selector Architecture (`drv_mode` 0..95 -> `dispatch_id` 0..24)

### 1.1 Proven Call Chain `[PROVEN]`

Every camera sensor-readout configuration resolves through a two-stage data-table lookup before reaching the IMX410 descriptor table (`0x1_1EAD_94B0`, 24 × `0xC0`-byte records, B17):

1. **Mode-class descriptor lookup (`0x1_1D25_AF70` -> `0x1_1D25_D4E0`):**
   - `0x1_1D25_D4E0` selects one of **17 descriptor headers** from literal pool `0x1_1D25_D700..0x1_1D25_D780` (`{u64 array_va, u32 count}`, 24-byte record stride).
   - `0x1_1D25_AF70` reads `[rec + 0x08]` as the camera internal **`drv_mode` index (`0..95`)**, which `0x1_1D25_B130` stores at `[ctx + 0x1C]`.
2. **`drv_mode` -> IMX410 `dispatch_id` table (`0x1_1D25_C9E0`):**
   - `0x1_1D25_C9E0` (`off 0x0CE8_DED0`) reads `w1 = [x0 + 0x1C]`, loads `x0 = [0x1_1D25_CA00]` = **`0x1_1EAB_4C30`** (`off 0x0E6E_6120`, 96 × `u32`), and returns `u32[w1]` (`0..24`, or `0xFFFF` for unused slots).
   - Companion 96-entry parallel tables at the same index `w1`:
     - **`0x1_1EAB_4DB0`** (`off 0x0E6E_62A0`, literal `[0x1_1D25_CA30]`): 96 × `u32` mode-class/pipeline aux flags.
     - **`0x1_1EAB_8470`** (`off 0x0E6E_9960`, literal `[0x1_1D25_CAC0]`): 96 × `u16` nominal frame rate × 100 (`2398`, `2400`, `2500`, `2997`, `4795`, `4800`, `5000`, `5994`, `10000`, `11988`, `12000`, `23977`, or `0xFFFF` for variable/dynamic).
   - Callers `0x1_1D25_E970` and `0x1_1D25_EB90` pass the returned `dispatch_id` straight to trampoline **`0x1_1D39_F810`** -> **`0x1_1D3A_9F10`** (`0x1_1EAD_A6B0` -> `0x1_1EAD_94B0 + mode*0xC0`).
   - Two secondary wrappers (`0x1_1D26_E0A0`, `0x1_1D26_E200`) map a small 8-entry table at **`0x1_1EAB_8790`** (`[0, 1, 0, 0, 14, 12, 14, 12]`) to `0x1_1D39_F810`.

### 1.2 Active 2×2 Binned 3K Drive Modes vs. Unreferenced IMX410 Modes

Out of 96 slots in `0x1_1EAB_4C30`, **64 slots are populated** (`[PROVEN]`), covering **15 of the 25** IMX410 `dispatch_id`s. Crucially, the firmware **already wires** several 2×2 CFA-preserving 3K modes directly into `0x1_1EAB_4C30` (`[PROVEN]`):

| `drv_mode` slots | `dispatch_id` | IMX410 `mode[]` | Active W×H (12-bit) | Binning | `f50` / `f82` | Nominal FPS (`0x1_1EAB_8470`) | Role / Notes |
| --- | --- | --- | --- | --- | --- | --- | --- |
| `10..13`, `34..37` | `1` | `mode[1]` | `6064×4040` | `(1,1)` | `519 / 4116` | `29.97 / 25 / 23.98 / 24` | `[PROVEN]` 6K Full-Frame 30p baseline |
| `22..29`, `46..49` | `7` | `mode[12]` | **`3032×2012`** | `(2,2)` | `519 / 2068` | **`59.94 / 50 / 47.95 / 48`** | `[PROVEN]` **Full-Field 3K 60p** already wired! |
| `42..45` | `18` | `mode[11]` | `3032×1708` | `(2,2)` | `519 / 1750` | `59.94 / 50 / 47.95 / 48` | `[PROVEN]` 16:9 3K 60p |
| `50..51` | `22` | `mode[16]` | **`3032×1176`** | `(2,2)` | `350 / 1218` | **`119.88 / 100.00`** | `[PROVEN]` **Full-Width 3K 100/120p** already wired! |
| `80` | `19` | `mode[13]` | **`3032×952`** | `(2,2)` | `350 / 994` | `0xFFFF` (VFR/S&Q) | `[PROVEN]` Full-Width 3K 120–180p class |
| `81` | `20` | `mode[14]` | **`3032×1152`** | `(2,2)` | `350 / 1194` | `0xFFFF` (VFR/S&Q) | `[PROVEN]` Full-Width 3K 100–120p class |

**10 IMX410 `dispatch_id`s are NEVER referenced anywhere in `0x1_1EAB_4C30` (`[PROVEN]`):**
- `disp=0` (`mode[0]` `6064×4040` 14-bit stills — referenced via `0x1_1EAB_8790` stills wrapper)
- `disp=2` (`mode[2]` `4160×2160` 12-bit `f50=519`), `disp=3` (`mode[3]` `4160×2160` 12-bit `f50=350`)
- **`disp=8` (`mode[17]` `3032×2012` 12-bit `(2,2)` `f50=350`, `f82=2068`)** — high-speed Full-Field 3K Open Gate (`[INFERRED]` ~88 fps ceiling / ~11.1 ms active readout vs ~16.4 ms for `mode[12]`, using `drv[10]` `519 × 4116 × 29.97 = 64.02M ticks/s` reference clock)
- `disp=9` (`mode[18]` `2020×336` `(3,12)` `f50=350`)
- `disp=10` (`mode[19]` `6064×4040` 12-bit `(1,1)` `f50=350` — `[INFERRED]` ~44 fps ceiling)
- `disp=14` (`mode[23]` `4160×2772` `f50=350` — referenced via `0x1_1EAB_8790`)
- `disp=17` (`mode[8]` `2020×1138` `(3,3)` `f50=350`)
- **`disp=21` (`mode[15]` `3032×1112` 12-bit `(2,2)` `f50=350`, `f82=1154`)** — high-speed Full-Width 3K 120p+ variant
- `disp=24` (`mode[5]` `2020×1342` `(3,3)` `f50=519`, duplicate fallback)

**Concrete Takeaway (`[INFERRED]` / `[UNKNOWN]`):**
- Stock FW 3.7 ALREADY routes 60p and 100/120p drive modes to 2×2 binned 3K (`mode[12]`, `mode[11]`, `mode[16]`, `mode[13]`, `mode[14]`) for live view / FHD / S&Q readout. What remains **`[UNKNOWN]`** offline is which stock menu video modes invoke `drv[22..29]` / `drv[50..51]` vs 4K60 APS-C (`drv[30..33]`, `mode[22]` `4160×2320`) and whether downstream ISP resizers (`B2R`/`R2Y`/`PWCH`) accept `3032×2012` (`mode[17]`) without geometry mismatch when recording.

---

## 2. Complete `pq_3dnr.c` Temporal NR Layout & V-Log Case Mapping

### 2.1 Memory Map & Low-DRAM Tuning Window `[PROVEN]`

| Region | VA Range | File Offset | Status in `rtdump.bin` | Purpose |
| --- | --- | --- | --- | --- |
| Low-DRAM PQ tuning segment | `0x1_0F87_0000..0x1_0F88_FFFF` (128 KiB) | Outside dump (`program` starts at `0x1_0F92_6000`) | **Not in dump** — read live via `op 0x75` | All `pq_*` tuning curves (207 pointer refs across `pq_*`) |
| `pq_3dnr` 7-ISO pointer tables | `0x1_1E8A_22A8..0x1_1E8A_2E08` (30 tables) | `0x0E4D_3798..0x0E4D_42F8` | **Present & verified** | 20 `bld_mvdet_50B` + 10 `spnr_58B` tables (`7 × {u64 iso_ptr, u64 data_ptr}`) |
| Live `pq_drv.c` context | `0x1_10C8_3000` (stride `0x9A00`), slot-0 `pq_3dnr` at **`0x1_10C8_9638`** (`+0x6638`) | Runtime RAM | Idle/zero in Service Mode dump | Active `x19` output struct populated by `pq_3dnr.c` |
| Shared ISP per-pipe record | `0x1_1786_FB38` (stride `0x2D0`) | Runtime RAM | Present | `+0x28` R2Y nested obj, `+0x2D` TDNR alpha flag, `+0x128` `TDNRFRM` bit-8 mask |
| `TDNR0` / `TDNR1` MMIO | `0x162C_0000` / `0x162C_1000` | Hardware MMIO (`op 0x48`) | Not in DRAM dump | `+0x040` TDNRFRM, `+0x468` MVDET, `+0x470..478` BLD thr, `+0x480..488` 5×12b `bld_alphaval`, `+0x6BC..73C` SPNR, `+0x780..784` ALPHA |

### 2.2 Proven 7-ISO Curve Table Layout (`0x1_1E8A_2xxx` -> `0x1_0F87_0000..0x1_0F88_FFFF`) `[PROVEN]`

Every one of the **30** `pq_3dnr` curve tables in literal pool `0x1_1D21_A2C8..0x1_1D21_A4C0` consists of **7 entries** of `{u64 iso_bp_ptr, u64 data_ptr}` where `data_ptr == iso_bp_ptr + 2` (`[PROVEN]` across all 210 entries):
- **20 × BLD/MVDET tables (`stride = 0x32` = 50 bytes/ISO step):** `s16 iso_bp` (`+0x00`) followed by `24 × u16` (`+0x02..+0x31`), interpolated by `0x1_1D24_C6A0` and consumed at `0x1_1D21_7508..0x1_1D21_7618` to populate `x19+0x37`, `0x38`, `0x3A`, `0x42`, `0x52`, `0x68..0x6E`.
- **10 × Companion SPNR tables (`stride = 0x3A` = 58 bytes/ISO step):** `s16 iso_bp` (`+0x00`) followed by `28 × u16` (`+0x02..+0x39`), interpolated by `0x1_1D24_C850` and consumed at `0x1_1D21_74C0..0x1_1D21_74F8` to populate `x19+0x32..0x35`.
- **Scalar BLD headers (`0x1_0F88_0B4E`, `0x0BE4`, `0x0CAC`, `0x0CDE`):** Loaded directly at `0x1_1D21_9F08..0x1_1D21_A144`:
  - `+0x00` (`u16`, low byte) -> `x19+0x36`
  - `+0x02..+0x05` (`4 × u8`) -> **`x19+0x3E..0x41` (`bld_thr[0..3]`)**
  - `+0x06..+0x08` (`3 × u8`) -> **`x19+0x4F..0x51` (`bld_y[0..2]`)**

### 2.3 Exact `bld_alphaval[0..4]` Slope Formula & V-Log Selector Fields `[PROVEN]`

At **`0x1_1D21_77C8..0x1_1D21_7A30`**, `pq_3dnr.c` computes the 12-bit hardware temporal blend slopes `x19+0x44..0x4D` (programmed into `TDNR0 + 0x480..0x488`) directly from `bld_thr[0..3]` and `bld_y[0..2]`:

$$q_i = \left\lfloor \frac{(\Delta x_i \ll 16) + (\Delta y_i \gg 1)}{\Delta y_i} \right\rfloor, \qquad \text{bld\_alphaval}[i] = \frac{\min(\max(q_i, 0), \text{0xFFF000}) + \text{0x800}}{4096}$$

where for segment 0 (`0x1_1D21_77C8`): $\Delta x_0 = \text{bld\_thr}[1] - \text{bld\_thr}[0]$, $\Delta y_0 = \text{bld\_y}[0]$; for segment 1 (`0x1_1D21_7880`): $\Delta x_1 = \text{bld\_thr}[2] - \text{bld\_thr}[1]$, $\Delta y_1 = \text{bld\_y}[1] - \text{bld\_y}[0]$; for segment 2 (`0x1_1D21_7958`): $\Delta x_2 = \text{bld\_thr}[3] - \text{bld\_thr}[2]$, $\Delta y_2 = \text{bld\_y}[2] - \text{bld\_y}[1]$.

**Input context (`x25`) selectors controlling V-Log & NR (`[PROVEN]`):**
- **`[x25 + 0x08]` (`u8` color/gamma profile, `0x1_1D21_73B4..0x1_1D21_73CC`):** When `[x25 + 0x08] ∈ {0x0F, 0x10}`, `pq_3dnr.c` subtracts `0x100` (`-1 EV` / Dual-Native-ISO offset) from signed ISO `[x25 + 0x1FA]` before curve lookup (`[INFERRED]` V-Log / HLG or high-base-ISO log profiles; exact numeric enum value for V-Log is `[UNKNOWN]` until live capture diffs Standard vs V-Log).
- **`[x25 + 0x09]` (`u8` movie/still flag) & `[x25 + 0x10]` (`u8` NR menu index `0..20`, `0x1_1D21_762C..0x1_1D21_9920`):** Selects a `u16` scaling factor from `0x1_0F88_3E3E..0x1_0F88_3E52` (table 0) or `0x1_0F88_3E8C..0x1_0F88_3EA6` (table 1).
- **`[x25 + 0xA74]` (`u32` mode/fps bucket, `0x1_1D3B_9D70`):** Built from FPS thresholds `<= 30`, `<= 60`, `<= 120` (`0x1_1D3B_9E28..0x1_1D3B_9E44`) and capture mode flags; dispatches across cases `0x09..0x11` in `0x1_1D21_73D4..0x1_1D21_8590` (with `[x25 + 0x0A]` selecting the sub-bank).

---

## 3. ProRes RAW Architectural Pipeline Audit (Read-Only)

This audit strictly separates **firmware code presence** from **silicon/microcode execution** and corrects an earlier symbol attribution:

1. **Full ProRes RAW Bayer encode parameter initialization IS present in firmware (`[PROVEN]`):**
   - **`VclVideoEncodeManager::SetInitParamEncode(const VCL_INIT_PARAM&, SAvpiVen_Init_Prores*, bool)`** (`0x1_1F5A_5F90`, assert string at `0x1_1F95_ED10`, referenced at `0x1_1F5A_6144`):
     - `0x1_1F5A_5FD8`: bit-depth switch (`w25 == 1` -> 10-bit `0xA`; `w25 == 2` -> 12-bit RAW branch).
     - `0x1_1F5A_6118`: RAW enable flag check (`ldr w0, [sp, #0x68]; cbz` skips RAW block).
     - `0x1_1F5A_6124`: 4-way Bayer CFA pattern switch (`w24 in {0, 1, 2, 3}` -> `[x28 + 0x38]`).
     - `0x1_1F5A_6178..0x1_1F5A_61C8`: copies 3 × `u16` white-balance factors (`[x28 + 0x58]`) and 4 × `u8` color-matrix metadata bytes (`[x28 + 0x60]`).
     - `0x1_1F5A_61CC..0x1_1F5A_61E0`: sets ProRes RAW codec profile ID `8` at `[x28 + 0x30]`.
2. **MOV muxer FourCC & Apple ProRes RAW QuickTime metadata ARE present (`[PROVEN]`):**
   - FourCC strings at `0x1_1F9E_EDC0..EDD8`: `apcn` (422), `apch` (422 HQ), **`aprn` (ProRes RAW)**, **`aprh` (ProRes RAW HQ)**, mapped cleanly by `0x1_1F76_1990` to enum IDs `1, 2, 3, 4`.
   - QuickTime metadata keys at `0x1_1F9A_4940..0x1_1F9A_53D8`: `com.apple.proresraw.whitebalance.bycct.whitebalancefactors` and `com.apple.proresraw.whitebalance.bycct.colormatrices`.
3. **Correction on `0x1_1F57_9350` & `0x1_1F57_49D0` (`[PROVEN]`):**
   - `0x1_1F57_9350` is **`VclDirectorDecMov::open`** (playback/decode, string `0x1_1F94_20C8`), NOT `Prores::SetInitParamEncode`.
   - Its branch `0x1_1F57_97B0 -> 0x1_1F57_49D0` (`VclDirectorDecMov::openSub`, string `0x1_1F94_18A0`) calls `0x1_1F56_3920` (`mov x0, #0; ret`) and guards against `0x1_1F7E_5820` (`VclChipCommunicatorIf::sendCmdOpen` assert stub). That stub reflects a compiled-out **dual-chip decode communicator**, not the single-chip ProRes RAW encode initializer.
4. **Mode-policy filter `prores_raw_id_filter` (`0x1_1D06_3FB0`, `off 0x0CC9_54A0`) (`[PROVEN]`):**
   - Verified all **12 direct `BL` call sites** (`0x1_1CB5_5D24`, `0x1_1CFE_E7DC/E83C/E8C8/E8F4/EB84`, `0x1_1CFF_F010`, `0x1_1D00_045C/05D4/19AC/420C`, `0x1_1D01_6818`), spanning menu visibility predicates, mode validators, and state flag `[ctx + 0x1751]`.
5. **Unproven Silicon Boundary (`[UNKNOWN]`):**
   - Firmware presence of `SAvpiVen_Init_Prores` RAW fields and `aprn`/`aprh` muxer tables does **not** prove whether the on-chip ProRes hardware block / microcode (`VclProResBootManager` / `proresIf(tsk)`) on S5 II silicon executes Bayer RAW encoding or rejects it in hardware/microcode.

---

## 3.1 First live read result — 2026-12-01

The connected camera was read in Service Mode (`04DA:2370`) with op `0x48`/`0x75`
only. Evidence is in
[`evidence/b18_live_2026-12-01/`](../../../research/evidence/b18_live_2026-12-01/README.md).

- TDNR0: `TDNRFRM=0x22`, frame-enable bit 8 **clear**, `bld_alphaval=[0,0,0,1360,0]`;
  TDNR1: all decoded fields zero.
- The 128 KiB `pq_3dnr` low-DRAM window completed with **0 retries**: 30 curve
  tables and 4 scalar blocks parsed, SHA-256
  `63d271611026ef99a6c0bb8e7b7ad3cef5132b0564cfe508f6e3387e0ff2d749`.
- PWCH is idle in Service Mode: `PWCHTRG=2` but `PWLSIZE=0`, `PWCHPAEN=0`, no
  configured ring addresses.
- Current stored quality is `0x0158`; the camera was **not** in a verified V-Log
  NR test mode. The NR/Sharpness menu sweep still needs manual menu changes.

The first 128 KiB read with 4 KiB unpaced chunks dropped the USB endpoint after
~2 minutes. The B18 tool now defaults to paced 512-byte chunks with 5 ms gaps;
the paced read completed in 150.5 s at 871 B/s with zero retries.

---

## 4. Day-1 Read-Only Live Runbook (When Camera Returns)

Use b18_tdnr_tuning_dump.py (strictly read-only `op 0x75` + `op 0x48`, zero writes) to close the remaining `[UNKNOWN]` V-Log / TDNR items in one session:

1. **Capture the 128 KiB low-DRAM PQ tuning window + live ISP MMIO in Standard & V-Log:**
   ```bash
   python3 s5ii_os/tools/b18_tdnr_tuning_dump.py capture \
     --label std_iso640 --setting-name profile --setting-value standard \
     --include-low-dram --out /tmp/b18_std_iso640.json

   python3 s5ii_os/tools/b18_tdnr_tuning_dump.py capture \
     --label vlog_iso640 --setting-name profile --setting-value vlog \
     --out /tmp/b18_vlog_iso640.json
   ```
2. **Decode all 30 `pq_3dnr` 7-ISO curves & verify the `bld_alphaval` formula offline:**
   ```bash
   python3 s5ii_os/tools/b18_tdnr_tuning_dump.py parse-offline \
     /tmp/b18_std_iso640.json --out /tmp/b18_std_parsed.json
   ```
3. **Diff Standard vs. V-Log (and NR `-5` / `0` / `+5` or ISO 640 vs. 4000):**
   ```bash
   python3 s5ii_os/tools/b18_tdnr_tuning_dump.py diff \
     /tmp/b18_std_iso640.json /tmp/b18_vlog_iso640.json
   ```
   This immediately shows whether Service Mode holds idle zeros vs active registers, identifies the exact `TDNR0` / `LTM` / `CNR` / `R2Y` register deltas between Standard and V-Log, and extracts all 210 `pq_3dnr` ISO breakpoints and temporal blend curves from `0x1_0F87_0000..0x1_0F88_FFFF` for offline analysis.

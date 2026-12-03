# B20 Offline Pre-Flight: `pq_pro_b2b` ISO 12800 Root Cause, Stride 1 3DNR Floor Probe & Stride 2 IMX410 Mode Probe

**Target:** Panasonic DC-S5M2 (`MC8223`, `MODEL_VA 0x1_0F93_601C = 0x0157`, `FW_VA 0x1_0F93_6008 & 0xFFFF = 0x0374`)  
**Static Reference:** `dumps/full_ram_dump_261MB_2026-11-28/rtdump.bin` (SHA-256 `b38ad07a5566b1ac523efb3ba98084da14d4e12da4cabe015d27d03acf1e44d2`)  
**Live Reference:** `evidence/b18_live_2026-12-01/low_dram_128k.bin` (SHA-256 `63d271611026ef99a6c0bb8e7b7ad3cef5132b0564cfe508f6e3387e0ff2d749`), `tdnr0_4k.bin`, `evidence/b15_vlog_2026-12-01/`  
**Status Tags:** Every claim is marked **`[PROVEN]`** (direct disassembly / live hardware capture), **`[INFERRED]`** (derived from proven structures), or **`[UNKNOWN]`** (not yet observed live on hardware).

---

## 1. Root Cause of ISO 12800 `pq_pro_b2b` Live Anomaly (`0x1_10C8_5E00` vs `0x1_10C8_5C68`)

### Live Observation
At Service Mode, V-Log, Sharpness 0, ISO 12800, both NR 0 and NR 10 showed `0x1_10C8_5E00 + 0x34 = 0x00000000` and `+0x9E..+0xBC = all 0`, while `+0x20..+0x2C` changed between reads.

### Proven Root Cause in `pq_pro_b2b.c` (`0x1_1D23_11E0..0x1_1D23_2E88`)
1. **`[PROVEN]` `0x1_10C8_5E00` (`x28 + 0x900`) is NOT the ELF NR sub-struct:**
   - At `0x1_1D23_12A4` (`add x20, x28, #0x900`), `pq_pro_b2b.c` populates the **Bayer gain / dithering PRNG sub-struct** at `0x1_10C8_5E00`.
   - `0x1_1D23_12D0..0x1_1D23_12F4` writes a 128-bit PRNG/LFSR seed (`0x32ade3da, 0x40808f04, 0x446519fc, 0x88b6a5d5` in `rtdump.bin`) into `[x28 + 0x920..0x92C]` (`0x1_10C8_5E20..0x1_10C8_5E2C`) that steps frame-to-frame — explaining why `+0x20..+0x2C` changed between reads.
   - `0x1_1D23_1300` (`str wzr, [x20, #0x34]`) unconditionally zeroes `0x1_10C8_5E34`, and `+0x9E..+0xBC` inside `0x1_10C8_5E00` are never written by ELF NR.
2. **`[PROVEN]` The actual ELF RAW spatial NR sub-struct is at `0x1_10C8_5C68` (`x28 + 0x768`):**
   - At `0x1_1D23_1510` (`add x20, x28, #0x768`), `pq_pro_b2b.c` reassigns `x20 = 0x1_10C8_5500 + 0x768 = 0x1_10C8_5C68` before the `a74` switch (`a74 == 16` -> `0x1_1D23_2E3C` -> movie branch `0x1_1D23_3E58`) and keeps `x20 = 0x1_10C8_5C68` through the entire ELF NR scaling loop (`0x1_1D23_20A4..0x1_1D23_35F0`):
     - `[x20 + 0x34]` (`elf_enable`) = **`0x1_10C8_5C9C`**
     - `[x20 + 0x7C..0x9C]` (`17 × u16` thresholds) = **`0x1_10C8_5CE4..0x1_10C8_5D04`**
     - `[x20 + 0x9E..0xC0]` (`18 × u16` scaled ELF gains) = **`0x1_10C8_5D06..0x1_10C8_5D28`**
     - `[x20 + 0xEC..0x12E]` (`34 × u16` secondary scaled ELF gains) = **`0x1_10C8_5D54..0x1_10C8_5D96`**
3. **`[PROVEN]` V-Log movie ELF 7-ISO table (`0x1_1E8A_69C8`) IS non-zero above ISO 640:**
   - Decoded directly from live `low_dram_128k.bin`:
     - `iso_bp = 683` (ISO 640 base): `[0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 16383, 16383, 0]`
     - `iso_bp = 1365` (ISO 3200): `[20, 10, 6, 0, 0, 0, 0, 12, 6, 0, 0, 0, 16383, 16383, 0]`
     - `iso_bp = 1366` (ISO 4000 dual native): `[12, 6, 2, 0, 0, 0, 0, 8, 4, 0, 0, 0, 16383, 16383, 0]`
     - `iso_bp = 2219..2987` (ISO 12800+): ramps up to **`[320, 160, 100, 72, 40, 20, 0, 168, 112, 88, 44, 16, 16383, 16383, 104]`**.
4. **`[PROVEN]` Bit-12 enable gate:** Entry into `0x1_1D23_14F8` (`x20 = 0x1_10C8_5C68`) is gated by `0x1_1D23_1274: tbnz w0, #0xc, 0x11d2314f8` on `[pq_in_ctx + 0xAB4]`. When bit 12 is clear (as in `rtdump.bin`), `0x1_1D23_1278` zeroes `[x28 + 0x778]` and skips ELF completely. Whether bit 12 is set in live Service Mode at ISO 12800 is **`[UNKNOWN]`** until `0x1_10C8_5C68` is read live (now fixed in both `b18_tdnr_tuning_dump.py` and `b20_tdnr_floor_probe.py status`).

---

## 2. Stride 1 Pre-Flight: V-Log Temporal 3DNR Floor Probe (`0x1_0F88_3E7E`)

### Static Isolation & Safety Proof
1. **`[PROVEN]` Zero cross-module side effects:** Exhaustive scan of all ARM64 code spans `>= 0x1_1C00_0000` in `rtdump.bin` for `ADD #0x12/#0x13 lsl #12` + `0x1e50..0x1eb0` / `0xe50..0xe5b0` and 64-bit literal pointers proves:
   - `0x1_0F88_3E7E..0x1_0F88_3EA7` (`21 × u16`, movie 3DNR scale table) is read **ONLY by `pq_3dnr.c`** (`0x1_1D21_7644` and `0x1_1D21_9854..0x1_1D21_9988`).
   - `0x1_0F88_3E54..0x1_0F88_3E7D` (`21 × u16`, movie B2B ELF scale table) is read **ONLY by `pq_pro_b2b.c`** (`0x1_1D23_226C` and `0x1_1D23_3EBC..0x1_1D23_4110`).
   - Zero other modules in the 261 MB firmware image reference `0x1_0F88_3E7E..0x1_0F88_3EA7`.
2. **`[PROVEN]` Exclusive NR-slider path & polarity:** Diffing live V-Log NR 5 (`0x8080`) vs NR 10 (`0xA680`) proves that ONLY `pq_3dnr_live_ctx` (`+0x5E..+0x7B`) and `TDNR0` `tdnr_wght` (`+0x4B0..+0x504`) changed — `tdnr_spnr`, `tdnr_pmsk`, `tdnr_mvdet_bld`, `tdnr_alpha`, `ltm_*`, `cnr_*`, `b2b_elf`, and `r2y_params` were 100% byte-for-byte identical. Higher `Wght` (`[1024,320,256,1280]` -> `[1328,415,332,1660]`) = stronger temporal 3DNR; therefore lowering `0x1_0F88_3E7E` below `0x8080` (`0x4080` = `0.50×`, `0x2080` = `0.25×`, `0x0080` = `0.00×`) weakens/zeroes the `TDNR0` temporal weight curve.
3. **`[PROVEN]` Division-free safe math:** All presets (`0x4080`, `0x2080`, `0x0080`, `0x8080`) keep `denom_lo == 0x80`, taking the division-free `ubfiz` path (`0x1_1D21_7658..0x1_1D21_7660`), and downstream `TDNR0` slope math has explicit `cmp; b.eq` zero-guards.
4. **`[INFERRED]` Residual ISO-dependent fields:** The 50-byte V-Log `pq_3dnr` curves (`0x1_1E8A_2A18..2E08`) also contain ISO-ramping `mvdet`/`bld` bytes (`+0x20..+0x29`: `[2,8,16,6,3]` at ISO 640 -> `[22,68,112,44,22]` at ISO 12800) that are NOT multiplied by `0x1_0F88_3E7E`. On-camera visual comparison at ISO 640 & ISO 4000 with `0x0080` (`0.00×`) will determine whether zeroing `Wght` fully eliminates temporal smearing or if `Bld`/`SPNR` contribute residual NR.

### Tool & On-Camera Runbook (`tools/b20_tdnr_floor_probe.py`)
Preconditions enforced automatically before any write: `MODEL == 0x0157`, `FW_LOW16 == 0x0374`, `0x1_0F88_3E7E in {0x8080, 0x4080, 0x2080, 0x0080}`, `0x1_0F88_3E80 == 0x8080`, `0x1_0F88_3EA6 == 0xA680`. Target address is hard-locked to `0x1_0F88_3E7E` (2 bytes volatile LPDDR4; reverts on `--restore` or battery pull).

```bash
# 0. Camera in Service Mode, V-Log, Sharpness 0, NR -5 (index 0), ISO 640 (or ISO 12800 to also check pq_pro_b2b 0x1_10C8_5C68!)
python3 s5ii_os/tools/b20_tdnr_floor_probe.py status \
  --out research/evidence/b20_live/stride1_status_stock.json

# 1. Dry-run first (zero writes)
python3 s5ii_os/tools/b20_tdnr_floor_probe.py apply --scale half

# 2. Apply 0.50x (0x4080) to 0x1_0F88_3E7E -> expects TDNR0 Wght = [512, 160, 128, 640, 640]
python3 s5ii_os/tools/b20_tdnr_floor_probe.py apply --scale half --execute \
  --out research/evidence/b20_live/stride1_apply_half.json
# (If TDNR0 Wght did not update immediately, nudge NR -5 -> -4 -> -5 on camera and re-run `status`)

# 3. Apply 0.00x (0x0080) -> expects TDNR0 Wght = [0, 0, 0, 0, 0]
python3 s5ii_os/tools/b20_tdnr_floor_probe.py apply --scale zero --execute \
  --out research/evidence/b20_live/stride1_apply_zero.json

# 4. Warm-switch DRAM retention test:
#    Leave 0x4080 (or 0x0080) written -> exit Service Mode via warm power switch ->
#    record a short V-Log clip if desired -> re-enter Service Mode (without removing battery) -> run read-only check:
python3 s5ii_os/tools/b20_tdnr_floor_probe.py check-retention --expected zero \
  --out research/evidence/b20_live/stride1_retention.json

# 5. Restore stock 0x8080 (1.00x)
python3 s5ii_os/tools/b20_tdnr_floor_probe.py restore --execute \
  --out research/evidence/b20_live/stride1_restore.json
```

---

## 3. Stride 2 Pre-Flight: IMX410 Live Sensor Mode & Readout Probe (`tools/b20_imx410_mode_probe.py`)

### Proven Live `.bss` Sensor Mode Anchors (Validated Against `rtdump.bin`)
Tracing `0x1_1D33_9880..0x1_1D33_9C20` and scanning all RAM pointers into `0x1_1EAD_94B0..0x1_1EAD_A6AF` (`24 × 0xC0` IMX410 hardware mode descriptors) proves four static `.bss` pointers track the live IMX410 mode:
- **`[PROVEN]` `0x1_172B_1220`** (inside `0x1_172B_1140..0x1_172B_123F` live sensor timing struct; also holds `INCK = 96000` at `+0x14`, `HMAX = 3520` at `+0x4C`)
- **`[PROVEN]` `0x1_172B_1498`** and **`0x1_172B_14A0`** (committed & shadow `mode_ptr`, compared on mode transitions at `0x1_1D33_98CC..0x1_1D33_9978`)
- **`[PROVEN]` `0x1_172C_1FD8`** (inside `0x1_172C_1FC0..0x1_172C_200F` crop/geometry struct; `+0x38`/`+0x3C` hold active output `W×H`, e.g. `2000×1336` in `rtdump.bin` where `mode_ptr = 0x1_1EAD_9B70` = `mode[9]` `2020×1342` `3×3` binning)

### Key IMX410 Hardware Modes of Interest (from `imx410_mode_selector_map.json`)
| `mode[i]` | Descriptor VA | Active `W×H` | Bits | Bin (`H×V`) | `f50` / `f82` | Stock `dispatch_id` / Status |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| `mode[1]` | `0x1_1EAD_9570` | `6064×4040` | 12b | `1×1` | `519 / 4116` | `disp=1` ACTIVE (6K30 / Open Gate) |
| `mode[11]` | `0x1_1EAD_9CF0` | `3032×1708` | 12b | `2×2` | `519 / 1750` | `disp=18` ACTIVE (3K 16:9 60p) |
| `mode[12]` | `0x1_1EAD_9DB0` | `3032×2012` | 12b | `2×2` | `519 / 2068` | `disp=7` ACTIVE (3K 3:2 60p) |
| `mode[16]` | `0x1_1EAD_A0B0` | `3032×1176` | 12b | `2×2` | `350 / 1218` | `disp=22` ACTIVE (3K 100/120p) |
| `mode[17]` | `0x1_1EAD_A170` | `3032×2012` | 12b | `2×2` | `350 / 2068` | `disp=8` **UNUSED** (~88.5 fps / ~11.0 ms) |
| `mode[19]` | `0x1_1EAD_A2F0` | `6064×4040` | 12b | `1×1` | `350 / 4116` | `disp=10` **UNUSED** (~44.4 fps / ~22.1 ms) |
| `mode[20]` | `0x1_1EAD_A3B0` | `6064×2360` | 12b | `1×1` | `350 / 2422` | `disp=11` ACTIVE (6K/4K 60p wide) |
| `mode[21]` | `0x1_1EAD_A470` | `4160×2772` | 12b | `1×1` | `519 / 2848` | `disp=12` ACTIVE (APS-C 3:2) |
| `mode[22]` | `0x1_1EAD_A530` | `4160×2320` | 12b | `1×1` | `519 / 2382` | `disp=13` ACTIVE (APS-C 4K60) |
| `mode[23]` | `0x1_1EAD_A5F0` | `4160×2772` | 12b | `1×1` | `350 / 2848` | `disp=14` **UNUSED** (~64.2 fps / ~15.2 ms) |

### Read-Only On-Camera Runbook (`tools/b20_imx410_mode_probe.py`)
100% strictly read-only (`op 0x75` + `op 0x48` only; zero writes):

```bash
# Switch camera menu to each stock movie mode (in Creative Video / V-Log), then capture:
python3 s5ii_os/tools/b20_imx410_mode_probe.py capture --mode-name stock_6k30 \
  --out research/evidence/b20_live/mode_6k30.json
python3 s5ii_os/tools/b20_imx410_mode_probe.py capture --mode-name stock_4k60_apsc \
  --out research/evidence/b20_live/mode_4k60_apsc.json
python3 s5ii_os/tools/b20_imx410_mode_probe.py capture --mode-name stock_fhd60_ff \
  --out research/evidence/b20_live/mode_fhd60_ff.json
python3 s5ii_os/tools/b20_imx410_mode_probe.py capture --mode-name stock_fhd120 \
  --out research/evidence/b20_live/mode_fhd120.json

# Diff all captured modes offline:
python3 s5ii_os/tools/b20_imx410_mode_probe.py diff \
  research/evidence/b20_live/mode_6k30.json \
  research/evidence/b20_live/mode_4k60_apsc.json \
  research/evidence/b20_live/mode_fhd60_ff.json \
  research/evidence/b20_live/mode_fhd120.json \
  --out research/evidence/b20_live/mode_diff.json
```

---

## 5. Live results (2026-12-01, Service Mode `04DA:2370`, V-Log, FW 3.7)

### 5.1 `pq_pro_b2b` ELF at the corrected sub-struct

Read `0x1_10C8_5C68` (`pq_pro_b2b + 0x768`), `0x140` bytes.

| Field | NR 10 | NR 0 |
|---|---|---|
| `+0x34` `elf_enable` | `0x00000003` | `0x00000000` |
| `+0x7C..+0x9C` thresholds | `47,47,38,22,16,13,11,9,8,7,7,6,6,5,5,5,4` | identical |
| `+0x9E..+0xC0` scaled | `10,5,3,1,1,0, 10,5,3,1,1,0, 13,6,4,1,1,0` | all `0` |
| `+0xEC..+0x12E` non-zero words | 9 | 9 |

The earlier `0x1_10C8_5E00` (`+0x900`) reads were the Bayer gain/PRNG sub-struct,
not the ELF NR block.

### 5.2 TDNR movie floor write (volatile, `0x1_0F88_3E7E`)

| Write | Readback | `TDNR0 + 0x4B0..` ch0 |
|---|---|---|
| stock `0x8080` | verified | `1024, 320, 256, 1280, 1280` |
| `0x4080` | verified | `512, 160, 128, 640, 640` |
| `0x0080` | verified | `0, 0, 0, 0, 0` |

Retention: after power OFF/ON into Normal Mode and back to Service Mode, the
word read `0x8080` both with and without a recording session in between.
The reload occurs on the mode transition.

### 5.3 Stock video modes (DRAM-only snapshots)

| Mode | IMX410 `mode[]` | Active W×H | Bin | Crop out | PQ bucket |
|---|---:|---|---|---|---:|
| 6K 30p | 1 | 6064×4040 | 1,1 | 5952×3968 | 16 |
| 4K 60p APS-C | 22 | 4160×2320 | 1,1 | 3984×2240 | 10 |
| FHD 60p FF | 11 | 3032×1708 | 2,2 | 3000×1684 | 12 |
| FHD 120p, idle before any record | 22 | 4160×2320 | 1,1 | 3984×2240 | 10 |
| FHD 120p, after one recording | 7 | 2020×1156 | 3,3 | 2000×1124 | 13 |

FHD 120p did not change the sensor mode pointer at idle; the mode-7 pointer
appeared only after a recording had been made, and persisted after it stopped.

### 5.4 Reads during recording

With a recording running, the first `op 0x75` DRAM read timed out, and a plain
identity read also timed out. The endpoint did not recover after recording
stopped; a USB replug was required. No during-recording snapshot was captured.

Evidence: `research/evidence/b20_live/`.

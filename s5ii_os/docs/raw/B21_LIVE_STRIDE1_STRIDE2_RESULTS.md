# B21 Live Hardware Results: Stride 1 (V-Log 3DNR Floor Broken to `0.00×` + `pq_pro_b2b` ELF Proven) & Stride 2 (IMX410 Sensor Readout Survey)

**Camera:** Panasonic DC-S5M2 (`MC8223`, `MODEL = 0x0157`, `FW_LOW16 = 0x0374`)  
**Evidence Directory:** `research/evidence/b20_live/` (`SHA256SUMS.txt` verified)  
**Status Tags:** Every claim is marked **`[PROVEN]`** (direct live silicon readback / disassembly), **`[INFERRED]`** (derived from proven captures), or **`[UNKNOWN]`**.

---

## 1. Stride 1 Results: V-Log Temporal 3DNR Floor (`0x1_0F88_3E7E`) & `pq_pro_b2b` ELF (`0x1_10C8_5C68`)

### A. Live `TDNR0` Temporal Weight Floor Broken to `0.50×` and `0.00×` — **`[PROVEN]`**

Using single 2-byte volatile `op 0x76` writes to `0x1_0F88_3E7E` (`pq_3dnr.c` movie NR 0 scale slot) with camera in Service Mode, V-Log, Sharpness 0, NR `-5` (`idx = 0`):

| Capture File | `0x1_0F88_3E7E` | `pq_3dnr` Tick | `pq_3dnr_live_ctx` Ch0..2 `Wght` | `TDNR0` MMIO `+0x4B0..+0x4D8` `Wght` | `TDNR0` Slopes `+0x4E0/+0x4E4` | `ctx == mmio` |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| `stride1_status_stock.json` (NR 10) | `0x8080` (idx 20 = `0xA680`) | `0x3c3` | `[1328, 415, 332, 1660, 1660]` | `[1328, 415, 332, 1660, 1660]` | `0x1f9a1000`, `0x00000a60` | **TRUE** |
| `stride1_status_nr0_sharp0.json` (NR 0 stock) | `0x8080` (`1.00×`) | `0x973` | `[1024, 320, 256, 1280, 1280]` | `[1024, 320, 256, 1280, 1280]` | `0x1fb11155`, `0x00000800` | **TRUE** |
| `stride1_apply_half.json` (`--scale half`) | **`0x4080` (`0.50×`)** | `0xaf3 -> 0xb13` | **`[512, 160, 128, 640, 640]`** | **`[512, 160, 128, 640, 640]`** | `0x1fd918ab`, `0x00000400` | **TRUE** |
| `stride1_apply_zero.json` (`--scale zero`) | **`0x0080` (`0.00×`)** | `0xb73 -> 0xb8b` | **`[0, 0, 0, 0, 0]`** | **`[0, 0, 0, 0, 0]`** | **`0x00000000`, `0x00000000`** | **TRUE** |

- **`[PROVEN]` Instant live propagation:** Both `0x4080` (`0.50×`) and `0x0080` (`0.00×`) propagated from volatile DRAM `0x1_0F88_3E7E` -> `pq_3dnr.c` -> `pq_3dnr_live_ctx` (`0x1_10C8_9638`) -> `TDNR0` hardware MMIO (`0x162C_04B0..0x162C_0508`) within 250 ms without requiring a menu nudge, with zero crashes or asserts, and exact integer match to offline predictions.
- **`[PROVEN]` `stride1_apply_zero_roundtrip.json` explanation:** In that capture, `write_verified_in_dram = True` (`0x1_0F88_3E7E` changed `0x8080 -> 0x0080`), while `TDNR0` stayed `[1024, 320, 256, 1280, 1280]` because `pq_pro_b2b_elf_5c68` simultaneously showed `elf_enable = 0x3` and `scaled_9e = [5, 3, 1, 1, 1, 0]` (half of NR 10's `[10, 5, 3, 1, 1, 0]`) — proving the active NR menu slot after the reboot was **NR 5 (`idx = 10`, reading `0x1_0F88_3E92`)**, not NR 0 (`0x1_0F88_3E7E`).

### B. Corrected `pq_pro_b2b` RAW Spatial ELF Sub-Struct (`0x1_10C8_5C68`) Confirmed Live — **`[PROVEN]`**

| Capture | NR Setting | `0x1_10C8_5C9C` (`+0x34` `elf_enable`) | `0x1_10C8_5CE4` (`+0x7C..+0x9C` thresh) | `0x1_10C8_5D06` (`+0x9E..+0xC0` scaled) | Non-Zero `+0xEC..+0x12E` |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `stride1_status_stock.json` | NR 10 | **`0x00000003`** | `[47,47,38,22,16,13,11,9,8,7,7,6,6,5,5,5,4]` | **`[10,5,3,1,1,0, 10,5,3,1,1,0, 13,6,4,1,1,0]`** | **18** |
| `stride1_apply_zero_roundtrip.json` | NR 5 | **`0x00000003`** | `[47,47,38,22,16,13,11,9,8,7,7,6,6,5,5,5,4]` | **`[5,3,1,1,1,0, 5,3,1,1,1,0, 6,3,2,1,1,0]`** | **18** |
| `stride1_status_nr0_sharp0.json` | NR 0 | **`0x00000000`** | `[47,47,38,22,16,13,11,9,8,7,7,6,6,5,5,5,4]` | **`[0,0,0,0,0,0, 0,0,0,0,0,0, 0,0,0,0,0,0]`** | **9** |

- **`[PROVEN]`** Stock V-Log `NR 0` already zeroes `pq_pro_b2b` RAW spatial ELF NR (`0x1_10C8_5C9C = 0`, `scaled_9e_c0 = all 0`), and stock `Sharpness 0` already zeroes `pq_r2y` HighEdge/MediumEdge LUTs (`B19`). **`pq_3dnr` (`0x1_0F88_3E7E`) was the sole remaining forced-on V-Log NR floor, and is now proven zeroable live.**

### C. Warm Power-Switch Retention Test — **`[PROVEN]` Reloaded on Boot**

- Both `stride1_retention.json` (with recording) and `stride1_retention_norecord.json` (without recording) returned **`RELOADED_TO_STOCK_0x8080`** across a power-switch cycle out of and back into Service Mode.
- **`[PROVEN]` Architectural implication:** Power-cycling the switch performs a full RTOS reload of the `0x1_0F87_0000..0x1_0F88_FFFF` PQ tuning segment from non-volatile storage. Therefore, volatile RAM ISP tuning (such as `0x1_0F88_3E7E = 0x0080`) applies **within the active Service Mode session** (recording clips directly while staying booted in Service Mode, or via an in-session Lightbulb OS `op 0x66` module) rather than surviving a power-switch reboot.

---

## 2. Stride 2 Results: Live IMX410 Sensor Mode & Readout Map — **`[PROVEN]`**

Four stock movie modes were captured live via `b20_imx410_mode_probe.py` (`op 0x75` read-only):

| Capture File | Camera Mode | Live IMX410 `mode[i]` | Sensor Active `W×H` | Bin (`H×V`) | `f50 / f82` | `HMAX` (`+0x4C`) | Crop Output `W×H` (`0x1_172C_1FF8`) | `a74` PQ Bucket |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| `mode_6k30.json` | 6K 30p Open Gate | **`mode[1]`** (`0x1_1EAD_9570`, `disp=1`) | `6064×4040` 12b | `1×1` | `519 / 4116` | `5200` | **`5952×3968`** | **`16`** |
| `mode_4k60_apsc.json` | 4K 60p APS-C | **`mode[22]`** (`0x1_1EAD_A530`, `disp=13`) | `4160×2320` 12b | `1×1` | `519 / 2382` | `2600` | **`3984×2240`** | **`10`** |
| `mode_fhd60_ff.json` | FHD 60p Full Frame | **`mode[11]`** (`0x1_1EAD_9CF0`, `disp=18`) | **`3032×1708`** 12b | **`2×2`** | `519 / 1750` | `2600` | **`3000×1684`** | **`12`** |
| `mode_fhd120.json` | FHD 120p (pre-rec standby) | `mode[22]` (`0x1_1EAD_A530`, `disp=13`) | `4160×2320` 12b | `1×1` | `519 / 2382` | `2600` | `3984×2240` | `10` |
| `mode_fhd120_after_record.json` | FHD 120p (engaged after REC) | **`mode[7]`** (`0x1_1EAD_99F0`, `disp=16`) | **`2020×1156`** 12b | **`3×3`** | **`350 / 1192`** | **`1760`** | **`2000×1124`** | **`13`** |

### Key Architectural Takeaways from Stride 2
1. **`[PROVEN]` Three live `.bss` pointers track the active movie sensor mode:** `0x1_172B_1220`, `0x1_172B_1498`, and `0x1_172C_1FD8` all switched in lockstep (`mode[1] -> mode[22] -> mode[11] -> mode[7]`), while `0x1_172B_14A0` remained on standby `mode[9]` (`0x1_1EAD_9B70`, `2020×1342` `3×3`).
2. **`[PROVEN]` Full-frame 3K `2×2` binned 60p already runs on stock S5 II:** Stock FHD 60p Full-Frame runs `mode[11]` (`3032×1708` `2×2` binned -> `3000×1684` ISP input, `a74 = 12`).
3. **`[PROVEN]` FHD 120p FF vs APS-C sensor modes decoded in `0x1_1EAB_5E90`:**
   - Full-Frame FHD 120p (`key = 0x004`, `drv = 54`) selects **`mode[7]` (`2020×1156`, `3×3` binned, `f50 = 350`)** — confirmed live in `mode_fhd120_after_record.json`!
   - APS-C FHD 120p (`key = 0x104`, `drv = 50`) in `0x1_1EAB_5E90` selects **`mode[16]` (`3032×1176`, `2×2` binned, `f50 = 350`)** — not yet captured live (`[UNKNOWN]` whether its `crop_bss` outputs `3000×1156` or crops to `~2000×1124`).
4. **`[PROVEN]` USB Service Mode behavior during active recording:** `active_fhd120_recording.json` timed out (`USBTimeoutError`) during active 120p recording, whereas post-record idle Service Mode (`mode_fhd120_after_record.json`) recovered cleanly and retained the last-engaged recording sensor mode (`mode[7]`) in `.bss`.

---

## 3. In-Session Service-Mode REC Persistence (2026-12-01)

Camera: 6K 30p, V-Log, Sharpness 0, NR 0, Service Mode. No power cycle between clips.

| Step | `0x1_0F88_3E7E` | `pq_3dnr` Tick | `TDNR0 + 0x4B0..` ch0 | `TDNRFRM` | `pq_pro_b2b +0x34` |
|---|---|---|---|---|---|
| After Clip A (stock) | `0x8080` | `0x02bf` | `1024, 320, 256, 1280, 1280` | `0x22` | `0x0` |
| Apply `0x0080` (`0.00×`) | `0x0080` | `0x0643 -> 0x065b` | `0, 0, 0, 0, 0` | `0x22` | `0x0` |
| After Clip B (`0.00×`) | `0x0080` | `0x134b` | `0, 0, 0, 0, 0` | `0x22` | `0x0` |
| After ISO 12800 REC (`0.00×`) | `0x0080` | `0x1a33` | `0, 0, 0, 0, 0` | `0x22` | `0x0` |
| Restore `0x8080` (`final_status_stock`) | `0x8080` | `0x1c17 -> 0x1ea7` | `1024, 320, 256, 1280, 1280` | `0x22` | `0x0` |

- **`[PROVEN]`** Both the volatile RAM scale word (`0x1_0F88_3E7E = 0x0080`) and the zeroed `TDNR0` hardware weights (`[0, 0, 0, 0, 0]`, slopes `0, 0`) survived full recording start/stop AND ISO switches up to ISO 12800 while staying in Service Mode, and restored cleanly to stock `0x8080` (`[1024, 320, 256, 1280, 1280]`). Values during active recording itself were not polled because `op 0x75` times out while a recording is running.

Evidence: `insession_clipA_stock_status.json`, `insession_apply_zero_before_clipB.json`, `insession_clipB_zero_status.json`, `insession_iso12800_zero_status.json`, `insession_restore_stock.json`, `final_status_stock.json` in `research/evidence/b20_live/`.

### B. Empirical Clip Measurements — `WGHT` Sign Inversion & Controlled 3-Way Proof **`[PROVEN]`**

Direct pixel and frame-to-frame temporal MAD measurements on recorded clips prove the exact hardware sign of `TDNR0 WGHT` (`0x1_0F88_3E7E`):

1. **Initial ISO 6400 / 12800 spatial std & edge gradient:**

| Clip | `0x1_0F88_3E7E` (`TDNR0 WGHT`) | Flat-Wall Patch Std | Text-Edge Gradient | Visual Effect |
| :--- | :--- | :--- | :--- | :--- |
| ISO 6400 stock | `0x8080` (`[1024, 320, 256, 1280, 1280]`) | `2.34` | `1.42` | Baseline |
| ISO 6400 `zero` | `0x0080` (`[0, 0, 0, 0, 0]`) | **`1.25`** (`-47%`) | **`1.22`** (`-14%`) | **Smoother / softer text** |
| ISO 12800 stock | `0x8080` (`[1024, 320, 256, 1280, 1280]`) | `2.69` | `1.64` | Baseline |
| ISO 12800 `zero` | `0x0080` (`[0, 0, 0, 0, 0]`) | **`1.33`** (`-51%`) | **`1.30`** (`-21%`) | **Visibly softer text** |

2. **Controlled 3-way temporal MAD (`t = 2.0 s` vs `t = 2.033 s`, flat wall, `evidence/b21_clip_compare/controlled/`):**

| State | `0x1_0F88_3E7E` | `TDNR0 WGHT` | Adjacent-Frame MAD | vs Stock | Visual Result (`compare3_*.png`) |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `stock` | `0x8080` | `[1024, 320, 256, 1280, 1280]` | `3.018` | — | Fine grain, crisp book text |
| `max` | **`0xFF10`** | **`[2047, 2047, 2047, 2047, 2047]`** | **`3.198`** | **`+6%`** | **Slightly crisper/denser grain (less temporal blending)** |
| `zero` | `0x0080` | `[0, 0, 0, 0, 0]` | **`0.221`** | **`-93%`** | **Heavily smoothed / near-frozen temporal IIR** |

- **`[PROVEN]` Hardware explanation (confirmed against `rtdump.bin` + `low_dram_128k.bin` + controlled clips):**
  1. `TDNR0` `BLDOF` (`+0x470..+0x478`) = `[0, 0, 0, 0, 255]`, `BLDSL` (`+0x480..+0x488`) = `[0, 0, 0, 1360, 0]`, `BLDBD` (`+0x490`) = `[0, 0, 0, 3]` -> **`0` = maximum temporal blending (previous frame), `255` = 100% incoming frame (bypass)**.
  2. In Panasonic's own `Table 0` ISO curve (`0x1_1E8A_2B68`, `low_dram_128k_parsed.json`), as ISO increases (`step 4 -> 5 -> 6`), Panasonic **lowers** `WGHT[0..1]` (`[1024, 320] -> [896, 312] -> [768, 304]`) while raising `BLDBD[3]` (`0 -> 4 -> 2 -> 3 -> 4 -> 5 -> 7`).
  3. Zeroing `WGHT` (`0x0080`) collapses the incoming-frame / motion-difference weight to `0` (`BLD(0) = 0`), forcing **maximum temporal smoothing** (`-93%` frame-to-frame MAD). Pushing `WGHT` up to hardware max `2047` (`0xFF10`) increases frame-to-frame temporal independence by **`+6%`** over stock `0x8080`, demonstrating that stock V-Log `NR -5` already runs near the upper edge of `WGHT` (and `0xFF10` pushes it all the way to the `0x7FF` ceiling).
- **Optional remaining verification (`[UNKNOWN]` whether `max 0xFF10` has any tiny residual blending left):**
  1. **Hardware fixed-alpha override (`TDNR_ALPHASEL` `0x162C_0780` = `1`, `TDNR_ALPHAVAL` `0x162C_0784` = `0x00FFFFFF`):** `IM_3DNR_Set_Alpha` (`0x1_1DA6_1528`, called by `ce_imgpipe_tdnr` `0x1_1D4D_D160`, never overwritten by `pq_3dnr.c`). Comparing its adjacent-frame MAD against `max 0xFF10` (`3.198`) would immediately prove whether `3.198` is already 100% temporal bypass or if a small residual blend remains below `BLDBD[3] = 3`.
  2. **Scalar `BLDOF[0..3]` override (`0x1_0F88_0B4E`, `0x1_0F88_0BE4`, `0x1_0F88_0CAC`, `0x1_0F88_0CDE`):** setting `BLDOF = [255, 255, 255, 255, 255]` forces `BLD(diff) = 255` for all differences `diff >= 0`.

---

## 4. Lightbulb OS v0.5 Upgrade Summary (`build/BULB.TXT`)

All offline upgrades below have been compiled into `s5ii_os/build/BULB.TXT` (`427,920 B`, 0 FP/NEON, 0 LSE atomics) and verified across layout audit, host release tests (`failures=0`), and all 13 HIL gates (`failures=0`):

1. **Solid Opaque Black Background Fix — `[PROVEN]` root cause from `0x1_1E8A_0640` / live `0x1_16DF_9848` CLUT8:**
   - Previous indices `LCOL_BLACK = 0xF4`, `LCOL_PANEL = 0xD7`, `LCOL_DKGRAY = 0x2D`, `LCOL_NAVY = 0x67` all had hardware CLUT8 alpha `0x00` (100% transparent), causing live-view bleed.
   - Replaced with hardware-verified `A = 0xFF` (live `A = 64`) opaque indices: `LCOL_BLACK = 0x01` `(1,1,1)`, `LCOL_PANEL = 0x0E` `(26,26,26)`, `LCOL_DKGRAY = 0x16` `(49,49,49)`, `LCOL_MIDGRAY = 0x19` `(67,67,67)`, `LCOL_WHITE = 0x02` `(255,255,255)`, `LCOL_NAVY = 0x10` `(6,47,64)`, `LCOL_DARKGREEN = 0x80` `(40,70,40)`, plus 3 verified translucent tints (`0xFC` 70%, `0xE6` 50%, `0x8F` 35%) for optional HUD transparency.
2. **Histogram / Stock UI Overdraw Fix (`kernel/kern_broker.c`, `kernel/kern_disp.c`):**
   - `osal_do_hide_gr1()` / `osal_do_restore_gr1()` now hide and restore **`GR1 | GR2` (`0x30`) on BOTH `pipe 0` AND `pipe 1`** (`PIPE1_GR1` 32-bit ARGB8888 plane), and `kern_broker_disp_keep_gr1_hidden()` re-asserts hiding if stock firmware re-enables GR1/GR2 while Lightbulb OS is visible.
   - `kern_disp_anti_clear_tick()` now verifies 6 sentinel coordinates (`(0,0)`, `(719,0)`, `(0,240)`, `(719,240)`, `(0,479)`, `(719,479)`) against their exact expected pixel values (instead of only 2 corners `== 0xFA`), catching both ~2 Hz clears and mid-screen histogram/overlay overdraw.
3. **Reliable Customizable OS Toggle (`kernel/kern_input.c`, `kernel/kern_main.c`):**
   - Default **`PLAY HOLD (0.6s)`** (configurable among 6 options: `PLAY HOLD (0.6s)`, `DISP+Q CHORD`, `Q HOLD (0.6s)`, `DISP HOLD (0.6s)`, `AF-ON+DISP CHORD`, `PLAY TAP`).
   - Toggling to **Hidden (Camera Passthrough Mode)** restores `GR1 | GR2`, clears Port-2 to `LCOL_TRANSP (0xFA)`, disables button suppression (`g_suppress_ui = 0`) so stock camera controls and recording work natively, and keeps polling the toggle hotkey every 25 ms to pop Lightbulb OS cleanly back into view.
4. **Full Customization + Live V-Log 3DNR Floor + IMX410 Telemetry (`modules/mod_settings.c`, `shell/home_ui.c`):**
   - Scrollable 18-row Settings menu with **6 opaque themes** (`MIDNIGHT`, `HIGH CONTRAST`, `AMBER NIGHT`, `MATRIX GREEN`, `SLATE MONO`, `CRIMSON DARK`), **5 background opacity modes** (`SOLID BLACK`, `DARK TINT 70%`, `SEMI-TRANS 50%`, `LIGHT TINT 35%`, `CLEAR OVERLAY`), **7 accent overrides**, **Home ISP bar toggle**, **V-Log 3DNR `WGHT` presets** (`STOCK 1.00x`, `WGHT 2.0x`, `WGHT 4.0x`, `WGHT MAX 2047`, `SMOOTH 0.50x`, `MAX SMOOTH 0.00x`, `NR 0 ONLY` vs `ALL FLOOR 0..14`, auto-restore on exit toggle), live read-only **IMX410 sensor mode & `TDNR0 Wght0` / `B2B_ELF`** readout, and persistent SD card config (`\DATA\BULBCFG.TXT`, auto-loaded on boot).
5. **Deploy to Camera:** Copy `s5ii_os/build/BULB.TXT` -> SD card `\BULB.TXT` and launch via `python3 s5ii_os/tools/rig.py boot --execute`.

---

## 4. Controlled Three-Way Clip Test (2026-12-01, 5888x3312, ISO 12800)

Same session, same framing, same light, manual exposure, V-Log, Sharpness 0,
NR 0. Three states applied over USB between recordings:

| Clip | State | `0x1_0F88_3E7E` | `TDNR0` ch0 | File |
|---|---|---|---|---|
| S | stock | `0x8080` | `1024, 320, 256, 1280, 1280` | `PS528875.MOV` |
| M | max | `0xFF10` | `2047, 2047, 2047, 2047, 2047` | `PS528876.MOV` |
| Z | zero | `0x0080` | `0, 0, 0, 0, 0` | `PS528877.MOV` |

Frame at t=2.0 s, flat-wall patch (800x600 crop at 500,250; 200x150 inner patch),
plus frame-to-frame difference between t=2.0 and t=2.033 s:

| Clip | patch mean | frame MAD | patch std |
|---|---:|---:|---:|
| stock | 73.89 | 3.018 | 7.489 |
| max | 74.53 | 3.198 | 7.510 |
| zero | 74.85 | 0.221 | 6.953 |

`frame MAD` falls by 93% at `0x0080` and rises by 6% at `0xFF10` relative to
stock. The rendered zooms show the same: zero is visibly smoother, max is only
marginally grainier than stock.

Screenshots: `research/evidence/b21_clip_compare/controlled/`
(`compare3_full.jpg`, `compare3_tl_zoom.png`, `compare3_br_zoom.png`).

---

## 5. All-Seven-Patch Clip vs Stock (2026-12-01, 5888x3312, ISO 12800)

Lightbulb OS "all 7 patches" = WGHT + TDNR alpha + R2Y YNR + R2Y edge + R2Y
edgeNR/CNR + CNR OTF_C + B2R HPF. Clips recorded back-to-back, same framing
(about 40 px horizontal drift between them), V-Log, Sharpness 0, NR 0.

| Clip | State | Duration | File |
|---|---|---|---|
| P | all 7 patches | 9.0 s | `PS528887.MOV` |
| S | stock | 14.0 s | `PS528888.MOV` |

Frame at t=2.0 s, wall patch and book-text crop:

| Clip | patch mean | frame MAD | patch std | BR gradient |
|---|---:|---:|---:|---:|
| 7 patches | 63.84 | 3.443 | 3.809 | 1.439 |
| stock | 64.41 | 3.270 | 3.670 | 1.394 |

Disabling all seven blocks raises frame-to-frame noise by 5.3%, patch std by
3.8%, and text-edge gradient by 3.2% relative to stock on this scene.

Screenshots: `research/evidence/b21_clip_compare/patches7/`
(`compare2_full.jpg`, `compare2_tl_zoom.png`, `compare2_br_zoom.png`, plus
per-clip full/TL/BR).

---

## 6. All-Seven-Patch Clip vs Stock, Second Pair (2026-12-02, 5888x3312, ISO 12800)

Clips: `PS528917.MOV` (stock, 6.0 s) and `PS528918.MOV` (all 7 patches,
7.0 s), 23.976p, V-Log, Sharpness 0, NR 0, same framing and light.

Frame at t=2.0 s, wall patch (200x150 of an 800x600 crop), YUV444:

| Clip | Y std | U std | V std | Y MAD | U MAD | V MAD | BR grad |
|---|---:|---:|---:|---:|---:|---:|---:|
| stock | 5.697 | 2.532 | 0.670 | 3.476 | 2.882 | 0.407 | 1.701 |
| all 7 disabled | 5.363 | 7.186 | 0.962 | 3.132 | 7.293 | 0.858 | 1.608 |

With all seven patches, chroma spatial variation rises 2.8x (U) and chroma
frame-to-frame noise rises 2.5x (U MAD), while luma noise falls slightly and
the text-edge gradient falls 5.5%. The wall shows visible yellow/green chroma
blotches and softer text.

Screenshots: `research/evidence/b21_clip_compare/disabled_v2/`.

---

## 7. All-Processing-Patches vs Stock, 4K Pair (2026-12-02, 3840x2160, ISO 12800)

Clips: `PS528938.MOV` (all processing patches on, 17.5 s) and `PS528939.MOV`
(stock, 11.0 s), 29.97p, V-Log, ISO 12800, same framing and light.

Frame at t=2.0 s, wall patch (200x150 of an 800x600 crop), YUV444:

| Clip | Y std | U std | V std | Y MAD | U MAD | V MAD | BR grad |
|---|---:|---:|---:|---:|---:|---:|---:|
| all patches | 4.529 | 7.600 | 1.792 | 3.046 | 8.147 | 1.811 | 1.703 |
| stock | 4.574 | 3.890 | 0.949 | 2.955 | 4.158 | 0.758 | 1.797 |

With all processing patches on, chroma spatial noise is 1.95x (U) and 1.89x (V)
stock, and chroma frame-to-frame noise is 1.96x (U MAD). Luma is unchanged
within 3%. Text-edge gradient is 5% lower.

Screenshots: `research/evidence/b21_clip_compare/allpatches_v3/`
(`compare2_full.jpg`, `compare2_tl_zoom.png`, `compare2_br_zoom.png`, plus
per-clip full/TL/BR).

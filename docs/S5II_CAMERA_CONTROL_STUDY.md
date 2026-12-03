# S5 II (`MC8223`, FW 3.7) — Display Compositor (T10) & Camera-Control Feasibility Study (T11)

**Classification:** Class O (offline synthesis of proven RTOS/Linux disassemblies and live read-only dumps). Zero camera writes. Minimal Class R read-only probe commands included in Section 4.

---

## Part 1 — T10: Display Compositor, `GR1` OSD & `0xFA` Clear/Swap Architecture

### 1.1 Proven Safe `GR1` Control Architecture (**T10 Primary Goal SOLVED & Verified Live**)

The earlier raw-task bit-21 Z-order swap (`0x1648_5480` + `0x1_1DA7_6E90` latch) hard-crashed the camera because `IM_DISP` HAL register latches require the DISP OSAL task context and locks. Disassembling `s5ii_disp_ec00_512.bin`, `s5ii_disp_ede0_1k.bin`, `s5ii_disp_e650_2k5.bin`, and `s5ii_disp_4180_768.bin` proved the **stock OSAL-safe DISP layer-control pipeline**, now verified live in `native_doom_gr1hide_success.txt`:

| VA | Function / Data | Proven Role & Context Requirement |
| :--- | :--- | :--- |
| **`0x1_1DA3_ED30`** | `disp_set_layer_mask_async(u32 pipe, u32 mask, void *arg, void (*cb)(void *))` | **Public OSAL-safe API.** Validates `pipe <= 3` and `(mask & 0xC) != 0xC`, updates requested mask table `0x1_17CE_18C0[pipe]`, posts a DISP mailbox command via `0x1_1DA4_E5F0`/`E604`, and returns `0` immediately. **Must be called from an OSAL task (`op 0x66` `s5ii_main` or `TSK4302`), NEVER from a raw `tk_cre_tsk` task.** |
| `0x1_17CE_18C0` | `u32 req_masks[4]` | Requested per-pipe layer enable bitmask (stock Pipe 0 = `0x17` = `MAIN | SUB | GR0 | GR1`). |
| `0x1_17CE_18E0` | `u32 eff_masks[4]` | Effective per-pipe layer enable bitmask (stock Pipe 0 = `0x15`). |
| `0x1_1DA4_E5F0` / `E604` | `disp_post_cmd(...)` | Allocates DISP queue envelope and posts to the DISP OSAL compositor worker task. |
| `0x1_1DA7_41C0` / `4360` | `IM_DISP_Set_Layer_Enable` / `Disable` | Executed safely inside the DISP OSAL worker task; programs hardware layer bits (`0x1 = MAIN`, `0x2 = SUB`, `0x4 = GR0`, `0x8 = GR1`) and triggers the DISP register latch atomically. |
| `0x1648_5480` | Pipe-1 Blend / Z-order MMIO | Read-only diagnostic (`0x2310` for GR0, `0x3210` for GR1). **Do not write from raw task.** |
| `0x1648_6440` / `6580` | Pipe-1 `GR0` (CLUT8) `hw_addr` & stride | Live Port-2 buffer (`A/B/C`: `0x4_23B9E000 / 0x4_23CCE000 / 0x4_23DFE000`), stride `0x500` (`1280`). |
| `0x1648_7440` / `7580` | Pipe-1 `GR1` (ARGB8888) `hw_addr` & stride | Live AF/OSD overlay (`0x4_25D2E100`), stride `0x1400` (`5120 = 1280 × 4`). Hidden cleanly by clearing bit 4 (`0x10`: `0x17 → 0x07`) via `0x1_1DA3_ED30(0, 0x07, NULL, NULL)` and restored (`0x07 → 0x17`) from `TSK4302` on `DISP+Q`. |

### 1.2 Audit of the ~2 Hz `0xFA` Clear/Swap Path (`0x1_1DA4_0A70`)

- **Proven commit chain (`s5ii_port2_clut_clear_analysis.md`, `s5ii_doom_plan.md:L258`):**
  - `0x1_1DA4_0A70(pipe_ctx, sel, plane_desc)` copies the `0x28`-byte descriptor into shadow table `0x1_17CE_1F30` and calls `0x1_1DA7_6E90(pipe, 0)` → `0x1_1DA4_0900` → `0x1_1DA3_F950` → `0x1_1DA7_6E90(pipe, 1)`.
  - A full BL-scan of `0x1_1DA4_0A70` hit only **`0x1_1DA3_B7D0`** (layer flags) and **`0x1_1DA4_E950`** (DISP command dispatcher). Neither contains a `0xFA` memset loop — proving the `0xFA` clear occurs **upstream in the UI drawing task** before posting a commit message to `0x1_1DA4_E950`.
- **Practical T10 verdict:**
  - **GR1 OSD / AF-box control:** **SOLVED & PROVEN SAFE** via OSAL `0x1_1DA3_ED30` (zero persistent writes, zero crashes, full restore on exit).
  - **~2 Hz `0xFA` clear:** Completely outrun (~18–28×) by cached Port-2 blitting (`0x1_23B9E000` + `dc cvac`). Patching the upstream `0xFA` UI task is unnecessary for clean fullscreen Doom and carries higher crash risk than keeping the proven cached blit + OSAL `GR1` hide.

---

## Part 2 — T11: Comprehensive Camera-Function Control Feasibility Study

### 2.1 Architectural Context Rule (Applies to ALL RTOS APIs)

The single most important rule discovered on the S5 II (`proven` across DFS, DISP, Audio, and TSK4302):
> **Panasonic OSAL APIs call `osal_get_tid()` (`0x1_1CA3_635C`) to route IPC replies, acquire mutexes, and tag queue envelopes. A raw T-Kernel `tk_cre_tsk` task is NOT in the 308-entry OSAL table (`0x1_0FAC_8FB8`) and will hang or fault inside any OSAL API.**

Therefore, any custom camera-control logic MUST execute in one of **three proven safe contexts**:
1. **Core 0 Service Handler (`op 0x66` / `TSK1155` OSAL context):** Safe for `DFS_*`, `0x1_1DA3_ED30` (DISP mask), `0x1_1DA5_5CF0/63A0` (Audio mgr), `0x1_1CB6_5510` (OSAL event poster), and spawning/signaling tasks.
2. **Core 2 Main Event Dispatcher (`TSK4302` OSAL context @ `0x1_1D0A_BA10` / `BB80`):** Runs continuously on Core 2 at 60 Hz+ (`DTQ266`); proven safe for intercepting/injecting UI & button events (`TSK1019`, `TSK2265`, `TSK4283`), restoring `GR1`, and stopping audio.
3. **Core 3 Linux Userspace (`psm` / `nwa` / `cam.cgi` — Stock Mode only):** Drives official Panasonic settings via 512-byte `cmd = 0x0002` `(NetType, NetValue)` packets over ICC `0xC001 → Core 2 0x8001` (`ICSM Pool 1`).

### 2.2 Callable API & Subsystem Feasibility Matrix

| Camera Function / Subsystem | Entry Point(s) & Addresses | Owning Core / Context | Status in Service Mode (`04DA:2370`) | Feasibility & Risk |
| :--- | :--- | :--- | :--- | :--- |
| **1. Synthetic Button / UI / Mode Events** (Shutter half/full, REC, AF-ON, MENU, D-pad, Q, DISP, PLAY) | **Poster:** `0x1_1CB6_5510(dst_dtq=266, src_dtq, src_tsk, type, evt_id, param, 0, -1)` → `DTQ266` → `TSK4302` (`0x1_1D0A_B800`) → `0x1_1CCD_3670(evt, param, 0)` | Core 0/2 OSAL (`TSK1155` or `TSK4302`) | **ACTIVE** (`TSK1019` K19 banks & `TSK4302` fully live!) | **HIGH feasibility, LOW risk.** Proven button bits (`Bank 0`/`Bank 2` in `doomgeneric_s5ii.c` + `evtscan_v2_report.txt`) allow programmatic shutter/REC/AF-ON/menu navigation without touching ISP registers. |
| **2. Display Layers / OSD / Overlay Control** | **`0x1_1DA3_ED30(pipe, mask, arg, cb)`** + Port-2 GR0 cached buffers (`0x1_23B9E000/CCE000/DFE000`) | Core 0/2 OSAL | **ACTIVE & PROVEN LIVE** | **SOLVED, LOW risk.** Full custom 720×480 CLUT8 HUD/menu rendering + clean `GR1` hide/show. |
| **3. SD Card File I/O** | **`DFS_Open` `0x1_1CF3_25D0`**, `Read` `2880`, `Write` `2A40`, `Seek` `2C10`, `Close` `2750` (42-op table in `s5ii_dfs_opcode_table.md`) | Core 0 OSAL (`op 0x66`) | **ACTIVE & PROVEN LIVE** | **SOLVED, LOW risk.** Full read/write/seek on SD volumes (`vol_tbl 0x1_15D4_8A38`). |
| **4. Camera Settings (ISO, Shutter Speed, Aperture, AF Mode, Video Format/Quality, Drive Mode)** | **Stock-mode `psm` wire path:** 512 B `cmd = 0x0002` `{NetType, NetValue}` via `NwabTaskMain.c` (`0x1_1CB6_6F60` → `0x1_1CB6_7500`, `264` setting groups @ `psm 0x47b7d0`, `179` video modes @ `0x475200`).<br>**Service-mode RTOS path:** `TSK4302` senders `TSK4008` (`0x1_1CF7_97E0`), `TSK4011` (`0x1_1CFB_4EA0`), `TSK4013` (`0x1_1D08_98C0`), `TSK4303` (`0x1_1D09_96C0`) & `evm_usbif` `0x1_1D08_57D0` (`0x11F202..14`). | Core 2 OSAL (or Linux `cam.cgi` / `04DA:2382` PTP in stock mode) | **`psm` subscriber INACTIVE in Service Mode** (only 3 subscribers in `0x1_142B_8DA0`: `Nwab`, `dfs`, `openssl`). `TSK4302` & `evm_usbif` are ACTIVE. | **MEDIUM-HIGH feasibility, LOW-MEDIUM risk.** In stock mode, HTTP `cam.cgi` / PTP `0x9102..9104` already control ISO/shutter/AF/REC safely. In Service Mode, mapping `0x1_1D08_57D0` and `TSK4303` (`0x1_1D09_96C0`) exposes direct RTOS setting/state triggers. |
| **5. Audio Output / Playback** | **`0x1_1DA5_5CF0` / `63A0`** (`aud_mgr_play_start/stop`) → `AUD_OUT` (`0x1_1D3D_7E80`) | Core 0/2 OSAL | **ACTIVE** (DMA runs; speaker amp power-on separate) | **MEDIUM feasibility, LOW risk.** Needs Class R mapping of external speaker-amp/codec power GPIO/I2C before audible speaker output. |
| **6. Recording / Bitrate / Codec Control** | `MC8223_allmenu.xml` vs `MC8223X_allmenu.xml` (`86` S5 IIX ALL-I / ProRes modes), `program` header `0x1_0F93_601C` (`0x0157` vs `0x0160`), `psm` `NetType 0xA1 / 0xEE` | Core 2 RTOS encoder tasks + Core 3 `psm` | Video ring idle in Service Mode | **MEDIUM feasibility, MEDIUM risk.** Kept strictly separate from Doom (`s5ii_allintra_test_plan.md`). |
| **7. Sensor Readout / ISP / RAW DMA / Custom Crops (XPAN 60p, Internal RAW)** | **`ce_sensorctrl`** (`0x1_1D4F_2000..5FFF`, Sony SLVS-EC ComboPHY `0x1600_0400`), **`ce_imgpipe_sen`** (`0x1_1D4B_8A70` VD, `A270` PWCH IRQ, `A9C0` main), **`ce_imgpipe_sro`** (`0x1_1D4C_1EE0`), **`IM_PRO` MMIO** (`0x1600_0000` SENTOP/P2M/PWCH `PWSA0..7 @+0x40`, `P2MVTRG/P2MVW @+0x50..5C`; `0x1680_0000` SRO) | Core 2 Real-time ISR/VD tasks (`prio 0x0D..0x18`) | **ACTIVE** (Live view runs in Service Mode!) | **LOW-MEDIUM feasibility, HIGH risk.** Requires synchronized `VD`-boundary parameter updates, trigger-stop guards (`ce_senctrl_check_trg_stopped`), and strict cache/NoC coherence. Never write `0x1600_xxxx`/`0x1680_xxxx` directly without stopping `TRG`/`PAEN` in `SEN_VD` context. |
| **8. Lens / AF Motor / Metering Control** | `TSK4302` AF/lens senders (`TSK1040/1041/1045/1052` → `0x1_1D06_9D60`, `TSK4008/4011/4013`, `TSK2265/4283` `0xEE000` joystick/AF stream) | Core 0/1/2 OSAL | **ACTIVE** (AF box moves live in Service Mode!) | **MEDIUM feasibility, MEDIUM risk.** Needs read-only disassembly of `0x1_1D02_9C60/9F50` (`TSK2265/4283`) and `0x1_1D06_9D60` before any live control. |

---

## 3. Recommended Phased Roadmap for Camera Control

1. **Phase 1 (Immediate, Low Risk — Native Controls & UI Automation):**
   - Complete **T2** (`EVTSCAN v3.1`, `param0=0x00040014`) to decode `0x000EE000` (`TSK2265`/`TSK4283`) joystick & dial words.
   - Use `0x1_1CB6_5510` (`DTQ266`) from OSAL context to synthesize clean button/control events (e.g., programmatic intervalometer, focus-bracket stepping, menu macro) with zero ISP risk.
2. **Phase 2 (Medium Risk — Direct RTOS Setting & State API):**
   - Execute the minimal **Class R** read-only dumps in Section 4 to map `0x1_1D08_57D0` (`evm_usbif` `0x11F202..14` handlers), `0x1_1CCD_3670` (UI/mode event forwarder), and `0x1_1D09_96C0` (`TSK4303` state handler).
   - This identifies the exact RTOS-internal setter entry points for ISO, shutter, aperture, AF mode, and recording start/stop without needing Core 3 `psm`.
3. **Phase 3 (High Risk, Long Term — Sensor / ISP / RAW Hook):**
   - Only after Phase 2 is solid, inspect live `SEN` `P2M`/`PWCH` registers (`0x1600_4000..6700`) read-only during live view to confirm active `PWSA0..3` RAW ring pointers and `P2MHW`/`P2MVW` dimensions before designing any `SEN_VD`-synchronized RAW tap or vertical-crop mode.

---

## 4. Batch 8 Decoded T2/T11 Handlers & Next Minimal Class R Probe Plan

### 4.1 Proven Batch 8 Decode (`s5ii_t11_{joy_9c00,fwd_3600,tsk4303_9680,usbif_5780}_1k.bin`)

1. **T2 Joystick / Dials (`0x1_1D02_9C60` & `0x1_1D02_9F50` in `s5ii_t11_joy_9c00_1k.bin`):**
   - **`TSK2265` (`0x1_1D02_9C60`):** Completion/ACK handler ONLY — checks `event_type == 1` and `evt == 0x000EE000`, zeroes `*(u32*)0x1_15D9_B410`, and returns immediately **without reading `msg->param`**.
   - **`TSK4283` (`0x1_1D02_9F50`):** Real `0x000EE000` event dispatcher:
     - `event_type == 1, evt == 0x000EE000`: loads `x0 = msg->param` (`0x1_212D_9F30`) and **tail-branches straight to `0x1_1D02_9A00(msg->param)`** (the exact joystick/dial payload decoder, 512 B immediately below our dump!).
     - `event_type == 1, evt == 0x000EE003 / 0x000EE004`: branches to `0x1_1D02_A010`.
     - `event_type == 0, evt == 0x0011F43D / 0x0011F43E`: clears `hword [0x1_1608_CBE0 + 0x14AA]` and calls `0x1_1D02_9CA0`.
   - **Bonus UI/AF lock helpers discovered in `0x1_1D02_9C00..9F4F`:** `0x1_1D02_9DC0(mask)` / `0x1_1D02_9E00(mask)` set/clear a 4-bit lock bitmask at `0x1_15D9_B400`/`0x1_15D9_B404` and toggle state byte `[0x1_1609_0BF8]` (triggers `0x1_1D03_9C90` refresh).
2. **`TSK4302` Downstream Forwarder (`0x1_1CCD_3670` in `s5ii_t11_fwd_3600_1k.bin`):**
   - `0x1_1CCD_3670` is a 1-instruction tail-branch **`b 0x1_1CB9_7330`** (the real UI/state event sink!).
   - Adjacent wrappers (`0x1_1CCD_3680/6A0/6C0/6E0`) emit `0x0F00_0002` and `0x0F00_0010` directly to `0x1_1CB9_7330`.
   - `0x1_1CCD_3700(mode_id, arg)` is a master camera mode-reset/transition routine that resets ~30 subsystem state machines (`0x1_1CB8_xxxx`), clears 20 UI flags via `0x1_1CB8_FEB0`, and posts `0x0F00_0003` to `0x1_1CB9_7330`.
3. **`evm_usbif` `event_type=0` Router (`0x1_1D08_57D0` in `s5ii_t11_usbif_5780_1k.bin`):**
   - Fully decoded dispatch for `0x101D..0x1035` and `0x11F201..0x11F20F`:
     - Returns mapped `0x0F01_0000..0x0F01_000B` UI/mode codes for `0x11F203` (`0x0F01_0000`), `0x101F` (`0x0F01_0003`, copies 36 B), `0x102F` (`0x0F01_0004`), `0x102D` (`0x0F01_0006`), `0x1031` (`0x0F01_0008`), `0x102C` (`0x0F01_0009`), `0x1030` (`0x0F01_000A`, copies 16 B + checks mode `0x309D`/`0x309E`), `0x1035` (`0x0F01_000B`).
     - Direct RTOS actions: `0x11F202` → `0x1_1CFE_3960(param)`; `0x11F204` → `0x1_1D02_7270(2)`; `0x11F206` → switches on `*(u16*)param` (`1/2/3`, sets mode `[base+0xb9]=5` + `0x1_1D39_23B0(3)`); `0x11F207` → `0x1_1D08_6A60()`; `0x11F208/209` → `0x1_1CF6_4560(2/3)`; `0x11F20F` → `0x1_1D2A_1600()`.
4. **`TSK4303` State Handler (`0x1_1D09_96C0` in `s5ii_t11_tsk4303_9680_1k.bin`):**
   - Dispatches `0xF001_xxxx` (sub-events `0..0x31`, jump table at `0x1_1D09_9840`), `0xF002_xxxx` (delegates to `0x1_1D09_7900`), `0xF003_0001..0004` (`0xF003_0002` → `0x1_1D38_F6E0`), and `0xF004_xxxx` (`0x1_1D09_99B0` jump table `0..0x30`, returning `0x0F03_0008` / `0x0F03_001E` / `0x0F0F_0055` to `TSK4302`).

### 4.2 Next Minimal Class R Read-Only Probes (`0x80`-Aligned, `<= 1 KiB`, Zero Writes)

| # | Target | Command (`Class R` Read-Only) | What It Unlocks |
| :-: | :--- | :--- | :--- |
| **1** | **T2 exact `0x000EE000` decoder** (`0x1_1D02_9A00..9BFF`) | `python3 s5ii_usb_check.py --dump48 0x11d029a00 512 s5ii_t2_ee000_9a00_512.bin --delay 0.002` | **Direct target of `TSK4283` (`0x1_1D02_9FFC: b 0x1_1D02_9A00`)** — gives exact joystick/dial struct offsets without guessing! |
| **2** | **`TSK4302` real event sink** (`0x1_1CB9_7330`) | `python3 s5ii_usb_check.py --dump48 0x11cb97300 1024 s5ii_t11_sink_7300_1k.bin --delay 0.002` | Decodes the master UI/mode/AF/recording event queue receiver behind `0x1_1CCD_3670`. |
| **3** | Live `PWCH` ch0 / `P2M` ch0 MMIO snapshot (`0x1600_7000` / `0x1600_6800`) | `python3 s5ii_usb_check.py --peek48 0x16007000 160 --delay 0.002` | Read-only check of live `PWSA0..3` RAW DMA addresses and `P2M` crop/pack settings during Service Mode live view. |

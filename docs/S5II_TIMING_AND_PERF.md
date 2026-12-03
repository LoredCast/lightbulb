# S5 II (`MC8223`, FW 3.7) — Timing / `CNTVCT_EL0` / Watchdog & Sustained Performance Study (T8 & T14)

**Classification:** Class O (offline forensic analysis of live telemetry/logs, `s5ii_dtb.dts`, `s5ii_tk_kernel_128k.dis`, `s5ii_m5_timer.py`, `evtscan_raw.txt`, `evtscan_v2_raw.txt`, `doomgeneric_s5ii.c`). Live verification probes at the end are explicitly marked **Class V** / **Class R**.

---

## Part 1 — T8: Timing, `CNTVCT_EL0` Frequency & Watchdog Characterization

### 1.1 Major Finding: Actual `CNTVCT_EL0` Clock Is `24.0 MHz`, Not `27.0 MHz` (CONFIRMED LIVE)

On stock S5 II FW 3.7, `CNTFRQ_EL0` is **not programmed by the bootloader and reads `0`** (`proven` in `s5ii_m5_timer.py` and `s5ii_doom_plan.md:L145`). The runtime originally assumed `S5II_CNTVCT_HZ = 27,000,000 Hz` from the DTB `genclk` node (`0x19BFCC0`), giving `S5II_TICKS_PER_MS = 27000UL`. It now uses **24,000,000 Hz / 24,000 ticks per ms** after the live confirmation in §1.4.

However, **two independent live timing datasets from EVTSCAN prove `CNTVCT_EL0` is actually ticking at `24.0 MHz` (`uclk48xi_div2 = 48 MHz / 2`, `s5ii_dtb.dts` L1027)** — making every nominal-27 MHz duration run **12.5% longer (`27 / 24 = 1.125×`)** in real wall-clock time:

| Evidence Source | Assumed Clock (`27 MHz`) | Measured Wall-Clock / Hardware Reference | Implied True `CNTVCT_EL0` Frequency |
| :--- | :--- | :--- | :--- |
| **`evtscan_v2_report.txt` + `s5ii_evtscan_v2_run.py`** (`dur=90 s`) | `90.0 s` nominal (`90 × 27,000,000 = 2.43×10⁹` ticks) | Host `time.sleep(100)` after trigger still read **`stage = 6`, `in = 8,019`** (`98.61%` of final `in = 8,132`); `EVTSCAN2 DONE` finished `~1.4 s` later during `copy2` (**`~101.4 s` wall clock**). Exact `24 MHz` prediction: **`90 × 27/24 = 101.25 s`**! | **`23.96 MHz`** (`27.0 × 90.0 / 101.4`) |
| **`evtscan_raw.txt` VSYNC cadence** (`TSK1041`, `evt=0x0011f003`, `dur=60 s`) | Reported interval `3 → 17 → 32 → 47 ms` = **`14.67–14.81 ms`**; `4,018` events in nominal `60.0 s` (`66.97 Hz` nominal!) | Real LCD/sensor VSYNC is **`59.94–60.0 Hz`** (`16.67–16.68 ms` period). `4,018 / 59.94 Hz = 67.03 s` real wall-clock (`60 × 27/24 = 67.50 s`). | **`24.17 MHz`** (`14.81 / 16.67 × 27 = 23.99 MHz`) |
| **`evtscan_raw.txt` 20 Hz timer** (`TSK1041`, `evt=0x0011f10b`) | Reported interval `31 → 76 → 120 → 165 ms` = **`44.67 ms`** (`1,349` events in nominal `60 s`) | Real 20 Hz heartbeat = **`50.00 ms`** (`3 × 16.67 ms`). `44.444 / 50.000 = 24 / 27 = 0.8889`. | **`24.00 MHz`** (`44.67 / 50.0 × 27 = 24.12 MHz`) |

**Why this directly solves the T8 "90 s run still reported stage 6 at t=100" mystery (`proven` mechanism):**
- `s5ii_evtscan_v2_run.py:L47` slept `100 s`, expecting a `90 s` scan to finish with 10 s to spare.
- Because `CNTVCT_EL0` ticks at `~24 MHz` while `evt_scan.c` divides by `27,000 ticks/ms`, a nominal `90 s` scan actually runs **`101.25 s`** (plus ~0.5 s DFS load startup), so at `t = 100 s` it was literally 1.4 s from completing (`stage 6`, `8,019 / 8,132` events)!

### 1.2 Explaining the Earlier `param0=0x4003C` (~20 s / Reboot) Anomaly

- **Duration parser check (`proven` clean):** Both `evt_scan.c` (`L345-347`: `param0 & 0xFFFF`, default 30 s, cap 180 s) and `doomgeneric_s5ii.c` (`L834-839`: `param0 & 0xFFFF`, cap 3600 s, `0` = unlimited in BG mode) parse `0x0004003C` cleanly as `bg=1, dur=60 s` (`0x3C`). There is **no** bit-masking or truncation bug in `param0` duration parsing.
- **Root cause of the early EVTSCAN v1 / `0x4003C` drop (`evtscan_result_partial.txt`):**
  - The log showed `TELEM magic=0xe7000002 stage=7 in_hits=5411 log_len=2034` — the 60 s scan actually **completed cleanly (`stage 7`)** before the camera rebooted to PID `0x2381` (standard MTP/PC mode) during host readback.
  - When a `param0=0x4003C` run appeared to end early (~20 s) during interactive button testing, pressing camera power/mode/playback controls while UI suppression was **OFF** (EVTSCAN intentionally passes buttons through to stock UI) triggered the camera's own mode transition or sleep/reboot path — not an EVTSCAN timer bug.

### 1.3 T-Kernel Tick, `tk_slp_tsk`, and Watchdog Architecture (`proven`)

| Subsystem | Address / Config | Behavior & Risk |
| :--- | :--- | :--- |
| **T-Kernel system tick** | `SYSCONF`: `TTimPeriod = 1` (`1 ms`); Milbeaut reload timer `0x0E00_00C0..C8` @ `6.75 MHz` (`54 MHz / 8`, reload `6749`) | Exact `1.000 ms` hardware tick independent of `CNTVCT_EL0`. |
| **`tk_slp_tsk(tmout_ms)`** | Stub `0x1_0F95_9CE0` → kernel `0x1_0F96_44A0` (`s5ii_tk_kernel_128k.dis`) | Accepts millisecond timeout (`w0 >= -1`; `-1` = forever, `0` = poll, `> 0` = ms ticks). Checks ISR/dispatch-disabled context (`DAIF.I` at `0x1_0F96_455C`) and returns `-0x190000` (`E_CTX`) if unsafe. Zero OSAL dependency — **proven safe** from raw `"DOOM"` task. |
| **ARM SP805 Watchdog** | `0x0C86_C000` (`s5ii_dtb.dts:L414-421`, `arm,sp805`, IRQ `0x0A`) | Marked `status = "disabled"` in Linux DTB; zero references in `s5ii_tk_kernel_128k.dis`. No watchdog reset occurred during 180 s–300 s Doom runs (`magic=0xD0000002`, `9,970 frames`). |
| **Host USB vs. Camera Power-Save** | `04DA:2370` (`usbd` ↔ Core 0 `TSK1155/1156`) | Host Linux USB autosuspend (`power/control=auto`, 2 s) can wedge transfers; `dev.reset()` recovers without losing DRAM. In BG Doom mode (`prio 120`, `tk_slp_tsk(5)`), stock thermal/power tasks continue running normally. |

### 1.4 Live Confirmation (2026-11-27 — COMPLETE, runtime updated)

The 60 s Class V comparison was run, plus shorter post-fix checks. A 60 s
nominal BG run on the old 27 MHz build took **~67.5 s wall clock** while
reporting `elapsed_ms = 60,135` — exactly `60 × 27/24`. After setting
`S5II_CNTVCT_HZ = 24000000UL` and `S5II_TICKS_PER_MS = 24000UL`, a 5 s sync
run reported `elapsed_ms = 5,157` and a 10 s BG run reported `10,156`, both
matching wall clock within startup overhead.

| Run | Build | Nominal | Wall clock | `elapsed_ms` | Result |
| :--- | :--- | :--- | :--- | :--- | :--- |
| Pre-fix BG | `661d8cd6…b46c` (27 MHz) | 60 s | ~67.5 s | 60,135 | confirms 24 MHz |
| Post-fix sync | `fdbea99d…5d04` (24 MHz) | 5 s | ~5.2 s | 5,157 | exact |
| Post-fix BG | `fdbea99d…5d04` (24 MHz) | 10 s | ~10.2 s | 10,156 | exact |

Final combined build: **367,072 B**, SHA-256 `fdbea99d…5d04` (24 MHz +
2ch 48k/24b audio). The T-Kernel 1 ms tick and the audio DMA clock are
independent and unchanged.

---

## Part 2 — T14: Sustained Performance, Thermal & Battery Analysis

### 2.1 Measured & Analytical Frame Budget (`proven` code + live telemetry)

From `doomgeneric_s5ii.c` (`DG_DrawFrame`, L577-628; main loop L875-884) and live 180 s run telemetry (`s5ii_doom_plan.md:L315`):

- **Live observed throughput:** `9,970 frames` in `180 s` nominal (`~202.5 s` real at 24 MHz) ≈ **`49–55 fps`** (exceeding Doom's 35 Hz game-tic rate!).
- **Per-frame memory & cache traffic in `DG_DrawFrame()`:**
  - Row expansion (`320 → 720` via `expand_row_320_to_720` + 256 B `g_active_lut`): `200` source rows × `320` pixels = `64,000` LUT lookups/frame.
  - Triple-buffer write (`b0`, `b1`, `b2`, `720 × 480` bytes each, pitch `1280`):
    - Total bytes written per frame: `3 × 720 × 480 = 1,036,800 B` (**~0.99 MiB/frame**).
    - Total `dc cvac` cache-line cleans per frame: `3 × 480 × ceil(720 / 64) = 3 × 480 × 12 = 17,280` lines/frame (`1,105,920 B` cleaned to PoC).
  - At 35 fps: **`~34.6 MiB/s`** LPDDR4 write + clean traffic — negligible on the S5 II's high-bandwidth LPDDR4 bus (designed for 6K video / 1.9 Gbps ProRes).
- **CPU scheduling & thermal headroom:**
  - The `"DOOM"` T-Kernel task runs at **`itskpri = 120`** (strictly lower priority than USB/DFS/ISP/audio/sensor/thermal tasks) and calls **`tk_slp_tsk(5)`** every `doomgeneric_Tick()` (`L882`).
  - With `5 ms` yield per tick + `DG_SleepMs()` yielding during frame pacing, the Cortex-A53 core running Doom spends substantial idle time in T-Kernel `IDLE`, leaving Cores 0–2 free to run Panasonic's stock thermal monitor and **active internal cooling fan** uninterrupted.
- **Compositor interference budget:**
  - **GR1 AF-focus overlay:** **Eliminated (0% interference)** via T1 OSAL hide (`0x1_1DA3_ED30`, `param0` bit 21).
  - **~2 Hz `0xFA` clear/swap:** Fires roughly every `~500 ms`; writing all 3 Port-2 buffers (`A/B/C`) at `35–55 Hz` (`18–28 ms` period) outruns the clear by `~18–28×`, keeping the image visually solid with minimal micro-flicker.

### 2.2 Future Optimization Headroom (Optional — Not Required Today)

If lower CPU/battery draw is desired during very long (>30 min) untethered play:
1. **Active-buffer targeting (read-only `0x1648_6440`):** `0x1648_6440` holds the live Port-2 `GR0` scanout PA (`A`, `B`, or `C`). Blitting only the currently scanned buffer + next buffer (2 of 3) or active-only (1 of 3) cuts blit DRAM traffic and `dc cvac` count by **33%–67%**.
2. **Batch `dc cvac` per buffer & 64-bit `stp` row copy:** Replacing per-row `memcpy` + `dc cvac` with 64-bit word stores into cached `0x1_23B9E000` cuts instruction overhead ~3–4×.
3. **Cap render rate at 35 fps:** Currently `DG_DrawFrame` runs ~50 fps; pacing strictly to 35 Hz (`~28.6 ms`, `tk_slp_tsk(10)`) cuts CPU and power draw ~30% with zero visual loss (Doom's engine only updates world state at 35 Hz).

### 2.3 Recommended Safe Sustained Configuration (`T14` Acceptance Deliverable)

| Parameter | Recommended Setting | Rationale |
| :--- | :--- | :--- |
| **Launch flags** | `launch_doom.py --execute --duration 0` (`param0 = 0x00250000`: BG, `-warp 1 1`, `hide_GR1`, audio OFF) | Untethered play, AF HUD hidden, zero audio DMA overhead, clean exit via `DISP + Q`. |
| **Task priority & yield** | `itskpri = 120`, `tk_slp_tsk(5)` per tick (already compiled in `DOOM.TXT`) | Guarantees stock RTOS thermal supervisor, fan control, and `TSK4302` input stay responsive. |
| **Camera cooling / lens** | Keep lens cap ON during long play sessions; leave camera Fan Mode on `AUTO1`/`AUTO2` | Capped lens minimizes sensor/ISP workload and heat; stock fan controller remains fully active under RTOS. |
| **Battery / session hygiene** | Exit cleanly via `DISP + Q` before power-off; monitor warm-body feel on sessions >20 min | Stock thermal shutdown remains completely untouched (zero writes to thermal/EEPROM tables). |

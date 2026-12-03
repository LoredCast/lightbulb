# S5 II Offline Background-Task ABI & Hardware Input Analysis

Strictly offline, read-only analysis of `s5ii_tk_kernel_128k.bin/.dis`, `s5ii_key_16k.dis`, `s5ii_dtb.dts`, `extracted/rfs1/pvc_pci_power.ko`, `s5ii_osal_task_map.tsv`, and `tsk4302_va.dis`.

---

## 1. Proven T-Kernel 2.0 SMP Task Creation & Yield ABI (`proven`)

All 83 T-Kernel `svc #0x6` stubs live in `0x1_0F95_9420..0x1_0F95_9E7F`, dispatching via the kernel pointer table at **`0x1_0F95_A2F0`** (`entry[fn_num - 0x8000]`).

| API | Stub VA | `fn_code` (`x16`) | Kernel Body | Proven Signature / Notes |
|---|---|---|---|---|
| **`tk_cre_tsk`** | **`0x1_0F95_95A0`** | `0x80010100` (1 arg) | `0x1_0F95_F350` | `int32_t tk_cre_tsk(const s5ii_T_CTSK *pk_ctsk)` → positive `tskid` (`0x0100_xxxx`) or negative error |
| **`tk_del_tsk`** | `0x1_0F95_96E0` | `0x80020100` (1 arg) | `0x1_0F95_F9F0` | `int32_t tk_del_tsk(int32_t tskid)` |
| **`tk_sta_tsk`** | **`0x1_0F95_9D80`** | `0x80030200` (2 args) | `0x1_0F95_FD10` | `int32_t tk_sta_tsk(int32_t tskid, int32_t stacd)` |
| **`tk_ext_tsk`** | `0x1_0F95_9860` | `0x80040000` (0 args) | `0x1_0F96_0170` | `void tk_ext_tsk(void)` |
| **`tk_exd_tsk`** | **`0x1_0F95_9840`** | `0x80050000` (0 args) | `0x1_0F96_04E0` | `void tk_exd_tsk(void)` (exits and deletes self + frees task stack) |
| **`tk_slp_tsk`** | **`0x1_0F95_9CE0`** | `0x801B0100` (1 arg) | `0x1_0F96_44A0` | `int32_t tk_slp_tsk(int32_t tmout_ms)` (zero-OSAL raw T-Kernel sleep; `tmout_ms >= 1` yields cleanly and returns `E_TMOUT`) |
| **`osal_dly_tsk`** | `0x1_1CA3_7064` | veneer | — | `int32_t osal_dly_tsk(uint32_t ms)` (proven in `KEY` task `0x1_1D52_9384` with `w0 = 0x64`) |

> **Proven DFS/OSAL constraint (`0x1_1CF3_0F30`):** The DFS IPC request builder (`0x1_1CF3_0F30`, called by `DFS_Open`/`DFS_Read`/`DFS_Close`) calls `osal_get_tid(&tid)` (`0x1_1CA3_635C` at `0x1_1CF3_0F4C`) and `osal_get_pri(0, &pri)` (`0x1_1CA3_7404` at `0x1_1CF3_0F58`), embedding the caller's OSAL TID at `[req+0x18]` (`0x1_1CF3_0F74`) to route the Linux DFS reply. A raw `tk_cre_tsk` task (`tskid = 0x10001FD`) is not registered in Panasonic's 308-entry OSAL table (`0x1000082..0x10001B5`), so calling `DFS_Open` from the BG task blocks indefinitely. **Fix:** `s5ii_main()` runs WAD validation and `s5ii_dfs_load_wad()` inside the `op 0x66` OSAL service task context *before* spawning `"DOOM"`, and `"DOOM"` never calls DFS or OSAL APIs (yielding via raw `tk_slp_tsk`).

### Exact 64-Bit `T_CTSK` Layout (Verified Line-by-Line in `0x1_0F95_F350`)

| Offset | Type | Field | Validation in `0x1_0F95_F350` | Value Used by `DOOM.TXT` |
|---|---|---|---|---|
| `+0x00` | `void *` | `exinf` | Stored to `[tcb + 0x18]` (`0x10F95F664`) | `(void *)param0` |
| `+0x08` | `uint32_t` | `tskatr` | Rejects `0xFFF0_0CA0` (`0x10F95F358`); `bits[9:8] == 0` (`TA_RNG0`) sets initial `SPSR_EL1 = 0x5` (EL1h, `0x10F95F714`); bit 12 (`TA_COP0`) allocates 528 B FP save buffer (`[tcb+0x138]`, checked in context switch `0x10F959F30`) | `0x00000043` (`TA_HLNG=1 \| TA_SSTKSZ=2 \| TA_DSNAME=0x40`, no FP needed with `-mgeneral-regs-only`) |
| `+0x10` | `void (*)(int32_t, void *)` | `task` | Stored to `[tcb + 0x28]` (`0x10F95F674`), initial `ELR_EL1` | `&s5ii_bg_task_entry` |
| `+0x18` | `int32_t` | `itskpri` | `1..255` (`sub #1; cmp #0xfe; b.hi E_PAR`, `0x10F95F370`) | `120` (lower priority than USB/DFS/ISP tasks) |
| `+0x1C` | `int32_t` | `stksz` | Added to `sstksz` for `TA_RNG0` (`0x10F95F48C`) | `0` |
| `+0x20` | `int32_t` | `sstksz` | Must be `>= 0x400` when `TA_SSTKSZ` set (`0x10F95F464`) | `0x10000` (64 KiB kernel task stack, auto-freed by `tk_exd_tsk`) |
| `+0x28..+0x48` | optional | `bufptr`, `ttbr0`, `asid`, `slicetime`, `domid`, `assprc` | Only read when corresponding `tskatr` bits (2, 3, 4, 16, 17) are set | `0` (SMP schedules across Cores 0–2) |
| `+0x50` | `char[8]` | `dsname` | Copied when `TA_DSNAME` (bit 6) set (`0x10F95F558`) | `"DOOM\0\0\0\0"` |

**Context-switch FP proof:** `0x1_0F95_9F30..0x1_0F95_9F88` skips saving `q0..q31` whenever `[tcb+0x138] == 0`. Compiling `DOOM.TXT` with `-mgeneral-regs-only` (0 FP/NEON instructions verified by `llvm-objdump`) ensures Doom never corrupts another task's FP state and never needs `TA_COP0`.

---

## 2. Hardware Input Architecture (`proven` MMIO map, button-to-bit mapping `unresolved` until live scan)

### 2.1 Direct Milbeaut M20V GPIO & Rotary-Encoder Hardware

| Peripheral | Base Address | Registers | Evidence | Status |
|---|---|---|---|---|
| **Main GPIO PDRs** (`pinctrl@d151000`) | **`0x0D15_1000`** | `26 × 4 B` (`0x0D15_1000..0x0D15_1064`) for ports `0..9, A..H, J..N, P, R, T` (`PDR` @ `+0x00`, `DDR` @ `+0x100`, `EPCR` @ `+0x200`) | `pvc_pci_power.ko` `init_gpio`/`convert_gpio`/`get_gpio` + `KEY` task reading `0x0D15_1018` | **Proven mapped & read-safe** (`ldr w; dsb ld`) |
| **PMC Always-On GPIO PDRs** (`pinctrl@dffb000`) | **`0x0DFF_B000`** | `0x0DFF_B000..0x0DFF_B01C` (always-on wake/power/body pins) | `KEY` task `0x1_1D52_9390` polls bits 8/9 of `0x0DFF_B000` | **Proven mapped & read-safe** |
| **6× Quadrature Up/Down Rotary Counters** (`updown@e004000`) | **`0x0E00_4000`** | `6 × 0x20 B` (`0x0E00_4000..0x0E00_40BF`), `socionext,milbeaut-updown-counter` | `s5ii_dtb.dts` (Front/Rear dials & control wheel hardware encoders) | **Likely mapped** (opt-in via `param0` bit 0 in `INPUTSCAN.TXT`) |

### 2.2 Read-Only Hardware Scanner (`INPUTSCAN.TXT`)
Built at `s5ii_doom/build/INPUTSCAN.TXT` using the same `0x1_C440_0000` loader (drop on SD as `\DOOM.TXT`):
- Polls all 26 Main GPIO PDRs + 8 PMC GPIO PDRs (and 6 rotary counters if `param0 & 1`) every 5 ms for 8 s while flashing the top port-2 bar yellow/red on any bit flip.
- Logs every edge `(ms, reg_addr, old, new, diff)` + per-port summary to `0x4_23F3_0000` (readable via `--peek48 0x423f30000 2048`).
- **Decision gate:**
  - If D-pad / AF-ON / MENU / Shutter / dials flip directly in `0x0D15_1000` / `0x0DFF_B000` / `0x0E00_4000`: wire those exact `(addr, bit)` masks directly into `DG_GetKey()` (~15 lines of C, zero hooks, 100% standalone camera play).
  - If buttons are silent on direct GPIO (meaning they arrive via a sub-MCU over SPI `0x0F00_0000..2000`, I2C `0x0E00_5000..5800`, or USIO UART `0x0E70_0000..0070`): inspect the 6 non-USB `TSK4302` forwarding handlers already mapped in `s5ii_osal_and_addrconv_analysis.md`:
    - `TSK1040 → 0x1_1CFB_2A30`
    - `TSK1041 / TSK1052 / TSK1045 → 0x1_1D06_9D60`
    - `TSK1019 → 0x1_1CFE_2E80`
    - `TSK4303 → 0x1_1D09_96C0`
    - Inline `#0x3006` / `#0x3007` in `TSK4302` (`0x1_1D0A_BD80` / `0x1_1D0A_BDCC`, event `0x0F03003E`, buffer `0x1_16B9_97A8`).

### 2.3 Immediate Playable Input Today — USB Keyboard over `op 0x76`
While native buttons are scanned, **background task mode (`param0 = 0x00050078`) + `s5ii_doom/usb_kbd.py --execute`** already gives full interactive play from a host PC keyboard:
- `DOOM.TXT` spawns `"DOOM"` at priority 120, returns to `op 0x66` immediately, and calls `osal_dly_tsk(5)` every tick so USB `op 0x76` stays responsive.
- `usb_kbd.py` writes 16-bit key events (`(pressed << 8) | doom_key`) to `0x1_23F3_F110 + slot*2` and increments 16-bit `head` at `0x1_23F3_F104` (2 USB transfers/event); `DG_GetKey()` consumes them from uncached `0x4_23F3_F100`.
- Press `X` (or run `usb_kbd.py --execute --quit-only`) to set `flags = 1` at `0x1_23F3_F10C`, causing Doom to restore `0xFA`, update telemetry (`0xD0000002`), and delete its own task cleanly via `tk_exd_tsk()`.

### 2.4 Live K19 joystick mapping (EVTSCAN v3.1, 2026-11-27)

The analog joystick is exposed in **Bank2 `p+0x20`** (held state), not the
one-shot `0xEE000` payload:

| Direction | Bit |
| :--- | :---: |
| Left | `0x01` |
| Right | `0x02` |
| Up | `0x04` |
| Down | `0x08` |
| Press | `0x10` |

The bit order matches the stock D-pad in Bank0. `+0x24` = pressed edge,
`+0x28` = held/repeat, `+0x2C` = released edge. Wired into
`s5ii_poll_native_keys()`; live-verified in Doom (build `364,368 B`, SHA
`e8bcd58b…147c`). Dials remain pending.

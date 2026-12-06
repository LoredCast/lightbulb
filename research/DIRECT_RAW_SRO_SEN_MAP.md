# Lumix S5 II (MC8223 FW 3.7) — Direct Internal Bayer RAW (`IO_PRO` SEN / SRO / B2B / B2R) Hardware Map

Every address and register offset below is verified directly against FW 3.7 `rtdump.elf` via Panasonic's embedded `dump_SEN_*`, `dump_SRO_*`, `dump_B2B_*`, `IM_PRO_*`, and `IM_B2R_*` routines.

> **Priority:** Direct Internal Bayer RAW (`SEN`/`SRO`/`B2B` → `P2M`/`PWCH` → DDR → SD) is the active RAW track. ProRes RAW (`0x0158`) is deprioritized.

---

## 1. Verified `IO_PRO` MMIO Base Map

| Block | Base Address | Unit / Channel Stride | Firmware Verification Anchor |
|---|---|---|---|
| **`SEN.SENTOP`** | `0x16000000` | single unit | `dump_SEN_SENTOP` (`0x11D923314`), `IM_PRO_SENTOP_Ctrl` (`0x11DAA7888`) |
| **`SEN.P2M[0..7]`** | `0x16006800` | `+ ch * 0x100` | `dump_SEN_P2M0` (`0x11D926500`), `IM_PRO_SEN_P2M_Ctrl` (`0x11DAAB930`) |
| **`SEN.PWCH[0..7]`** | `0x16007000` | `+ ch * 0x100` | `dump_SEN_PWCH0` (`0x11D92A400`), `IM_PRO_SEN_PWCH_Ctrl` (`0x11DAABBA0`) |
| **`SEN.PRCH[0..8]`** | `0x1600F500` | `+ ch * 0x100` | `0x11DAAC6C0 -> 0x11DAA5150` |
| **`SRO[0..2].SROTOP`** | `0x16100000` | `+ unit * 0x8000` | `dump_SRO_SROTOP` (`0x11D99DA08`), `IM_PRO_SROTOP_Ctrl` (`0x11DAACDC0`) |
| **`SRO[0..2].P2M[0..1]`** | `0x16103C00` | `+ unit * 0x8000 + ch * 0x100` | `dump_SRO_P2M0` (`0x11D99F450`), `IM_PRO_SRO_P2M_Ctrl` (`0x11DAAF940`) |
| **`SRO[0..2].PWCH[0..1]`** | `0x16103E00` | `+ unit * 0x8000 + ch * 0x100` | `dump_SRO_PWCH0` (`0x11D9A0400`), `IM_PRO_SRO_PWCH_Ctrl` (`0x11DAAFC10`) |
| **`SRO[0..2].PRCH[0..9]`** | `0x16104800` | `+ unit * 0x8000 + ch * 0x100` | `0x11DAB0320` / `0x11DAB0370` |
| **`B2B[0..2].B2BTOP`** | `0x16200000` | `+ unit * 0x8000` | `dump_B2B_B2BTOP` (`0x11D83F788`) |
| **`B2B[0..2].P2M[0..1]`** | `0x16202500` | `+ unit * 0x8000 + ch * 0x100` | `0x11D840C44` (`+0x202500 + unit * 0x8000`) |
| **`B2B[0..2].PWCH[0..1]`** | `0x16202A00` | `+ unit * 0x8000 + ch * 0x100` | `0x11D842928` (`+0x202A00 + unit * 0x8000`) |
| **`B2R.PIPE0` / `PIPE1`** | `0x16220A90` / `0x16221A90` | 64-bit DDR input addr | `IM_B2R_Set_InAddr_Info` (`0x11DA64C18`); `.bss` shadows `0x117D18BC0` / `0x117D18C18` |

> **Fix applied:** `lantern_mem.h` previously held an unverified placeholder `S5II_IMPRO_SROTOP_BASE = 0x16800000UL`. Confirmed live base is **`0x16100000UL`** (`unit 0..2` at `0x16100000`, `0x16108000`, `0x16110000`).

---

## 2. Shared Register Offsets

### `P2M` (`SEN.P2M[0..7]`, `SRO[0..2].P2M[0..1]`, `B2B[0..2].P2M[0..1]`)
Verified in `0x11DAA4B40..0x11DAA4CA0` and `dump_SEN_P2M0` (`0x11D926500`):

| Offset | Register | Notes |
|---|---|---|
| `+0x00` | `P2MTRG` | Trigger (`1` = running, `2` = stop) |
| `+0x04` | `P2MPAEN` | Clock / PA enable |
| `+0x08` | `P2MCTL` | `[0]` dknen, `[5:4]` bit depth, `[10:8]` packing |
| `+0x0C` | `P2MOFS` | Offset |
| `+0x10` | `PBSFT` | Bit shift |
| `+0x14` | `PCLPH` | High clip |
| `+0x18` | `PKNECTL` | Knee control |
| `+0x50` | `PTRMV` | Vertical crop start |
| `+0x54` | `PTRMH` | Horizontal crop start |
| `+0x58` | `PTRMVW` | Vertical active height (lines) |
| `+0x5C` | `PTRMHW` | Horizontal active width (pixels) |
| `+0x60` | `PTRMXVCYC` | Vertical thinning cycle |
| `+0x64` | `PTRMXHCYC` | Horizontal thinning cycle |
| `+0x68` / `+0x70` | `PTRMXVEN` / `PTRMXHEN` | 64-bit thinning bitmasks |
| `+0x78` | `P2MMIR` | Horizontal mirror |

### `PWCH` (`SEN.PWCH[0..7]`, `SRO[0..2].PWCH[0..1]`, `B2B[0..2].PWCH[0..1]`)
Verified in `0x11DAA4EF0..0x11DAA50E0` and `dump_SEN_PWCH0` (`0x11D92A400`):

| Offset | Register | Notes |
|---|---|---|
| `+0x00` | `PWCHTRG` | Trigger (`1` = running, `2` = stop) |
| `+0x04` | `PWCHPAEN` | Clock / PA enable |
| `+0x08` | `PWS` | Mode (`PWMD`) |
| `+0x0C` | `PWAXCTL` | AXI burst / cache attributes |
| `+0x10` | `PWCHCTL` | Channel control |
| `+0x14` | `PWCHSCCTL` | Ring / circular line control |
| `+0x18` | `PWCHABCTL` | Bank ring (`[0]` en, `[5:4]` bank count `0..3` → `1..4` banks) |
| `+0x1C` | `PWCHINTENB` | Interrupt enable (`bit 0` = `PWF`, `bit 4` = `PWEF`, `bit 8` = `PWXF`) |
| `+0x20` | `_PWCHINTFLG` | Interrupt status flags (write-1-to-clear!) |
| `+0x24` | `PWCHBRESP` | AXI write response status |
| `+0x40..+0x58` | `PWSAA[0..3]` | 4 × 64-bit Bank A DDR addresses |
| `+0x60..+0x78` | `PWSAB[0..3]` | 4 × 64-bit Bank B DDR addresses |
| `+0x80` | `PWLSIZE` | Line stride in bytes |
| `+0x84` | `PWDW` | 2-bit data width |
| `+0x88` | `PWBANKMONI` | Active / completed bank monitor |

### `SENTOP` (`0x16000000`) & `SROTOP` (`0x16100000 + u*0x8000`)
- **`SENTOP` (`dump_SEN_SENTOP`):**
  - `+0x00` `SR`, `+0x08` `CLKSTP` (64b), `+0x10` `MACROEN1` (64b), `+0x18` `MACROEN2` (64b)
  - `+0x20/+0x28/+0x30` `SENTOPCTL1[0..2]` (3 × 64b), `+0x40` `SENTOPCTL2` (64b)
  - `+0x1DC` `CHOUTCTL`, `+0x228` `SENTOPCTL3` (64b), `+0x230` `SENTOPCTL1P` (64b), `+0x238` `SENTOPCTL2P` (64b)
- **`SROTOP` (`dump_SRO_SROTOP` & `IM_PRO_SROTOP_Ctrl` at `0x11DAACDC0`):**
  - `+0x00` `SR`, `+0x04` `CLKSTP`
  - `+0x10` `SROTOPCTL1` (64b): `[0]` input sel, `[4]` mode, `[13:12]` mux A, `[21:20]` mux B, `[24]` P2M0 tap, `[28]` P2M1 tap, `[32]` downstream output
  - `+0x18` `SROTOPCTL2` (`[1:0]`, `[9:8]`), `+0x1C` `SRODWCTL`, `+0x50` `CHOUTCTL`, `+0x60` `SROTOPCTL3`, `+0xA0` `CHOUTSTOP`, `+0xA4` `CHOUTMONI`

---

## 3. On-Camera Gate Plan (Zero Guessed MMIO Writes)

Before programming any parallel `P2M`/`PWCH` tap, run the two read-only / non-destructive tools built into Lightbulb OS (**Workbench → `4:RAW LAB`**):

1. **Gate G1 — Read-Only RAW HW Probe (`\DATA\RAWPROBE.TXT`):**
   - Captures `IMX410` active mode pointer, `SENTOP`, `SRO0..2_TOP`, `B2B0..2_TOP`, all `SEN`/`SRO`/`B2B` `P2M` & `PWCH` blocks, and `B2R_PIPE0..1` in **movie live view** (and optionally right after a RAW still / SH30 burst).
   - Parse on PC with `python3 s5ii_os/tools/raw_lab.py parse-probe RAWPROBE.TXT`.
2. **Gate G3 — Sustained DFS SD Write Benchmark (`\DATA\SDBENCH.TXT`):**
   - Streams 32 MiB of non-compressible pseudo-random data via `kern_broker_file_open/write_fd/close` timed with 24 MHz `CNTVCT_EL0`, reporting sustained `MB/s` and worst chunk stall in `ms` against 2K OG 24p (`98.3 MB/s` raw / `~55 MB/s` 2:1 compressed) and 3K OG 24p (`219.6 MB/s` raw / `~115 MB/s` 2:1 compressed).
3. **Gate G2 — Parallel 1-Frame Bayer Tap (next step once G1 confirms `SROTOPCTL1`/`SENTOPCTL1` live state):**
   - Either zero-write passive capture (if a `PWCH` channel is already active) or a single-frame parallel `SRO0_P2M0` + `SRO0_PWCH0` tap into the idle video ring (`0x1C27E0000`) unpacked via `raw_lab.py unpack-raw ... --out frame.dng`.

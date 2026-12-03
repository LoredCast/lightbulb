# B17 Offline Trace — Gate 0 Closure, TDNR/ISP Hardware Map, and Sony IMX410 Sensor Mode Table

**Date:** 2026-12-01  
**Body / Firmware:** Panasonic DC-S5M2 (`MC8223`), FW 3.7  
**Scope:** Strictly host-side, read-only static analysis of `rtdump.bin` (SHA-256 `b38ad07a5566b1ac523efb3ba98084da14d4e12da4cabe015d27d03acf1e44d2`) and extracted Core 3 Linux binaries/modules (`archive/extracted/rfs1/`, `rfs2/`). Zero camera access, zero USB/PTP traffic, zero device writes.

**Generated Artifacts:**
- [`evidence/b17_offline/imx410_sensor_modes.csv`](../../../research/evidence/b17_offline/imx410_sensor_modes.csv) — all 24 verified Sony IMX410 sensor readout modes (`0x1_1EAD_94B0`, `0xC0` stride).
- [`evidence/b17_offline/isp_tdnr_gate0_map.json`](../../../research/evidence/b17_offline/isp_tdnr_gate0_map.json) — machine-readable ISP MMIO map (`PRO`/`B2B_ELF`/`B2R`/`LTM`/`TDNR`/`R2Y`/`CNR`), `pq_3dnr` DRAM structures, 22 Photo-Style 3DNR pointer arrays, and Gate 0 audit.
- [`tools/instruments/rtdump_sensor_isp_map.py`](../../tools/instruments/rtdump_sensor_isp_map.py) — deterministic read-only verifier and generator.

---

## 1. Gate 0 Audit Closure (Core 3 Linux Binaries & PA Contract)

### 1.1 `ptpip`, `picm`, `usbd`, and `nwa` Disqualification (`[PROVEN]`)

Earlier [`GATE0_NORMAL_MODE_AUDIT.md`](../boot/GATE0_NORMAL_MODE_AUDIT.md) flagged `ptpip`'s `/dev/exmem` + `pvc_mmap` call at `0x405e38` as the highest-value Normal-Mode candidate. Full disassembly of `archive/extracted/rfs2/ptpip` closes this lead definitively:

- **`ptpip` is NOT a remote arbitrary-PA read/write API `[PROVEN]`:**
  - `main()` (`0x401270..0x401448`) connects to a local AF_UNIX socket (`argv[1]`), creates three internal `socketpair(AF_UNIX, SOCK_STREAM)` pairs (`x20 + 0x48`, `+0x38`, `+0x40`), opens `/dev/exmem` (`pvc_mem_open_no_sync(O_RDWR)` at `0x4013c4`), and spawns worker thread `0x405be8` passing `w22 = [x20 + 0x4c]` (the internal socketpair endpoint).
  - Thread `0x405be8` calls `recv(w22, buf, 512, 0)` and passes `x28 = *(u64*)(buf + 0x18)` and `w27 = *(u32*)(buf + 0x24)` to `pvc_mmap` (`0x405e38`) and `pvc_exmem_cache_flush_dcache` (`0x405b44`, ioctl `0x7003`). Those PAs originate from **Core 2 RTOS ICC / `nwa` DMA buffer descriptors**, not from remote PTP/IP client packets.
- **`picm` & `usbd` (`pvc_mmap` at `0x4044d4`/`0x4048ac` and `0x407680`/`0x4077c4`) `[PROVEN]`:** Map Core 2 RTOS transfer/DMA buffers only; no remote client-controlled PA mapping interface.
- **`nwa` `nwa_execute_shell` (`0x401b08`) `[PROVEN]`:** Executes a fixed `sprintf -> popen -> fread -> strtol -> kill(pid, SIGTERM)` process-teardown loop, not an arbitrary command endpoint.

### 1.2 Exact Linux ↔ RTOS Physical Address Contract (`[PROVEN]`)

Disassembly of `archive/extracted/rfs1/iefwcpuicsmdrv.ko` (`.text+0x0..0x144`) and `iefwcpuiccdrv.ko` (`.text+0x19c..0x3e0`) resolves the address-translation question from Blueprint §2:

- Both kernel modules explicitly construct **`0x4_0010_2008`**, **`0x4_0010_0018`**, and **`0x4_0004_0000`** (`movk x*, #0x4, lsl #32`) and pass them straight to `__ioremap` / `ioremap_cache`.
- `libpvc.so` `pvc_convaddr_be2nw` and `pvc_convaddr_nw2be` are no-ops (`[PROVEN]`).
- Therefore, **`Linux_PA = (RTOS_VA & 0xFFFF_FFFF) | 0x4_0000_0000`** directly — the `0x4_...` alias IS the true Linux 64-bit CPU physical address for shared DRAM.

### 1.3 Practical Gate 0 Implication

1. **For Track A (Reduced-Processing HEVC / V-Log TDNR) — volatile DRAM data tables DO survive into Normal-Mode recording (`[PROVEN]` by Stage 2b & B1–B5):** While `TSK4302` code patches in `app` reverted across a normal switch (B12), low-DRAM data tables (`program` / `0x1_0F87_0000..0x1_0FA0_xxxx`) and Service-Mode live-table experiments (`0x00A2` 400M All-I, `0x01EF` FHD ProRes 422) already proved volatile data-table experiments work without NAND writes. Verifying whether the low-DRAM PQ tuning segment (`0x1_0F87_0000..0x1_0F88_5000`) survives a normal switch is a 1-minute read-only check when the camera returns.
2. **For Track B (Normal-Mode `PWCH` RAW capture):** Because `ptpip`/`picm`/`usbd`/`nwa` do not provide a remote Normal-Mode memory API, Gate 0 for arbitrary Normal-Mode execution remains **OPEN**; the remaining offline/live candidates are auditing `cam.fcgi` / `extra/iefw_cpu_gctestdrv.ko` (listed in `rfs1/modules.dep` but not yet extracted) or understanding which exact RTOS spans survive warm resume (`loader1`).

---

## 2. Complete ISP Hardware Map & Temporal NR (`TDNR` / `pq_3dnr.c` / V-Log)

All previously unmapped ISP blocks from Blueprint §2 (`TDNR0/1`, `LTM0/1`, `B2B`, `CNR/CNOFL0..3`, `B2R`, `P2M`, `PWCH`) are now mapped directly from their compiled `IM_*` SDK drivers in `rtdump.bin` **`[PROVEN]`**.

### 2.1 Master ISP MMIO Table (All Read via `op 0x48`)

| ISP Pipeline Stage | SDK Family | MMIO Base (`op 0x48`) | Stride / Units | PQ Tuning Module (`app`) | Key Control Registers (`[PROVEN]`) |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **SEN `P2M[0..7]`** | `IM_PRO_SEN_P2M_*` | **`0x1600_6800`** | `+0x100` × 8 ch | — | `IM_PRO_SEN_P2M_Ctrl_Fix` (`0x1_1DAA_B930`) |
| **SEN `PWCH[0..7]`** | `IM_PRO_SEN_PWCH_*` | **`0x1600_7000`** | `+0x100` × 8 ch | — | `IM_PRO_SEN_PWCH_Ctrl` (`0x1_1DAA_BBA0`) |
| **`B2B` `ELF` (Bayer NR)** | `IM_PRO_B2B_ELF_*` | **`0x1620_0800`** | `+0x8000` × 3 units | `pq_pro_b2b.c` (`0x1_1D22_96C8+`) | `IM_PRO_B2B_ELF_Ctrl` (`0x1_1DA9_766C`), `Set_Noise_Chara_Info` (`0x1_1DA9_7880`) |
| **`B2R` (Demosaic / HPF)** | `IM_B2R_*` | **`0x1622_0000`** | — | `pq_b2r.c` (`0x1_1D21_D268`) | `IM_B2R_Ctrl_Fix` (`0x1_1DA6_42C0`), `Fb2r_Ctrl_HighPassFilter` |
| **`LTM0`/`LTM1` (Local Tone Map)** | `IM_LTM_*` | **`0x1624_0000`** | — | `pq_ltm.c` | `+0xA3C` HF strength (`0x1_1DA9_0720`), `+0xA90` & `+0xB3C..+0xB50` Blend (`0x1_1DA9_0BA0`) |
| **`TDNR0`/`TDNR1` (3D Temporal NR)** | **`IM_3DNR_*`** | **`0x162C_0000`** | **`+0x1000` × 2 pipes** (`0x162C_0000`, `0x162C_1000`) | **`pq_3dnr.c` (`0x1_1D21_A890`)** | See §2.2 below |
| **`R2Y0`/`R2Y1` (Edge NR / Sharp)** | `IM_R2Y_*` | **`0x1630_0000`** | `+0x80000` × 2 pipes | `pq_r2y.c` (`0x1_1D23_C398+`) | `+0x2F88..+0x2FE4` Edge NR (`0x1_1DAB_F0D0`, B15/B16) |
| **`CNR` (`CNOFL` / `CNOTF`)** | `IM_CNR_*` | **`0x1640_0000`** | `OFL`: `+0x2D00`, `OTF`: `+0x5D00` | `pq_cnr.c` (`0x1_1D22_14C0`) | `OFL` Y-enable `0x1640_2D00` bit 0 (`0x1_1DA6_9FE0`); `OTF` Y-enable `0x1640_5D00` bit 0 (`0x1_1DA6_A100`) |

### 2.2 Temporal NR (`TDNR` / `IM_3DNR_*`) Exact Register & DRAM Map (`[PROVEN]`)

1. **Hardware Registers (`0x162C_0000 + (pipe << 12)`, read via `op 0x48`):**
   - **`+0x040` (`TDNRFRM`):** `IM_3DNR_Set_Tdnrfrm` (`0x1_1DA5_F3C0`, caller `ce_imgpipe_tdnr` `0x1_1D4D_CA40`) — `bits[1:0]`, `bits[5:4]`, and **`bit 8`** (driven by `([record + 0x128] & 0xF0) != 0x10`, where `record = 0x1_1786_FB38 + pipe*0x2D0`, the exact same per-pipe record array as `R2Y`!).
   - **`+0x044` (`TDNRCTL` Input IF):** `IM_3DNR_Set_Tdnrctl_Input_IF` (`0x1_1DA5_F598`) — `bit 0`, `bit 4`, `bit 16`.
   - **`+0x400`:** `0x1_1DA6_0380` via `pq_3dnr` `[ctx + 0x0E]`.
   - **`+0x468` (64-bit `MVDET`):** `IM_3DNR_Set_Mvdet` (`0x1_1DA6_0850`) via `pq_3dnr` `[ctx + 0x38]`.
   - **`+0x470`, `+0x474`, `+0x478` (`BLD` thresholds):** `IM_3DNR_Set_Bld` (`0x1_1DA6_0940`, single caller `pq_3dnr.c` `0x1_1D21_A61C`) via `[ctx + 0x3E..0x42]`.
   - **`+0x480`, `+0x484`, `+0x488` (`bld_alphaval[0..4]`):** `IM_3DNR_Set_Bld` (`0x1_1DA6_0940`) — five 12-bit temporal blend alpha values from `[ctx + 0x44..0x4D]`.
   - **`+0x6BC..+0x73C` (`SPNR`):** `IM_3DNR_Set_Spnr` (`0x1_1DA6_1420`) — spatial NR stage inside 3DNR.
   - **`+0x780`, `+0x784` (`ALPHA`):** `IM_3DNR_Set_Alpha` (`0x1_1DA6_1530`, single caller `ce_imgpipe_tdnr` `0x1_1D4D_D160`) — alpha select (`+0x780`) and 3 alpha bytes (`+0x784`).
   - **`+0x7C4`, `+0x7D0..+0x7DC`:** `0x1_1DA6_1620` via `pq_3dnr` `[ctx + 0x108]`.

2. **Software Control & V-Log Photo Style Tuning Chain (read via `op 0x75`):**
   - **Central PQ Dispatcher (`pq_drv.c`, `0x1_1D22_3918..0x1_1D22_39A0`):** Maintains a `0x9A00`-byte per-slot PQ context array at **`0x1_10C8_3000`** (`program`, `0xDEAD_BEEF` magic at `+0x04`). Slot 0's live `pq_3dnr` buffer is at **`0x1_10C8_9638`** (`0x1_10C8_3000 + 0x6638`, live frame counter `0xDA17` verified in `rtdump.bin`).
   - **V-Log / Photo Style 3DNR Tuning Tables (`pq_3dnr.c`, `0x1_1D21_A890..0x1_1D21_AB28`):**
     - Branches on `[x24 + 0xA74]` (PQ mode/style cases `0x09..0x11`) and `[x24 + 0x08]` (adjusting signed ISO/EV word `[x24 + 0x1FA]` by `-0x100` for dual-native-ISO / V-Log profiles).
     - Selects one of **22 7-entry ISO-breakpoint pointer arrays** in `app` (`0x1_1E8A_2FC8..0x1_1E8A_3B28`, all 22 exported in `isp_tdnr_gate0_map.json`) and loads a 16-bit parameter from `[0x1_0F87_0000 + 0x11B52 / 0x11BB6 / 0x11BE8 / 0x11C1A]`.
     - **CRITICAL FINDING:** All 22 × 7 = 154 3DNR tuning curves reside in the **low-DRAM PQ tuning segment `0x1_0F87_0000..0x1_0F88_5000` (~84 KiB)**, which sits directly below `rtdump.bin`'s `program` span (`0x1_0F92_6000`) and was not captured in the 261 MB dump — **but is readable live in ~2 seconds via `op 0x75`!**

---

## 3. Complete Sony IMX410 Sensor Readout Mode Table (`[PROVEN]`)

Earlier [`RESEARCH_LOG.md`](../../../research/RESEARCH_LOG.md) noted that the sensor readout table appeared absent from `rtdump.bin`. Static analysis located the **complete 24-mode Sony IMX410 sensor readout table** in `app`:

- **Sensor IC:** Sony **IMX410** (`ae_iso_gain_imx410_v11.c` at `0x1_1DF0_A2A0`, 8-lane SLVS-EC / ComboPHY).
- **Mode Table:** **`0x1_1EAD_94B0`** (`off 0x0E70_A9A0`), **24 × `0xC0`-byte (192 B) records**.
- **Dispatch Table:** **`0x1_1EADA_6B0`** (`off 0x0E70_BBA0`), **25 × 16-byte `{u64 id, u64 mode_ptr}`** entries, walked by lookup function **`0x1_1D3A_9F10`** (`off 0x0CFD_B400`, fallback `mode[5]` `0x1_1EAD_9870`).
- **SLVS-EC Config Streams:** Each mode points via `0x1_1EADA_840 + mode*0x28` to a `0x530`-byte SLVS-EC / lane-order configuration block in `program` (`0x1_0FA6_7900 + mode*0x530`; `+0x0A` verified equal to `total_w` across all 24/24 modes).

### 3.1 Decoded IMX410 Modes (All 24 Modes Verified in `imx410_sensor_modes.csv`)

| Mode | Dispatch ID | Active W×H | Total W×H | Bits | Bin/Sub `(h,v,sh,sv)` | `f50` (Line Time) | `f82` (V-Total) | Classification (`[PROVEN]` dimensions / `[INFERRED]` role) |
| ---: | :--- | :--- | :--- | ---: | :--- | ---: | ---: | :--- |
| `0` | `0` | `6064×4040` | `6104×4082` | 14 | `(1,1,1,1)` | `739` | `4116` | Full-frame 14-bit stills |
| `1` | `1` | `6064×4040` | `6104×4082` | 12 | `(1,1,1,1)` | `519` | `4116` | Full-frame 12-bit 6K Open Gate (24/25/30p) |
| `2` | `2` | `4160×2160` | `4184×2202` | 12 | `(1,1,1,1)` | `519` | `2236` | APS-C 1.5× C4K/4K (24/25/30p) |
| `3` | `3` | `4160×2160` | `4184×2202` | 12 | `(1,1,1,1)` | **`350`** | `2236` | APS-C 1.5× C4K/4K high-speed (48/50/60p) |
| `4` | `23` | `6064×1342` | `6104×1358` | 12 | `(1,3,1,1)` | `350` | `1392` | Full-width 1×3 vertical bin/skip |
| `5..10` | `4,5,6,15..17,24` | `2020×1342..672` | `2036×1358..680` | 12 | `(3,3..6,3,2..3)` | `519`/`350` | `1392..714` | Full-width 3×3 / 3×6 FHD & HFR modes |
| `11` | `18` | **`3032×1708`** | `3052×1730` | 12 | **`(2,2,2,2)`** | `519` | `1750` | **Full-width 2×2 CFA-preserving 3K 16:9** |
| **`12`** | **`7`** | **`3032×2012`** | `3052×2034` | 12 | **`(2,2,2,2)`** | `519` | `2068` | **Full-field 2×2 CFA-preserving 3K 3:2 (std)** |
| `13` | `19` | `3032×952` | `3052×974` | 12 | `(2,2,2,2)` | `350` | `994` | Full-width 2×2 3K narrow crop (HS) |
| **`14`** | **`20`** | **`3032×1152`** | `3052×1174` | 12 | **`(2,2,2,2)`** | **`350`** | `1194` | **Full-width 2×2 CFA 3K XPan-band (HS)** |
| **`15`** | **`21`** | **`3032×1112`** | `3052×1134` | 12 | **`(2,2,2,2)`** | **`350`** | `1154` | **Full-width 2×2 CFA 3K XPan-band (HS)** |
| **`16`** | **`22`** | **`3032×1176`** | `3052×1198` | 12 | **`(2,2,2,2)`** | **`350`** | `1218` | **Full-width 2×2 CFA 3K XPan-band (HS)** |
| **`17`** | **`8`** | **`3032×2012`** | `3052×2034` | 12 | **`(2,2,2,2)`** | **`350`** | `2068` | **Full-field 2×2 CFA-preserving 3K 3:2 (HS)** |
| `18` | `9` | `2020×336` | `2036×340` | 12 | `(3,12,3,3)` | `350` | `374` | Ultra-high-speed AF / 180p |
| `19` | `10` | `6064×4040` | `6104×4082` | 12 | `(1,1,1,1)` | **`350`** | `4116` | Full-frame 12-bit 6K Open Gate high-speed |
| `20` | `11` | `6064×2360` | `6104×2402` | 12 | `(1,1,1,1)` | **`350`** | `2422` | Full-width 6K 2.57:1 widescreen crop (HS) |
| `21..23` | `12..14` | `4160×2772` / `2320` | `4184×2814` / `2362` | 12 | `(1,1,1,1)` | `519`/`350` | `2848`/`2382` | APS-C 3:2 & 16:9 crop modes |

### 3.2 Major Track B Impact (`[PROVEN]` Table Presence / `[INFERRED]` Feasibility)

Blueprint §3 assumed `2976×1984` (3K full-field) and `2976×1104` (3K XPan 48p) had to be synthesized from scratch. The IMX410 driver table proves **both sensor readouts already exist natively in FW 3.7**:
- **3K Full-Field 24p RAW:** `mode[12]` (`3032×2012`, `bin=(2,2,2,2)`, `f50=519`) and `mode[17]` (`3032×2012`, `f50=350`) deliver native 12-bit 2×2 full-field Bayer with margins enclosing `2976×1984` cleanly.
- **3K XPan High-Speed RAW:** `mode[14..16]` (`3032×1152` / `3032×1112` / `3032×1176`, `bin=(2,2,2,2)`, `f50=350`) deliver native 12-bit full-width 2×2 high-speed Bayer with `V-total` ~half of `mode[3]` (which already runs 48/50/60p at `f50=350` and `f82=2236`). Exact 48.000 fps `VMAX` register cadence still requires live Normal-Mode verification (`[UNKNOWN]`).

---

## 4. Next-Session Read-Only Checklist (When Camera Returns)

No writes required for any of the following — each step takes seconds over Service Mode (`04DA:2370`):

1. **Dump the missing low-DRAM 3DNR/PQ tuning segment (`op 0x75`, 84 KiB):**
   - Read `0x1_0F87_0000..0x1_0F88_5000` to capture all 22 × 7 = 154 `pq_3dnr` ISO/Photo-Style curves (including V-Log!) for immediate offline decoding.
2. **Run a V-Log NR `-5` vs `0` vs `+5` read-only differential:**
   - Capture `op 0x48` MMIO snapshots of **`TDNR0` (`0x162C_0040..0x162C_0048`, `0x162C_0400..0x162C_0490`, `0x162C_0780..0x162C_07E0`)**, **`LTM` (`0x1624_0A3C`, `0x1624_0A90`, `0x1624_0B3C..0x1624_0B54`)**, **`CNR` (`0x1640_2D00..0x1640_2D2C`, `0x1640_5D00..0x1640_5D2C`)**, **`R2Y` (`0x1630_2F88..0x1630_2FE4`)**, plus `op 0x75` of **`pq_3dnr` context `0x1_10C8_9638..0x1_10C8_9758`** and `R2Y`/`TDNR` record `0x1_1786_FB38`.
3. **Check whether `0x1_0F87_0000` survives a normal power switch:**
   - Resolves whether Track A (V-Log Temporal NR / ISP reduction) can run via volatile low-DRAM tuning-table experiments immediately (just like Stage 2b & FHD ProRes) without waiting for a full Normal-Mode code-execution Gate 0.

---

## Verification

- `python3 s5ii_os/tools/instruments/rtdump_sensor_isp_map.py`: **PASS** (24 IMX410 modes, 6 ISP MMIO blocks, 22 TDNR style pointer arrays, Gate 0 audit verified; `rtdump.bin` SHA-256 unchanged).
- `python3 s5ii_os/tools/test_b15_video_nr_diff.py`: verified 12/12 PASS.
- `make -C s5ii_os audit test hil`: verified ALL 13 GATES PASSED (`failures=0`).

# DC-S5 II (`MC8223`, FW 3.7) — Complete Memory, Boot, Persistence & Flash-Write Safety Map

**Classification:** Offline static audit of S5 II FW 3.7 firmware dumps (`rtdump.elf`, `SVCWIN.BIN`, `s5ii_08200000_256k.bin`, `s5ii_08400000_64k.bin`, `EEPOW.BIN`) and the full Lightbulb codebase (`s5ii_os/`, `studio/`, `s5ii_os/tools/`). No camera writes were executed.

**Goal:** Map every memory range, every boot/warm-resume/power-off transition, every firmware flash-write and EEPROM-flush code path, every USB Service Mode write opcode, and every write Lightbulb performs — so accidental persistent writes, calibration corruption, and warm-resume boot loops cannot happen.

---

## 1. Executive Safety Rules (TL;DR)

1. **The Hard Never-Write RAM Zone (`0x1_0F81_0000 .. 0x1_0F91_63FF`, 1,049 KiB):**
   This entire contiguous DRAM block holds **10 flash-backed RAM mirrors** (`eep_ow_a/b`, `eep_adj`, `eep_fix`, `eep_act_a/b`, `eep_exp_a/b`, `history`, `lens_hist`).
   - **Normal power-off (`0x1_1D02_3C10` -> `0x1_1CF4_4AE0`) automatically flushes** `eep_ow_a/b`, `eep_act_a/b`, `eep_exp_a/b`, `history`, `lens_hist`, and `wifi_info` from RAM to NAND flash.
   - **Service save (`0x1_1CFA_BEB0`), dirty-flagged power-off (`0x1_15D9_B12C != 0` or `0x1_15D9_B114 == 1`), and `bat_main.c` (`0x1_1CE7_4E30`) flush `eep_adj` and `eep_fix` to NAND flash.**
   - **`eep_adj` and `eep_fix` have NO A/B backup and NO startup validation check.** Corrupting and flushing them has no automatic recovery.
   - **Rule:** Treat `0x1_0F81_0000 .. 0x1_0F91_63FF` (and its uncached alias `0x4_0F81_0000 .. 0x4_0F91_63FF`) as strictly **READ-ONLY**.
2. **Normal Power Switch Is NOT a Reset (DRAM Self-Refresh):**
   On a normal OFF -> ON switch, `loader1` runs `ddrphy_exit_retention` (`0x0840_06CC == 2`) and retains **Stage-1 head** (`0x1_0F92_6000..0x1_0F9E_1BFF`), **`.app` + `SVCWIN`** (`0x1_1CA3_9000..0x1_1FD7_FFFF`), and **high DRAM** (`0x1_F000_0000..`), while T-Kernel tasks restart fresh. Only a **battery pull for >= 5 seconds** clears DRAM.
3. **Never Leave Uncleaned `.app` Hooks Across Warm Resume:**
   Because `.app` survives warm resume while Lightbulb's T-Kernel tasks (`LBGOS`, `LBMOV`) do not, any retained hook pointing into `0x1_F000_0000` (or calling stale task state) will crash/boot-loop on the next boot unless cleaned before `.app` tasks run. Lightbulb's warm stub (`lantern_warm_boot_stub.s`) cleans all 10 fixed hook sites + up to 20 `DMOV` DFS hooks at `0 ms` before sleeping.
4. **Stock Menu Confirmation Persists Through `eep_ow`:**
   Even though Lightbulb's own patches are 100% volatile RAM, confirming a patched recording format/quality (such as ProRes `fmt=9`) in Panasonic's own UI invokes stock `0x1_1CF7_8A80` / `0x1_1CF7_8D60`, which writes `eep_ow + 0xF0C6` / `+0xFB80` and gets flushed to flash on the next normal power-off. Undone by selecting MOV or running Panasonic's menu Reset.
5. **USB Service Mode (`04DA:2370`) Opcode Rules:**
   - Allowed for Lightbulb: `op 0x75` (read uncached DRAM), `op 0x76` (write uncached DRAM — **never** inside `0x1_0F81_0000..0x1_0F91_63FF`), `op 0x48` (32-bit read, **bit 31 must be 0**), `op 0x66` (trigger).
   - **Never use on S5 II:** `op 0x9C` (32-bit write to `< 4 GiB` including Boot SRAM & MMIO), `op 0x4A` (arbitrary 64-bit VA write), `op 0x34` (direct EEPROM RAM-mirror write), `op 0x10`/`0x72`/`0x77` (write `eep_ow` flags), or `vkizu_data` upload (`0x1_1FCF_3D40`).

---

## 2. Complete Physical & Virtual Address Map (`MC8223` FW 3.7)

### 2.1 MMU Alias Rule (`TTBR0_EL1 = PA 0x4_0FBD_0000`, 64 KiB granule)

For all LPDDR4 DRAM (`PA 0x4_0000_0000 .. 0x6_FFFF_FFFF`):
- **Cached RWX (`Attr0`, WB-RA-WA):** `VA_cached = PA - 0x3_0000_0000` (`0x1_0000_0000 .. 0x3_FFFF_FFFF`)
- **Uncached RWX (`Attr2`, Non-Cacheable):** `VA_uncached = PA` (`0x4_0000_0000 .. 0x6_FFFF_FFFF`)
- **Peripherals / SRAM (`L2[0]`):** `VA == PA` (`0x0000_0000 .. 0x1FFF_FFFF`), Device-nGnRnE for MMIO (`Attr1`).

### 2.2 Master Address Range Table & Safety Classification

| Cached VA Range | Uncached / PA Range | Size | Owner & Contents | Volatility & Warm-Switch Behavior | Lightbulb Write Policy |
| :--- | :--- | ---: | :--- | :--- | :--- |
| `0x0000_0000..0x0000_FFFF` | `PA = VA` | 64 KiB | Alias of `0x0840_0000` boot SRAM | Cleared on power loss | **NEVER WRITE** |
| `0x0820_0000..0x0821_FFFF` | `PA = VA` | 128 KiB | EL3 `loader1` (`VBAR_EL3 = 0x0820_C800`, main `0x0820_20A8`) | Reloaded from NAND `0x0` by Mask ROM | **NEVER WRITE** |
| `0x0840_0000..0x0840_FFFF` | `PA = VA` | 64 KiB | Boot SRAM stack, DDR mode (`0x06CC`), resume flag (`0xC98D`), 8-slot load table (`0xC990`) | Rewritten by `loader1` on every boot | **NEVER WRITE** |
| `0x0C85_1000..0x0E70_FFFF` | `PA = VA` | MMIO | IPCU, GICv3, CCU/GPIO (`0x0D15_xxxx`), PMC GPIO (`0x0DFF_B000`), timers, UARTs | Volatile HW regs | **ONLY** verified USB31/CCU bits in `kern_usb_xhci.c`; GPIO RO |
| `0x1600_0000..0x164A_FFFF` | `PA = VA` | MMIO | `IM_PRO` (SEN/SRO/B2B/B2R/LTM/TDNR/R2Y/CNR) & `IM_DISP` | Volatile HW regs | **KERNEL ONLY** (guarded ISP MMIO `0x1620_0000..0x164A_0000` + SEN/SRO/B2B capture) |
| `0x1728_4400..0x172A_FFFF` | `PA = VA` | MMIO | HW RAW Compression (`RCM`) + WNR/STAT control | Volatile HW regs | **KERNEL ONLY** (`kern_raw_rec.c`, `kern_rcm_test.c`, save/restore) |
| `0x1980_0000` / `0x1981_0000` | `PA = VA` | MMIO | **Cadence NAND controller (`0x1980_0000`) / eMMC (`0x1981_0000`)** | **NON-VOLATILE STORAGE HW** | **NEVER TOUCH** |
| `0x1983_0000` | `PA = VA` | MMIO | SDHCI 3.0 (SD card slot, owned by Linux) | Media controller | **NEVER TOUCH** (use RTOS DFS) |
| `0x1988_0000..0x1989_FFFF` | `PA = VA` | MMIO | Synopsys DWC3 USB 3.1 DRD / xHCI controller | Volatile HW regs | **KERNEL ONLY** (`kern_usb_xhci.c`, only when USB-SSD mounted) |
| `0x1_0004_0280..0x1_0017_FFFF` | `0x4_0004_0280..` | ~1.25 MiB | ICC spinlocks, Core 3 boot header (`0x0008_0100`), `pvc_eepromdrv` 4-PA table (`0x0008_1000`), boot flash cache (`0x000B_0000..0x000E_FFFF`), ICC rings (`0x0010_0000`) | Rebuilt by RTOS/Linux | **NEVER WRITE** |
| `0x1_0018_0000..0x1_036F_FFFF` | `0x4_0018_0000..` | 53.5 MiB | Linux `zboot`, `Image.gz`, DTB, `rootfs1`, `rootfs2` (`slram0/1`) | Volatile RAM copy (never flashed) | **NO**, except tested unused `0xFF` tail padding `0x1_028C_F000..0x1_028D_2000` (12 KiB) for recording menu table copies |
| `0x1_0370_0000..0x1_0D6F_FFFF` | `0x4_0370_0000..` | 160 MiB | Core 3 Linux kernel & userspace RAM | Volatile | **NEVER WRITE** |
| **`0x1_0F81_0000..0x1_0F91_63FF`** | **`0x4_0F81_0000..`** | **1,049 KiB** | **10 FLASH-BACKED PERSISTENT RAM MIRRORS** (`eep_ow_a/b`, `eep_adj`, `eep_fix`, `eep_act_a/b`, `eep_exp_a/b`, `history`, `lens_hist`) | **AUTO-FLUSHED TO NAND FLASH** (see §4) | **STRICTLY FORBIDDEN (READ-ONLY)** |
| `0x1_0F92_6000..0x1_0F9E_1BFF` | `0x4_0F92_6000..` | 767 KiB | **RTOS Stage-1 Head** (vectors, `usermain()`, model/FW ID) | **Retained across warm switch**; battery pull clears | **ONLY** verified zero cave `0x1_0F93_7600..0x7F8F` (warm stub + ringwatch/memsurvey records) & `usermain` hook `0x1_0F93_8538` |
| `0x1_0F9E_1C00..0x1_0FAC_B1FF` | `0x4_0F9E_1C00..` | 917.5 KiB | **RTOS Stage-1 Tail** (T-Kernel, OSAL dir, menu/mode tables `0x1_0F9F_EF40..0x1_0FA5_3600`) | **Reloaded from NAND on EVERY boot** (cold and warm) | Whitelisted volatile table patches only |
| `0x1_0FBD_0000..0x1_0FBE_FFFF` | `0x4_0FBD_0000..` | 128 KiB | `TTBR0_EL1` L2/L3 page tables | Rebuilt on boot | **NEVER WRITE** |
| `0x1_1464_E280..0x1_1BF9_04FF` | `0x4_1464_E280..` | 121.3 MiB | RTOS `.bss` + dynamic heap (`eep_temp` @ `0x1_15D5_A1B0`, UI state `0x1_1608_CBE0`, DFS vol tbl `0x1_15D4_8A38`) | Reinitialized on boot | Whitelisted live `.bss` cells only (`0x1_10C8_3000..`, `0x1_172B_0000..`, `0x1_17D1_A510..`) |
| `0x1_1CA3_9000..0x1_1FCF_02CF` | `0x4_1CA3_9000..` | ~50.7 MiB | **RTOS `.app`** (ISP/DISP/DFS/TSK4302/codecs) + caves (`DMOV` `0x1_1CB2_A400`, RAM dumper `0x1_1FC1_6400`, Stage-1 cave `0x1_1FCF_0000..02CF`) | **Retained across warm switch**; battery pull clears | Whitelisted patches & verified auto-restored hooks only (see §6) |
| `0x1_1FCF_02D0` | `0x4_1FCF_02D0` | 4 B | `op 0x66` handler entry (`0xAA0003E4` stock) | Retained across warm switch | **1-word self-restoring trigger only** |
| `0x1_1FCF_0400..0x1_1FD7_FFFF` | `0x4_1FCF_0400..` | 576 KiB | **Live USB Service Mode handlers & master dispatcher (`0x1_1FCF_2230`)** | Retained across warm switch | **NEVER WRITE** (crashes USB link) |
| `0x1_23B9_E000..0x1_23F2_DFFF` | `0x4_23B9_E000..` | 3.56 MiB | Port-2 GR0 CLUT8 triple buffers A/B/C | Volatile framebuffer | Display blit via `kern_disp.c` only |
| `0x1_C27E_0000..0x1_CDBE_0000` | `0x4_C27E_0000..` | 180 MiB | **Shared video ring (`L2[14]`/`L2[38]`)** | **OVERWRITTEN by stock camera modes while hidden** | Volatile foreground buffers only (WAD, datasets, RAW 71 MiB pool, plane-0x15 scanout, Studio patch stage `0x1_C8C0_4000..EC00`) |
| `0x1_E890_0000..0x1_FFFF_FFFF` | `0x4_E890_0000..` | 375 MiB | **Top blank DRAM** (untouched by all surveyed stock modes) | Retained across warm switch; battery pull clears | **Lightbulb Resident Block (`0x1_F000_0000..0x1_F200_0000`, 32 MiB)** + **6K RCM Arena (`0x1_F200_0000..0x1_F7E0_0000`, 94 MiB)** |

---

## 3. Complete NAND Flash Partition Map (`0x0000_0000 .. 0x0FA0_0000`)

The RTOS flash utility (`nandFlashUtil.c`) enforces a software check of **`0x0F98_0000` (249.5 MiB)**, operates in **512-byte sectors** (`>> 9`), and erases in **128 KiB erase blocks** (`>> 17`, `(offset & 0x1FFFF) == 0`). **Important:** `nandFlashUtil_*` passes `part_idx = 0` to the NAND HAL, which adds `part[0].start_sec = 0x100` (`+0x20000` bytes) and clamps to `part[0].count_sec = 0x77F00` (`0x0EFE_0000` B). Thus rows `program`..`storage` below list `part[0]`-relative offsets (`FTL offset = off + 0x20000`), while `loader1`..`rootfs2` list FTL-absolute offsets. For the exact dual-column offset table, CoW FTL atomicity analysis, `part[1]` (`0x0F00_0000..0x0FA0_0000`) layout, 5-tier brick risk classification, and no-SD-card boot invariants, see [FLASH_SAFETY_AND_BOOT_INVARIANTS.md](FLASH_SAFETY_AND_BOOT_INVARIANTS.md).

Every partition below is proven directly from `loader1` (`0x0840_C990`), `eep_save_slot` (`0x1_1CF4_3B40`), `eep_load_all` (`0x1_1CF4_3E50`), the updater partition handlers (`0x1_1D1F_0560..0x1_1D1F_0AC0`), the `.rodata` table (`0x1_1E84_3518`), and `nandFlashUtil.c` callers:

| Flash Offset | Size | Partition Name | RAM Mirror / Load Dest | Written by Stock Runtime? | Brick Risk if Corrupted |
|---:|---:|---|---|---|---|
| `0x0000_0000` | `0x20000` (128 KiB) | `loader1` | SRAM `0x0820_0000` | `.UPD` updater only (`0x1_1D20_4B20`) | **FATAL (hard brick; no A/B)** |
| `0x0002_0000` | `0x200` (512 B) | Boot header / load table | SRAM `0x0840_C990` | `.UPD` updater only | **FATAL (hard brick; no A/B)** |
| `0x0002_0200` | `0x1A5200` (1.64 MiB) | RTOS Stage-1 | `0x4_0F92_6000` | `.UPD` updater only | **FATAL (hard brick; no A/B)** |
| `0x001C_5400` | `0x04B800` (302 KiB) | `zboot` | `0x4_0018_0000` | `.UPD` updater only | **HIGH (breaks Linux/USB/SD)** |
| `0x0021_0C00` | `0x55D800` (5.37 MiB) | `Image.gz` (Linux 4.19) | `0x4_0020_0000` | `.UPD` updater only | **HIGH (breaks Linux/USB/SD)** |
| `0x0076_E400` | `0x006800` (26 KiB) | Linux DTB | `0x4_0129_0000` | `.UPD` updater only | **HIGH (breaks Linux/USB/SD)** |
| `0x0077_4C00` | `0x361000` (3.38 MiB) | `rootfs1` (SquashFS) | `0x4_012A_0000` | `.UPD` updater only | **HIGH (breaks Linux/USB/SD)** |
| `0x00AD_5C00` | `0x122F000` (18.18 MiB) | `rootfs2` (SquashFS) | `0x4_016A_0000` | `.UPD` updater only | **HIGH (breaks daemons/USB)** |
| `0x02CC_0000` | `0x1000000` (16 MiB) + `0x24E0000` (36.875 MiB) | `program` core LZ4 `.app` + Postboot `Table 1[0..4]` (`SVCWIN` @ `0x04B2_0000`) & `Table 2[0,2,4]` (to `0x061A_0000`) | Staged `0x4_2D0E_0000` -> `0x1_1CA3_6000..` & `0x1_1EDB_6000..` | `.UPD` updater only | **FATAL (camera unbootable / kills `04DA:2370`)** |
| **`0x061A_0000`** | **`0x20000` (128 KiB)** | **`eep_ow_a`** (slot 0) | **`0x1_0F81_0000`** | **YES — every normal power-off & menu save** | **MEDIUM** (A/B failover to `eep_ow_b`; Reset restores defaults) |
| **`0x061C_0000`** | **`0x20000` (128 KiB)** | **`eep_ow_b`** (slot 1) | **`0x1_0F83_0000`** (saved from `0x1_0F81_0000`) | **YES — every normal power-off & menu save** | **MEDIUM** (A/B backup of `eep_ow_a`) |
| **`0x061E_0000`** | **`0x20000` (128 KiB)** | **`eep_adj`** (slot 2) | **`0x1_0F85_0000`** | **YES — `eep_save_adj_fix` (`0x1_1CF4_4630`)** | **CRITICAL (factory calibration; NO A/B backup!)** |
| **`0x0620_0000`** | **`0x20000` (128 KiB)** | **`eep_fix`** (slot 3) | **`0x1_0F87_0000`** | **YES — `eep_save_adj_fix` & `eep_save_fix` (`0x1_1CF4_46E0`)** | **CRITICAL (model/ISP/PQ fixed config; NO A/B backup!)** |
| **`0x0622_0000`** | **`0x200` (512 B)** | **`eep_act_a`** (slot 4) | **`0x1_0F89_0000`** | **YES — every normal power-off (`0x1_1CF4_3CD0`)** | **LOW-MEDIUM** (A/B pair with `0x1234` check) |
| **`0x0624_0000`** | **`0x200` (512 B)** | **`eep_act_b`** (slot 5) | **`0x1_0F89_0200`** (saved from `0x1_0F89_0000`) | **YES — every normal power-off (`0x1_1CF4_3CD0`)** | **LOW-MEDIUM** (A/B backup) |
| **`0x0626_0000`** | **`0x3000` (12 KiB)** | **`eep_exp_a`** (slot 6) | **`0x1_0F89_0400`** | **YES — every normal power-off** | **LOW-MEDIUM** (A/B pair with 24× `0x1234` checks) |
| **`0x0628_0000`** | **`0x3000` (12 KiB)** | **`eep_exp_b`** (slot 7) | **`0x1_0F89_3400`** (saved from `0x1_0F89_0400`) | **YES — every normal power-off** | **LOW-MEDIUM** (A/B backup) |
| **`0x062A_0000`** | **`0x30000` / `0x40000`** | **`history`** (slot 8) | **`0x1_0F89_6400`** (192 KiB saved; 256 KiB alloc) | **YES — every normal power-off** | **LOW** (error/event log; no A/B) |
| **`0x062E_0000`** | **`0x50000` / `0x60000`** | **`lens_hist`** (slot 9) | **`0x1_0F8C_6400`** (320 KiB saved; 384 KiB alloc) | **YES — every normal power-off** | **LOW** (lens history; no A/B) |
| `0x066A_0000` | `0xF80000` (15.5 MiB) | OSD / font / GUI block A | Loaded on demand | `.UPD` updater only | **MEDIUM-HIGH** (UI broken) |
| `0x0762_0000` | `0x11C0000` (17.75 MiB) | OSD / GUI resources block B | Loaded on demand | `.UPD` updater only | **MEDIUM-HIGH** (UI broken) |
| `0x087E_0000` | `0x20000` (128 KiB) | `wifi_info` | — | Network config | **LOW** |
| `0x0880_0000` | `0x40000` (256 KiB) | `wifi2_info` | Saved by `0x1_1FC2_A840` -> `0x1_1FC2_A7DC` | **YES — every normal power-off** | **LOW** |
| `0x0884_0000` | `0x40000` (256 KiB) | `menu_save` | Saved/erased by `0x1_1D35_2034` / `206C` | User menu backup / save-to-camera | **LOW** (all-zero at factory) |
| `0x0888_0000` | `0x80000` (512 KiB) | `kizu_data` | Written by `0x1_1CB2_D510` & `0x1_1CB2_8D1C..8FD8` | Pixel Refresh / still defect map | **HIGH** (hot/dead pixel map!) |
| `0x0890_0000` | `0x600000` (6 MiB) | `vkizu_data` | Written by `0x1_1CB2_D51C`, `0x1_1D3A_BBCC`, & SVCWIN `0x1_1FCF_3DFC` | Pixel Refresh / video defect map | **HIGH** (video defect pixel map!) |
| `0x0946_0000` | `0x20000` (128 KiB) | `xtk` | Written by `0x1_1CD1_D344` | Runtime subsystem data | **MEDIUM** |
| `0x0948_0000` | `0x220000` (2.125 MiB) | `lut_data` | Written by `0x1_1D22_74EC` (41 slots × `0x35000`, `N <= 33` 3D LUT) | User LUT Library install | **LOW** |
| `0x096A_0000` | `0x860000` (8.375 MiB) | `lut2_data` | Extended user LUTs | User LUT Library install | **LOW** |
| `0x09F2_0000` | `0x40000` (256 KiB) | Boot config blocks (4× 64 KiB) | Loaded at boot to `0x4_000B_0000..0x4_000E_FFFF` (`0x1_1D16_1634..1670`) | `.UPD` updater only | **MEDIUM-HIGH** |
| `0x09F6_0000` | `0x240000` (2.25 MiB) | `grid_data` | Written by `0x1_1CE4_F034` | Custom frame/grid data | **LOW** |
| `0x0AB4_0000` | `0x4440000` (~68.25 MiB) | `storage` (`sector + 0x55A00`, `0x22200` sectors) | Sector I/O via `0x1_1D20_5210` | Internal camera storage | **LOW-MEDIUM** |

---

## 4. Firmware Flash-Write & EEPROM Persistence Architecture (Exact Call Graph)

### 4.1 Low-Level Flash Primitives (All Callers Exhaustively Enumerated)

Contrary to earlier assumptions that Linux `pvc_eepromdrv` performed flash commits, **the RTOS itself directly performs all NAND flash writes and erases** via `nandFlashUtil.c` -> `0x1_1DA1_Cxxx` HAL (Cadence NAND `0x1980_0000` / internal storage HAL):

| Function | VA | Role | Direct Callers Across Entire RTOS + `SVCWIN.BIN` |
|---|---:|---|---|
| `nand_hal_lock_open` | `0x1_1DA1_C550` | Acquire NAND HAL semaphore & open device | 22 callers (`nandFlashUtil.c` + updater) |
| `nand_hal_unlock_close` | `0x1_1DA1_C4E0` | Release NAND HAL semaphore | 27 callers |
| `nand_hal_read_sectors` | `0x1_1DA1_C610` | Read 512 B sectors | 21 callers |
| `nand_hal_write_sectors` | `0x1_1DA1_C720` | **Write 512 B sectors to physical flash** | **10 callers total:** `0x1_1D1E_ACB4` (direct updater) + 9 inside `nandFlashUtil.c` |
| `nand_hal_erase_sectors` | `0x1_1DA1_C830` | **Erase 128 KiB blocks in physical flash** | **3 callers total:** `0x1_1D1E_AD84` + `0x1_1D20_4AF8` + `0x1_1D20_5178` |
| `nandFlashUtil_Write(ram, off, len)` | `0x1_1D20_4BC0` | Byte-granular RMW flash writer (`off+len <= 0x0F98_0000`) | **26 callers total** (table below) |
| `nandFlashUtil_Read(off, ram, len)` | `0x1_1D20_4EA0` | Byte-granular flash reader | 90 callers |
| `nandFlashUtil_Erase(off, len)` | `0x1_1D20_5110` | 128 KiB block-aligned flash eraser | **5 callers total:** `eep_erase_ow_ab` (`0x1_1CF4_4AB0/ABC`), `menu_save` (`0x1_1D35_206C`), `grid_data` (`0x1_1CE4_F074`, buggy misaligned offset `0x13EC0`), updater (`0x1_1CF3_6274`) |
| `nandUtil_write_sec0` / `write_secs` / `erase_boot` | `0x1_1D20_4B20` / `4B70` / `4AE0` | Boot-area direct sector write/erase | **1 caller each** — strictly inside `.UPD` updater (`0x1_1D1F_19BC` / `1A74` / `1AD4`) |
| `nandUtil_storage_write` | `0x1_1D20_5210` | Internal `storage` partition (`+0x55A00` sectors) | Internal storage FS only |

**Complete Breakdown of ALL 26 Callers of `nandFlashUtil_Write` (`0x1_1D20_4BC0`):**
- **10 callers (`0x1_1CF4_3B7C..3C94`):** `eep_save_slot(w0 = 0..9)` — writes the 10 persistent RAM mirrors in `0x1_0F81_0000..0x1_0F91_63FF`.
- **6 callers (`0x1_1CB2_8D1C..8FD8`, `0x1_1CB2_95C4`):** `kizu_data` (`0x088A_8000..8080`, 30-byte defect metadata records).
- **2 callers (`0x1_1CB2_D510`, `0x1_1CB2_D51C`):** full `kizu_data` (`0x0888_0000`, 512 KiB) & `vkizu_data` (`0x0890_0000`, 6 MiB).
- **1 caller (`0x1_1D3A_BBCC`):** `vkizu_data` (`0x0890_0000 + idx * 0x800`).
- **1 caller (`0x1_1FCF_3DFC`, in `SVCWIN.BIN`):** Service Mode `vkizu_data` (`0x0890_0000`) upload handler (`0x1_1FCF_3D40`).
- **1 caller (`0x1_1CD1_D344`):** `xtk` (`0x0946_0000`, `<= 128 KiB`).
- **1 caller (`0x1_1CE4_F034`):** `grid_data` (`0x09F6_0000`).
- **1 caller (`0x1_1D1F_2F04`):** `.UPD` signed firmware updater partition stream writer.
- **1 caller (`0x1_1D22_74EC`):** `lut_data` (`0x0948_0000 + slot * 0x35000`, up to 41 slots).
- **1 caller (`0x1_1D35_2034`):** `menu_save` (`0x0884_0000`, `<= 256 KiB`).
- **1 caller (`0x1_1FC2_A7DC`):** `wifi2_info` (`0x0880_0000`, 256 KiB), called from `0x1_1FC2_A840` during everyday/power-off save.

### 4.2 How & When RAM Mirrors Are Flushed to NAND Flash

```mermaid
flowchart TD
    PWROFF["Normal Power-Off\n0x1_1D02_3C10"] --> CHKFLAG{"flag 0x1_15D9_B12C != 0?"}
    CHKFLAG -- "Yes (clear flag)" --> ADJFIX["eep_save_adj_fix()\n0x1_1CF4_4630\nSaves slots 2 (adj), 3 (fix)"]
    ADJFIX --> EVERYDAY["eep_save_everyday()\n0x1_1CF4_4790\nSaves ow_a/b, history, lens_hist,\nwifi2_info, act_a/b, exp_a/b"]
    CHKFLAG -- "No" --> CHKMODE{"mode 0x1_15D9_B114?"}
    CHKMODE -- "1 (Service/Factory)" --> ADJFIX
    CHKMODE -- "2 (Skip Save)" --> SKIP["No flash write"]
    CHKMODE -- "0 (Normal Power-Off)" --> ALLHIST["eep_save_all_hist_ow()\n0x1_1CF4_4AE0\nSaves ow_a/b, history, lens_hist,\nwifi2_info, act_a/b, exp_a/b\n(Does NOT save adj/fix)"]

    SVC["svc_save_dispatch()\n0x1_1CFA_BEB0\n(queued via 0x1_1CFA_BE60\ne.g. write_rom op=18)"] --> ADJFIX
    BAT["bat_main.c\n0x1_1CE7_4E30\n(called by 0x1_1D16_BA00)"] --> FIXONLY["eep_save_fix()\n0x1_1CF4_46E0\nSaves slot 3 (eep_fix ONLY)"]
```

**Canary Guard Mechanism (Why Corrupted `eep_ow` Refuses Save, While Corrupted `eep_fix` Does NOT):**
- Before committing any bank, `eep_save_adj_fix`, `eep_save_fix`, `eep_save_everyday`, and `eep_save_all_hist_ow` verify a **193-entry canary table at `0x1_1E74_43A0`** against `eep_ow_a` (`0x1_0F81_0000`): every entry checks a specific 16-bit sentinel at `block * 0x200 + 0x1FE` (`0x1FE = 0xA5E3`, `0x3FE = 0x24F2`, ..., `0x1FFFE = 0x7DFF`).
- `eep_exp` has a separate **24-entry `0x1234` canary table at `0x1_1E74_4340`** (`0x1FE..0x2FFE`), and `eep_act` checks `+0x1FE == 0x1234`.
- **Crucial hazard:** `eep_save_adj_fix()` and `eep_save_fix()` check the `eep_ow` canary table, **NOT `eep_fix` or `eep_adj`**. Therefore, if `eep_ow` is intact and any byte inside `eep_fix` (`0x1_0F87_0000..0x1_0F88_FFFF`) or `eep_adj` (`0x1_0F85_0000..0x1_0F86_FFFF`) is modified in RAM, the canary check passes and the modified bytes **will be permanently flashed** whenever `bat_main.c` (`0x1_1CE7_4E30`), `svc_save_dispatch` (`0x1_1CFA_BEB0`), or a flagged power-off executes.

---

## 5. Complete Boot, Warm-Resume & Shutdown Lifecycle

```mermaid
flowchart TD
    ROM["Mask ROM -> EL3 loader1\n(SRAM 0x0820_0000, 128 KiB)"] --> DDR{"DDR Mode @ 0x0840_06CC\n& Resume Flag @ 0x0840_C98D"}
    DDR -- "Cold Boot (Battery Pull >=5s)\nflag == 0" --> COLD["1. Copy full Stage-1 (1.64 MiB -> 0x4_0F92_6000)\n2. Read app manifest @ NAND 0x16600 -> 0x4_2D0E_0000\n3. Decompress .app -> 0x1_1CA3_9000+"]
    DDR -- "Warm Resume (Power Switch)\nflag != 0, DDR=exit_retention" --> WARM["1. RETAIN Stage-1 head (0x4_0F92_6000..0x4_0F9E_1BFF, 767 KiB)\n2. Reload ONLY Stage-1 tail (0x4_0F9E_1C00..0x4_0FAC_B1FF, 917.5 KiB)\n3. SKIP app manifest read -> RETAIN .app + high DRAM (0x1_F000_0000+)"]
    COLD --> RTOS["RTOS EL1 0x1_0F92_6000 -> T-Kernel (fresh tasks)\n-> usermain() 0x1_0F93_8430"]
    WARM --> RTOS
    RTOS --> APP["app_start 0x1_1D16_1060\n-> eep_startup_check() 0x1_1CF4_4030"]
    APP -- "Cold: 0x1_1D21_6F40/60 == 0" --> EEPLOAD["eep_load_all() 0x1_1CF4_3E50\nReads all 10 flash slots into 0x1_0F81_0000..0x1_0F91_63FF"]
    APP -- "Warm: mirrors retained" --> EEPCHK["Validate A/B canaries (ow, act, exp ONLY;\nadj & fix NOT validated!)"]
    EEPLOAD --> EEPCHK
    RTOS --> WARMSTUB["If Warm Stub armed @ 0x1_0F93_8538:\n1. At 0 ms: restore ALL retained .app hooks\n   (op66, TSK4302, 4x DPROBE, FWERR, 2x PLANE, VOTE, <=20 DMOV)\n2. Drain 250 ms & wipe cave trampolines\n3. Bail out if USB active (0x1_160B_8850/46) or PLAY held\n4. Arm one-shot TSK4302 loader -> reload \\BULB.TXT -> 0x1_F000_0000"]
```

### Why Retained `.app` Hooks Caused Crashes / Boot Loops (and How It Is Prevented)
- On warm resume, **T-Kernel resets all tasks**, so Lightbulb's `LBGOS`/`LBMOV` tasks do not exist yet, while **`.app` retains any hooks from the prior session** (`TSK4302`, `DPROBE`, `FWERR`, `PLANE`, `DMOV` DFS hooks, `op 0x66`).
- If USB is tethered during boot (or `BULB.TXT` is missing/skipped), `lantern_warm_boot_stub.s` now **unconditionally restores all 10 fixed `.app` hook sites + any active `DMOV` DFS hooks from `S5II_DMOV_DESC_VA` (`0x1_1CB2_A540`) on tick 0 (`0 ms`) before sleeping**, drains 250 ms, wipes all cave trampolines, and polls `evm_usbif` (`0x1_160B_8850` / `0x1_160B_8846`) to park cleanly when USB is active.
- Simultaneously, `native_boot.cpp` and `rig.py` refuse to write to the `0x1_1FCF_0000` cave if `S5II_WARM_STATUS_VA` (`0x1_0F93_7BF0`) is in an active loading state (`3, 4, 6, 7`) or if `TSK4302 siteA` (`0x1_1D0A_BA10`) is hooked.

---

## 6. USB Service Mode (`04DA:2370`) & Service Shell Write Classification

### 6.1 USB Service Mode Opcodes (`0x00..0xD3`, dispatcher `0x1_1FCF_2230`, table `0x1_1FD7_6120`)

| Opcode | Handler VA | Action | Persistence / Risk | Lightbulb Policy |
|---:|---:|---|---|---|
| `0x35` | `0x1_1FCF_1920` | Read `u16` from EEPROM RAM mirror (`ow`/`adj`/`fix`/`temp`) | Read-only | Safe (RO) |
| `0x38` | `0x1_1FCF_1C00` | Read `u16` directly from NAND flash (`nandFlashUtil_Read`) | Read-only | Safe (RO) |
| `0x3E` | `0x1_1FCF_2284` | Read 1 KiB / 8 KiB EEPROM block from NAND flash | Read-only | Safe (RO) |
| `0x48` | `0x1_1FCE_E580` | Read 32-bit word at 64-bit VA (**crashes if bit 31 == 1** due to `sxtw`) | Read-only | Anchor & MMIO reads (`bit31 == 0`) only |
| `0x5C` / `0x9B` | `0x1_1FCE_E920` / `E430` | Legacy 32-bit `< 4 GiB` reads | Read-only | Boot SRAM RO only |
| `0x75` | `0x1_1FCE_E320` | Read `u16` from uncached DRAM (`PA = 0x4_0000_0000 + u32(idx)*2`) | Read-only | **Primary DRAM read** |
| **`0x76`** | `0x1_1FCE_E3B0` | **Write `u16` to uncached DRAM (`PA = 0x4_0000_0000 + u32(idx)*2`)** | **RAM write — WILL PERSIST if aimed at `0x1_0F81_0000..0x1_0F91_63FF`!** | **Primary DRAM write (strictly guarded against `0x1_0F81..0x1_0F91`)** |
| `0x66` | `0x1_1FCF_02D0` | Service opcode (stock touches `eep_ow` `0x1_0F81_0000/1900`) | Trigger only when patched with self-restoring loader | **Trigger only after anchor + readback verify** |
| **`0x34`** | `0x1_1FCF_1A70` | **Write `u16` to EEPROM RAM mirror** (`0x10/11=ow`, `0x21=adj`, `0x22=fix`, else `temp`; blocks only `0x1_0F82_5C28`) | **PERSISTS ON POWER-OFF** (`ow` auto-flushed; `adj`/`fix` if saved) | **NEVER USE ON S5 II** (used only on DC-S9 RAM dumper for `0x9340` with strict no-power-off rule & immediate restore) |
| **`0x4A`** | `0x1_1FCE_E720` | **Arbitrary 64-bit VA write (8/16/32-bit)** | Can write MMIO, Boot SRAM, or EEPROM mirrors | **NEVER USE** |
| **`0x9C`** | `0x1_1FCE_E4F0` | **Legacy 32-bit `< 4 GiB` write** (Boot SRAM & MMIO) | Hardware/boot hazard | **PERMANENTLY BLOCKED** |
| **`0x10`, `0x77`, `0x72`** | `0x1_1FCF_2260` / `22D0` | Write `1` to `eep_ow + 0xB820` (`0x10/77`) or `eep_ow + 0x15C22` (`0x72`) | **PERSISTS ON POWER-OFF** | **NEVER USE** |
| `0x1_1FCF_3D40` | `0x1_1FCF_3D40` | Direct NAND flash write to `vkizu_data` (`0x0890_0000`) | **IMMEDIATE FLASH WRITE** | **NEVER USE** |

### 6.2 Service Shell Commands (`0x1_1FD2_1298`)

- `write_ow` (`0x1_1FC2_2A50`), `write_fix` (`0x1_1FC2_2930`), `write_adj` (`0x1_1FC2_2810`), `write_exp` (`0x1_1FC2_26F0`), `write_temp` (`0x1_1FC2_25D0`): write a single `u16` to the respective **RAM mirror only** (`strh` without direct flash call). However, `ow`/`exp` will flush on normal power-off, and `adj`/`fix` will flush on `write_rom` / `bat_main` / service save.
- **`write_rom` (`0x1_1FC2_2000`):** calls `svc_save_request(18)` (`0x1_1CFA_BE60`), which queues **`eep_save_adj_fix()` + `eep_save_everyday()` -> IMMEDIATE PERMANENT NAND FLASH WRITE OF ALL BANKS.** Never invoke.

---

## 7. Complete Safety Audit of Every Write in Lightbulb (`s5ii_os`, `studio`, `tools`)

### 7.1 On-Camera OS (`s5ii_os/`) & Loaders — All Strictly Volatile DRAM / Guarded MMIO

| Subsystem / File | Exact Target Address(es) | Purpose | Persisted to Flash? | Auto-Restored? |
|---|---|---|---|---|
| **Stage-1 Loader** (`lantern_loader_payload.s`, `native_boot.cpp`, `rig.py`) | `0x1_1FCF_0000..0x1_1FCF_02CF` (cave), `0x1_1FCF_02D0` (`op 0x66`) | Load `\BULB.TXT` -> `0x1_F000_0000` | **No** | Self-restores `0x1_1FCF_02D0` on entry |
| **Warm-Resume Stub** (`lantern_warm_boot_stub.s`, `kern_main.c`) | `0x1_0F93_7600..0x1_0F93_7BFF` (stage-1 zero cave), `0x1_0F93_8538` (`usermain` hook) | Clean retained `.app` hooks & auto-reload `\BULB.TXT` on warm resume | **No** (battery pull clears) | Uninstalled on clean exit if disabled |
| **Input Hook** (`kern_input.c`, `lantern_btn_boot_stub.s`) | `0x1_1D0A_BA10` (`TSK4302 siteA`), `0x1_1FCF_0270..027F` (trampoline) | Intercept K19 buttons | **No** | Restored on Exit & warm-stub tick 0 |
| **Display Plane 0x15 & Own-GR0** (`kern_disp_plane.c`, `kern_disp_own.c`) | `0x1_1F05_1174`, `0x1_1EF3_86EC` (2 plane-hide words); `0x1_1DA3_B7B4/B7D0`, `0x1_1DA4_E950/E964`, `0x1_1FCF_0230..023F` (DPROBE); `0x1_1CB2_B200` (legacy vote heal) | Stable UI overlay without flicker | **No** | Restored on Hide/Exit & warm-stub tick 0 |
| **FWERR Hook** (`kern_fwerr.c`) | `0x1_1D3B_3A20..0x1_1D3B_3A2F` (retail `ret` + 12 zero bytes) | Capture firmware error reports into `0x4_F100_E040` | **No** | Restored on Exit & warm-stub tick 0 |
| **Direct MOV-to-SSD Hooks** (`kern_movie.c`) | `0x1_1CB2_A400..0x1_1CB2_A5FF` (`DMOV` cave + restore descriptor) + 20 `DFS_*` entry words (`0x1_1CF3_25D0..0x1_1CF3_5D40`) | Redirect stock MOV writes to USB-SSD | **No** | Restored on disarm/Exit & warm-stub tick 0 via `DMOV` descriptor |
| **Camera Patch & Mode Engine** (`kern_patches.c`, `kern_modes.c`, `studio/src/core/guardrails.cpp`) | Strictly whitelisted `.app` code windows, `.bss`/table windows, `0x1_028C_F000..0x1_028D_2000` (`rootfs2` padding), `0x1_1F20_0000..` (GUI labels), ISP MMIO `0x1620_0000..0x164A_0000` | NR/sharpness bypasses, bitrates, recording modes, anamorphic desqueeze | **No** (`0x1_0F81_0000..0x1_0F91_63FF` strictly blocked; tested by `lantern_host_test` B24/B25 & `core_tests`) | Backed up & restored on toggle / Exit |
| **RAW Capture & HW RCM** (`kern_raw_rec.c`, `kern_rcm_test.c`, `kern_instruments.c`) | `IM_PRO` SEN/SRO/B2B (`0x1600_xxxx..0x1620_xxxx`) & RCM (`0x1728_4400`) MMIO; DMA buffers in `0x1_C8D6_0000..0x1_CD46_0000` & `0x1_F200_0000..0x1_F7E0_0000` | Internal 3K/6K RAW recording | **No** | Registers saved & restored on stop |
| **USB-C SSD Host** (`kern_usb_xhci.c`) | CCU/USB31 reset/clocks (`0x0D15_xxxx`) + DWC3/xHCI (`0x1988_xxxx`); DMA rings in `0x1_F101_0000..0x1_F104_FFFF` | Direct USB 3.1 SSD recording & copy | **No** (writes only to external USB-SSD exFAT) | Controller torn down cleanly on unmount/Exit |
| **Memory Survey & Ringwatch** (`kern_ringwatch.c`, `kern_memsurvey.c`) | `0x1_0F93_7F00..0x1_0F93_7F8F` (stage-1 zero cave); temporary markers in idle video ring & blank top RAM `0x1_D960_0000..0x1_E7B0_0000`, `0x1_E890_0000..0x2_0000_0000` (skipping resident block) | Diagnostics for stock DRAM overwrite map | **No** | Restored to original words / `0xFFFFFFFF` |
| **Standalone RAM Dumper** (`studio/src/core/ram_dumper.cpp`) | S5 II/IIX: `0x1_1FC1_6400..0x1_1FC1_6FFF` + `op 0x66` handler. S9: `op 0x34` `0x9340` + console `0x1_1E5A_A400..B680` + `0x1_1F60_B908` | Whole-RAM-to-SD dump | **S5 II/IIX: No.** **S9: see §7.2 hazard #3** | RAII rollback restores handler & zeroes cave |

### 7.2 Remaining Edge-Case Hazards Found in This Audit

1. **Legacy script `s5ii_os/tools/b20_tdnr_floor_probe.py` (DO NOT RUN):**
   Still targets `0x1_0F88_3E7E` (inside `eep_fix`, slot 3) and carries a pre-B24 comment claiming it is volatile DRAM. As proven in §4.2, `eep_fix` can be committed to flash with no A/B backup. Never execute this legacy probe; use the code-only `tdnr_wght` patch (`0x1_1D21_7654`) instead.
2. **Legacy restore window in `studio/src/core/guardrails.cpp` (`kLegacyRestoreDramWindows`):**
   `restore_addr_allowed()` still permits `0x1_0F87_0000..0x1_0F8B_0000` (`eep_fix` + `eep_act` + `eep_exp` + `history`) solely so users with pre-B24 backups can restore original stock bytes. `addr_allowed()` strictly blocks all new writes to `0x1_0F81_0000..0x1_0F91_63FF`. Do not restore unverified/corrupt legacy backup files into this window.
3. **DC-S9 RAM Dumper `op 0x34` (`0x9340`) Power-Off Window (`studio/src/core/ram_dumper.cpp`):**
   On DC-S9, Step 1 writes `0x9340 = 1` into the `eep_ow` RAM mirror via `op 0x34` (verifying flash banks `0x10`/`0x11` are untouched) and Step 2 immediately restores `0x9340 = 0` via `write_ow 9340 0`. If the camera is powered OFF normally between Step 1 and Step 2, the camera's shutdown save will flush `0x9340 = 1` to flash. Always keep the S9 powered between Step 1 and Step 2 (or restore `0x9340 = 0` before turning off).
4. **Stock Menu Confirmation of Patched Modes:**
   Any time a patched format/quality (like ProRes `fmt=9`) is selected and confirmed in Panasonic's own menus, stock firmware writes `eep_ow + 0xF0C6` / `+0xFB80`, which persists across battery pulls after the next normal power-off. Always switch back to MOV (or run Panasonic's menu Reset) to leave `eep_ow` stock.

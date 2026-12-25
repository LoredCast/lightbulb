# DC-S5 II (`MC8223`, FW 3.7) — Verified NAND Flash Safety Tiers, FTL Architecture, Reversibility & No-SD-Card Boot Invariants

**Classification:** 100% static-verified offline safety & reliability analysis of S5 II FW 3.7 dumps (`rtdump.elf`, `s5ii_08200000_256k.bin`, `s5ii_08400000_64k.bin`, `SVCWIN.BIN`). Zero camera writes executed; no flash-writing code or protection-bypass procedures.

**Companion doc:** [MEMORY_BOOT_AND_FLASH_WRITE_MAP.md](MEMORY_BOOT_AND_FLASH_WRITE_MAP.md) (RAM map, EEPROM flush call graph, USB Service Mode opcodes, and Lightbulb volatile-write audit).

---

## 1. Executive Summary (Verified Verdict)

1. **Zero A/B Boot Slots & Unified Software Recovery Dependency:**
   The S5 II has **no A/B failover** for its boot chain (`loader1`, Boot Header, RTOS Stage-1, DDR PHY `slot[7]`, LZ4 core `program`, Postboot overlays `Table 1`/`Table 2` including `SVCWIN.BIN`, or the 5 Core 3 Linux partitions). Both **USB Service Mode (`04DA:2370`, via Linux `usbd` + `Table 1[4]` `SVCWIN.BIN`)** and **stock `.UPD` SD reflashing (via Linux `mmc0` + `dfs`)** require the entire chain to boot cleanly. Corrupting any Tier 0 region destroys every software recovery path simultaneously.
2. **The `part[0]` `+0x20000` (128 KiB) Hardware Offset Shift (`PROVEN`):**
   Every call to `nandFlashUtil_*` passes `part_idx = 0`, and the NAND HAL (`0x1_1DA1_C720`/`C610`) adds `part[0].start_sec = 0x100` (`+0x20000` bytes). Thus every `nandFlashUtil` offset `off` maps to **FTL byte offset = `off + 0x20000`**, and `part[0]` hard-clamps at `0x0EFE_0000` (FTL `0x0F00_0000`).
3. **Complete 250 MiB Flash Map — ALL 46 `nandFlashUtil_Read` Callers & Both Postboot Tables Resolved (`PROVEN`):**
   - `program` (`part[0]+0x02CC_0000 .. 0x0619_FFFF`, 52.875 MiB) is **16.0 MiB LZ4 core `.app`** (`0x02CC_0000..0x03CB_FFFF`) followed immediately by **36.875 MiB of uncompressed postboot overlays** (`Table 1[0..4]` @ `0x1_1E84_29E0` + `Table 2[0,2,4]` @ `0x1_1E84_2AA0`), ending at the exact start of `eep_ow_a` (`0x061A_0000`). **`Table 1[4]` (`part[0]+0x04B2_0000`, 1.75 MiB -> `0x1_1FC1_6000..0x1_1FDD_5FFF`) holds `SVCWIN.BIN` (`04DA:2370`) uncompressed on flash.**
   - Active read-only firmware blocks also occupy `part[0]+0x0932_0000..0x0945_FFFF`, `0x09F0_0000..0x09F5_FFFF`, and `0x0A30_0000..0x0AB3_FFFF`.
   - `loader1` (`0x0820_1E58`/`1EC0`) actively reads/writes **`part[1]` block 0 (`FTL 0x0F00_0000..0x0F01_FFFF`, 128 KiB)** for LPDDR4 quickboot training.
4. **Stock `.UPD` Reflash CANNOT Reverse a FW 3.7 Change (`PROVEN` at `0x1_1D1F_12A4..12B8`):**
   Panasonic's updater checks `file_version > current_version` (`cmp w0, w1; b.le reject`) and **rejects re-flashing stock `S5m2_V37.bin` over FW 3.7**. True 100% easy reversibility therefore **must** rely on: (a) an exact SHA-256 backup of the original stock 128 KiB block(s), (b) keeping **USB Service Mode (`04DA:2370`) unconditionally reachable**, and (c) a verified readback-checked software restore (on-camera + USB `04DA:2370`), with future higher official `.UPD` releases (V3.8+) as an additional full-image reset.
5. **What It Takes for a Flash-Resident SD Loader to Always Boot Without SD, Survive Bad Payloads, Keep Service Mode Reachable, and Stay 100% Reversible:**
   See **§5 & §6** for the exact architecture, the Stage-1 FTL Block 1 trade-off (`0x1_0F93_7600` + `0x1_0F93_8538` share Block 1 with the 512 B Boot Header & EL1 vectors!), and the **2 remaining read-only verifications** needed before zero unknowns remain on physical hardware.

---

## 2. Physical NAND Hardware, CoW FTL & Partition Geometry (`PROVEN`)

Verified directly from `loader1`'s Boot SRAM NAND struct (`0x0840_3EB4`), the runtime RTOS NAND HAL struct (`0x1_17CD_69F8`, pointer `0x1_1DA1_C828`), `FTL_write` (`0x1_1DB1_7B70`), `FTL_write_core` (`0x1_1DB1_6960`), `FTL_write_partial_block` (`0x1_1DB1_6340`), `FTL_erase` (`0x1_1DB1_7940`), and `FTL_boot_scan` (`0x1_1DB1_5718..5D00`):

### 2.1 Raw Chip & Software FTL Parameters

| Parameter | Proven Value | Source Address | Meaning |
|---|---:|---|---|
| Controller MMIO | `0x1980_0000` | DTB `nand-controller@19800000` (`disabled` in Linux) | Cadence NAND controller, owned exclusively by `loader1` & RTOS |
| Page size | `0x800` (2,048 B) | `[struct + 0x44]` | 4 × 512 B sectors per NAND page (`+0x50 = 4`) |
| Pages per block | `0x40` (64) | `[struct + 0x48]` | `64 × 2,048 B = 128 KiB` physical erase block |
| Sectors per block | `0x100` (256) | `[struct + 0x4C]` | `256 × 512 B = 128 KiB` (`0x20000` B) |
| Total physical blocks | `0x800` (2,048) | `[struct + 0x54]` | **256.0 MiB** raw NAND chip (2 × 1,024-block zones) |
| FTL usable logical blocks | `2,000` (`2 × 1,000`) | `0x1_1DB1_794C..7978`, `0x1_1DB1_86B0` | **250.0 MiB (`0x0FA0_0000`)** logical address space; **48 spare blocks (6.0 MiB)** for bad-block retirement & CoW pool |

### 2.2 Hardware Partition Table (`part[0..3]`) & The `+0x20000` Shift

| Partition | `start_sec` | `count_sec` | FTL Byte Range | Size | Access Path & Owners |
|---|---:|---:|---|---:|---|
| *(Raw Block 0)* | `0x00000` | `0x00100` | `0x0000_0000..0x0001_FFFF` | 128 KiB | **Outside `part[0]`.** Mask ROM loads `loader1`. Written ONLY by `.UPD` updater via `nand_hal_raw_write` (`0x1_1DA1_C980`) / `nand_hal_raw_erase` (`0x1_1DA1_C9A0`). |
| **`part[0]`** | `0x00100` | `0x77F00` | `0x0002_0000..0x0EFF_FFFF` | 239.875 MiB | **All RTOS APIs (`nandFlashUtil_*`, `eep_*`, `storage`, postboot loader, `.UPD`, Linux loader) pass `part_idx = 0`.** HAL adds `+0x100` sectors (`+0x20000` B) and rejects `off >= 0x0EFE_0000` with `EINVAL (3)`. |
| **`part[1]`** | `0x78000` | `0x05000` | `0x0F00_0000..0x0F9F_FFFF` | 10.00 MiB | **Block 0 (`0x0F00_0000..0x0F01_FFFF`, 128 KiB)** is read/written by `loader1` (`0x0820_1E58`/`1EC0`, struct `[0x0840_0230] = 0x0840_C974`) for **LPDDR4 quickboot training** (4× readback `memcmp` retry). Blocks `1..79` (`0x0F02_0000..0x0F9F_FFFF`, 9.875 MiB) have **0 callers** in `loader1` or RTOS `.app`. |
| `part[2]`, `part[3]` | `0x7D000` | `0` | — | 0 B | Unused (`count_sec = 0`). |

### 2.3 FTL Copy-on-Write & Torn-Write Power-Loss Recovery (`100% PROVEN`)

Disassembly of `FTL_write_core` (`0x1_1DB1_6960`), `FTL_write_partial_block` (`0x1_1DB1_6340`), and `FTL_boot_scan` (`0x1_1DB1_59F8..5D00`) proves:

1. **Both full-block AND partial-block overwrites are 100% Copy-on-Write atomic within a single 128 KiB block:**
   - Acquires OSAL mutex (`0x1_1CA3_6854`) and HAL semaphore (`0x1_1DA1_C550`).
   - Allocates a fresh erased physical block `new_pbn` from the zone's free pool (`0x1_1DB1_4200`). If none available (`0xFFFF`), returns `-3` leaving `old_pbn` untouched.
   - Reads `old_pbn` OOB generation counter `[oob+3]` (`0x1_1DB1_4520`) and stamps `(lbn, (old_gen + 1) mod 0xFE)` into `new_pbn`'s OOB header.
   - For partial-block writes (`0x1_1DB1_6340..6778`), copies untouched prefix pages (`0..start-1`) from `old_pbn` -> `new_pbn` (`0x1_1DB1_4FB0`), writes modified pages (`0x1_1DB1_4D50`), and copies untouched suffix pages (`end..63`) from `old_pbn` -> `new_pbn` (`0x1_1DB1_6674`).
   - **Only after all 64 pages of `new_pbn` finish programming cleanly** does the FTL update `L2P[lbn] = new_pbn` (`0x1_1DB1_8860` / `0x1_1DB1_6688`) and **then** erase `old_pbn` (`0x1_1DB1_4150` / `0x1_1DB1_6690`). On any write error, `new_pbn` is retired/erased and retried while `old_pbn` stays intact.
2. **Boot-time torn-write resolution (`0x1_1DB1_5A58..5B64`):**
   - If power fails between programming `new_pbn` and erasing `old_pbn`, `FTL_boot_scan` finds two physical blocks claiming the same `lbn`.
   - It reads **every single page `0..63` of BOTH blocks** (`0x1_1DB1_48A0` in loop `w23 = 0..63`, verifying ECC & program completion) and extracts each block's OOB generation `[oob+3]`.
   - Any partially written block (`w23 != 64` at `0x1_1DB1_5B00`) is immediately rejected and erased (`0x1_1DB1_5CC4`), keeping the complete block.
   - If both blocks pass all 64 pages, the newer generation wins and the older block is erased.
3. **What is NOT power-loss atomic:**
   - Calling `nandFlashUtil_Erase` (`0x1_1D20_5110`) before `Write` (`FTL_erase` immediately erases `old_pbn` and sets `L2P = 0xFFFF`).
   - Multi-block writes spanning `>= 2` 128 KiB blocks (`> 0x20000` or crossing a `0x20000` boundary).
   - Raw block 0 (`loader1`, written via `nand_hal_raw_erase` + `nand_hal_raw_write`).

### 2.4 `loader1` <-> RTOS FTL Cross-Compatibility & Cold-Boot Order (`100% PROVEN`)

- **Identical FTL library in `loader1` and runtime RTOS:** Disassembly of `loader1` (`0x0820_5E08` -> `0x0820_A978`, `0x0820_5ED8` write) confirms the exact same `part[0..3]` geometry (`start_sec = 0x100` / `0x78000`), the exact same `0x3E8` (`1,000` blocks/zone) overprovisioning (10 code sites in `loader1`), and the exact same `0x1F40` (`8,000`) L2P table stride (29 code sites in `loader1`). A single-block CoW update written through runtime RTOS `FTL_write` is read cleanly by `loader1` on the next cold boot.
- **Zero hidden checks on Stage-1 Block 1:** `loader1` (`0x0820_2130..22BC`, `0x0820_22DC`, `0x0820_1DF4`) performs zero CRC/hash checks on Stage-1 (`slot[0]`), and static xref scans across all of Stage-1 and `.app` confirm **0 references** to `0x1_0F93_7600..0x1_0F93_7F8F`.
- **Cold-boot `.app` decompression completes BEFORE `0x1_0F93_8538`:** `stage1_app_decompress` (`0x1_0F95_8060`) is called at `0x1_0F93_8440` (top of `usermain()`), before `usermain()` spawns `app_start` (`0x1_0F93_8530`) and before `0x1_0F93_8538`. Thus `.app` (`0x1_1CA3_6000..0x1_1EDB_5FFF`) is already decompressed in DRAM on both cold boot and warm resume when `0x1_0F93_8538` runs.

---

## 3. Boot-Chain Verification, Failure Modes & Recovery Surfaces (`PROVEN`)

### 3.1 Exact Cold-Boot vs. Warm-Resume Sequence & Failure Behavior

| Boot Stage | Verified Code Address | Integrity / Decompression Check | Behavior on Failure | Recovery Possible? |
|---|---|---|---|---|
| **EL3 `loader1`** | `0x0820_2130..22BC` | Reads `part[0]` sec `0` (boot header), DDR PHY `slot[7]`, `part[1]` blk 0 DDR training, Stage-1 `slot[0]` (cold: full `0xD29` secs -> `0x4_0F92_6000`; warm: tail `0x72B` secs -> `0x4_0F9E_1C00`), and on cold boot reads `program` manifest (`part[0]` sec `0x16600`) + LZ4 core payload -> `0x4_2D0E_0000`. **Zero boot-time signature or CRC check on Stage-1 or `program`.** | Every single read/DDR/handoff failure enters an **infinite spin `b .`** (`0x0820_2138`, `2164`, `21A4`, `2218`, `2288`, `2298`). | **NONE** (hard brick). |
| **Stage-1 `.app` LZ4 Decompressor** | `0x1_0F95_8060..80E0` | On cold boot (`[0x4_0008_0108] == 0`), calls **`LZ4_decompress_safe`** (`0x1_0F95_80E0`) from `0x1_2D0E_0000` -> `0x1_1CA3_6000` (cap `0x238_0000`, ending `0x1_1EDB_5FFF`) and checks returned length == `[0x4_0008_0100]`. | Decompress error (`w0 <= 0`) -> **`b 0x10f9580d0`**; length mismatch -> **`b 0x10f9580cc`** (infinite hang). | **NONE.** 1 bad byte in LZ4 core = permanent cold-boot brick. |
| **Stage-1 `usermain()` -> `app_start`** | `0x1_0F93_84FC..8544` | Spawns `app_start` (`0x1_1D16_1060`) as an **independent T-Kernel task** (`0x1_0F93_8530`), then stock `usermain()` calls `osal_slp_tsk(-1)` (`0x1_0F93_8538`) and sleeps forever. | If code at `0x1_0F93_8538` faults synchronously or spins without yielding on Core 0, `app_start` can stall/crash before USB/Linux starts. | **NONE** if `app_start`/Linux never starts. |
| **Postboot Overlay Loader (`Table 1` & `Table 2`)** | `0x1_1D1E_5950..5A60` | Reads uncompressed overlays via `nandFlashUtil_Read` (`Table 1[0..4]` @ `0x1_1E84_29E0`, `Table 2[0,2,4]` @ `0x1_1E84_2AA0`) and checks `"LOAD"` magic (`0x44414F4C` at `0x1_1D1E_5998`). **`Table 1[4]` loads `SVCWIN.BIN` (`0x1_1FC1_6000..0x1_1FDD_5FFF`).** | Returns `0` (error) to `0x1_1D1E_A9A0` -> calls firmware error handler `0x1_1CA3_7424`. If `Table 1[4]` fails, **`04DA:2370` Service Mode handlers never load!** | **NONE** if `Table 1[4]` (`SVCWIN`) fails. |
| **Core 3 Linux Loader** | `0x1_1D1F_2580..27E0` | Reads boot header (`part[0]` sec `0`) and copies `slot[2..6]` (`zboot`, `Image.gz`, DTB, `rootfs1`, `rootfs2`) into RAM. | Corrupt gzip/DTB/SquashFS prevents `nwa`, `usbd`, and `dfs` from starting. | **NONE.** Both USB `04DA:2370` (`usbd`) and SD `.UPD` (`dfs`) run on Core 3 Linux! |
| **Stock `.UPD` Version Check** | `0x1_1D1F_12A4..12B8` | Compares `.UPD` u16 version against current FW version (`0x0370` for V3.7): `cmp w0, w1; b.le 0x11d1f1540`. | **Rejects same-version (`V3.7` -> `V3.7`) and downgrades** with error `0x8000_0064`. | Only a **higher** official `.UPD` (V3.8+) flashes via standard SD update. |

---

## 4. Complete Zero-Overlap 250 MiB Flash Map & 5-Tier Safety Classification (`PROVEN`)

Every single one of the **46 `nandFlashUtil_Read` callers** (43 immediate + 3 dynamic: `Table 1`, `Table 2`, `.UPD` stream), **26 `nandFlashUtil_Write` callers**, **5 `nandFlashUtil_Erase` callers**, and all `loader1` NAND reads/writes are accounted for below with zero overlaps:

| Tier | FTL Byte Range | HAL Address | Size | Contents & Proven Accessors | Recoverability if Corrupted |
|---|---|---|---:|---|---|
| **Tier 0** | `0x0000_0000..0x0001_FFFF` | *(raw blk 0)* | 128 KiB | `loader1` (EL3) | **HARD BRICK** (no software recovery) |
| **Tier 0** | `0x0002_0000..0x0002_01FF` | `part[0]+0x0000_0000` | 512 B | Boot header / 8-slot load table *(shares FTL Block 1 with Stage-1 head!)* | **HARD BRICK** |
| **Tier 0** | `0x0002_0200..0x001C_53FF` | `part[0]+0x0000_0200` | 1.64 MiB | RTOS Stage-1 (`slot[0]`, vectors + T-Kernel + LZ4 decompressor + `usermain`) | **HARD BRICK** |
| **Tier 0** | `0x001C_5400..0x01D0_4BFF` | `part[0]+0x001A_5400` | 27.25 MiB | Core 3 Linux: `zboot`, `Image.gz`, DTB, `rootfs1`, `rootfs2` (`slot[2..6]`) | **HARD BRICK** (kills `usbd` + `dfs`) |
| **Tier 0** | `0x01D0_4C00..0x01D4_EBFF` | `part[0]+0x01CE_4C00` | 296 KiB | DDR PHY firmware (`slot[7]`, read by `loader1` `0x0820_1F8C`) | **HARD BRICK** |
| *Physically Empty* | `0x01D6_0000..0x02CD_FFFF` | `part[0]+0x01D4_0000` | 15.500 MiB | **PROVEN EMPTY ON LIVE CAMERA (`FLASHPRB.TXT`):** 124/124 blocks `all_ff`, `data=0` | Safe read-only verified blank |
| **Tier 0** | `0x02CE_0000..0x03CD_FFFF` | `part[0]+0x02CC_0000` | 16.00 MiB | `program` core **LZ4** `.app` + manifest (`0x1_1CA3_6000..0x1_1EDB_5FFF`) | **HARD BRICK** (1 bad byte -> LZ4 `b .`) |
| **Tier 0** | `0x03CE_0000..0x04CF_FFFF` | `part[0]+0x03CC_0000` | 16.125 MiB | Postboot `Table 1[0..4]` uncompressed overlays (**`[4]` @ `0x04B2_0000` = `SVCWIN.BIN`**) | **HARD BRICK** if `[4]` (`SVCWIN`) or core breaks |
| **Tier 0/2** | `0x04D0_0000..0x061B_FFFF` | `part[0]+0x04CE_0000` | 20.75 MiB | Postboot `Table 2[0,2,4]` uncompressed overlay data (ends exactly at `eep_ow_a`) | Breaks `.app` overlays / Service Mode |
| **Tier 3** | `0x061C_0000..0x061F_FFFF` | `part[0]+0x061A_0000` | 256 KiB | `eep_ow_a` / `eep_ow_b` (193-canary A/B user settings) | A/B failover; Menu Reset |
| **Tier 1** | `0x0620_0000..0x0623_FFFF` | `part[0]+0x061E_0000` | 256 KiB | **`eep_adj` + `eep_fix` (factory calibration/config, NO A/B, NO canary!)** | **IRREPLACEABLE** without unit backup |
| **Tier 3** | `0x0624_0000..0x0635_FFFF` | `part[0]+0x0622_0000` | 1.125 MiB | `eep_act_a/b`, `eep_exp_a/b`, `history`, `lens_hist` | A/B failover / non-critical logs |
| **Tier 2** | `0x0636_0000..0x066B_FFFF` | `part[0]+0x0634_0000` | 3.375 MiB | **REAL FIRMWARE DATA (`FLASHPRB.TXT`):** 27/27 blocks non-empty (hidden stock resource/audio tables) | **DO NOT WRITE** |
| **Tier 2** | `0x066C_0000..0x087F_FFFF` | `part[0]+0x066A_0000` | 33.25 MiB | OSD / font / GUI blocks A & B | UI broken; USB `04DA:2370` still boots |
| **Tier 3/4** | `0x0880_0000..0x0889_FFFF` | `part[0]+0x087E_0000` | 640 KiB | `wifi_info` (128K), `wifi2_info` (256K), `menu_save` (256K, **Tier 4**) | Recoverable via Menu Reset |
| **Tier 1** | `0x088A_0000..0x08F1_FFFF` | `part[0]+0x0888_0000` | 6.50 MiB | **`kizu_data` (512K) + `vkizu_data` (6M, read via `0x11200<<11` at `0x1_1D3A_BD04`)** | **IRREPLACEABLE** defect maps (Pixel Refresh only partial) |
| **Tier 2** | `0x08F2_0000..0x0933_FFFF` | `part[0]+0x08F0_0000` | 4.125 MiB | **REAL FIRMWARE DATA (`FLASHPRB.TXT`):** **`"USBCHARGE"`** (`55534243 48415247 4500…`, 24 data blocks + 2 zero + 7 `0xFF`) | **DO NOT WRITE** |
| **Tier 2** | `0x0934_0000..0x0947_FFFF` | `part[0]+0x0932_0000` | 1.25 MiB | Read-only firmware blocks (`0x0932`/`0934`/`093C`, read by `0x1_1D11_4084..0C0`) | Stock data; USB `04DA:2370` still boots |
| **Tier 2** | `0x0948_0000..0x0949_FFFF` | `part[0]+0x0946_0000` | 128 KiB | `xtk` (read/written by `0x1_1CD1_D344`/`D3A8`) | Subsystem data |
| **Tier 4** | `0x094A_0000..0x09F1_FFFF` | `part[0]+0x0948_0000` | 10.50 MiB | `lut_data` (2.125M) + `lut2_data` (8.375M) — user Real Time LUTs | Boot/Service Mode completely unaffected |
| **Tier 2** | `0x09F2_0000..0x09F7_FFFF` | `part[0]+0x09F0_0000` | 384 KiB | Boot config blocks (`0x09F0..09F5`, read by `0x1_1D19_10F8..` & `0x1_1D16_1634..`) | Stock boot config; do not touch |
| **Tier 4** | `0x09F8_0000..0x0A1B_FFFF` | `part[0]+0x09F6_0000` | 2.25 MiB | `grid_data` — user custom frame markers | Boot/Service Mode completely unaffected |
| **Tier 2** | `0x0A1C_0000..0x0A31_FFFF` | `part[0]+0x0A1A_0000` | 1.375 MiB | **REAL FIRMWARE DATA (`FLASHPRB.TXT`):** **`"VPMN" ... "nano"`** (`56504d4e … 6e616e6f`, 11/11 blocks non-empty) | **DO NOT WRITE** |
| **Tier 2** | `0x0A32_0000..0x0AB5_FFFF` | `part[0]+0x0A30_0000` | 8.25 MiB | Read-only firmware blocks (`0x0A30`/`0A46`/`0A9E`, read by `0x1_1D12_6404..4C0`) | Stock data |
| **Tier 4** | `0x0AB6_0000..0x0EF9_FFFF` | `part[0]+0x0AB4_0000` | 68.25 MiB | `storage` internal camera filesystem (`0x1_1D20_5210`) | Boot/Service Mode completely unaffected |
| **Tier 4** | `0x0EFA_0000..0x0EFF_FFFF` | `part[0]+0x0EF8_0000` | 384 KiB | **PROVEN EMPTY ON LIVE CAMERA (`FLASHPRB.TXT`):** 3/3 blocks FTL-unmapped (`rc=11`, `data=0`) | Safe isolated `part[0]` tail |
| **Tier 2** | `0x0F00_0000..0x0F01_FFFF` | `part[1]+0x0000_0000` | 128 KiB | **`loader1` LPDDR4 quickboot training cache** (`FLASHPRB.TXT`: **`"MILBEAUT"`** header, 19,055 non-FF bytes) | **DO NOT TOUCH** |
| **Tier 4** | **`0x0F02_0000..0x0F9F_FFFF`** | **`part[1]+0x0002_0000`** | **9.875 MiB** | **PROVEN EMPTY ON LIVE CAMERA (`FLASHPRB.TXT`):** **79/79 blocks FTL-unmapped (`rc=11`, `data=0`)** — 0 callers in `loader1` & RTOS | **Highest isolation** (physically proven empty & outside `part[0]`) |

---

## 5. Deep Analysis: A Hypothetical Flash-Resident SD Loader — Brick Surface, No-SD Boot, Service Mode & 100% Reversibility

This section directly answers: *if a minimal SD-card loader (like Lightbulb's current volatile [lantern_warm_boot_stub.s](../../loader/lantern_warm_boot_stub.s)) were ever stored in flash, what exact mechanics make it fail-safe when the SD card is removed, when the SD payload crashes, when entering Service Mode, and when uninstalling?*

### 5.1 Exact Geometry & Trade-Off of the Stage-1 Hook Location (`FTL Block 1`)

- Stock Stage-1 (`slot[0]`, uncompressed) has a **verified 2,448-byte all-zero cave** at `VA 0x1_0F93_7600 .. 0x1_0F93_7F8F` (`0x1_0F93_7F90..7FFF` contains 87 non-zero stock bytes — **never exceed `0x1_0F93_7F8F`**).
- `usermain()`'s final instruction `0x1_0F93_8538` (`bl 0x10f93cdf0` = `osal_slp_tsk(-1)`) runs **after `app_start` (`0x1_1D16_1060`) has already been spawned as an independent T-Kernel task (`0x1_0F93_8530`)**.
- Both `0x1_0F93_7600..7F8F` (`part[0]+0x11800`) and `0x1_0F93_8538` (`part[0]+0x12738`) sit inside **FTL Block 1 (`FTL 0x0002_0000 .. 0x0003_FFFF`)**:
  - **Pro (Power-loss atomicity):** Because both sit in **one single 128 KiB FTL block**, a single HAL-locked CoW overwrite (without pre-erase) is **power-loss atomic** at the hardware FTL layer (§2.3).
  - **Con (Tier 0 blast radius during the write):** FTL Block 1 **also contains the 512 B Boot Header (`0x0002_0000..01FF`) and Stage-1's EL1 reset/exception vectors (`0x0002_0200..`)**. Any bug in constructing or writing the 128 KiB block image—or any CPU exception / infinite spin loop inside the stub itself—permanently bricks the camera (zero software recovery).
  - **Mitigation rule:** Never assemble or patch Block 1 "by hand" or via unaligned partial writes without: (1) reading the full 128 KiB Block 1 into RAM, (2) verifying its exact stock SHA-256 hash matches FW 3.7, (3) patching **only** the verified cave bytes (`+0x11800..+0x1218F`) and the single 4-byte `bl` at `+0x12738` while asserting bytes `0x0000..0x117FF` and `0x1273C..0x1FFFF` are 100% bit-identical to stock, (4) testing the exact binary image in **volatile RAM first** across cold-like/warm boots and Service Mode, and (5) saving the exact 128 KiB stock Block 1 backup off-camera before touching flash.

### 5.2 The 8 Hard Invariants Guaranteeing No-SD Boot, Bad-Payload Survival & Service Mode Reachability

```mermaid
flowchart TD
    PWR["Power ON (Cold Battery Pull or Warm Switch)\nStock loader1 -> Stage-1 -> spawns independent app_start task"] --> UMAIN["usermain() @ 0x1_0F93_8538\n(app_start + SVCWIN + Linux usbd/dfs already booting independently!)"]
    UMAIN --> CLEAN["1. Wait for .app anchors (cooperative sleep)\nRestore ALL retained .app hooks at 0 ms before anything else"]
    CLEAN --> SVC{"2. Service Mode OR USB Active\n(evm_usbif 0x1160B8850/46\nOR Service Mode latch\nOR PLAYBACK held)?"}
    SVC -- "Yes" --> PARK["PARK IMMEDIATELY\nosal_slp_tsk(-1)\n100% stock camera & 04DA:2370!"]
    SVC -- "No" --> LOCK{"3. Crash-Lockout Tripped?\n(Warm RAM status == 4/7\nOR optional Tier-4 counter)"}
    LOCK -- "Yes" --> PARK
    LOCK -- "No" --> SD{"4. Non-Blocking SD Poll\nCheck vol_A (0x1_15D4_8A38) <= 6 s\nRe-check USB/Service Mode every 250 ms!"}
    SD -- "No SD Card (vol_A == 0)\nor timeout" --> PARK
    SD -- "SD Card Present" --> FILE{"5. Open \\BULB.TXT via DFS_Open\nVerify Header Magic + FW 3.7 Anchor\n+ Bounds + Full CRC32/SHA-256"}
    FILE -- "Missing, corrupt, wrong FW,\nor bad hash" --> PARK
    FILE -- "100% Valid" --> LAUNCH["6. Mark 'attempting' BEFORE jump\nRestore TSK4302 hook BEFORE jump\nLaunch payload in isolated BG task"]
    LAUNCH -- "Payload fails / crashes" --> RECOVER["Remove SD card (or hold PLAYBACK)\n-> Next boot GUARANTEED 100% stock\n& 04DA:2370 Service Mode ALWAYS works!"]
```

1. **Invariant 1 — Complete Task Isolation from `app_start`, `SVCWIN`, and Linux (`PROVEN`):**
   Because `app_start` (`0x1_1D16_1060`) is already running in its own T-Kernel task before `0x1_0F93_8538`, the loader stub **must only sleep cooperatively (`tk_slp_tsk`)** and must **never** spin-wait, disable interrupts, or hold any stock OSAL mutex/semaphore. Even if the stub parks or errors, `app_start`, `Table 1[4]` (`SVCWIN.BIN`), `TSK1155`/`TSK1156`, and Core 3 Linux (`usbd` + `dfs`) finish booting identically to stock.
2. **Invariant 2 — Guaranteed No-SD-Card Stock Boot (`PROVEN`):**
   - Stock camera boot does not require an SD card; `vol_A` (`0x1_15D4_8A38`) stays `0` and `DFS_Open(0, ...)` (`0x1_1CF3_25D0`) immediately returns `0xA401` without hanging.
   - If the loader polls `vol_A` with a strict bounded timeout (e.g. `<= 6 s`) and exits straight to `osal_slp_tsk(-1)` when `vol_A == 0`, then **removing the SD card guarantees 100% stock boot on EVERY cold or warm power-on**, even if the SD payload (`\BULB.TXT`) is completely broken or crashing—because zero bytes from SD are ever loaded or executed.
3. **Invariant 3 — Guaranteed Service Mode (`04DA:2370`) Reachability (CRITICAL EDGE CASE):**
   - Never touch `SVCWIN.BIN` (`Table 1[4]` `0x1_1FC1_6000..0x1_1FDD_5FFF`), `op 0x66` (`0x1_1FCF_02D0`), or `TSK1155`/`TSK1156` inside a flash-resident boot loader.
   - Poll `evm_usbif` (`0x1_160B_8850` / `0x1_160B_8846`) on every 250 ms tick and bail out immediately if USB is active.
   - **Important gap caught in audit:** Today, [lantern_warm_boot_stub.s](../../loader/lantern_warm_boot_stub.s) checks `PLAYBACK` bit 5 only *after* `TSK4302` fires. If a user boots into Temporary Service Mode (`PLAYBACK + AF-ON + Power ON`) **with an SD card still inserted and plugs in the USB cable a few seconds later**, `evm_usbif` is `0` during early settle! A flash-resident loader must **also** check the stock Service Mode latch (or raw hardware `PLAYBACK`/`AF-ON` GPIO state) **before** ever arming `TSK4302` so Service Mode is 100% untouched even with an SD card inserted and USB plugged in late.
4. **Invariant 4 — Strict Pre-Execution Integrity Verification:**
   Verify magic header, target FW 3.7 anchor, size cap (`128 B .. 3 MiB`), and full **CRC32 / SHA-256 digest** of `\BULB.TXT` **before** calling a single instruction of it. Truncated, mismatched, or corrupted files degrade silently to stock.
5. **Invariant 5 — 0 ms Unconditional Retained-Hook Cleanup:**
   Because normal power OFF -> ON retains `.app` in LPDDR4 self-refresh while T-Kernel restarts fresh, restore all known `.app` hook sites to stock at `0 ms` before checking USB, escape buttons, or SD presence.
6. **Invariant 6 — Cold-Boot vs. Warm-Resume Lockout Honesty:**
   A RAM status word (`0x1_0F93_7BF0`) automatically blocks a second boot attempt across warm power switches, **but is cleared by a battery pull**. Across a battery pull, the two zero-wear failsafes are **(a) removing the SD card** (always 100% stock) and **(b) holding `PLAYBACK` / `PLAYBACK + AF-ON`** (always skips load and allows USB `04DA:2370` recovery). Never write a crash-lockout counter to NAND flash on every normal boot (would burn NAND P/E cycles).
7. **Invariant 7 — Zero-Side-Effect Reversibility (Because Stock `.UPD` Rejects V3.7 -> V3.7):**
   Because `0x1_1D1F_12B4` rejects re-flashing stock `S5m2_V37.bin` over FW 3.7:
   - **Mandatory off-camera backup:** Dump and SHA-256 verify the exact original 128 KiB stock block (plus full `eep_adj`, `eep_fix`, `kizu_data`, `vkizu_data` calibration backup) before any flash write is ever permitted.
   - **Dual-path one-click restore:** Reversibility must work both **(a) on-camera** (restores exact stock 128 KiB block via HAL-locked CoW write + byte-for-byte readback verify) AND **(b) over USB Service Mode `04DA:2370`** (works even with no SD card or broken UI, because Invariant 3 guarantees `04DA:2370` always boots).
   - **Official `.UPD` forward compatibility:** Any future official Panasonic update with `version > 3.7` overwrites `loader1`, Stage-1, Linux, and `program` cleanly back to factory stock.
8. **Invariant 8 — Hardware Write Checklist (Preconditions):**
   Battery `>= 50%` or AC dummy battery; idle state (no recording, no Pixel Refresh, no shutdown); single 128 KiB block CoW write through stock HAL (`0x1_1DA1_C550`/`C720`/`C4E0`) with **no prior `Erase`**; never poke Cadence NAND MMIO `0x1980_0000` directly; mandatory full-block readback `memcmp` verification (matching `loader1`'s own `0x0820_1EC0` rule).

---

## 6. Built-In Read-Only Verification Probes (`Workbench -> RAW LAB`)

Both remaining physical-hardware verifications are built directly into Lightbulb OS (`kernel/kern_flashprobe.c`, **100% read-only — zero flash-write or flash-erase symbols referenced anywhere**) under **`Tools -> Workbench -> RAW LAB`**:

1. **`Flash & Gap Probe (RO)` -> `\DATA\FLASHPRB.TXT` + `\DATA\BLK1_RO.BIN`:**
   - Verifies all three FW 3.7 read-only NAND HAL prologue anchors (`0x1_1DA1_C550`, `0x1_1DA1_C610`, `0x1_1DA1_C4E0`), reads **FTL Block 1** (`part[0]` sec `0..255`, 128 KiB), saves a read-only backup to `\DATA\BLK1_RO.BIN`, checks that the 2,448 B Stage-1 cave (`+0x11800..0x1218F`) is all-zero on physical flash and `+0x12738 == 0x9400122E`, compares Block 1 against Boot SRAM `0x0840_C990` and live Stage-1 RAM `0x1_0F92_6000`, inspects `part[1]` block 0 (`loader1` DDR training), and scans **every single block** of `part[1]` tail (79 blocks, 9.875 MiB) and all 5 unreferenced `part[0]` gaps (198 blocks, 24.8 MiB) to prove which blocks are FTL-unmapped / `0xFF` vs. `DATA`.
2. **`Service & GPIO Probe (RO)` -> `\DATA\SVCPRB00.TXT`, `\DATA\SVCPRB01.TXT`, ...:**
   - Captures all 34 proven read-safe GPIO registers (`0x0D15_1000..1064`, `0x0DFF_B000..B01C`), live K19 banks, `evm_usbif` (`0x1_160B_8840..889F`), Boot SRAM mode words, Stage-1/`SVCWIN` state, and 256-byte page CRC32 maps across RTOS USB/bootmode BSS windows.
   - **Live hardware results (`SVCPRB00..03` Service Mode vs. `SVCPRB04` Normal Mode, FW 3.7):**
     - **Boot SRAM (`0x0840_06C0`, `0x0840_C980`):** `holes=1` (unmapped in EL1 RTOS page tables after `loader1` handoff — physically isolated from RTOS).
     - **USB VBUS / cable GPIO (`0x0D15_1020` bit 0):** Clean `1` (`0x00000EFB`) in all 4 Service Mode runs vs. `0` (`0x00000EFA`) in Normal Mode with USB unplugged — a hardware-level USB-present bit readable even before `evm_usbif` finishes initializing.
     - **`evm_usbif` (`0x1_160B_8840`):** Cleanly `mode (+0x0C) = 2`, `session (+0x10) = 2`, `+0x14 = 1`, `+0x48 = 0x00010001` across all 4 Service Mode runs vs. `0, 0, 0, 0x00000001` in Normal Mode.
     - **`APP_BOOTMODE` (`0x1_16D2_BDA8`):** `0` in cold Service Mode (`SVCPRB00`, `SVCPRB03`) and `0` in Normal Mode (`SVCPRB04`), `1` only in warm-resumed Service Mode (`SVCPRB01`, `SVCPRB02`) — confirmed warm-resume flag, not a Service Mode latch.
     - **Warm-stub return-code bug caught by `SVCPRB04`:** `[STAGE1_WARM_ST]+0x10` (`0x1_0F93_7BF0`) read `0x00000005` (`FAILED`) during a healthy Normal-Mode boot because S5 II T-Kernel 2.0 SMP task IDs include domain ID `1` in bits `[31:24]` (`0x0100_01FD`), exceeding an erroneous `0x8000` ceiling in `lantern_warm_boot_stub.s`. Fixed to accept any signed positive `int32_t` task ID (`> 0`) while still classifying `0`, negative T-Kernel errors, and `0xB0AD10AD` as failed.

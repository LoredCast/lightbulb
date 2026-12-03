# Panasonic DC-S5 II — Boot-Time Code Execution & Persistence Design Review

**Target:** DC-S5 II (`MC8223`), FW 3.7 (`0x0374`), NAND boot chain
**Scope:** host-side design/risk analysis only. No camera access, no USB/PTP, no NAND/flash/EEPROM write, no repo file modified.
**Inputs:** `s5ii_os/BOOT_HOOK_FINAL_REPORT.md`, `STOCK_BOOT_SURFACE_REPORT.md`, `PERSIST_SETTING_FINAL_REPORT.md`, `S5II_MEMORY_MAP.md`, `S5II_BOOT_AND_SERVICE_STUDY.md`, `evidence/power_switch_retention_2026-11-28.md`, `S5II_CODE_SURVIVAL_TEST_PLAN.md`, `s5ii_firmware_research.md`, `S5m2_V37.bin`, `S5m2XV27.bin`, `s5ii_08200000_256k.bin`, `s5ii_08400000_64k.bin`, `rtdump.bin`.

**Confidence tags:** `[PROVEN]` = directly read/computed from a cited artifact; `[INFERRED]` = follows from cited evidence but not directly observed; `[UNKNOWN]` = no sufficient artifact.

---

## 0. Executive answer

1. **No stock SD body-code autoload was found.** `loader1`, the 8-slot load table, stage-1, the 49 init scripts, the audited daemons, and the 212 USB service opcodes have no “read a file from SD and execute it” path. The only SD-triggered firmware path is the signed `.UPD` updater, which is user-confirmed and update-only.
2. **No boot-time authentication was found** in `loader1` or stage-1. `.UPD` has strong ECDSA/CRC/AES, but it is package/update-path verification, not boot-content verification. Mask ROM is undumped and remains the main unknown.
3. **The only live-proven code execution is volatile Service Mode**: H1 (`op 0x66` + cave) and H2 (`TSK4302` input hook). A normal power switch preserves DRAM; a battery pull clears it. H2 survival across a normal switch into stock mode is **not yet proven**.
4. **Persistent code requires a NAND write.** The boot layout and a loader1 NAND read/write API are now identified. The API is proven as code, but whether EL1 RTOS code can execute it and access the NAND controller is **unknown**; this is the single most important experiment.
5. **Recommended persistent path:** a **stage-1 block-1 bootstrap** — patch `usermain` to a stub in the existing 64 KB zero run, or redirect the boot header to a full patched stage-1 in the free NAND gap. It is the smallest true boot-code write set, avoids recompressing `program`, and avoids `loader1`. Rehearse it first as a **volatile DRAM patch + normal switch**; only then write NAND.
6. **Highest-payoff path if brick risk is accepted:** `loader1` patch (EL3, full boot menu/SD-FAT/A-B control), or the S5 II X cross-flash if the payoff is stock feature parity rather than custom code. Both require a donor body and a proven hardware recovery path first.

---

## 1. Ground truth: NAND map and boot flow

### 1.1 NAND layout

`loader1` reads the 512-byte boot header + 8 × 32-byte load table from NAND offset `0x20000`, then copies entry 0 (stage-1) to `0x4_0F926000`. Device table at `0x0840_3EB4`: device 0 base `0x20000`, size `491,264` sectors; device 1 base `0xF000000`, size `20,480` sectors.

| Region | NAND offset | Size | Load destination | Notes |
|---|---:|---:|---|---|
| `loader1` | `0x00000..0x1FFFF` | 128 KiB | SRAM `0x0820_0000` | block 0; mask ROM loads it `[PROVEN]` |
| boot header | `0x20000..0x201FF` | 512 B | SRAM `0x0840_C990` | 8 × 32 B entries; entry 0 stage-1 `[PROVEN]` |
| stage-1 | `0x20200..0x1C53FF` | 1,724,928 B | `0x4_0F926000` | 0xD29 sectors; entry 0 `[PROVEN]` |
| `zboot` | `0x1C5400..0x210BFF` | 309,248 B | `0x4_00180000` | entry 2 `[PROVEN]` |
| `Image.gz` | `0x210C00..0x76E3FF` | 5,625,856 B | `0x4_00200000` | entry 3 `[PROVEN]` |
| DTB | `0x76E400..0x774BFF` | 26,624 B | `0x4_01290000` | entry 4 `[PROVEN]` |
| `rootfs1` | `0x774C00..0xAD5BFF` | 3,543,040 B | `0x4_012A0000` | squashfs, RO `[PROVEN]` |
| `rootfs2` | `0xAD5C00..0x1D04BFF` | 19,066,880 B | `0x4_016A0000` | squashfs, RO `[PROVEN]` |
| slot 7 | `0x1D04C00..0x1D4EBFF` | 303,104 B | none | reserved/nonzero; avoid `[PROVEN]` |
| free gap | `0x1D4EC00..0x2CDFFFF` | ~15.5 MiB | none | candidate payload A/B area; verify `0xFF` |
| `program` | `0x2CE0000..0x59A0000` | 46,923,776 B | staged at `0x4_2D0E0000` | 358 × 128 KiB blocks; manifest 2 KiB, image at +0x800 `[PROVEN]` |
| `eep_ow_a` | `0x61A0000..0x61BFFFF` | 128 KiB | mirror `0x1_0F81_0000` | inferred flash mapping `[INFERRED]` |
| `eep_ow_b` | `0x61C0000..0x61DFFFF` | 128 KiB | mirror `0x1_0F83_0000` | inferred `[INFERRED]` |
| `eep_fix` | `0x6200000..0x621FFFF` | 128 KiB | mirror `0x1_0F87_0000` | model/calibration `[INFERRED]` |
| `menu_save` | `0x8840000..0x887FFFF` | 256 KiB | none | factory zero; data only `[INFERRED]` |

**NAND geometry** `[INFERRED]` from the driver state at `0x0840_C03C`: 2 KiB page, 64 pages/block, 256 sectors/block = **128 KiB erase block**. Read function `0x0820A978` divides sector by `[0x840C03C+0x18]=256` to get a block index. Confirm the ONFI parameter page before any write.

### 1.2 Load table (entry 0 and neighbours)

From `s5ii_08400000_64k.bin` at `0xC990`; each entry is 8 × u32: `dest_lo,dest_hi,entry_lo,entry_hi,startA,countA,startB,countB`.

| # | dest | start A | count A | start B | count B | Meaning |
|---:|---|---:|---:|---:|---:|---|
| 0 | `0x4_0F926000` | `0x1` | `0xD29` | `0x5FF` | `0x72B` | stage-1; B = warm-resume tail |
| 1 | `0x4_03700000` | `0xD2A` | 0 | `0xD2A` | 0 | Linux RAM reservation |
| 2 | `0x4_00180000` | `0xD2A` | `0x25C` | `0xD2A` | `0x25C` | `zboot` |
| 3 | `0x4_00200000` | `0xF86` | `0x2AEC` | `0xF86` | `0x2AEC` | `Image.gz` |
| 4 | `0x4_01290000` | `0x3A72` | `0x34` | `0x3A72` | `0x34` | DTB |
| 5 | `0x4_012A0000` | `0x3AA6` | `0x1B08` | `0x3AA6` | `0x1B08` | `rootfs1` |
| 6 | `0x4_016A0000` | `0x55AE` | `0x9178` | `0x55AE` | `0x9178` | `rootfs2` |
| 7 | 0 | `0xE726` | `0x250` | `0xE726` | `0x250` | reserved |

`loader1` main path copies only entry 0 on cold boot; on warm resume it copies only the tail `0x72B` sectors to `dest + (0x5FF-1)*512 = 0x4_0F9E1C00`, skipping the first `0xBFC00` bytes (785,408 B) of stage-1. It also skips the second-stage app-manifest read (NAND `0x16600`) when the resume flag is nonzero. The post-boot SRAM dump has the resume flag `0x0840_C98D = 0x01` `[PROVEN]`.

### 1.3 Stage-1 / block-1 overlap

Stage-1 starts at NAND `0x20200`, so **block 1 (`0x20000..0x3FFFF`) contains the 512-byte boot header plus stage-1 bytes 0..0x1FDFF (130,560 B)**. `usermain()` at VA `0x1_0F938430` is stage-1 offset `0x12430`, NAND `0x32630`, block-1 offset `0x12630`. The 64 KB zero run at stage-1 offset `0x44D..0x10000` is NAND `0x2064D..0x30200` (4-byte aligned start `0x20650`), entirely inside block 1. This is the key in-place patch window.

`usermain` first instruction is `stp x19,x30,[sp,#-0x40]!` (`0xA9BC7BF3`). The app-start literal is at stage-1 offset `0x12570` (NAND `0x32770`) and holds `0x1_1D161060`. A 4-byte `BL` from `usermain` to the zero-run payload is in range.

### 1.4 NAND access API in `loader1`

`loader1` contains a full Cadence NAND driver (`0x08206D2C..0x082074C4` init, `0x08207800+` ECC/read/write). Useful callable addresses `[PROVEN code, UNKNOWN EL1 callability]`:

| Function | Address | Signature / role |
|---|---|---|
| device read wrapper | `0x08205E08` | `(w0=sector, w1=count, x2=buf, w3=device)`; adds device base, bounds-checks |
| device write wrapper | `0x08205ED8` | same args; calls raw write |
| raw NAND read | `0x0820A978` | `(w0=absolute_sector, w1=count, x2=buf)`; ECC/retry |
| raw NAND write | `0x0820AA20` | `(w0=absolute_sector, w1=count, x2=buf)`; erase semantics unproven |
| write+readback+compare | `0x08201EC0` | `(x0=buf, w1=len)`; uses a descriptor at `0x0840_0230` |
| geometry/state | `0x0840_C03C`, `0x0840_3EB4`, `0x0840_0400` | page/block, device table, locks |

The driver is written for EL3 but contains no EL3-only system-register instructions in the read/write path. Whether the NAND MMIO at `0x1980_0000` is accessible from EL1, and whether the loader1 SRAM page is executable at EL1, is **the critical unknown**. A read-only call from an H1 payload settles it.

**Erase is the second unknown.** The write wrapper programs pages; NAND requires an erase first. No erase function has been identified with certainty. The `.UPD` update module (`lgn_updupdate_nand.c`, `nand_rw.c`, `nandFlashUtil.c`) has the authoritative erase/program path, but its low-level code is not fully mapped; it may sit above `0x1FCD0000`, outside `rtdump.bin`. A write rehearsal on a known-erased gap block can prove programming; a second write to the same block proves whether erase is handled.

---

## 2. Ranked persistence table

### 2.1 No-NAND / volatile paths

| Rank | Path | Persistence | Boot-time execution point | Write set | Risk | Minimal proof |
|---:|---|---|---|---|---|---|
| 1 | **H2 `TSK4302` hook + normal-switch survival** | normal switch only; battery pull clears; survival unproven | 60 Hz input task after app start | DRAM: `0x1_1D0A_BA10` (4 B), `0x1_1D0A_BB80` (4 B), `0x1_1FCF_0270..027F` (16 B), cave `0x1_1FCF_0000..02CF` (720 B), payload `0x1_C4400000+`, marker `0x1_C8C0_F100` | low–medium | `S5II_CODE_SURVIVAL_TEST_PLAN.md` Stage 2 marker test |
| 2 | H1 `op 0x66` one-shot | none (Service Mode only) | USB trigger | handler `0x1_1FCF_02D0` + cave/trampoline | medium–high | live-proven by Doom loader; repeat benign marker |
| 3 | H3 `DFS_Open` wrapper | none | any DFS call | `0x1_1CF_325D0` + trampoline | high (breaks all file I/O) | not recommended |
| 4 | **Volatile stage-1 rehearsal** | warm switch only | `usermain()` at boot | DRAM: patch `0x1_0F938430` (4 B) + stub in DRAM | low–medium | patch DRAM `usermain`, normal switch, observe marker |

### 2.2 Persistent NAND paths

| Rank | Path | Persistence | Boot-time execution point | Write set | Risk | Recovery | Minimal proof |
|---:|---|---|---|---|---|---|---|
| 1 | **Stage-1 block-1 in-place bootstrap** | full | `usermain()` before app start | NAND `0x20000..0x3FFFF` (128 KiB block = header + stage-1 first 130,560 B); `usermain` BL at `0x32630`; payload in zero run `0x20650..0x30200` | high (bad block write = no boot) | official `.UPD` reflash if bootable; hardware programmer if not | volatile rehearsal, then donor NAND write |
| 2 | **Stage-1 header redirect to gap image** | full | loader loads patched stage-1 from gap at `0x4_0F926000` | gap `0x1D60000..0x1F051FF` (patched 1.64 MiB stage-1) + block 1 header `0x20000..0x201FF` (entry 0 start `0xEA00`, count `0xD29`, startB `0xEFFE`, countB `0x72B`) | high (header block is single point of failure) | same as above | write/verify gap copy first; then header; cold boot |
| 3 | **Stage-1 block-1 stub + gap A/B payload** | full | `usermain()` stub loads payload via NAND API | block 1 (`usermain` BL + stub) + gap slots A/B | high, but payload updates are safer | same; A/B payload fallback | requires EL1 NAND read proof |
| 4 | **`eep_ow` settings / region field** | full | none (data only) | `eep_ow_a 0x61A0000..0x61BFFFF`, `eep_ow_b 0x61C0000..0x61DFFFF`; fields `+0xF0C6`, `+0xFB80`, `+0x15C26/0x15C28` | medium–low (settings only) | stock Reset/menu; restore A/B | read-only before/after stock menu; reversible one-field write |
| 5 | **`rootfs2` daemon/init patch** | full | Linux init, after RTOS app start | NAND `0xAD5C00..0x1D04BFF` (18.18 MiB; rebuild squashfs 4.0 LZO, pad `0xFF`); partial first/last blocks | medium–high | restore `rootfs2`; Service Mode may fail if `usbd` patched; hardware | donor body with marker script writing to SD |
| 6 | **`rootfs1` `finit`/init patch** | full | earliest Linux | NAND `0x774C00..0xAD5BFF` (3,543,040 B = 3.38 MiB); partial blocks | high (`rootfs1` is root) | restore `rootfs1`; hardware | donor body |
| 7 | **`program`/app-region patch** | full | app start / early app | NAND `0x2CE0000..0x59A0000` (46.9 MiB, 358 blocks); manifest `0x2CE0000`, image `0x2CE0800` | high; requires recompression or proven uncompressed layout | official reflash if bootable; hardware | dump staged `0x4_2D0E0000`; identify format; donor patch |
| 8 | **`loader1` patch** | full | EL3, before DRAM/stage-1 | NAND block 0 `0x0..0x1FFFF`; payload in zero run `0x82150A9` (28.5 KiB) or `0x821E600` (4.6 KiB) | very high (no boot; mask ROM unknown) | mask ROM (unknown) or hardware programmer | donor body + hardware recovery first |
| 9 | **S5 II X cross-flash** | full | full IIX firmware | `program`, `compress_pr`, 6 × postboot, `osdover`, possibly `eep_fix`; exact non-load-table offsets from updater map | very high (calibration/model) | full NAND restore; hardware | donor body; read-only diff already done |
| 10 | Service-mode SD script / shell | SD only; Service Mode each boot | manual shell | SD file, no camera write | low | remove SD file | UART/FFS shell `help`/`ls`/`script` |
| 11 | Hardware programmer / off-chip | full; recovery enabler | offline | full NAND `0x0..0xFA00000` (250 MiB) | physical | — | read donor NAND ID + first blocks |

**Ranking rationale:** rank 1 is the lowest-risk *persistent boot-code* path because it touches one 128 KiB block, avoids `program` recompression, avoids `loader1`, and can be fully rehearsed in volatile DRAM. Rank 2 separates the large image write from the boot-critical header write. Rank 4 is lower risk but cannot run code; rank 5 is lower risk than a boot-chain patch but cannot reliably install RTOS hooks early enough. Rank 8/9 are the high-payoff, high-risk end.

---

## 3. Detailed path analysis

### (a) H2 survival across a normal switch

**Write set (volatile only):**
- `0x1_1D0A_BA10` 4 B (site A; stock `0x97FFFCAC`)
- `0x1_1D0A_BB80` 4 B (site B; stock `0x97F09EBC`)
- `0x1_1FCF_0270..0x1FCF_027F` 16 B trampoline
- `0x1_1FCF_0000..0x1FCF_02CF` 720 B cave (full stock backup/restore mandatory; the dump has 495/720 nonzero)
- payload at `0x1_C4400000..0x1_C47FFFFF` (4 MiB)
- marker at `0x1_C8C0_F100` (256 B)

**Prerequisites:** Service Mode (`PLAYBACK + AF ON`), H1 `op 0x66` trigger, stock anchors, `dc ivac` + `ic ialluis` cache maintenance, DFS up for the payload.

**Boot execution point:** `TSK4302` input task at ~60 Hz, after app start. Not early enough to own sensor/ISP init, but early enough to install recorder hooks before the user records.

**Persistence:** normal switch only; battery pull clears. H2 survival into stock mode is **unknown**. Normal-switch DRAM retention is proven only for data pages, not the app code region.

**Recovery:** restore site A/B, trampoline, handler, cave; battery pull. A bad hook can hang input/UI.

**Brick risk:** low–medium (no persistent change; service dispatcher/input task can wedge).

**Detection:** none persistent; service anchors.

**Minimal proof:** `S5II_CODE_SURVIVAL_TEST_PLAN.md` Stage 2: install a benign 64-bit marker payload, normal switch to stock, press the mapped button, switch back to Service Mode, read site words + marker. Battery-pull control. Interpretation table: patched/marker = survived and reached; patched/no marker = survived but not reached; stock/no marker = app region reloaded, route closed.

**Confidence:** sites/trigger `[PROVEN]`; survival `[UNKNOWN]`.

---

### (b) Patched stage-1 / `program` in NAND

#### B1. Stage-1 block-1 in-place bootstrap

**Write set:** NAND `0x20000..0x3FFFF` (one 128 KiB block). This block is the 512-byte boot header + stage-1 bytes `0..0x1FDFF`. Patch `usermain` at NAND `0x32630` with a `BL` to a stub in the zero run at `0x20650..0x30200` (up to ~64 KiB). The rest of stage-1 (blocks 2–14) stays stock.

**Prerequisites:** full block backup; NAND write + erase with ECC; readback verify; a proven hardware recovery or official reflash path; the volatile rehearsal below.

**Boot execution point:** EL1 `usermain()`; the app-start task is started at the end of `usermain`, and the app region is expected to be decompressed by then `[INFERRED]`. If the app region is not yet ready at `usermain`, the stub can instead rewrite the 64-bit app-start literal at stage-1 offset `0x12570` (NAND `0x32770`, currently `0x1_1D161060`) to a wrapper. The wrapper runs after decompression, patches the app region, then calls the real `0x1_1D161060`. This two-stage hook avoids depending on the exact decompression order. Either way, the hook is installed before the app starts, early enough to own the recording/sensor hooks.

**Persistence:** full, survives battery pull.

**Recovery:** if the block write is good but the payload is bad, a skip flag/stub fallback can boot stock. If the block write is bad, no boot; official `.UPD` reflash only works if the camera boots far enough, otherwise hardware programmer. There is no on-camera A/B for block 1.

**Brick risk:** high. A power loss during block erase/program leaves the header or stage-1 start invalid.

**Detection:** no boot-time hash/signature found; stage-1 version word unchanged; service diagnostics may checksum (unknown). The official updater will overwrite the patched stage-1, which is also the clean removal path if the camera boots.

**Minimal proof:** first the **volatile DRAM rehearsal**: H1 installs the same stub in DRAM and patches `usermain` at `0x1_0F938430`; normal power switch; the stub should run from retained DRAM, write a marker, and return to stock boot. Battery-pull control. Only after that, write the exact block to a donor body and then the main camera.

**Confidence:** block content/addresses `[PROVEN]`; EL1 execution/cache behavior `[INFERRED]`; NAND erase `[UNKNOWN]`.

#### B2. Stage-1 header redirect to a gap image

**Write set:** first write a full patched stage-1 (1,724,928 B) to the free gap at NAND `0x1D60000..0x1F051FF` (13 blocks; verify `0xFF` first); then rewrite block 1 with only the 512-byte header: entry 0 `start=0xEA00`, `count=0xD29`, `dest=0x4_0F926000`, `startB=0xEFFE`, `countB=0x72B`. The original stage-1 blocks 2–14 stay intact; block 1’s original stage-1 start is erased.

**Prerequisites:** same as B1, plus the ability to write a 1.64 MiB contiguous gap image and verify its SHA-256 before touching the header.

**Boot execution point:** loader1 loads the patched stage-1 from the gap; `usermain` runs as normal.

**Persistence:** full.

**Recovery:** if the header write fails, no boot; hardware. If the gap image is bad, it is detected before the header write; do not proceed.

**Brick risk:** high, but the boot-critical program is only 512 B; the large write is non-boot-critical until the header changes.

**Minimal proof:** write the gap image, read it back, compare SHA-256; then write the header on a donor body; cold boot.

**Confidence:** loader entry semantics `[PROVEN]`; gap free `[UNKNOWN until read]`; header write/erase `[UNKNOWN]`.

#### B3. Stage-1 stub + gap A/B payload

**Write set:** block 1 (`usermain` BL + small stub in the zero run); gap slots A/B, each with a header (magic, version, load address, length, CRC/SHA-256, model ID) + payload. The stub reads slot A, validates, loads; on failure tries B; on both failure returns to stock `usermain+4`. Payload updates only touch the gap, never block 1.

**Prerequisite:** the EL1 NAND read API must work (`0x08205E08` or raw `0x0820A978`). If it does not, this design collapses to B1/B2 with an embedded payload.

**Payoff:** one-time boot-block risk, then safe A/B payload updates; payload can be large (multiple MiB) and can include the RAW recorder or a loader that waits for DFS and reads `\RAW.BIN` from SD.

**Confidence:** driver code `[PROVEN]`; EL1 callability `[UNKNOWN]`; gap free `[UNKNOWN]`.

#### B4. `program` / app-region patch

**Write set:** `program` NAND `0x2CE0000..0x59A0000` (46,923,776 B, 358 × 128 KiB blocks). Manifest at `0x2CE0000` (2 KiB), image at `0x2CE0800`. A patch to one function requires either:
- the `program` image to be uncompressed and directly patchable in place, or
- recompression with the exact proprietary format, or
- patching the **decompressed app region in DRAM** at every boot via B1/B3 (recommended, avoids `program` writes).

**Prerequisites:** a read-only dump of the staged image at `0x4_2D0E0000` and the `.UPD` plaintext digest comparison to identify the format; full `program` backup; donor-body test.

**Boot execution point:** app start/early app, after stage-1 decompression.

**Persistence:** full.

**Recovery:** official `.UPD` reflash if bootable; hardware otherwise.

**Brick risk:** high (large write set; bad app may kill Service Mode too).

**Detection:** no boot hash found; version check only.

**Minimal proof:** dump the staged image, inspect entropy/opcodes, compare to the runtime `program` image; patch a benign marker on a donor.

**Confidence:** offsets `[PROVEN]`; compression format `[UNKNOWN]`.

---

### (c) Patched `loader1`

**Write set:** NAND `0x0..0x1FFFF` (block 0, 128 KiB). Payload in the 28.5 KiB zero run at `0x82150A9` or the 4.6 KiB run at `0x821E600`. Patch the main path after the stage-1 copy (around `0x0820228C`) to call the payload before `eret`.

**Prerequisites:** raw NAND write at absolute sector 0 (outside device 0’s `0x20000` base; use `0x0820AA20` or the updater’s loader1 path); full block backup; donor body; proven mask-ROM/hardware recovery. Writing loader1 also risks the boot header/stage-1 if the erase block geometry is misread.

**Boot execution point:** EL3, before DRAM init/stage-1. Highest privilege and earliest possible.

**Persistence:** full.

**Recovery:** mask ROM recovery is **unknown**; if absent, a bad loader1 is a hardware-only brick. This is the main reason it is last.

**Brick risk:** very high.

**Detection:** mask ROM may checksum loader1 (unknown); otherwise no boot-time auth found.

**Payoff:** a proper boot menu, A/B stage-1 selection, SDHCI/FAT autoload, and recovery logic; the only path that can add a real SD bootloader.

**Minimal proof:** donor body only: patch loader1 to write a marker to SRAM/DRAM and continue; verify boot; then add payload loading. Do not touch the main camera until hardware recovery is proven.

**Confidence:** loader1 code/space `[PROVEN]`; mask ROM recovery `[UNKNOWN]`.

---

### (d) Patched Linux rootfs / daemons

**Layout:** `rootfs1` squashfs 4.0 LZO at NAND `0x774C00..0xAD5BFF` (3,543,040 B = 3.38 MiB partition); `rootfs2` at `0xAD5C00..0x1D04BFF` (19,066,880 B = 18.18 MiB partition). Both are mounted read-only; `finit` remounts `/` read-only; `/usr/pvc/etc` and `/tmp` are tmpfs; no overlay, no writable persistent root. `/dev/mem`, `/dev/exmem`, `devmem2/3` exist; root can write physical memory.

**Daemons:** `dfs` is in `rootfs1`; `usbd`, `psm`, `nwa`/`nws`, `ua` are in `rootfs2`/`rootfs1`. Boot order: `finit` → `rcS` → `S02-mount` → `S10-ifup` (`nwa`) → `mediastart` (`dfs`) → `usbdevstart` (`usbd`). `nwa` is the earliest application daemon; `usbd` later.

**Write set:** rebuild the squashfs with the patched file, keep the same LZO/131072 block options, pad to partition size with `0xFF`, write the partition. `rootfs2` is 18.18 MiB; `rootfs1` is 3.38 MiB. First/last blocks may share with neighbours; read-modify-write the full 128 KiB blocks.

**Boot execution point:** Linux init, after the RTOS app has started. A patched `finit` is earliest Linux; a patched `nwa`/`usbd` runs later but still before user interaction.

**Persistence:** full, no boot-time signature check found.

**Recovery:** restore the partition from the golden dump. If `rootfs2`/`usbd` is bad, Service Mode USB may fail; if `rootfs1` is bad, Linux may not boot at all. Hardware programmer is the fallback.

**Brick risk:** medium–high. The boot chain/stage-1 remain intact, but a bad rootfs can leave the camera without USB/service recovery.

**Detection:** mount/daemon errors, missing features, USB PID changes; no cryptographic check.

**Can it run a RAW recorder early enough?** Linux code execution is late relative to sensor/ISP init. It can serve as a loader/controller: use `/dev/mem`/`/dev/exmem` or ICC to write RTOS DRAM, then trigger an RTOS cache-maintenance/execute path. But Linux cannot invalidate the RTOS I-cache directly; a pure Linux write to RTOS code is not sufficient without an RTOS-side `ic ialluis`. This makes Linux a weaker path for installing a RAW recorder than a stage-1 bootstrap.

**Minimal proof:** donor body with a patched `rootfs2` init script that writes a marker file to SD at boot; verify mount and boot; then test RTOS injection separately.

**Confidence:** layout/daemons `[PROVEN]`; RTOS injection `[UNKNOWN/INFERRED]`; no overlay `[PROVEN]`.

---

### (e) Service-mode SD script / autoload

**What exists:** the HJ Shell has a 170-entry command table at `0x1_1FD21298`, including `script`, `xmodem`, `ls`, `echo`, `wait`, `keytest`. The shell module is at `0x1_1D11FC08`/`0x1_1D120280`. The physical transport (UART `serial1` at `0x0E700070`, 115200 8N1 vs USB CDC vs FunctionFS) is **not proven**. Service Mode `04DA:2370` is FunctionFS, not a text console.

**Write set:** SD file only; no camera write.

**Boot execution point:** Service Mode only, manual shell. The stock firmware updater may probe SD at boot, but it is signed and user-confirmed.

**Persistence:** SD file persists; the execution requires Service Mode each boot.

**Recovery:** remove the SD file.

**Brick risk:** low, but shell commands can be destructive.

**Minimal proof:** find UART test pads or a shell transport; get a prompt; run `help`, `ls`, then a harmless `script` that echoes to a file.

**Confidence:** shell command table `[PROVEN]`; transport `[UNKNOWN]`; autoload `[NOT FOUND]`.

---

### (f) S5 II X firmware / model port

**What differs:** `S5m2_V37.bin` (`MC8223`, 3.7) vs `S5m2XV27.bin` (`MC8223X`, 2.7), both 179,207,168 B, 58 partitions. 48/58 partitions are identical; the differences are `program`, `compress_pr`, 6 × `postboot*_r`, `eep_fix`, `osdover`. `S5m2XV27.bin` is the IIX model.

**Write set:** at minimum `program` (`0x2CE0000..0x59A0000`), `compress_pr` (16 MiB), the six postboot partitions, `osdover` (15.5 MiB); `eep_fix` is model/calibration and should be left alone unless the donor proves otherwise. Exact non-load-table offsets require the updater partition map or a full NAND dump comparison.

**Prerequisites:** full NAND backup; donor body; understanding of model/calibration checks; hardware recovery.

**Boot execution point:** full IIX firmware; stock IIX features.

**Persistence:** full.

**Recovery:** restore the S5 II full NAND; if the camera boots, official 3.7 `.UPD` reflash. If not, hardware.

**Brick risk:** very high (model/calibration mismatch; `eep_fix` differs; downgrade 3.7→2.7).

**Payoff:** IIX stock features (ProRes, All-I, USB-SSD, possibly more). It is not a custom-code path by itself, but it could be combined with a stage-1 bootstrap.

**Minimal proof:** donor body; flash only the non-`eep_fix` differing partitions; see if it boots and reports IIX. No main-camera write before the donor works.

**Confidence:** partition diff `[PROVEN]`; cross-flash compatibility `[UNKNOWN]`.

---

### (g) Hardware programmer / off-chip

**Write set:** full NAND `0x0..0xFA00000` (250 MiB), or specific partitions. Requires identifying the NAND chip (BGA), pinout, programmer ECC/bad-block support, and whether JTAG/UART test pads exist. `serial1` at `0x0E700070`, 115200 8N1 is a candidate; the kernel cmdline is `console=null`, but the bootloader/RTOS may print.

**Boot execution point:** offline; this is the recovery/backup enabler.

**Persistence:** full.

**Recovery:** this *is* the recovery path; it also enables offline patching.

**Brick risk:** physical (BGA rework, board damage).

**Minimal proof:** read the NAND ID and first blocks on a donor body; compare `loader1`/stage-1 to the known images; verify ECC.

**Confidence:** NAND controller/board `[PROVEN]`; chip/test-pad access `[UNKNOWN]`.

---

## 4. Staged ladder

| Stage | Action | Pass criteria | Stop conditions |
|---:|---|---|---|
| **0 — Read-only baseline** | Collect model/FW/version, full `rtdump`, `loader1`, SRAM, `EEPOW`, `SVCWIN`, `rootfs1/2`, DTB, staged `program` at `0x4_2D0E0000`; SHA-256 manifest; verify H1/H2 anchors and marker page idle | All anchors match; artifacts hashed; staged image readable | Any anchor mismatch; missing artifact; USB/read instability |
| **1 — H1 volatile marker** | Install H1 one-shot payload; write unique marker to `0x1_C8C0_F100`; restore handler/trampoline/cave | Marker present; stock anchors restored; no crash | USB wedge; display corruption; anchor mismatch |
| **2 — Volatile stage-1 rehearsal** | H1 copies stub to DRAM and patches `usermain` (`0x1_0F938430`) with `BL`; normal switch; stub writes marker; battery-pull control | Stub runs on warm boot; stock boot completes; marker unique; battery pull clears | No boot; hang; marker absent; stock boot corrupted |
| **3 — H2 survival** | Install H2 marker; normal switch to stock; press mapped button; switch back; read sites + marker; battery-pull control | Patched sites + marker present; stock mode reached | Anchors changed; marker absent; boot hang |
| **4 — NAND read primitive** | H1 calls `0x08205E08` to read header/stage-1; compare to known; then raw `0x0820A978` for `loader1`; dump full NAND to SD | Byte-identical reads; full dump hashes match | EL1 fault/hang; read mismatch; ECC errors |
| **5 — NAND write rehearsal** | Verify a `0xFF` gap block; write 128 KiB test pattern; read back; erase/restore if possible | Write/readback identical; boot unaffected | Write fail; readback mismatch; ECC error; any boot change |
| **6 — Persistent boot-code patch (stage-1 bootstrap; the "NAND app-region patch" is implemented by installing app hooks from stage-1, not by rewriting the 46.9 MiB `program`)** | Write block 1 (or gap image + header) with the rehearsed patch; readback verify; cold boot; battery pull; cold boot | Persistent marker on cold boot; stock boot; official reflash can restore | No boot; marker absent; readback mismatch; hang |
| **7 — Loader1 (optional)** | Donor body: patch loader1 marker; verify; add fixed-sector/SD payload; only then main camera | Donor boots and runs payload; hardware recovery proven | Any no-boot on donor; no hardware recovery |

**Backups:** full NAND dump (250 MiB), block 0, block 1, stage-1, `program`, `eep_ow` A/B, `rootfs1/2`; SHA-256 manifest; two off-camera copies. The NAND dump is the gate for stages 5–7.

**Checksums:** SHA-256 per partition/block; readback compare after every write; store the manifest off-camera.

**Restore:** official `.UPD` reflash if bootable (clean signed restore); NAND write from the golden dump if the write primitive works; hardware programmer if not. Test the restore on a donor before the main camera.

**Watchdog:** SP805 at `0x0C86C000` (disabled in Linux DTB). Optional: the stage-1 stub enables a watchdog before risky work, increments a retained-SRAM boot counter, and skips the patch after N resets. Verify it does not conflict with the RTOS watchdog. A skip chord/GPIO check is preferable if the stage-1 key path is known.

**Stop conditions (any one):** stock anchor mismatch; NAND read/write/ECC error; readback mismatch; boot failure; USB wedge that does not recover; display/OSD corruption; unexpected reset; thermal warning; Service Mode unavailable; any deviation from the approved bytes/addresses.

---

## 5. Loader1 / stage-1 patch feasibility

### 5.1 Free space

| Image | Free region | Size | Notes |
|---|---|---:|---|
| `loader1` | `0x82150A9..0x821C000` | 28,471 B | largest zero run; verify no xrefs/BSS use |
| `loader1` | `0x821E600..0x821F800` | 4,608 B | near end; fallback stub |
| stage-1 | `0x1_0F92644D..0x1_0F936000` | 64,435 B | block 1 zero run; starts mid-byte, use `0x450` |
| stage-1 | `0x1_0F93AAFC`, `0x1_0F96634C`, `0x1_0F97553C` | 4,084 B each | small stubs |
| stage-1 | `0x1_0F9E1DAD..0x1_0F9E2750` | 2,467 B | tail, reloaded on warm resume |

The stage-1 64 KB run is the best in-place payload window. The `loader1` 28.5 KB run is enough for a boot menu/stub.

### 5.2 Checks and authentication

- `loader1`: no AES/SHA/ECDSA/CRC instructions or tables; only range validation in the copy API (`device ≤ 3`, `offset+count ≤ device_size`). `[PROVEN]`
- stage-1: no SHA-256 K table, AES S-box, or CRC32 table; no boot-path hash found. `[PROVEN/NOT FOUND]`
- `.UPD`: CRC32 + ECDSA P-256 + AES-CTR + SHA-256, but only in the update module; not called by `loader1`/stage-1. `[PROVEN]`
- Mask ROM: undumped; a loader1 checksum/recovery path cannot be excluded. `[UNKNOWN]`
- RTOS warm-resume version compare at `0x1_1CB67FC0` is a consistency check, not a signature. `[PROVEN]`

### 5.3 Warm-resume behavior

`loader1` cold path copies `0xD29` sectors to `0x4_0F926000`. Warm resume copies only `0x72B` sectors to `0x4_0F9E1C00`, skipping the first `0xBFC00` bytes. `usermain` and block 1 are in the skipped region, so their DRAM content is retained and still executed; a cold boot reloads them from NAND. The app-manifest read at NAND `0x16600` is skipped on resume; whether stage-1 re-decompresses the app region is **unknown**. The volatile rehearsal (stage 2) is designed to answer this.

### 5.4 App manifest

At NAND `0x16600`, loader1 reads 4 sectors (2 KiB) to `0x4_2D0E0000`, copies `header[0]`/`header[4]` to `0x4_0008_0100/0104`, then reads `(header[4]+0x1FF)>>9` sectors from `0x16604` over the same buffer. The manifest is the first 2 KiB of `program`; the image starts at `0x2CE0800`. A `program` patch must preserve `header[0]`/`header[4]` and any manifest checksum. The format is **unknown**; dump it read-only before planning a `program` write.

### 5.5 Recovery if a patch fails

- **Block 1 / stage-1 bad:** no boot; official `.UPD` reflash only if the camera reaches the updater; otherwise hardware programmer. No on-camera A/B.
- **Gap image bad before header change:** safe; stock still boots. Verify SHA-256 before touching the header.
- **Header bad:** no boot; hardware.
- **`loader1` bad:** no boot; mask ROM recovery unknown; hardware only.
- **`program` bad:** app/Service Mode may fail; official reflash only if bootable; hardware otherwise.

### 5.6 Can a patched stage-1 load a payload from SD without FAT?

- **As-is: no.** Stage-1 has no SDHCI references (`0x19830000`), no FAT/MBR strings, and no block driver. It cannot read SD.
- **Fixed sectors / raw partition:** still requires an SDHCI block driver (controller init, card enumeration, block read). That is smaller than a FAT driver but still new code and hardware access; not present in stage-1.
- **Appended payload:** easiest. Put the payload in the stage-1 free space (64 KB) or in the free NAND gap, and have the stub load it via the loader1 NAND API. No SD/FAT needed.
- **Loader1 patch:** can add SDHCI/FAT, but that is a large code addition and the highest-risk path.
- **After DFS is up:** the stage-1 stub can patch an app-start/recording function to a loader that waits for DFS and reads `\RAW.BIN` from SD. This is the recommended way to get a large recorder payload without a stage-1 FAT driver.

---

## 6. Linux-side persistence

| Question | Answer | Confidence |
|---|---|---|
| Is `rootfs1` writable? | No; squashfs 4.0 LZO, mounted RO from `slram0`; `finit` remounts `/` RO. | `[PROVEN]` |
| Is `rootfs2` writable/overlay? | No; squashfs 4.0 LZO, mounted RO at `/mnt/rfs2`; no overlay, no `pivot_root`. | `[PROVEN]` |
| Writable persistent areas? | `eep_ow`/`menu_save` data partitions; no writable root. `/tmp` and `/usr/pvc/etc` are tmpfs. | `[PROVEN/INFERRED]` |
| Can a daemon be patched in NAND? | Yes, by rebuilding the squashfs and writing the partition; no boot-time signature check found. | `[INFERRED]` |
| Which daemon runs earliest? | `finit` (rootfs1) → `S02-mount` → `S10-ifup`/`nwa` → `mediastart`/`dfs` → `usbdevstart`/`usbd`. `nwa` is the earliest application daemon. | `[PROVEN]` |
| Can Linux patch RTOS code? | It can write `/dev/mem`/`/dev/exmem`/ICC shared memory, but the RTOS I-cache must be invalidated on the RTOS side; a pure Linux write is not sufficient. | `[INFERRED/UNKNOWN]` |
| Is Linux early enough for a RAW recorder? | No for sensor/ISP init; maybe as a loader/controller after RTOS app start. | `[INFERRED]` |
| Recovery if rootfs is bad? | Restore the partition; `rootfs1` bad = Linux may not boot; `rootfs2` bad = USB/service daemons may fail. Hardware fallback. | `[INFERRED]` |

**Recommendation:** use Linux persistence only as a secondary/fallback path or for a Linux-side controller. The stage-1 bootstrap is earlier and avoids the rootfs write.

---

## 7. Recommendation

### 7.1 Lowest-risk persistent path that can run a custom RAW recorder at boot

**Stage-1 block-1 bootstrap (Design B1/B2), rehearsed first in volatile DRAM.**

Why:
- It is the smallest true boot-code write set: one 128 KiB block (B1) or one header block + a verified gap image (B2).
- It runs at `usermain()` after stage-1 decompression and before the app-start task, early enough to install recording/sensor hooks.
- It avoids recompressing the 46.9 MiB `program` and avoids `loader1`.
- It can be fully rehearsed without NAND: H1 patches `usermain` in DRAM, normal switch, stub runs from retained DRAM. If it fails, battery pull.
- It can be made update-safe: block 1 contains a small stub; the large payload lives in the gap with A/B slots and a magic/CRC. Payload updates never touch block 1.

**Prerequisite before the first NAND write:** full NAND dump, block-1 backup, donor-body write test, and a hardware programmer or proven mask-ROM recovery. The volatile rehearsal works without them.

### 7.2 Highest-payoff path if brick risk is accepted

- **For custom code:** `loader1` patch. EL3 access lets you build a proper boot menu, A/B stage-1, SDHCI/FAT autoload, and a recovery path. It is also the only path that can add a real SD bootloader. Risk: a bad loader1 is a hardware-only brick unless mask ROM recovery exists.
- **For stock features:** S5 II X cross-flash. It may unlock IIX ProRes/All-I/USB-SSD features on the S5 II, but `eep_fix`/calibration differences make it a full-firmware gamble. Use a donor body and a full NAND backup.

### 7.3 Known risks of other starting points

- `program` recompression: the compression format is unknown and the write set is 46.9 MiB.
- `loader1`: there is no proven recovery.
- IIX cross-flash: calibration/model risk is highest.
- A normal power switch is not a restore; only a battery pull clears volatile DRAM.

---

## 8. Minimal experiments, priority order

| # | Experiment | Type | Why | Stop |
|---:|---|---|---|---|
| E0 | Host-side: reconstruct block 1, check zero-run xrefs, parse staged `program` manifest/first 64 KB, confirm ONFI geometry | read-only | proves the patch window and compression format | any mismatch |
| E1 | Live read-only: dump `0x4_2D0E0000` (manifest + first 64 KB), `0x1_1CA39000` app start, `0x1_0F938430` `usermain`, `0x1_0F938570` literal, `eep_ow` fields | read-only `op 0x75` | confirms patch targets and app-region readiness | USB wedge |
| E2 | H1 benign marker (`0x1_C8C0_F100`) | volatile | proves code execution/cache | anchor mismatch |
| E3 | **Volatile stage-1 rehearsal**: patch DRAM `usermain`, normal switch, marker | volatile | proves the boot-time stub without NAND | no boot/hang |
| E4 | H2 marker survival across normal switch | volatile | answers the no-NAND path | anchor mismatch |
| E5 | NAND read via `0x08205E08` / `0x0820A978` | read-only NAND | proves EL1 NAND access | EL1 fault |
| E6 | Full NAND dump to SD | read-only NAND | golden backup; gate for all writes | read mismatch |
| E7 | Gap block write/readback/erase | persistent write (gap only) | proves write/erase/ECC | write/readback fail |
| E8 | Persistent stage-1 block-1/gap+header patch | persistent boot write | final persistent hook | no boot |
| E9 | Loader1 donor-body patch | persistent boot write | highest payoff | any donor no-boot |

E3 is the key de-risking step: it gives the same boot-time execution as the NAND patch with battery-pull recovery. E5 is the key enabler for the A/B gap payload. E7 is the first persistent write and should be done on a disposable gap block, not a boot block.

---

## 9. Confidence / unknowns

| Claim | Status |
|---|---|
| Boot chain/load table, stage-1 entry, `usermain`, app start | `[PROVEN]` |
| Block 1 = header + stage-1 first 130,560 B; 64 KB zero run inside | `[PROVEN]` |
| NAND 128 KiB erase block | `[INFERRED]` from driver geometry; confirm ONFI |
| `loader1` NAND read/write API exists | `[PROVEN]` code |
| EL1 can call the NAND API / access NAND MMIO | `[UNKNOWN]` — E5 |
| NAND erase function / write semantics | `[UNKNOWN]` — E7 |
| No boot-time authentication in loader1/stage-1 | `[PROVEN/NOT FOUND]`; mask ROM `[UNKNOWN]` |
| Normal switch preserves DRAM | `[PROVEN]` |
| H2 survives into stock mode | `[UNKNOWN]` — E4 |
| App region re-decompressed on warm resume | `[UNKNOWN]` — E3 |
| `program` compression format | `[UNKNOWN]` — E0/E1 |
| `eep_ow` flash mapping/A-B commit | `[INFERRED/UNKNOWN]` |
| `rootfs1/2` squashfs rebuild + NAND write | `[INFERRED]` |
| IIX cross-flash compatibility | `[UNKNOWN]` |
| Mask ROM recovery / UART/JTAG test pads | `[UNKNOWN]` |

**Bottom line:** the project now has a plausible, testable persistent boot path that does not require `loader1` or `program` recompression: a stage-1 `usermain` bootstrap, rehearsed in volatile DRAM, then written as one 128 KiB block (or a gap image + header). The critical unknowns are EL1 NAND access, erase semantics, and mask-ROM recovery. Prove those on a donor body before any boot-block write on the main camera.

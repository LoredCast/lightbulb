# S5 II (`MC8223`, FW 3.7) — Boot Chain, Firmware Integrity & SD-Card Service/Autoload Study (T6 & T12)

**Classification:** Class O — **Documentation only (`P` boundary strictly enforced).**  
**Scope:** Strictly offline audit of existing dumps, extracted Linux rootfs/init scripts, RTOS disassembly, and `.UPD` container structure. **Zero** camera writes, **zero** flash/EEPROM/boot-chain modifications, **zero** protection-bypass designs.

---

## 1. Executive Verdict (T6 & T12 Acceptance Answers)

| Question | Verdict | Summary Evidence |
| :--- | :---: | :--- |
| **T6:** Does stock S5 II FW 3.7 provide a non-persistent SD-card service/autoload workflow that launches body code at boot without USB? | **NO body-code autoload found yet** (negative finding across the enumerated surfaces) | `loader1`, RTOS `usermain()` / `0x1_1D16_1060`, `/sbin/finit` + all 49 `/etc/init.d/*` scripts (49/49 recovered from the live rootfs1), and the 212 `04DA:2370` USB opcode handlers do not read/execute an SD boot script or body-code binary. **Scope limits in §6:** daemon internals, all 308 RTOS tasks, and the on-camera service menu were not fully audited; the stock firmware updater is a separate SD path. |
| **T6 (specific check):** What is `0x1_0FA4_B26C`? | **DFS transport mode flag (`proven`) — NOT an SD-autoload trigger** | Audited in `dfs_api_16k.dis`: `uint8_t` flag at `0x1_0FA4_B26C` selects `0` = Linux `/usr/pvc/bin/dfs` IPC proxy (`0x12000`) vs. non-zero = native RTOS FAT fallback (`0x1_1CB3_xxxx`). It does not control boot or service-mode auto-execution. |
| **T12:** Which boot/autoload options are **volatile**? | **1 verified volatile path (Service Mode USB trigger); 0 SD-card body-code autoload paths found yet** | The only verified non-persistent path that loads & runs code without modifying flash/EEPROM is booting into Temporary Service Mode (`PLAYBACK + AF ON + Power ON`, `04DA:2370`) and issuing a volatile DRAM trigger over USB. The stock SD-card firmware updater exists but is user-triggered and **writes flash**. |

> **Current evidence gap:** no SD boot hook has been found yet. This is not a conclusion that the vendor disallows or blocks such a path; it only reflects the surfaces audited so far.

---

## 2. Stock Boot Chain & Hardware Initialization (`proven`)

Reconstructed from `s5ii_08200000_256k.bin`, `s5ii_08400000_64k.bin`, `s5ii_app_start_8k.bin`, `s5ii_dtb.dts`, and `s5ii_firmware_research.md`:

1. **On-Chip Mask ROM → EL3 `loader1` (`0x0820_0000 .. 0x0821_FFFF`, 128 KiB):**
   - Reset stub at `0x0000_0000` (alias of `0x0840_0000`) jumps directly to `0x0820_0000`.
   - `loader1` initializes LPDDR4 (`ddrphy_quickboot` / `ddrphy_fulltraining` / `ddrphy_exit_retention`), parses the fixed flash load table at `0x0840_C990` (not `0x0840_C990`; that is the boot-mode struct pointer), and copies **entry 0 (RTOS stage-1)** plus the app manifest/image into LPDDR4 (`PA 0x4_0000_0000+`). It does **not** copy `zboot`, `Image.gz`, `DTB`, `rootfs1`, or `rootfs2` in its main path; those entries are consumed later (consumer inferred).
   - `loader1` builds `TTBR0_EL1` at `PA 0x4_0FBD_0000` (`0x0840_CB90..0x0840_CFD8`) and releases:
     - **Cores 0–2 (EL1 RTOS):** `PA 0x4_0F92_6000` (`0x0840_0200`) → `VBAR_EL1 = 0x1_0F93_6800` → `SMP T-Kernel Version 1.00.01` (`0x1_0F98_8B90`) → `usermain()` (`0x1_0F93_8430`) → Panasonic main app startup `0x1_1D16_1060` (starts 62 core OSAL tasks and `postboot` overlays at `0x1_1EE9_9F00+`).
     - **Core 3 (EL2/EL1 Linux):** `PA 0x4_0008_0C00` → `zboot` (`0x4_0018_0000`) → `Image.gz` (`Linux 4.19.124` AArch64, `nr_cpu=1`, `nokaslr`, `rdinit=/sbin/finit`, `root=/dev/mtdblock0` from RAM-backed `slram0`/`slram1`).
2. **Linux Core 3 Init Sequence (`s5ii_rootfs1_files.txt` & extracted `/etc/init.d/*`):**
   - `/sbin/finit` mounts `slram0`/`slram1` (`S02-mount`), loads Milbeaut/ICC kernel modules (`S03-modules`, `iccdrvstart`: `iefwcpuiccdrv.ko`, `iefwcpuicsmdrv.ko`, `pvc_dfs_lock.ko`), and starts `/usr/pvc/bin/nwa` (`Core 3 ICC 0xC001 ↔ Core 2 RTOS 0x8001`).
   - Core 2 RTOS (`NwabTaskMain.c` `0x1_1CB6_7D30`) sends `0x5004` (`NET_EVT_MODEL_CONFIG`, `ModelNumber = 0x0157` from compiled-in `program` header `0x1_0F93_601C`), triggering `/etc/init.d/{netstart,usbdevstart,usbhostinit,mediastart}` which launch `dfs`, `usbd`, `ua`, and `nws`.
   - **Audit of all 49 `/etc/init.d/*` scripts and all 1,528 files in `rootfs1` + `rootfs2`:** Zero **init scripts** scan `/mnt/sd*`, `/dev/sdd*`, or any FAT volume for autorun scripts, `.SH`, `.BIN`, `.DAT`, or service payloads. This does **not** cover the internals of every daemon (`dfs`, `usbd`, `ua`, `nwa`, `nws`, `psm`, `cam.fcgi`); see §6.

---

## 3. Firmware Update Integrity & Authentication Requirements (`proven`)

Audited from `S5m2_V37.bin` (`179,207,168 B`), `S5m2XV27.bin`, and `lumix-fullframe-reverse/docs/en/{02-firmware-structure,03-crypto-analysis}.md`:

1. **Stock SD-card firmware update (`S5m2_V37.bin` / `.BIN` in SD root):**
   - Triggered manually via *Menu → Setup → Version Disp. → Firmware Update* (or Playback button with update file present). **Open question:** whether the camera also probes the SD root for an update at every power-on (and only prompts) has **not** been traced; that would still be a user-confirmed flash, not a body-code autoload.
   - **Cryptographic protections:**
     - Container `CRC32` over `0x200..EOF`.
     - **ECDSA P-256 digital signature** (`64 B` `(r || s)` at header `+0x220`) verified by the camera before flashing; blocks any modified `.UPD`/`.BIN` container.
     - Per-partition **AES-CTR-class encryption** with unique per-model + per-partition subkeys and 12-byte nonces (`+0x4C..+0x57` in each 92-byte entry at `+0x2DC`).
     - Per-partition plaintext **SHA-256 digest** (`+0x2C..+0x4B`).
   - **Status:** modified firmware fails the signature check. As of now, all project changes are volatile.

---

## 4. Service Mode Workflow & `0x1_0FA4_B26C` Audit (`proven`)

### 4.1 Temporary Service Mode (`PLAYBACK + AF ON + Power ON`)
- Holding `PLAYBACK + AF ON` during power-on enters Panasonic's Temporary Service Mode (`04DA:2370`, USB interface `ff/a0/b0`).
- `/etc/init.d/usbgadget` brings up DWC3 FunctionFS (`UseFFS=1`), `usbd` bridges raw USB frames over Core 3 ICC `0xC002 → Core 0 0x0001`, and Core 0 RTOS (`TSK1156` → `TSK1155` → `0x1_1FCF_2230`) executes the 212-opcode service table (`0x00..0xD3`).
- **EEPROM / ROM Backup:** The temporary service menu includes `[ROM BACKUP]` options that read/write EEPROM calibration partitions. They are not used in this project so far.
- **No SD auto-exec in the USB opcode handlers (`proven` for the dispatch layer):** Auditing `s5ii_opcode_jtbl.bin` (212 opcodes), `s5ii_app_start_8k.bin`, and `s5ii_svc_class_16k_b.dis` confirms that the service handlers only access the SD card on explicit USB commands (e.g., `\USBTEST0.tmp` read/write test via `DFS_Open/Read/Write/Close`), never automatically at boot. **Not covered:** the on-camera service menu / UI-driven actions, which are not part of the USB opcode table.

### 4.2 Exact Role of `0x1_0FA4_B26C` (`proven`)
- In `s5ii_dfs_opcode_table.md` (`dfs_api_16k.dis:0x11CF32604, 0x11CF32770, 0x11CF328B8, 0x11CF32A78`):
  - `0x1_0FA4_B26C == 0` (stock default): `DFS_Open/Read/Write/Close` route over ICC `0x12000` to Linux `/usr/pvc/bin/dfs` using volume handles in `0x1_15D4_8A38`.
  - `0x1_0FA4_B26C != 0`: redirects DFS wrappers to direct native RTOS FAT functions (`0x1_1CB3_xxxx`), which reject Linux proxy volume handles (`0xA401`).
- **Conclusion:** `0x1_0FA4_B26C` is purely an internal DFS transport selector, unrelated to boot or service-mode autoloading.

---

## 5. Summary of Options (T12)

| Option | Stock/Documented? | Volatile? | Requires USB Host? | Verdict & Recommendation |
| :--- | :---: | :---: | :---: | :--- |
| **1. Temporary Service Mode + One-Shot Volatile USB Trigger (`launch_doom.py`)** | Stock `04DA:2370` + volatile DRAM | **YES** (battery pull restores 100% stock) | Yes (trigger only; untethered afterward!) | **RECOMMENDED — best workflow so far.** Supports untethered play after a ~1 s USB trigger; portable via an Android phone (OTG/WebUSB/Termux) or pocket SBC (e.g., Raspberry Pi Zero). |
| **2. Stock-Mode PTP/MTP (`04DA:2382`) / Wi-Fi HTTP (`cam.cgi`)** | Stock tether/app API | **YES** | Yes (USB or Wi-Fi) | Useful for standard camera remote control (`psm` settings/shutter), but exposes **no** arbitrary code execution or display takeover. |
| **3. SD-Card Auto-Exec at Stock Boot** | **No body-code path found yet** on FW 3.7 | N/A | No | **No body-code autoload has been found in the audited surfaces.** The stock SD firmware updater exists but is user-triggered and writes flash; the boot-time scan behavior and several non-init surfaces remain untraced (§6). |
| **4. Flash / Bootloader / `.UPD` Modification** | No; cryptographically closed | **NO** | No | Not used so far; modified packages fail the signature check. |

### Practical Portable Alternative (Volatile)
Because Doom runs **completely untethered** once launched (and the host USB link is not needed during play, per T4/T7), the closest equivalent to "boot-to-Doom on the go" while staying volatile is:
1. Keep only `\DOOM.TXT` and `\FREEDOOM.WAD` on the SD card.
2. Boot holding `PLAYBACK + AF ON`, connect a tiny USB-C host (laptop, Linux handheld, Raspberry Pi Zero, or Android OTG running `launch_doom.py --execute --duration 0`) for ~2–5 seconds to fire the one-shot `op 0x76` + `op 0x66` trigger.
3. Unplug USB and play untethered; press **`DISP + Q`** (or power cycle / battery pull) to return cleanly to stock camera operation.

---

## 6. Scope Limits & Falsification Checklist (why “0 autoload” is narrower than it sounds)

The T6 result is a **negative finding across the enumerated surfaces**, not a proof that the camera never reads or acts on the SD card at boot. Read the verdict as:

> **No body-code autoload has been found in `loader1`, the RTOS main startup, the 47 Linux init scripts, or the 212 USB service-opcode handlers yet. A stock, user-triggered SD firmware update exists and writes flash.**

### 6.1 Surfaces not fully audited

1. **`loader1` storage initialization:** The loader's storage MMIO is the **Cadence NAND controller at `0x1980_0000`** (DTB `nand-controller@19800000`, `status = "disabled"` for Linux), using the fixed flash load table at `0x0840_C990`. Its disassembly contains **no `0x1983_0000` SDHCI references** (the SD card is Linux `mmc0@19830000`, `status = "okay"`), and no FAT/MBR/path strings. Pre-Linux SD autoload is therefore **very unlikely**, though not mathematically excluded without a full NAND/FAT trace.
2. **RTOS task corpus:** `usermain()` and the Panasonic app-start path were audited, but all **308 OSAL tasks** were not individually searched for `DFS_Open`/`DFS_Read` call sites or fixed SD paths. A late-starting task could still probe the card.
3. **Linux daemons:** the 47 init scripts were audited. **`dfs` is now fully audited** (477,648 B reconstructed; exactly one `system()` call = the fixed `modprobe sdd debug_log_addr=… debug_log_size=…`; no `popen`/`exec*`/`fork`; no autoload/script strings), so the main SD-serving daemon path is closed. `usbd`, `ua`, `nwa`, `nws`, `psm`, and `cam.fcgi` were not fully disassembled; `/etc/www/cam.fcgi` exposes a `/firmware/send` endpoint — a stock-mode upload path, not a boot autoload.
4. **On-camera service menu:** only the USB opcode dispatch was audited. UI-driven service actions (card test, firmware update, ROM backup) are outside that table and were not traced.
5. **Firmware-updater boot probe:** whether the body checks the SD root for `S5m2_V37.bin`/`.UPD` on every power-on and merely prompts is **not traced**. This is a user-confirmed flash path, not a body-code autoload — but it is still an SD-triggered boot path.
6. **Other SD-driven parsers:** image metadata (`\DCIM`), LUT/settings import, and lens `.plf` handling are SD-driven code paths, but they do not execute body code. They are parser surfaces, not a boot autoload.
7. **Mask ROM:** not dumped; a recovery/service path there cannot be ruled out from the current evidence.

### 6.2 Clean falsification experiments (Class O/R, no camera writes)

- **Offline (highest value):** disassemble `loader1`'s `0x1980_0000` storage init and check for MBR/FAT parsing vs the fixed load table; xref `DFS_Open`/`DFS_Read` across the RTOS task start functions; disassemble `finit`, `rcS`, `rc.local`, `S02-mount`, `mediastart`, and `usbgadget`; inspect the service-menu strings and UI handlers.
- **Live Class R:** place a **dummy, invalid** firmware-named file in the SD root (e.g. `S5M2_V99.BIN`), boot normally, and observe whether the camera prompts for an update. Do **not** confirm an update. A prompt proves boot-time SD firmware detection; no prompt means the updater is menu/Playback-triggered. No camera writes occur if the prompt is declined.
- **Live Class R (optional):** create benign `\AUTORUN.TXT`/`\SERVICE.TXT` markers and watch whether any DFS/USB activity appears at boot. This is weaker evidence (absence of a prompt does not prove absence of a read), but it can catch an obvious loader.

Until those are done, the honest claim is **“no evidence of body-code autoload in the audited surfaces”**, not “the camera has zero SD autoload paths.”

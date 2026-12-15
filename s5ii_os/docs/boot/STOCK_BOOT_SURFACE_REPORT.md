# Stock-Mode Boot Surface — Host-Side Static Read-Only Report (T18)

**Date:** 2026-11-28  
**Target:** DC-S5 II (`MC8223`), stock firmware 3.7  
**Task input:** [`STOCK_BOOT_SURFACE_NEXT.md`](STOCK_BOOT_SURFACE_NEXT.md)  
**Scope:** strictly host-side static analysis of existing dumps, disassemblies,
extracted rootfs text, firmware images, and prior live-read-only evidence. No
camera access; no USB/PTP/rig/rigctl execution; no device, flash, EEPROM,
calibration, or boot-chain writes. No boot-chain patch or exploit is designed
or proposed.

Confidence tags: **proven** = directly read from the cited file/address;
**inferred** = follows from cited evidence but is not a direct read; **unknown**
= no sufficient host-side evidence.

---

## 0. Bottom line

1. **No stock-mode SD body-code autoload was found in any newly audited
   surface.** The boot chain, Linux init scripts, `dfs`, `usbd`, `ua`, `nwa`,
   `nws`, `psm`, `cam.fcgi`, and the audited RTOS dispatcher/task-entry windows
   contain no boot-time “read a file from SD and execute it” path. **Proven
   negative** for the cited files; **not proven** for the full 308-task RTOS
   corpus, the on-camera service menu, or the firmware updater.

2. **The stock firmware updater remains the only known SD-triggered firmware
   path, and it is user-confirmed and writes flash.** No `.UPD`/`.BIN`
   path string or boot-time probe exists in the audited Linux binaries or RTOS
   dumps. Whether the body probes the SD root at every power-on is **unknown**;
   if it does, it is a prompt/verification path, not body-code execution.

3. **The SoC/boot chain supports a retained-DRAM boot mode.** `loader1` selects
   `ddrphy_quickboot` / `ddrphy_fulltraining` / `ddrphy_exit_retention` from
   `0x0840_06CC` (`proven` from `s5ii_08200000_256k.bin`). The live SRAM dump
   has mode `2` (`exit_retention`) at that address (`proven`). This is hardware
   capability, not proof that a normal power switch uses it.

4. **A normal power switch preserves DRAM; battery pull clears it.** Proven
   live on 2026-11-28 with a read-only A/B test: the `0x1_C8C0_F000` status
   page and `0x1_C8C0_0000` log page were byte-identical after a normal switch,
   and all `0xFF` after a battery pull. Hook/code survival into stock mode is
   still not demonstrated; the stock boot may reload `program`/`postboot`.
   [`evidence/power_switch_retention_2026-11-28.md`](../../../research/evidence/power_switch_retention_2026-11-28.md).

5. **A stock-mode payload/patch path is therefore not plausible from the
   audited SD/boot surfaces.** The only remaining conceptual route is a
   Service-Mode-installed hook that survives a normal power switch **and** is
   not overwritten by the stock boot’s code reload. Both conditions are
   unproven. No audited SD-autoload path provides a way to change the
   PTP `0x06000013` model/allowlist; the only conceptual volatile route is that
   persistence/code-reload question.

---

## 1. Method and artifacts

### 1.1 New host-side work in this task

- Recovered and audited **45 of 49** `/etc/init.d/*` scripts as contiguous text
  in the host artifact `/tmp/rootfs1_frag7_dec.bin` (129,843 B,
  SHA-256 `cbf53417…e37d52`, decompressed from
  `s5ii_rfs1_frag7.bin`). The four scripts not present
  in that fragment (`usbvbus_on`, `usbvbus_off`, `wlan_setting`,
  `wlan_mod_restart`) are listed in `s5ii_rootfs1_files.txt`
  and are marked **unaudited** here.
- Re-disassembled and audited the Linux daemons `usbd`, `nwa`, `nws`, `psm`,
  `ua`, `ua_p2`, and the `ua`/`ua_p2` `system()`/`execl()` sites.
- Ran a static AArch64 `BL` scan for the RTOS DFS wrappers
  `DFS_Open 0x1_1CF325D0`, `DFS_Close 0x1_1CF32750`,
  `DFS_Read 0x1_1CF32880`, `DFS_Write 0x1_1CF32A40`, and
  `DFS_Seek 0x1_1CF32C10` across the existing RTOS dumps with known base VAs.
- Traced the boot-time `0x1_1D161BE4` call in `s5ii_app_start_8k.bin` to the
  native-FAT helper `0x1_1CB35440` and checked its argument setup.
- Decoded `loader1`’s boot-mode selection at `0x0840_06CC` and the
  `ddrphy_*` paths.
- Re-read the RTOS warm-resume state machine at `0x1_1CB67FC0` in
  `s5ii_core2_nwa_8k.bin`.

### 1.2 Prior evidence reused

- [`S5II_BOOT_AND_SERVICE_STUDY.md`](../../../docs/S5II_BOOT_AND_SERVICE_STUDY.md) §2 and
  §6 (boot chain, prior init-script and loader audit, scope limits).
- [`s5ii_firmware_research.md`](../../../docs/s5ii_firmware_research.md) (memory map,
  service handlers, DFS API, task table, `dfs` audit).
- [`RECOVERY.md`](../status/RECOVERY.md) (cold power-cycle protocol).
- [`s5ii_doom_plan.md`](../../../doom/s5ii_doom_plan.md) (battery-pull vs. USB-reset
  behavior).
- `NEON_DUMPS_NOTES.md` Batch 8/9 (`dfs` and daemon
  audit).
- [`s5ii_dfs_opcode_table.md`](../../../research/notes/storage/s5ii_dfs_opcode_table.md) (DFS wrapper
  signatures).
- [`RTOS_CODEC_GATE_REPORT.md`](../codec/RTOS_CODEC_GATE_REPORT.md) and
  [`evidence/codec_parity_gate_2026-11-28.md`](../../../research/evidence/codec_parity_gate_2026-11-28.md)
  (the stock-mode PTP gate that motivates this task).

### 1.3 Restrictions honored

No camera, USB, PTP, `rig`, or `rigctl` command was run. No device memory,
flash, EEPROM, calibration, or boot-chain write was performed. The only
repository change is this Markdown report. `make -C s5ii_os audit test hil`
remained green (layout audit, host test, and all 13 HIL gates passed).

---

## 2. Updated surface matrix

| # | Surface | Status | What was checked | Evidence |
|---|---|---|---|---|
| 1 | Mask ROM | **unaudited** | Not dumped; cannot rule out a recovery path | `S5II_BOOT_AND_SERVICE_STUDY.md` §6.1 item 7 |
| 2 | `loader1` (`0x0820_0000..0x0821_FFFF`) | **audited** | No SDHCI (`0x1983_0000`) refs; only NAND `0x1980_0000`; no FAT/MBR/path strings; boot-mode DDR retention paths decoded | `s5ii_08200000_256k.bin`; `boot_el3.dis:6994..7480`; §3.1 below |
| 3 | RTOS `usermain()` / Panasonic app start `0x1_1D16_1060` | **audited (main path)** | 67 `osal_sta_tsk` calls; one call into the native-FAT region `0x1_1D161BE4 → 0x1_1CB35440`; no path/buffer args | `s5ii_app_start_8k.bin`; `app_start.dis:687..744` |
| 4 | 308 OSAL task start functions | **partially audited / candidate (late-start DFS)** | `s5ii_osal_task_map.tsv` has 308 rows; only 4 entry VAs resolved (3 dedicated dumps); no DFS wrapper calls in the dumped entry/dispatcher windows | `s5ii_osal_task_map.tsv`; §3.4 |
| 5 | `/sbin/finit`, `rcS`, `rc.local`, `S02-mount` | **audited (scripts); finit by prior study** | Scripts do not scan SD; `mount -a` is the only generic mount; `/etc/fstab` not recovered | `rootfs1_frag7_dec.bin`; `s5ii_rootfs1_files.txt:218,530`; §3.2 |
| 6 | `/etc/init.d/*` (49/49 recovered from live rootfs1) | **audited** | No `/mnt/sd*`, `/dev/mmc*`, `for` over SD, or script execution from SD | live rootfs1; §3.2 |
| 7 | `mediastart` / `dfs` | **audited** | `mediastart` only starts `./dfs`; `dfs` has one fixed `modprobe` `system()`, no `popen`/`exec*`/`fork` | `rootfs1_frag7_dec.bin` 0x93549..0x93644; `NEON_DUMPS_NOTES.md` Batch 9; §3.2–3.3 |
| 8 | `usbd` | **audited** | Raw USB↔ICC bridge; `system()` only starts/stops fixed `/etc/init.d/usb*` and `/tmp/usbgadget.conf`; no SD path | `extracted/rfs2/usbd`; `usbd.dis:0x402c80,0x40475c,0x4048f8`; §3.3 |
| 9 | `ua` / `ua_p2` | **audited** | Mass-storage agents; DFSLib sector I/O; `ua_p2` fixed `/sbin/reboot`; no file execution | `extracted/rfs2/ua`, `ua_p2`; §3.3 |
| 10 | `nwa` | **audited** | `system()` only fixed init scripts, `modprobe`, `pkill`, power-state writes; no SD path | `extracted/rfs1/nwa`; §3.3 |
| 11 | `nws` | **audited** | `system()` only fixed `pkill`/`modprobe -r` and `date` from a config struct; no SD path | `extracted/rfs2/nws`; §3.3 |
| 12 | `psm` | **audited (command strings)** | All `/etc/init.d`, `ifconfig`, cert, `rm /tmp/devid`, `execl` targets are fixed; no `/mnt`, `/dev/mmc`, or SD path | `rfs2-menu/usr/pvc/bin/psm`; §3.3 |
| 13 | `cam.fcgi` | **audited** | No `system`/`popen`/`exec*`; `/firmware/send` is an HTTP upload endpoint, not a boot loader | `s5ii_cam.fcgi`; §3.3 |
| 14 | 212 USB service opcode handlers | **audited** | SD only on explicit `\USBTEST0.tmp` commands; no auto-exec | `S5II_BOOT_AND_SERVICE_STUDY.md` §4.1; `s5ii_svc_class_16k_b.bin` DFS calls |
| 15 | On-camera service menu / UI handlers | **unaudited** | UI-driven actions (card test, firmware update, ROM backup) not dumped | §6.1 item 4 of the boot study |
| 16 | Firmware-updater boot probe | **candidate / unknown** | No `.UPD`/`.BIN` strings in audited Linux or RTOS dumps; no boot-time call traced | §3.6 |
| 17 | LUT / settings / media parsers | **candidate (data-only) / unaudited** | Read files, but no execution path identified | §6.1 item 6 of the boot study |

**Status meaning:** “audited” = the cited file/range was read in this task or
the cited prior audit; “partially audited” = some entries are covered but the
negative is not corpus-wide; “unknown/unaudited” = no sufficient evidence.

---

## 3. Q1 — Does any unaudited stock surface read/execute a file from SD at boot?

### 3.1 Boot chain (`loader1`)

**Proven:**

- `loader1` contains no reference to the SDHCI controller at `0x1983_0000`.
  The only storage MMIO base in the disassembly is the Cadence NAND controller
  `0x1980_0000` (12 `adrp` references at `0x8206D2C..0x82074C4`; e.g.
  `boot_el3.dis:6994`, `:7029`, `:7079`). `grep` for `0x19830000` returns no
  match.
- `loader1` contains no FAT/MBR/path strings: the only printable boot strings
  are `ddrphy_quickboot start`, `ddrphy_fulltraining start`,
  `ddrphy_exit_retention start`, `ddrphy NG`, `ddrphy OK`, and `MILBEAUT`
  (`s5ii_08200000_256k.bin` offsets `0x10630..0x1068B`).
- The prior audit reached the same conclusion: the loader uses the fixed flash
  load table at `0x0840_C990`, not an SD filesystem
  (`S5II_BOOT_AND_SERVICE_STUDY.md` §2, §6.1 item 1).

**Inferred:** pre-Linux SD body-code autoload is very unlikely. **Unknown:**
mask ROM behavior (not dumped).

### 3.2 Linux init (`finit`, `rcS`, `rc.local`, `S02-mount`, `mediastart`)

The recovered scripts are contiguous in `/tmp/rootfs1_frag7_dec.bin`.
Offsets below are decimal file offsets in that artifact.

| Script | Range | Relevant behavior | SD scan/exec? |
|---|---|---|---|
| `S02-mount` | `77530..78792` | `mount -t proc`, `mount -t sysfs`, `mount -a`, tmpfs on `/usr/pvc/etc` | **No**; `mount -a` is generic and `/etc/fstab` was not recovered |
| `mediastart` | `93549..93644` | `modprobe pvc_dfs_lock`; `cd /usr/pvc/bin; ./dfs&` | **No** |
| `rc.local` | `101761..102168` | Loops `/etc/init.d/S??*` and runs each `start` | **No**; fixed rootfs directory |
| `rcS` | `102168..102693` | `exec /etc/init.d/rc S` | **No** |
| `usbdevstart` | `106761..106874` | `cd /usr/pvc/bin; ./usbd&` | **No** |
| `usbgadget` | `106874..113186` | Configfs/FunctionFS helper; `. $2` sources the config path passed by the caller | **No SD path**; only `/tmp/usbgadget.conf` from `usbd` (see §3.3) |
| `netstart` | `100420..101002` | `mount -t squashfs -n -r /dev/mtdblock1 /mnt/rfs2` | **No SD**; internal `mtdblock1` |
| `usbdevicestart` | `103791..105389` | Loads DWC3/gadget modules; starts `ua` | **No** |

**Proven:** none of the 49 recovered scripts contains a scan of `/mnt/sd*`,
`/dev/mmc*`, `/dev/sd*`, a `for` loop over SD, or an execution of a file from
SD. The four previously missing scripts (`usbvbus_on`, `usbvbus_off`,
`wlan_setting`, `wlan_mod_restart`) were recovered from the live rootfs1 and
contain only GPIO/firmware/module operations. `/etc/fstab` was recovered from
the live rootfs1 and contains only `tmpfs`/`devpts`; there is no SD or USB
entry. `mount -a` therefore cannot mount an SD volume at boot. `finit` was
audited in the prior study (`S5II_BOOT_AND_SERVICE_STUDY.md` §2).

### 3.3 Linux daemons

#### `usbd`

**Proven:** `usbd` is a raw USB↔ICC bridge plus gadget manager. Its strings and
disassembly show:

- `/etc/init.d/usbgadget` at file offset `0x8B48`;
- `/tmp/usbgadget.conf` at `0x9290`;
- `UseFFS=%d` at `0x93A2`;
- `0x402C80` builds `"/etc/init.d/usbgadget" + " test_packet"` and calls
  `system()`;
- `0x40475C` and `0x4048F8` build `%s stop %s` / `%s start %s` with
  `/tmp/usbgadget.conf` and call `system()`.

There is no SD path in these commands. The config file is written by `usbd`
itself from USB/ICC data; the audited call sites use the fixed `/tmp` path.
`usbgadget` does source `$2` as a shell fragment, but no audited caller passes
an SD path.

**Unknown:** whether any stock-mode USB descriptor negotiation can influence
the config fields enough to alter the sourced shell content; that is a
stock-USB parser question, not an SD boot autoload, and is outside this task.

#### `ua` / `ua_p2`

**Proven:** `ua` and `ua_p2` are USB mass-storage agents built around
`libDFSLib.so` (`DFSLib_DeviceOpen`, `DFSLib_DeviceSectorRead`,
`DFSLib_DeviceSectorWrite`, `DFSLib_DeviceGetGeoInfo`). They read/write SD
sectors as a block device; they do not parse or execute a file. `ua_p2` has one
`system()` at `0x40224C` using the fixed string `/sbin/reboot` (file offset
`0xA4E8`).

**Proven:** no path-string execution in `ua`/`ua_p2`. **Inferred:** a
card-controlled filesystem cannot cause code execution through these agents
without a separate parser bug, which was not investigated.

#### `nwa`

**Proven:** `nwa` has `system`, `popen`, and `fork` imports, but the command
strings (file offsets) are fixed:

- `/etc/init.d/netstart` (`0x35F8`), `usbdevstart` (`0x3610`),
  `usbhostinit` (`0x3640`), `mediastart` (`0x3690`), `usbhostterm` (`0x3758`),
  `mfgdevstop` (`0x3850`);
- `wifidonglestart %s` / `wifidonglestop %s` (`0x37F8`/`0x3868`), where `%s`
  is an interface name from an RTOS event, not a filesystem path;
- `echo -n mem > /sys/power/state` (`0x3788`) and
  `echo freeze > /sys/power/state` (`0x36B8`);
- `modprobe pvc_eepromdrv` (`0x3660`) and `pkill -e ipeasyc` (`0x3810`).

The one `popen()` at `0x401B48` runs `pgrep \b%s\b` (string `0x3580`) as a
process-existence check; it does not open a file. The RTOS lifecycle commands `0x500C` (mediastart), `0x5009` (freeze),
`0x500E`/`0x500F` (suspend/resume) are fixed actions. No SD path reaches
`system()`.

#### `nws`

**Proven:** `nws`’s `system()` calls at `0x401050..0x401098` are fixed
`pkill nwa`, `pkill kaosmile`, and `modprobe -r dhd/pvc01s_sdio/ppckao/ppcirq/ppcdev`
(strings at file offsets `0x1A90..0x1B08`). The call at `0x4017C4` builds a
`date %02d%02d%02d%02d%d.%02d` command from a `SET_CONFIG` struct; it is a
clock setter, not a file loader.

#### `psm`

**Proven:** `psm` contains many `system()`/`execl()` sites. The recovered
static command/path strings (file offsets) are fixed:

- `/etc/init.d/lighttpd` (`0x6D498`), `make_cert_root` (`0xA0DA8`),
  `make_cert_server` (`0xA10C8`);
- `rm -f /tmp/devid` (`0x72700`), `ifconfig …` (`0xA1438`, `0xA14A0`),
  `pkill -f dhcpd` (`0xA1578`), `/usr/sbin/dhcpd` (`0xA1720`),
  `/usr/sbin/dhcpcd` (`0xA1810`);
- `execl` targets `/usr/pvc/bin/overnat` (`0x46D440`, call `0x4053C0`) and
  `/usr/pvc/bin/dlna` (`0x483DB0`, call `0x4345D8`).

A full path-string scan of `psm` finds no `/mnt`, `/dev/mmc`, `/dev/sd`, or
media-gallery *filesystem* command. The `/media/*`, `/lut/*`, and `/firmware/*`
strings are HTTP/CGI endpoint names, not shell paths.

**Residual taint point:** one `popen()` at `0x46A458` executes a caller-supplied
command string (its `x0` argument); the audited callers build it from fixed
data, but this is the main place a runtime path could enter. **Unknown:**
whether any caller can supply an SD-derived command; no evidence of one was
found.

#### `cam.fcgi`

**Proven:** `cam.fcgi` has no `system`, `popen`, `exec*`, or `fork` imports
(`readelf -Ws`). Its strings include `/firmware/send`, `/media/*`, and
`/admin/`; it is a FastCGI bridge to `psm`/`/dev/exmem`. `/firmware/send` is an
HTTP upload endpoint, not a boot-time SD reader.

### 3.4 RTOS OSAL tasks and the app-start path

**Proven:**

- `s5ii_osal_task_map.tsv` contains **308** task rows. Only **4** entry VAs are
  resolved: `TSK1155 0x1_1FD01A20`, `TSK1156 0x1_1FD01980`,
  `TSK4267 0x1_1D1EA8D0`, `TSK4302 0x1_1D0AB800`; dedicated dumps exist for
  TSK1156/TSK4267/TSK4302, while TSK1155 is resolved but not separately dumped.
  67 rows have an `app_start_call_va` (the `tk_sta_tsk` call site), not an
  entry VA.
- A static `BL` scan for the DFS wrappers across the dumps with known base VAs
  found DFS calls **only** in `s5ii_svc_class_16k_b.bin`:
  `0x1FCEAE98` (`DFS_Open`), `0x1FCEAED0` (`DFS_Read`), `0x1FCEAEF8`
  (`DFS_Close`), `0x1FCEAF18` (`DFS_Open`), `0x1FCEAF44` (`DFS_Write`),
  `0x1FCEAF58` (`DFS_Close`), `0x1FCEAF74` (`DFS_Open`), `0x1FCEAF84`
  (`DFS_Close`), `0x1FCEAF9C` (`DFS_Close`), `0x1FCEAFBC` (`DFS_Seek`),
  `0x1FCEB238` (`DFS_Open`), `0x1FCEB264` (`DFS_Write`), `0x1FCEB28C`
  (`DFS_Close`), `0x1FCEB294` (`DFS_Close`), `0x1FCEB2AC` (`DFS_Close`),
  `0x1FCEB2C4` (`DFS_Seek`).
- Zero DFS-wrapper calls were found in `s5ii_app_start_8k.bin`,
  `s5ii_core0_ptp_64k.bin`, `s5ii_core2_nwa_8k.bin`,
  `s5ii_core2_icc8001_8k.bin`, `s5ii_core2_nwa_missing_12k.bin`,
  `s5ii_core2_nwa_tail_16k.bin`, `s5ii_master_dispatch_16k.bin`,
  `s5ii_async_dispatch_12k.bin`, `s5ii_tsk1156_2k.bin`,
  `s5ii_tsk4267_2k.bin`, or `s5ii_tsk4302_2k.bin`.
- `s5ii_app_start_8k.bin` has one call into the native-FAT region between the
  task starts: `0x1D161BE4 → 0x1CB35440` (`app_start.dis:744`). The call site has no
  path/buffer/volume arguments set up; `x0` still holds the previous task-ID
  pointer value. `0x1CB35440` lies in the native-FAT region
  (`0x1CB35xxx`) but is **not** one of the known DFS wrappers (`DFS_Open
  0x1CF325D0`, `DFS_Read 0x1CF32880`). Its role is **unknown**; it is
  consistent with a no-argument DFS/card init or a task-scheduler helper, not
  with a file open.

**Proven negative:** the audited RTOS dispatcher/task-entry windows do not call
the DFS wrappers from task startup. **Unknown:** 304 of the 308 task entry
functions are not dumped; a late-starting task could still contain a DFS read
that is not visible in the current dumps. This is the largest remaining Q1 gap.

### 3.5 On-camera service menu / UI

**Unknown.** The USB opcode dispatch was audited, but the on-camera service
menu actions (card test, firmware update, ROM backup) are UI/handler code in the
RTOS application region and are not in the existing dumps. The service menu’s
`[ROM BACKUP]` path is an EEPROM read/write path and was not used
(`S5II_BOOT_AND_SERVICE_STUDY.md` §4.1). No evidence of a boot-time UI autoload
was found.

### 3.6 Firmware-updater boot probe

**Proven:**

- No `.UPD`, `.BIN`, `S5M2_V`, or firmware-file path string appears in the
  audited Linux daemons or RTOS dumps. `psm` has `fw_update_mode`,
  `lens_fw_update_mode`, and `PsmCmd_Camctrl_FwUpdateMode` (strings at
  `0x88768`, `0x88778`, `0x8F250`), but these are command/menu handlers, not a
  boot-time scanner. `cam.fcgi` exposes `/firmware/send` as an HTTP upload
  endpoint.
- The updater itself is not in the audited Linux binaries; it is expected to be
  in the RTOS application/`postboot` region, which is not dumped.

**Unknown:** whether the body checks the SD root for an update file at every
power-on and only prompts. This is a user-confirmed flash path, not body-code
execution; it is still an SD-triggered boot path worth testing read-only.

---

## 4. SD-autoload candidates and evidence for/against

| Candidate | Evidence for | Evidence against | Status |
|---|---|---|---|
| **Firmware updater boot probe** (`S5M2_V37.BIN`/`.UPD` in SD root) | `psm` has `PsmCmd_Camctrl_FwUpdateMode` (`0x8F250`) and `cam.fcgi` has `/firmware/send`; camera updaters commonly detect a file (inferred) | No `.UPD`/`.BIN` string or boot-time call in audited Linux/RTOS dumps; existing evidence says update is menu/Playback-triggered; `.UPD` is ECDSA-signed and user-confirmed | **Unknown; user-confirmed flash path, not body-code** |
| **`usbgadget` config sourcing** | `usbgadget` executes `. $2`; a caller could in principle pass a script path | Only audited caller is `usbd`, which always passes `/tmp/usbgadget.conf`; no SD path; Service-Mode gadget, not a stock boot loader | **Rejected for SD boot** (proven call sites) |
| **`nwa` lifecycle commands** | `nwa` runs `/etc/init.d/mediastart`, `netstart`, `usbdevstart`, etc. from RTOS events | All paths are fixed rootfs scripts; no SD path; `0x500C` is a boot/lifecycle event, not an autoload | **Rejected** (proven strings/call sites) |
| **`psm` shell commands** | Many `system()`/`execl()` sites | All command strings are fixed init scripts, network tools, cert scripts, or `/tmp`; no `/mnt`/`/dev/mmc` command | **Rejected for SD exec** (proven strings) |
| **`dfs` / media scan** | `dfs` is the SD filesystem proxy; media/gallery paths read SD | `dfs` has one fixed `modprobe` `system()`; no `popen`/`exec*`/`fork`; it serves reads, does not execute | **Rejected for body-code** (proven) |
| **`ua`/`ua_p2` mass storage** | They read/write SD sectors | Block-device only; `ua_p2` fixed `/sbin/reboot`; no file execution | **Rejected for body-code** (proven) |
| **LUT/settings/media parsers** | `psm` exposes `/lut/*` and `/media/*` endpoints; `MC8223_allmenu.xml:539` declares a LUT menu item | Data parsers; no execution path identified; no boot-time call traced | **Data-only; not a code path** (unknown details) |
| **Service-menu card test / ROM backup** | Service menu can access SD/EEPROM (`S5II_BOOT_AND_SERVICE_STUDY.md` §4.1) | User-triggered, not boot; ROM backup is EEPROM read/write | **Not used** |
| **RTOS late-start task DFS read** | 304 task entries not dumped | No DFS calls in the 4 known entries or the app-start dispatcher; no path strings in audited dumps | **Unknown; largest gap** |
| **Mask ROM recovery path** | Mask ROM not dumped (`S5II_BOOT_AND_SERVICE_STUDY.md` §6.1 item 7) | No evidence | **Unknown** |

**Conclusion:** no candidate in the audited set both (a) runs at stock boot and
(b) executes an SD file. The firmware updater is the only SD-triggered firmware
path, and it is a signed, user-confirmed flash path; whether it is also probed
at boot is unknown.

---

## 5. Q2 — Does a normal power switch preserve DRAM/RTOS state or hooks?

### 5.1 Proven facts

1. **Battery removal clears the volatile state.** The Doom plan records that a
   battery pull resets the DFS mode flag `0x1_0FA4B26C`, DRAM, and the
   handler/cave (`s5ii_doom_plan.md:22`). `RECOVERY.md` §2/§4 uses the same
   distinction: camera DRAM is volatile, and the cold protocol is power OFF +
   battery disconnect for at least 5 s to drain standby rails
   (`PWRCNT` cold latch reset) (`RECOVERY.md:40,61..66`).
2. **A host USB reset preserves DRAM and hooks.** After a USB endpoint wedge,
   `dev.reset()` + re-enumeration recovered the link without a reboot; the
   handler, cave payload, and the first 9 MiB of DRAM survived
   (`s5ii_doom_plan.md:302`). This proves that “volatile” does not mean “lost on
   every reset”; it means “lost on power removal.”
3. **The boot chain has a retained-DRAM mode.** `loader1` reads
   `0x0840_06CC` at `0x8204518` and dispatches:
   - `0` → `0x820453C` / `0x8210630` = `ddrphy_quickboot start`;
   - `1` → `0x8204714` / `0x8210648` = `ddrphy_fulltraining start`;
   - `2` → `0x8204B70` / `0x8210663` = `ddrphy_exit_retention start`.
   The live 64 KiB SRAM dump `s5ii_08400000_64k.bin` has `0x0840_06CC = 2`
   (`+0x6CC` = `02 00 00 00`). That is consistent with the retention-exit path
   having been selected on that boot, but the dump is post-boot and does not by
   itself prove which path ran. `0x8206678` is the mode-setting helper: it
   writes `0x0840_06CC = 1` at `0x82066D8`/`0x82066FC`/`0x820670C` and `= 2` at
   `0x8206760`, based on two bytes at the pointer arguments.
4. **The RTOS has a warm-resume state machine.** `s5ii_core2_nwa_8k.dis`
   `0x1CB67FC0` switches on a state variable; state 4 at `0x1CB68014`
   compares a live version word (`[0x1CB68348]`) with a cached word at
   `PA 0x4_036F_FFFC` (`0x1CB68060..0x1CB68078`), stores the new value, logs
   line 1164, and rebuilds the `0x5004` model-config packet at `0x1CB680C0`
   (`s5ii_firmware_research.md:446`). This proves a warm-resume version-check
   concept in the RTOS, not the normal power-switch behavior.

### 5.2 Inferred but not proven

- **Medium confidence:** a normal power switch may leave the standby rails
  powered and DRAM in self-refresh, because the documented cold reset requires
  battery disconnection to “drain standby rails” and reset `PWRCNT`
  (`RECOVERY.md:61..66`). The loader’s retention mode and the RTOS warm-resume
  state machine are consistent with this.
- **Medium confidence:** the stock boot reloads `program`/`postboot` from the
  fixed flash load table on a cold boot (`S5II_BOOT_AND_SERVICE_STUDY.md` §2),
  which would overwrite a hook placed in RTOS code. Whether the
  quickboot/retention path skips that reload is **unknown**; the audited
  loader image-copy helpers do not themselves read `0x0840_06CC`, but the full
  copy call graph was not traced.
- **Low/medium confidence:** the operational instruction “battery-pull required
  before normal use” after a hook run (`s5ii_doom_plan.md:22`) implies the team
  did not trust a normal power switch to clear the volatile state. It is not a
  controlled A/B measurement.

### 5.3 Unknown / contradictory evidence

- `NEON_DUMPS_NOTES.md:203` says the camera was “power-cycled” after a Doom run
  and the previous run’s audio/telemetry pages read `0xFF`. If that was a
  normal power switch, it is evidence against DRAM retention; if it was a
  battery pull (the documented recovery), it is evidence for nothing. The note
  does not distinguish the two.
- `s5ii_firmware_research(1).md:74` states that the **S5 Mark I** unlock
  survives a normal power switch via DRAM self-refresh. That is an analogous
  platform (old 32-bit ARM), not proof for the S5 II.
- `s5ii_allintra_test_plan.md:185..186` warns that a research flag may persist
  after a “normal power-cycle” and require battery removal. This is weak
  evidence that some state survives a normal switch, but the flag may live in
  EEPROM or another non-DRAM store.

### 5.4 Can a Service Mode payload/hook survive into stock mode?

**Answer: not demonstrated; conditionally plausible.**

Two independent conditions would both need to hold:

1. A normal power switch must preserve the DRAM page containing the hook/payload.
2. The stock boot must not overwrite that page with a fresh copy of the
   `program`/`postboot` code before the hooked function runs.

Condition 1 is plausible (medium confidence) from the retention mode and the
cold-recovery protocol. Condition 2 is **unknown**; the boot chain is documented
as copying `program` from flash, and the only evidence for a skip is the
existence of a warm-resume state machine, which is not a code-reload bypass.
No experiment has shown a Service Mode hook at `0x1D0A_BA10` or the op-0x66
cave surviving a normal power switch into stock mode.

**Practical consequence:** normal-switch DRAM retention is now proven (live
addendum, §9), but a stock-mode payload/patch path is **not yet usable** for
the PTP `0x06000013` gate. It still requires a separate volatile-hook
experiment proving that the hook survives the stock boot and is reached in
stock mode.

---

## 6. Is a stock-mode payload or patch path plausible?

| Route | Evidence | Verdict |
|---|---|---|
| **SD body-code autoload at stock boot** | No audited surface reads/executes an SD file at boot; only the signed firmware updater reads an update file, user-triggered | **Not plausible from current evidence** |
| **Stock feature that loads a data file (LUT/settings/firmware)** | Stock parsers exist, but they load data, not code; no boot-time execution path | **Data-only; cannot change the PTP allowlist without a parser/code bug** |
| **Service Mode hook surviving a normal power switch into stock mode** | Retention hardware exists; battery pull clears; normal-switch behavior unproven; code reload behavior unknown | **Plausible but unproven; the only remaining volatile route** |
| **Flash/EEPROM/boot-chain modification** | Cryptographically closed | **Not considered in this report** |
| **PTP/cam.cgi parser exploit** | Not investigated; would be exploit design | **Out of scope** |

The PTP `0x06000013` gate is a model/capability allowlist
(`RTOS_CODEC_GATE_REPORT.md` §0.1, §2.7). Acting on it in stock mode requires
either a stock-mode code-execution entry or a stock-mode data path that changes
the model/allowlist. No such entry was found. The only credible volatile route
is the power-switch hook-survival question, which is unresolved.

---

## 7. Read-only test plan (not executed)

### 7.1 Host-side (no camera)

1. **Init-script corpus — completed.** All 49 scripts were recovered from the
   live rootfs1; the four previously missing scripts (`usbvbus_on`,
   `usbvbus_off`, `wlan_setting`, `wlan_mod_restart`) contain no SD path.
2. **`/etc/fstab` — completed.** It contains only `tmpfs`/`devpts`; no SD or USB
   entry. `mount -a` cannot mount an SD volume at boot.
3. **Disassemble `/sbin/finit`** from rootfs1 (or reconstruct it from a
   repaired SquashFS image) and confirm its `exec`/`mount` calls. The prior
   study says it was audited; this would make the citation first-hand.
4. **Identify `0x1_1CB35440`.** Dump or reconstruct the native-FAT helper called
   once from `0x1D161BE4`; determine whether it is `DFS_Init`/card init or a
   file operation. If it is a file operation, recover its arguments. This is
   the highest-value host-side RTOS gap.
5. **Extend the DFS `BL` scan** to the remaining app-region dumps as they are
   captured. The current scan covers only the dumps with known base VAs; the
   304 unknown task entries are not covered.
6. **Audit the firmware-update call graph** in `psm` and `cam.fcgi`
   (`PsmCmd_Camctrl_FwUpdateMode`, `/firmware/send`, `/firmware/send-prepare`)
   to determine whether any path checks SD at startup or only after a user
   command. This is static only; no updater execution.

### 7.2 Live-read-only (no writes)

1. **Firmware boot-probe test.** Use a disposable SD card with a dummy,
   invalid firmware-named file in the root (e.g. `S5M2_V99.BIN`) and boot
   normally. The dummy file is an SD-media write, not a camera or firmware
   write. Observe whether the camera prompts for an update. **Do not
   confirm the update.** A prompt proves boot-time SD firmware detection; no
   prompt is evidence (not proof) that the updater is menu/Playback-triggered.
   No camera write occurs if the prompt is declined.
2. **Normal-power-switch DRAM retention test.** In Service Mode, read a small
   set of known volatile DRAM pages that change during use (e.g. a live RTOS
   counter/log page, not an EEPROM mirror). Record the values. Switch the
   camera OFF normally, then ON normally into Service Mode, and re-read the
   same pages. Control: repeat after a battery pull. If the values persist
   after a normal switch but not after a battery pull, normal-switch retention
   is proven. This is read-only (low-ring `op 0x75`/`op 0x48` reads only); it
   needs a known-safe page list.
3. **Empty-SD boot observation.** Boot stock with a blank/disposable SD and
   watch for any DFS/USB activity or prompt. This is weak evidence; absence of
   a prompt does not prove absence of a read.

### 7.3 Not part of this report

- Installing a Service Mode hook and then testing survival across a normal
  power switch requires a Class V volatile write. It is **not** part of this
  read-only plan.
- Persistent changes. As of now, everything is volatile.
- `op 0x9C`, high-ring `op 0x48`, and raw DISP MMIO are not used.

---

## 8. Explicit unknowns and confidence

| Claim | Status | Evidence / gap |
|---|---|---|
| `loader1` does not reference SDHCI or FAT/MBR paths | **proven** | `s5ii_08200000_256k.bin`; `boot_el3.dis:6994..7480`; no `0x19830000` match |
| `loader1` supports `ddrphy_exit_retention` and selects it from `0x0840_06CC` | **proven** | `boot_el3.dis:0x8204518,0x8204524,0x8204530,0x8204550`; strings `0x8210630/0x8210648/0x8210663` |
| Live SRAM dump has `0x0840_06CC = 2` | **proven** | `s5ii_08400000_64k.bin` `+0x6CC` = `02 00 00 00` |
| Normal power switch preserves DRAM | **proven (live 2026-11-28)** | `evidence/power_switch_retention_2026-11-28.md`; byte-identical pages after normal switch, all `0xFF` after battery pull |
| Battery pull clears DRAM/handler/cave | **proven (operational)** | `s5ii_doom_plan.md:22`; `RECOVERY.md:40` |
| Host USB reset preserves DRAM/handler/cave | **proven (operational)** | `s5ii_doom_plan.md:302` |
| Service Mode hook survives into stock mode | **unknown** | No experiment; code-reload behavior untraced |
| Init scripts scan/execute SD at boot | **proven negative for 49/49 recovered scripts** | live rootfs1; §3.2 |
| `finit` scans/executes SD | **prior audit says no; not re-disassembled** | `S5II_BOOT_AND_SERVICE_STUDY.md` §2 |
| `dfs` executes SD files | **proven negative** | `NEON_DUMPS_NOTES.md` Batch 9; one fixed `modprobe` `system()` |
| `usbd`/`nwa`/`nws`/`psm`/`ua`/`cam.fcgi` execute SD files | **proven negative for recovered command strings** | §3.3 |
| 308 RTOS tasks contain no DFS boot read | **unknown** | Only 4 entry VAs dumped; 304 unknown |
| `0x1CB35440` is a file operation | **unknown** | Called once from `0x1D161BE4` with no path args; likely init |
| Firmware updater probes SD at every power-on | **unknown** | No `.UPD`/`.BIN` string or boot call in audited dumps |
| On-camera service menu autoloads a file | **unknown** | UI/handler region not dumped |
| Stock-mode payload/patch path exists today | **not proven; not plausible from audited surfaces** | §6 |

---

## 8.5 Live addendum — normal-switch retention (2026-11-28)

Read-only `op 0x75` test, Service Mode `04DA:2370`:

- Pages: `0x1_C8C0_F000` (96 B status) and `0x1_C8C0_0000` (256 B log).
- Baseline, normal power switch, battery pull.
- Normal switch: **0 / 0 bytes differed**; both pages byte-identical.
- Battery pull (≥5 s): status 92/96 and log 256/256 bytes differed; all `0xFF`.

**Conclusion:** a normal S5 II power switch preserves these DRAM pages;
battery pull clears them. This proves the retention behavior, not hook/code
survival across the stock boot reload.

Evidence: [`evidence/power_switch_retention_2026-11-28.md`](../../../research/evidence/power_switch_retention_2026-11-28.md).

## 9. Appendix — key addresses and artifacts

| Item | Address / artifact | Use |
|---|---|---|
| EL3 `loader1` | `s5ii_08200000_256k.bin`, base `0x0820_0000` | Boot mode, DDR retention, no SDHCI |
| Boot SRAM / mode word | `0x0840_06CC`; `s5ii_08400000_64k.bin` `+0x6CC` | `0` quickboot, `1` fulltraining, `2` exit_retention |
| RTOS app start | `0x1_1D16_1060`; `s5ii_app_start_8k.bin` | 67 `osal_sta_tsk` calls; `0x1D161BE4` extra call |
| Native-FAT helper | `0x1_1CB35440` | Unknown role; called once at app start |
| DFS wrappers | `DFS_Open 0x1_1CF325D0`, `DFS_Read 0x1_1CF32880`, `DFS_Write 0x1_1CF32A40`, `DFS_Close 0x1_1CF32750`, `DFS_Seek 0x1_1CF32C10` | Static `BL` scan targets |
| Service DFS calls | `s5ii_svc_class_16k_b.bin` `0x1FCEAE98..0x1FCEB2C4` | Explicit USB `\USBTEST0.tmp` path |
| RTOS warm-resume | `0x1_1CB67FC0`; `s5ii_core2_nwa_8k.bin` | Version check vs. `PA 0x4_036F_FFFC` |
| Linux init scripts | live rootfs1 (`ROOTFS1.BIN`) | 49/49 scripts, offsets in §3.2 |
| `usbd` gadget commands | `0x402C80`, `0x40475C`, `0x4048F8`; strings `0x8B48`, `0x9290`, `0x93A2` | Fixed `/tmp/usbgadget.conf` |
| `psm` fixed exec targets | `0x46D440` (`overnat`), `0x483DB0` (`dlna`) | No SD path |
| `ua_p2` reboot | `0x40224C`; string `0xA4E8` | Fixed `/sbin/reboot` |
| `cam.fcgi` firmware endpoint | string `/firmware/send` | HTTP upload, not boot |

---

## 10. Safety and scope statement

The static analysis in this report did not access the camera. The live
addendum in §8.5 used read-only `op 0x75` reads and physical power cycling; no
camera, flash, EEPROM, calibration, or boot-chain write was performed. No
boot-chain patch or exploit is designed or proposed. The remaining live test
plans in §7.2 are plans only.

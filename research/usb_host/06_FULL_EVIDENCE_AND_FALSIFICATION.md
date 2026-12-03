# S5 II USB-SSD Recording — Full Evidence, Reasoning, and Adversarial Falsification Dossier

**Prepared:** 2026-11-28  
**Target:** Panasonic DC-S5 II, model `MC8223`, firmware 3.7  
**Scope:** stock camera firmware; camera-side recording to a USB-C SSD or any USB mass-storage volume  
**Purpose:** a single self-contained packet for Neon or any independent reviewer. No shell, camera, or artifact access is required to read it.  
**Correction log:** `07_AUDIT_RESPONSE.md` records the external-audit fixes (open flags, cave capture, built-in modules, stale `UNKNOWN`s, confidence boundary).

---

## 0. Bottom line

> **For the audited stock S5 II firmware, there is no camera-side recorder path that writes MOV/ProRes files to a USB mass-storage volume.**

The USB-C port and the Linux USB host stack are real. The camera kernel contains the standard USB mass-storage/SCSI/exFAT stack, so it can enumerate a USB SSD; runtime enumeration was not observed in this session and is not needed for the conclusion. The missing piece is the **file-service sink**: the recorder's Linux file service, `/usr/pvc/bin/dfs`, opens only the two SD-card character devices `/dev/sdd0` and `/dev/sdd1`. It has no USB block-device path, no mount, and no hotplug consumer. `/dev/sdd0` and `/dev/sdd1` are not USB block devices; they are static character nodes served by the Panasonic `sdd.ko` “V11 SD device driver.”

This is a **structural negative at the file-service layer**, not a missing menu trigger and not a hardware absence.

### 0.1 What is claimed

1. The stock S5 II recorder writes its files through the RTOS DFS API to the Linux `dfs` service. `[PROVEN-LIVE + PROVEN-STATIC]`
2. That `dfs` binary exposes only two storage devices: `/dev/sdd0` and `/dev/sdd1`. `[PROVEN-STATIC]`
3. Those two nodes are static character devices `c 80,0` and `c 80,1`, not the USB-storage block device `/dev/sda` `b 8,0`. `[PROVEN-STATIC]`
4. `sdd.ko` is the Panasonic V11 SD device driver, a character driver with SD/SDIO/MMC code and no USB/SCSI/UAS imports or strings. `[PROVEN-STATIC]`
5. No stock init script, mount table, udev/mdev/hotplug rule, or alternate file service mounts or opens `/dev/sda` for the recorder. `[PROVEN-STATIC for the recovered rootfs]`
6. Therefore the audited stock S5 II DFS path cannot write recorder video to a USB-C SSD. `[PROVEN-STATIC for the DFS/sdd.ko path; STRONGLY INFERRED that no unrecovered rootfs2 byte or remaining un-dumped RTOS task hides an alternate path; the 0x1FCE service window is now dumped; live DFS-to-SD path observed]`

### 0.2 What is **not** claimed

- **Not** “the S5 II has no USB host.” It has DWC3/xHCI host support (`usbhoststart`, `usbhostinit`, `uha`, `xhci-plat-hcd`, `dwc3-milbeaut hostmode=1`).
- **Not** “the kernel cannot enumerate a USB SSD.” `usb-storage`, `uas`, `scsi_mod`, `sd_mod`, and `exfat` are built in, and static `/dev/sda` block nodes exist.
- **Not** “there is no way to get video onto an SSD by any means.” External HDMI recorders, computer tethering, network/wireless SSDs, copying files after recording, custom code, and an S5 IIX are all outside this claim.
- **Not** “no future firmware could add it.” The claim is FW 3.7 as audited.
- **Not** “a determined custom patch cannot add it.” A custom USB-aware `dfs`/mount/recorder path is conceivable; it is not stock, and it is not claimed impossible.

### 0.3 Confidence boundary

| Layer | Status |
|---|---|
| The stock `dfs` opens only `/dev/sdd0`/`/dev/sdd1`; those are SD character devices; `sdd.ko` is the V11 SD driver; no mount/hotplug consumer in the recovered rootfs | **`PROVEN-STATIC`** |
| The live recorder file path is RTOS DFS -> this rootfs1 `dfs` | **`PROVEN-LIVE + PROVEN-STATIC`** |
| No unrecovered `rootfs2` binary or remaining un-dumped RTOS task hides a direct USB file writer | **`STRONGLY INFERRED`** — rootfs2 has no `dfs`, no mount/hotplug agent, and `dfs` links no rootfs2 storage library; `USB_StartHost` posts `0x10AB` and the audited file API is DFS. The `0x1FCE` service window is now dumped and its USB code is MSC target/gadget. Not every rootfs2 byte or RTOS task was disassembled. |
| No custom patch, firmware transplant, S5 IIX rootfs, or external workflow could add/record to an SSD | **Not claimed** — explicitly `NON-STOCK`/outside scope |

This is why the operational answer is decisive while the absolute “no possible alternate code anywhere” claim is not made.

### 0.4 Confidence tags used below

| Tag | Meaning |
|---|---|
| `PROVEN-STATIC` | Directly read from the cited bytes, strings, symbols, disassembly, or rootfs file. |
| `PROVEN-LIVE` | Directly observed on the live camera in service mode. |
| `INFERRED` | Follows from the cited evidence but is not a direct byte-level observation. |
| `UNKNOWN` | The relevant artifact is missing or was not inspected. |
| `NON-STOCK` | Possible only with custom code, a firmware transplant, a hardware mod, or an external workflow. |

---

## 1. Chain of custody: the artifacts really are from the live camera

### 1.1 Live `rootfs1` dump

The camera was in service mode as USB `04DA:2370`. A one-shot cave payload read the live `rootfs1` mapping and wrote it to the camera SD card through the stock DFS API.

| Item | Value |
|---|---|
| Read-only source VA | `0x1_012A_0000` |
| Length | `0x360AA5` = 3,541,669 B |
| Output on camera SD | `\DATA\ROOTFS1.BIN` |
| DFS `open` / `write` / `close` status | `0x0` / `0x0` / `0x0` |
| Completion marker | `0x44444444` |
| Payload size | 488 B |
| Payload SHA-256 | `d6f5ca99038c1d853ce9d0431f84272dd6c8d70b1c504451b3df52b12ba18d94` |
| Cave before/after (live session) | 720 B, all zero; restored. The archived `rtdump.bin` service dump differs: it contains non-zero code/data in the 720 B range, so full backup/restore is mandatory, never a zero-page assumption. |
| Stock op `0x66` handler before/after | `0xAA0003E4`; restored |

The image on the host:

```text
size:       3,541,669 B
SHA-256:    98d430b6c0394c9ffa7af6600d0e5bf86269045bc83d30ab7c5a76a4a962944f
magic:      68 73 71 73  ("hsqs")
filesystem: SquashFS 4.0, LZO, 131072-byte blocks
inodes:     982
fragments:  28
```

This matters because the `dfs` and `sdd.ko` analyzed below were extracted from **the running camera's rootfs**, not from an unrelated firmware download.

### 1.2 Extracted artifacts and identity

| Artifact | Size | SHA-256 | Build ID |
|---|---:|---|---|
| `ROOTFS1.BIN` | 3,541,669 B | `98d430b6c0394c9ffa7af6600d0e5bf86269045bc83d30ab7c5a76a4a962944f` | — |
| `dfs` (`/usr/pvc/bin/dfs`) | 477,648 B | `fb8bcf3b3eb55f9b4904f6f394e79d0cf3216ffcc3807ea5cafd6f3c3d8dd115` | `2632f889b2567020bce384280de23cba590e925c` |
| `sdd.ko` (`/lib/modules/4.19.124/extra/sdd.ko`) | 459,896 B | `ac8ed5fe3862b98f96a9884776cbeecb3c75a33b9354f7f178a23d5922f03fe8` | `feda6ce8f236728c81ce26884d0bc8b6de944a59` |

Cross-checks:

- **Boot-chain check:** rootfs1 is not replaced by rootfs2. There is no `pivot_root`, `switch_root`, or `chroot` in the rootfs. `/sbin/finit` also contains no `pivot_root`/`chroot`/`rfs2`/`mtdblock` string; it mounts proc/sysfs/devpts/tmpfs, remounts `/` read-only, and runs `rc.local`. `/etc/init.d/netstart` only does `mkdir /mnt/rfs2` and `mount -t squashfs -n -r /dev/mtdblock1 /mnt/rfs2`. Rootfs2 is a secondary mount, not the new root. `/usr/pvc/bin/dfs` is a regular file in rootfs1 (not a symlink to `/mnt/rfs2`), and `mediastart` runs `./dfs` after `cd /usr/pvc/bin`. The rootfs2 file list contains **no `dfs`**; rootfs1 is the only copy. The start chain is `/etc/init.d/S10-ifup` -> `nwa` -> `/etc/init.d/mediastart` -> rootfs1 `./dfs`. `nwa` loads the literal `/etc/init.d/mediastart` at `0x402010`, passes it to `0x401d38`, and the child calls `system()` at `0x401ddc`. Therefore the audited `dfs` is the runtime file service, and the rootfs1 `/dev` nodes are the runtime `/dev` nodes.
- The `dfs` extracted from the live rootfs is byte-identical to the separately recovered `s5ii_dfs.elf` (`cmp` returned identical; same SHA-256).
- The `sdd.ko` extracted from the live rootfs matches the saved evidence copy byte-for-byte.
- `dfs` is named directly by `/etc/init.d/mediastart`:

```sh
#!/bin/sh
export LD_LIBRARY_PATH=/usr/pvc/lib
modprobe pvc_dfs_lock
cd /usr/pvc/bin
./dfs&
```

### 1.3 Live proof that the DFS path writes to SD

Two independent live observations:

1. **DFS hello test:** an M5 payload opened `\HELLO.TXT`, wrote 16 bytes through `DFS_Open`/`DFS_Write`/`DFS_Close`, and read the exact bytes back. All statuses were `0`.
2. **Rootfs dump:** the 3,541,669-byte `ROOTFS1.BIN` was written to the SD card through the same DFS API with statuses `0`/`0`/`0`.

This proves the audited file service is live and functional, and that its normal target is the SD card. It does not by itself prove the absence of a USB volume; the static `dfs` audit in §3 does that.

---

## 2. The recorder's file path

### 2.1 RTOS DFS API

The recorder-side wrappers are:

| API | Address | Opcode | Signature |
|---|---|---:|---|
| `DFS_Open` | `0x1_1CF325D0` | `0x08` | `(vol_handle, &file_handle, path, access_mode, open_flags, opt_ext)` |
| `DFS_Write` | `0x1_1CF32A40` | `0x0C` | `(file_handle, buffer, length, &written, flags, opt_ext)` |
| `DFS_Close` | `0x1_1CF32750` | `0x09` | `(file_handle, opt_ext)` |

Live state showed the Linux proxy active:

```text
DFS volume table at 0x1_15D4_8A38: 3 x 0x18 bytes
entry 0: populated (SD volume pointer), dev=0
entry 1: empty, dev=0xFFFFFFFF
entry 2: empty, dev=0xFFFFFFFF
native/proxy flag 0x1_0FA4B26C = 0   (Linux dfs proxy)
```

The live `\HELLO.TXT` write/read test used exactly this proxy and succeeded on SD.

### 2.2 The Linux server is `dfs`

The S5 II Linux side has one file service started by `mediastart`: `./dfs`. `dfs` imports `open`, `fopen`, `ioctl`, and `system`, and listens on local Unix sockets:

```text
/tmp/unix_sockstream_dfs_th
/tmp/unix_sockstream_nwa
/tmp/unix_sockstream_dfslib
```

Those are IPC channels, not storage devices. The storage paths in the same binary are only:

```text
modprobe sdd debug_log_addr=%lld debug_log_size=%d
/dev/sdd0
/dev/sdd1
FAT12 / FAT16 / FAT32 / EXFAT
/dev/exmem
```

---

## 3. Decisive binary evidence: `dfs` is SD-only

### 3.1 Identity

```text
file:      ELF 64-bit LSB executable, ARM aarch64, dynamically linked, stripped
size:      477,648 B
SHA-256:   fb8bcf3b3eb55f9b4904f6f394e79d0cf3216ffcc3807ea5cafd6f3c3d8dd115
Build ID:  2632f889b2567020bce384280de23cba590e925c
interp:    /lib/ld-linux-aarch64.so.1
```

### 3.2 Imports: no mount, no exec, no plugin loader

Relevant undefined symbols:

```text
open, fopen, system, ioctl, socket, connect, listen, accept,
recv, send, select, pthread_*, malloc/free, memcpy/memset,
pvc_eeprom_*, libnetutil/PVC_NetEvt_sendFilter
```

There is **no** import of:

```text
mount, umount, popen, fork, vfork, execve, execl, dlopen, dlsym,
openat, syscall, mknod
```

`system` is imported, so it was resolved completely; see §3.3. The only `system()` call is not a mount.

A further structural point: `dfs` imports **no** `read`, `write`, `pread`,
`pwrite`, `fread`, or `fwrite`. It does not use the normal block-device or VFS
read/write API at all. Its storage access is through `ioctl` on the
`/dev/sdd0`/`/dev/sdd1` character devices; `mmap` is used for `/dev/exmem`
shared memory, and the three `fopen` sites are GPIO sysfs. That is why a plain `/dev/sda` symlink or mount cannot substitute for
the `sdd` driver: the interface is different.

### 3.3 Every `open` / `fopen` / `system` call site

`open@plt` is at `0x401570`. The complete call-site set is:

| Call site | Call | Resolved path | Purpose |
|---:|---|---|---|
| `0x40F650` | `open@plt` | `/dev/sdd0` (`0x46CB60`) | SD slot 0 |
| `0x415C18` | `open@plt` | `/dev/sdd1` (`0x46CE88`) | SD slot 1 |
| `0x43DB40` | `open@plt` | `/dev/exmem` (`0x4728F8`) | shared-memory mapping, not storage |

Disassembly excerpts:

```asm
; 0x40F650: open("/dev/sdd0", flags)
40f648: 2a1603e1    mov  w1, w22
40f64c: aa1403e0    mov  x0, x20        ; x20 = "/dev/sdd0"
40f650: 97ffc7c8    bl   0x401570 <open@plt>

; 0x415C18: open("/dev/sdd1", flags)
415c10: 2a1603e1    mov  w1, w22
415c14: aa1403e0    mov  x0, x20        ; x20 = "/dev/sdd1"
415c18: 97ffae56    bl   0x401570 <open@plt>

; 0x43DB40: open("/dev/exmem", O_RDWR)
43db30: b00001a0    adrp x0, 0x472000
43db38: 9123e000    add  x0, x0, #0x8f8 ; "/dev/exmem"
43db40: 97ff0e8c    bl   0x401570 <open@plt>
```

`fopen@plt` is at `0x401540`. The complete call-site set is:

| Call site | Resolved path | Purpose |
|---:|---|---|
| `0x404EB0` | `/sys/class/gpio/gpio%d/value` | GPIO read |
| `0x41EF5C` | `/sys/class/gpio/export` | GPIO export |
| `0x41EFB8` | `/sys/class/gpio/export` | GPIO export |

`system@plt` is at `0x4015F0`. There is exactly one call site:

```asm
40f3c0: b00002e1    adrp x1, 0x46c000
40f3c4: 912ca021    add  x1, x1, #0xb28   ; "modprobe sdd debug_log_addr=%lld debug_log_size=%d"
40f3d4: 97ffc843    bl   0x4014e0 <sprintf@plt>
40f3d8: 910083a0    add  x0, x29, #0x20
40f3dc: 97ffc885    bl   0x4015f0 <system@plt>
```

So `dfs` loads the `sdd` module, then opens `/dev/sdd0` and `/dev/sdd1`. It never runs `mount`, never opens `/dev/sda`, and never launches another file service.

### 3.4 Exhaustive negative string search

```text
$ strings -a s5ii_dfs.elf | rg -i 'usb|scsi|uas|/dev/sda|/dev/sdb|/mnt/usb|usb-storage|usb_storage'
NO MATCHES
```

The complete `/dev`-path set is:

```text
/dev/sdd0
/dev/sdd1
/dev/exmem
```

The only other path-shaped strings are the GPIO sysfs entries and the three local Unix sockets. There is no `/mnt/usb`, no `/dev/sda`, no `/dev/uhadev`, no `/dev/usb_mem0`, and no SCSI/UAS path.

### 3.5 `dfs` uses custom SD ioctls, not block-device reads

`dfs` opens the `sdd` character node and issues Panasonic-specific ioctl commands. Examples from the disassembly:

```asm
40f44c: d28ba1c1    mov  x1, #0x5d0e
40f454: f2b80201    movk x1, #0xc010, lsl #16   ; ioctl cmd 0xC0105D0E
40f468: 97ffc90a    bl   0x401890 <ioctl@plt>

40f49c: d28ba201    mov  x1, #0x5d10
40f4a4: f2b00081    movk x1, #0x8004, lsl #16   ; ioctl cmd 0x80045D10
40f4a8: 97ffc8fa    bl   0x401890 <ioctl@plt>
```

These are SD-driver commands. A generic USB block device (`/dev/sda`, SCSI disk) does not implement them. This is why even a hypothetical `/dev/sdd0 -> /dev/sda` symlink would not be a stock drop-in: `dfs` does not use the block-device read/write API here; it uses the `sdd` character-driver ioctl interface.

The FAT12/16/32/EXFAT parsers in `dfs` are not evidence of a USB path. They are used on the two `sdd` character devices; there is no third device or mountpoint for them to parse.

---

## 4. `/dev/sdd0` and `/dev/sdd1` are SD character devices

### 4.1 Static device nodes in the live rootfs

`unsquashfs -ll` on the live `ROOTFS1.BIN` shows:

```text
brw-rw-rw- root/root   8,  0   /dev/sda
brw-rw-rw- root/root   8,  1   /dev/sda1
brw-rw-rw- root/root   8, 16   /dev/sdb
brw-rw-rw- root/root   8, 17   /dev/sdb1
crw-rw-rw- root/root  80,  0   /dev/sdd0
crw-rw-rw- root/root  80,  1   /dev/sdd1
crw-rw-rw- root/root 121,  0   /dev/uhadev
crw-rw-rw- root/root 240,  0   /dev/usb_mem0
```

The distinction is decisive:

- `/dev/sda` is a **block** device, major 8 — the normal Linux SCSI/USB-storage disk name.
- `/dev/sdd0` and `/dev/sdd1` are **character** devices, major 80 — the Panasonic `sdd` SD interface.
- `/dev/uhadev` is a character device used by `uha` for ICC request/response.
- `/dev/usb_mem0` is a character memory device used by the USB gadget side.

`dfs` opens the `c 80,0` and `c 80,1` nodes. It does not open the `b 8,0` node.

The naming is also wrong for a SCSI disk: standard Linux SCSI naming is `/dev/sdd`
for the whole disk and `/dev/sdd1` for a partition, not `/dev/sdd0`. The
`sdd0`/`sdd1` pair is the custom Panasonic SD character interface.

### 4.2 `sdd.ko` is the V11 SD device driver

`modinfo` on the extracted module:

```text
license:       Proprietary
description:   V11 SD device driver
author:        Panasonic
depends:       (blank)
name:          sdd
vermagic:      4.19.124 SMP mod_unload modversions aarch64
parm:          debug_log_addr:ullong
parm:          debug_log_size:uint
```

It is a **character** driver:

```text
undefined kernel APIs:
  register_chrdev_region, cdev_init, cdev_add, cdev_del,
  unregister_chrdev_region
no block APIs:
  register_blkdev, __register_blkdev, add_disk, gendisk,
  blk_init_queue, blk_mq_*  -> none
```

It imports no USB/SCSI/UAS symbol:

```text
$ nm -a sdd.ko | rg -i 'usb|scsi|uas'
NO MATCHES
```

It contains no USB/SCSI/UAS string:

```text
$ strings -a sdd.ko | rg -i 'usb|scsi|uas'
NO MATCHES
```

Its symbol population is SD/SDIO/MMC:

```text
520 symbol names containing MD_SD
126 symbol names containing gSD
 18 symbol names containing Media_Custom_SD
  2 symbol names containing MMC
  2 symbol names containing UHS
  0 symbol names containing USB, SCSI, or UAS
```

Representative symbols:

```text
MD_SD1_Init_Card
MD_SD2_Init_Card
MD_SD1_Init_Cardif
MD_SD2_Init_Cardif
Media_Custom_SD_Ch1_Uhs1_Int_Handler
Media_Custom_SD_Ch1_Uhs2_Int_Handler
Media_Custom_SD_Change_Voltage_CB
Media_Custom_SD_Get_SDCDX
Media_Custom_SD_Get_WP
gSD1_Card_Status
gSD2_Card_Status
```

Representative strings:

```text
SDIO MD_SD1_Set_Internal_Clock_Enable() Timeout
SDIO MD_SD1_Send_Command11 Card Type Error(SDSC or MMC)
SDIO MD_SD1_Send_Command17 ...
SDIO MD_SD1_Send_Command18 ...
SDIO MD_SD1_Send_Command24 ...
SDIO MD_SD1_Send_Command25 ...
SDIO1 initialize(UHS2)..
SDIO1 initialize(UHS1)..
SDIO1 Ejected.
SDIO1 Inserted.
```

The module dependency line is:

```text
extra/sdd.ko: extra/pvc_dfs_lock.ko
```

`pvc_dfs_lock.ko` is only a mutex wrapper (“DFS Lock Device Driver for linux”; imports `mutex_lock`/`mutex_unlock`). The separate SD host controller is:

```text
kernel/drivers/mmc/host/sdhci-milbeaut.ko
```

and the module aliases identify it as the Socionext Milbeaut SDHCI controller. This is the internal SD host path, not USB.

### 4.3 Why `/dev/sdd0` cannot be a renamed USB device in stock firmware

- The node is a static `c 80,0` node in the SquashFS image, not a udev-created symlink.
- There is no udev daemon, no `mdev`, no hotplug script, and no `usbmount` in the rootfs. The only udev-named files are the client library `libudev.so.1.6.3` and its symlink.
- `sdd.ko` registers a character-major device and uses SD host-controller MMIO/IRQs (`__ioremap`, `request_threaded_irq`, `__arm_smccc_smc`). It has no USB bus code.
- USB storage in Linux is the SCSI block path (`usb-storage`/`uas` -> `scsi_mod` -> `sd_mod`), which creates block devices such as `/dev/sda`, not `c 80,0`.
- Replacing `/dev/sdd0` with a symlink to `/dev/sda` is not stock: the rootfs is read-only SquashFS, `/dev` is static, there is no code to create the link, and `dfs` uses SD-specific ioctls, not block reads.

---

## 5. The kernel supports USB storage; the file service does not use it

This section is important because it shows the negative is not “the port is dead.” The host path is present; the missing part is the consumer.

### 5.1 Built-in USB storage / SCSI / exFAT

`/lib/modules/4.19.124/modules.builtin` contains:

```text
kernel/drivers/scsi/scsi_mod.ko
kernel/drivers/scsi/sd_mod.ko
kernel/drivers/staging/exfat/exfat.ko
kernel/drivers/usb/storage/uas.ko
kernel/drivers/usb/storage/usb-storage.ko
```

So the kernel has the normal USB mass-storage -> SCSI disk -> block layer -> exFAT stack. A USB SSD can be enumerated. That does not create a DFS volume.

### 5.2 Host-start scripts

`/etc/init.d/usbhoststart`:

```sh
#!/bin/sh
# usb-host start script

export LD_LIBRARY_PATH=/usr/pvc/lib
export PATH=/bin:/sbin:/usr/bin:/usr/sbin:/usr/pvc/bin

echo "054c:0cfe:u" > /sys/module/usb_storage/parameters/quirks

modprobe xhci-plat-hcd
RET=$?
if test 0 -ne $RET; then
    echo "xhci-plat-hcd : modprobe failed($RET)"
    exit 255
fi

modprobe dwc3-milbeaut hostmode=1
RET=$?
if test 0 -ne $RET; then
    modprobe -r xhci-plat-hcd
    echo "dwc3-milbeaut : modprobe failed($RET)"
    exit 255
fi
```

`/etc/init.d/usbhostinit`:

```sh
#!/bin/sh
# usb-host init script

echo "### modprobe usbcore"
modprobe usbcore

echo "### modprobe uhadev"
modprobe uhadev

cd /usr/pvc/bin

# activate "usbh_agent" process
./uha&
```

`uha` is the ICC-controlled host agent. Its strings include:

```text
/etc/init.d/usbhoststart
/etc/init.d/usbhoststop
/dev/uhadev
uha_dev_open
uha_dev_read
uha_dev_write
CPU_Icc_Open
CPU_Icc_Read
```

Its only `system()` call site is at `0x401028`; `x19` is set to either `usbhoststart` or `usbhoststop`. It does not mount anything and has no `/dev/sda` string.

### 5.3 `/dev/sda` exists but no recovered user-space file opens it

`/dev/sda` and `/dev/sda1` are static block nodes (`b 8,0`, `b 8,1`), as shown in §4.1. That means the device name is anticipated by the rootfs. But an exhaustive string search of the recovered rootfs found:

```text
only file containing literal "/dev/sd" ...:  /usr/pvc/bin/dfs
occurrences:
  /dev/sdd0
  /dev/sdd1
```

No script, daemon, or binary in the recovered rootfs contains `/dev/sda`, `/dev/sdb`, `/mnt/usb`, or a USB-storage mount command. The static `/dev/sda` node is unused by the recorder.

### 5.4 `fstab`, `mount -a`, and hotplug

The live rootfs `/etc/fstab` is:

```text
tmpfs /tmp tmpfs defaults 0 0
none /dev/pts devpts defaults 0 0
tmpfs /dev/shm tmpfs defaults,mode=0777 0 0
tmpfs /dev/bus tmpfs defaults,mode=0777 0 0
tmpfs /run tmpfs defaults,mode=0755 0 0
#tmpfs /var tmpfs defaults,mode=0755 0 0
```

There is no USB entry. `/etc/init.d/S02-mount` runs `mount -a` at boot only. Even if a USB entry existed, `mount -a` is not a hotplug mechanism; it would not mount an SSD attached later.

The only mounted paths are:

```text
/mnt/rfs2      (squashfs from /dev/mtdblock1)
/mnt/CamShare  (created by netstart; no mount shown)
```

There is no `/mnt/usb`. The combined rootfs1/rootfs2 file lists contain no `udevd`, `mdev`, `hotplug`, `usbmount`, or `autofs` script. `libudev.so.1` is a client library, not a daemon.

### 5.5 The gadget side is the opposite direction

The camera also has USB **device/gadget** support. That is not a host storage sink:

| Component | Evidence | Direction |
|---|---|---|
| `ua` | 39,288 B; imports `open64`, `ioctl`; strings `/dev/g_ms`, `/dev/scullp0`, `ua_SCSICmdRead/Write/Inquiry/ReadCapacity`, “Write Protect ON” | Camera exports a SCSI target to a host |
| `ua_p2` | 62,376 B; strings `/dev/g_ms_p2`, `/dev/scullp0`, same SCSI target command set | Second gadget/target port |
| `usbd` | 44,096 B; strings `/dev/usb_mem`, `/etc/init.d/usbgadget`, configfs gadget paths, `/tmp/ptp` | Device/gadget manager |
| `usb_mem.ko` | 7,328 B; `description=USB memory device driver`; imports only `cdev_*`, `register_chrdev_region`, copy helpers | Character memory buffer for gadget/FunctionFS |
| `usb_f_mass_storage.ko`, `g_pvc_mass_storage*.ko` | `modules.dep` gadget-function entries | Camera acts as a USB mass-storage device to a host |

In gadget mode the camera is the USB **device**; the host computer sees the camera’s storage. The camera does not gain block access to the host’s SSD. This is the reverse of what USB-SSD recording would require.

---

## 6. Why `+0x6BF5`, the menu, and the UI strings do not rescue it

### 6.1 The RTOS gate is real but only selects a mode

`0x1D0881E0` returns media mode `3` iff the RTOS byte at `+0x6BF5` is `1`; the media manager at `0x1D040348` consumes that result. The generic host state machine `0x1_1CF6_3D00` and `USB_StartHost` at `0x1_1D08_7FE0` are real; `USB_StartHost` accepts modes `0`, `1`, `2` and delegates to `0x1_FCE_12F0` (the undumped ICC host request).

That is a **mode-selection and host-start** path. It does not add a USB volume to `dfs`.

### 6.2 The DFS volume table has no USB entry

Live table: 3 entries × `0x18` bytes. Entry 0 is the SD volume (`dev=0`); entries 1 and 2 are empty (`dev=0xFFFFFFFF`). There is no third populated volume and no USB device string in `dfs` to populate one.

### 6.3 The UI strings are shared assets

The RTOS image contains:

```text
USB HOST           0x1_1F20_A9D0
(USB-SSD)          0x1_1F2B_74B0
ProRes RAW         0x1_1F20_9770
ProRes RAW HQ      0x1_1F20_97A0
800Mbps            0x1_1F20_97E0
600Mbps            0x1_1F20_97F0
```

These are UI/OSD resources. Their presence does not create a file-service volume. The S5 II Linux menu XML (`MC8223_allmenu.xml`) contains no `USB-SSD` item; the S5 IIX XML also contains no `usb`/`ssd` string. The remote menu is model-filtered and is not the on-camera RTOS menu.

**External corroboration (not used as proof):** Panasonic's public support answer 14988 (`support-uk.panasonic.eu`, as recorded in the prior research) says USB-SSD recording is S5 IIX-only. The local proof above does not depend on that statement.

### 6.4 The required counterfactual

For stock S5 II USB-SSD recording you would need all of:

1. USB host start.
2. USB SSD enumeration as a block device.
3. `+0x6BF5 == 1` / media mode 3.
4. **A USB-capable DFS volume or equivalent file-service sink.**

Items 1–3 are present or reachable. Item 4 is absent from the audited `dfs`. No combination of stock S5 II state writes a video file to a USB block device.

---

## 7. Adversarial audit: every alternate route I could think of

This is the part to attack. Each row is a route that could, in principle, overturn the conclusion.

| # | Route | Why it might work | What the evidence says | Status |
|---:|---|---|---|---|
| 1 | `dfs` opens `/dev/sda` or another USB block device directly | The kernel has `usb-storage`/`sd_mod` | Only three `open` sites: `/dev/sdd0`, `/dev/sdd1`, `/dev/exmem`; no `/dev/sda` string; no `openat`/`syscall` | **Excluded for audited `dfs`** |
| 2 | `dfs` runs `mount`/`cp` through `system()` | `system` is imported | Exactly one `system` call, format `modprobe sdd ...`; no `mount` import or string; no `popen`/`fork`/`exec*` | **Excluded** |
| 3 | `dfs` dynamically loads a USB plugin | A plugin could add a volume | No `dlopen`/`dlsym`; no plugin path strings | **Excluded** |
| 4 | `/dev/sdd0` is a renamed USB block device | Device names are arbitrary | Static `c 80,0`; USB storage is `b 8,0` `/dev/sda`; `sdd.ko` is SD char driver; no udev/mdev rename; `/dev` static | **Excluded** |
| 5 | `sdd.ko` is actually a USB/SCSI driver | Name is ambiguous | `modinfo` “V11 SD device driver”; 0 USB/SCSI/UAS imports/strings; 520 `MD_SD` symbols; char cdev; no block APIs | **Excluded** |
| 6 | `uhadev.ko` is a raw USB block/SCSI bridge used by `dfs` | It is a USB-related char device; bytes missing | `dfs` never opens `/dev/uhadev`; `uha` opens it for char ICC request/response; no `dfs` path | **Not a sink**; body `UNKNOWN` |
| 7 | `usb_mem.ko` / `/dev/usb_mem0` is a host storage sink | Name suggests USB memory | `description=USB memory device driver`; char cdev; only `cdev_*`/copy imports; `usbd` uses it for gadget/FunctionFS | **Excluded** (gadget side) |
| 8 | `ua`/`ua_p2` gadget mass storage records to a host SSD | They speak SCSI | They are SCSI **target** agents exposing `/dev/g_ms` and `/dev/scullp0` to a host; opposite direction; no host `/dev/sda` | **Excluded** |
| 9 | `usbd` / `g_pvc_mass_storage` mounts a host SSD | USB device manager | Configfs gadget/device manager; strings `/dev/usb_mem`, `usbgadget`, gadget UDC; no `/dev/sda`/mount | **Excluded** |
| 10 | `uha`/`nwa` mounts USB storage | They start USB host | `uha` only executes `usbhoststart`/`usbhoststop`; `nwa` starts `usbhostinit`/`usbd`; no mount or `/dev/sda` | **Excluded** |
| 11 | `mount -a`/`fstab` auto-mounts USB | `mount -a` exists | fstab only tmpfs/devpts; no USB; boot-only, not hotplug | **Excluded** |
| 12 | udev/mdev/hotplug auto-mounts | Standard Linux behavior | No udevd/mdev/hotplug/usbmount/autofs; only `libudev` client library | **Excluded** |
| 13 | Some other process opens `/dev/sda` and writes video | Static `/dev/sda` exists | No recovered file contains literal `/dev/sda`; only `dfs` has `/dev/sd*`, and only sdd0/1 | **Excluded for recovered rootfs** |
| 14 | Recorder bypasses `dfs` and writes USB directly from RTOS | RTOS has USB host FSM | Audited file path is DFS proxy; `USB_StartHost` posts `0x10AB` (`M_SET_USB_HOST`); no RTOS USB storage/SCSI/file writer in dumped ranges; `+0x6BF5` only selects mode. The `0x1FCE` service window is now dumped; its USB code is MSC target/gadget. No direct writer there. | **No evidence; excluded** |
| 15 | `+0x6BF5` or media mode 3 creates the sink | The gate is writable | Only selects mode; `dfs` still has no USB volume; volume table entry 2 empty; UI string is shared | **Excluded** |
| 16 | Hidden menu/XML item enables USB-SSD | Menus can be model-filtered | 0 `usb`/`ssd` strings in both S5 II and IIX XML; no stock trigger; even a menu item cannot add a `dfs` path | **Excluded** |
| 17 | USB-C hardware lacks host mode | Would explain negative | DWC3/xHCI host stack present; `usbhoststart` loads `hostmode=1`; `/dev/sda` nodes exist | **False**; hardware is capable |
| 18 | USB4/PCIe/NVMe SSD path | USB-C could tunnel PCIe | S5 II is USB 3.2 Gen2, not USB4; no NVMe driver/mount/sink in rootfs | **Not stock** |
| 19 | USB card reader with an SD card | Kernel sees SCSI disk | Enumerates as `/dev/sda`; `dfs` only opens sdd0/1; also not an SSD | **Excluded** |
| 20 | USB SSD that presents as an SD card / SDHCI over USB | Could match `/dev/sdd0` | No standard; SDHCI is the internal MMC host; USB mass storage is SCSI block; `sdd.ko` has no USB | **Not stock / no standard device** |
| 21 | External HDMI recorder with SSD | A real way to record to SSD | Different signal path; not camera USB file service | **Outside claim** |
| 22 | Computer tethering / Lumix Tether to PC SSD | Host can record | Host-side recording; camera is not writing to the SSD; outside claim | **Outside claim** |
| 23 | Network/wireless SSD, FTP, NFS, SMB | Network file transfer | `dfs` has no network file path/mount; `/mnt/CamShare` is not mounted; NFS modules exist but no mount; not USB | **Outside claim / not USB** |
| 24 | Record to SD, then copy to SSD with a camera function | Would satisfy “video on SSD” | No stock copy-to-USB function; `dfs` only sdd0/1; root shell/custom code would be needed | **Not stock** |
| 25 | Cross-flash S5 IIX firmware or patch model ID | IIX supports USB-SSD | At the `.UPD` partition level, host-related partitions are byte-identical; `program`/`postboot`/`osdover` differ, but FW 3.7 vs 2.7 is a confound. No IIX **rootfs** is available, so the IIX `dfs` is not diffed. IIX must have a USB-aware `dfs` or equivalent; untested. | **Open non-stock path** |
| 26 | Custom `dfs`/mount/RTOS patch | Service mode/cave code could modify software | Would need host start + enumeration + a third DFS volume/USB-aware file service + recorder handoff; multi-component, not a one-field write | **Open non-stock path** |
| 27 | Hardware mod wiring an SSD to the SD bus | Could make it look like SD | Custom hardware; SDHCI is not USB; not stock | **Not stock** |
| 28 | Future firmware update | Vendor could add feature | Not FW 3.7; outside audited scope | **Outside scope** |
| 29 | Plug/unplug an SSD and diff runtime state | A real enumeration test could show `/dev/sda` or a mount | One USB-C port: service-mode device mode and host mode are mutually exclusive; `uha` starts host only on ICC command 1, not on plug; no udev/mdev/hotplug/mount; even if `/dev/sda` appears, `dfs` has no path to it | **Tests enumeration only; not probative for recording** |

### 7.1 Plug/unplug an SSD: what it can and cannot prove

A physical plug/unplug test is worth doing only as a **host-enumeration** check. It
cannot close the recording question by itself.

What blocks a clean telemetry run:

- The S5 II has **one USB-C port**. In service mode it is a USB **device**
  (`04DA:2370`). Hosting an SSD requires the same DWC3 controller in **host**
  mode (`dwc3-milbeaut hostmode=1`). The two roles are mutually exclusive; a
  USB-C hub does not create two USB hosts on one bus.
- `usbhoststart` is not a hotplug script. `usbhostinit` loads `uhadev` and starts
  `uha`; `uha` calls `usbhoststart` only when it receives ICC command byte `1`.
  Plugging an SSD does not, by itself, issue that command.
- There is no stock udev/mdev/hotplug/mount consumer. Even if the kernel
  enumerates the SSD as `/dev/sda`, `dfs` opens only `/dev/sdd0`/`/dev/sdd1`.
- With the service-mode link disconnected, there is no shell/serial/log channel
  in the stock firmware to read `/dev`, `/proc/mounts`, `dmesg`, or the `dfs`
  volume table.

What a test could show:

| Observation | What it proves | Does it change the verdict? |
|---|---|---|
| USB analyzer sees enumeration, `/dev/sda` appears | Kernel/host stack enumerated the SSD | Only upgrades “host can enumerate” from static support to live observation; **no** |
| `/proc/mounts` gains a USB mount | A mount consumer exists | Would challenge; no stock consumer is known |
| `dfs` volume table gains a populated third entry | A USB DFS volume exists | Would challenge; `dfs` has no USB path |
| Camera UI shows a USB-SSD recording option | A menu/trigger exists | Would challenge the menu-gate part, but still needs the `dfs` sink |
| Nothing happens | Consistent with no stock host trigger | Does not prove absence; no telemetry |

A **firmware/rootfs diff** before and after plugging would show nothing: plugging
an SSD cannot change the read-only rootfs. A **runtime-state diff** (`+0x6BF5`,
`0x1_15D7_10FC`, the DFS volume table) is more relevant, but the service-mode
reconnect may reset the host state, and the decisive `dfs` binary/path set does
not change.

**Conclusion:** a plug/unplug diff can falsify “the kernel never enumerates a USB
SSD,” but it cannot create or prove a recorder sink. The stock negative is at the
`dfs` file-service layer, downstream of enumeration.

### 7.2 The IIX partition comparison: what was and was not compared

The partition-level comparison was between `S5m2_V37.bin` (S5 II, FW 3.7) and
`S5m2XV27.bin` (S5 IIX, FW 2.7), not a rootfs comparison.

Byte-identical host-related partitions included:

```text
usbcharge, hm_c_ddr, hm_d_ddr, hr_c_prog, hr_d_prog, hr_c_ddr,
all hm_d_nw_* partitions, osddata, music, menu_save
```

Partitions that differed included:

```text
program, compress_pr, postboot1_r (group 1), postboot3_r (group 1),
postboot5_r (group 1), postboot1_r (group 2), postboot3_r (group 2),
postboot5_r (group 2), eep_fix, osdover
```

Because the two images are different firmware versions (3.7 vs 2.7), the
differences cannot be attributed to the IIX SSD feature. The S5 IIX **rootfs**
and its `dfs` were not available, so “host partitions identical” is not a claim
that the two file services are identical. It only rules out a trivial host-stack
partition replacement as the explanation.

### 7.3 The strongest possible objections, answered

**“The kernel has `usb-storage`, so the camera can use an SSD.”**  
Enumeration is not a file service. The kernel can create `/dev/sda`; `dfs` never opens it. The static `/dev/sda` node is present but unused. A block device with no mount and no consumer is not a recording sink.

**“`+0x6BF5` is the SSD flag; setting it should enable recording.”**  
`+0x6BF5` selects media mode 3. The recorder still asks DFS for a volume. `dfs` has only the two SD paths. The flag is necessary but not sufficient; the missing component is the file-service sink.

**“The S5 IIX only differs by a model ID, so the S5 II can do it.”**  
The host-related partitions are identical, but the model ID is not the only difference. The S5 II `dfs` is SD-only; the IIX must have a USB-aware `dfs` or equivalent. No IIX rootfs was available to diff. A model-ID patch would not add a USB path to the S5 II `dfs`.

**“`sdd.ko` could be a USB driver with an SD-sounding name.”**  
`modinfo` says “V11 SD device driver”; it imports no USB/SCSI/UAS symbols and contains no such strings; it registers a char device and uses SDHCI/SDIO/MMC commands. It is the SD driver.

**“`/dev/sdd0` could be a udev alias for the USB disk.”**  
It is a static `c 80,0` node in the read-only SquashFS, not a udev symlink. There is no udev daemon or mdev. USB storage is `b 8,0` `/dev/sda`.

**“A symlink `/dev/sdd0 -> /dev/sda` would fix it.”**  
Not stock: `/dev` is static/read-only, no code creates the link, and `dfs` uses SD-specific ioctls (`0xC0105D0E`, `0x80045D10`, etc.), not block reads. A symlink alone would not satisfy the driver interface.

**“`uhadev` is the hidden USB bridge.”**  
`dfs` never opens `/dev/uhadev`. `uha` uses it as a char ICC request/response device. Even if `uhadev.ko` contained a block bridge (unproven), the audited `dfs` has no path to it.

**“A USB gadget mass-storage agent could expose the SSD to the camera.”**  
Gadget mode makes the camera a USB device to a host. The host sees the camera’s storage; the camera does not get block access to the host’s SSD. `ua`/`ua_p2` are SCSI targets, not host storage clients.

**“An external HDMI recorder proves the camera can record to SSD.”**  
It proves a different workflow: HDMI out to a recorder with its own SSD. It does not create a camera USB file-service volume. Same for tethering and network transfer.

---

## 8. Falsification checklist for Neon

No commands are required. The checks below can be done by reading the embedded results. If any “overturn” condition is met, the conclusion must be revised.

| Check | Expected from this dossier | What would overturn the conclusion |
|---|---|---|
| `dfs` storage paths | Only `/dev/sdd0`, `/dev/sdd1`, `/dev/exmem` | A real `/dev/sda`, `/dev/uhadev`, `/mnt/usb`, USB/SCSI path, or a dynamic path constructor |
| `dfs` `system()` | One call: `modprobe sdd ...` | A `mount`, `cp`, `sh -c`, or other storage command |
| `dfs` imports | No `mount`, `popen`, `fork`, `exec*`, `dlopen`, `openat`, `syscall` | Any such import used for storage |
| `dfs` open sites | Three: sdd0, sdd1, exmem | A fourth storage open site |
| `/dev/sdd0` type | `c 80,0` character | `b 8,*` block, or a symlink to `/dev/sda` |
| `/dev/sdd1` type | `c 80,1` character | `b 8,*` block, or a symlink to `/dev/sda` |
| `sdd.ko` identity | “V11 SD device driver” | A USB/SCSI/UAS driver description or imports |
| `sdd.ko` symbols/strings | 0 USB/SCSI/UAS | Any USB/SCSI/UAS symbol or string |
| Kernel USB storage | `usb-storage`, `uas`, `scsi_mod`, `sd_mod`, `exfat` present | Absent kernel support would weaken the “host can enumerate” claim, but not the `dfs` negative |
| Mount/hotplug | fstab has no USB; no udev/mdev/hotplug | A stock USB mount/hotplug consumer |
| Alternate file service | `mediastart` starts `dfs`; no other recorder file service | A second service that mounts `/dev/sda` and is used by the recorder |
| `+0x6BF5` | Mode selector only; no DFS USB volume | A stock path where mode 3 populates a USB DFS volume |
| Menu/XML | No USB/SSD item in either model XML | A stock menu item that enables a USB file service |
| S5 IIX | No IIX rootfs; IIX-only external statement | An IIX `dfs` with a USB path that can be legitimately run on S5 II stock |

### 8.1 If you find any of these, stop and revise

1. A stock S5 II `dfs` with a USB block-device path or a mount.
2. A stock service that mounts `/dev/sda` and a recorder path that writes there.
3. A stock `sdd.ko`/driver that maps USB mass storage to `/dev/sdd0`/`/dev/sdd1`.
4. A stock RTOS direct USB file writer that bypasses `dfs`.
5. A stock menu/flag path that creates a USB file-service volume, not just a mode.
6. A stock S5 II firmware build that differs from the audited FW 3.7 `dfs`.

### 8.2 What would **not** falsify it

- An external HDMI recorder writing to an SSD.
- A computer recording a tether stream to its own SSD.
- A network/wireless SSD or FTP/NFS transfer.
- Copying files from SD to an SSD after recording.
- A custom patch, cave payload, or firmware transplant.
- An S5 IIX, or a future firmware version.
- The kernel enumerating `/dev/sda` without a consumer.

---

## 9. Residual unknowns and honest limits

The conclusion is about the **stock recorder file path**. These unknowns do not create a stock USB sink, but they are the places a non-stock path could hide.

| Unknown | Status | Why it does not change the stock conclusion |
|---|---|---|
| Full `rootfs2` contents | Partially recovered; some binaries are symlinks to `/mnt/rfs2`; `libDFSLib.so` bytes not available | The running `dfs` is the rootfs1 real file started by `mediastart`; it is the audited file service. A separate rootfs2 library cannot add a volume to `dfs` unless `dfs` supports it, and the binary has no such path. |
| `uhadev.ko` body | 16,352 B file listed; bytes missing from the sparse fragment | `dfs` never opens `/dev/uhadev`; `uha` treats it as a char ICC device. Even a hidden block bridge would not be used by `dfs`. |
| `0x1_FCE_12F0` ICC host request | Outside the dumped RTOS spans | It is a generic host-start link; it cannot add a Linux DFS volume. This is the main un-dumped RTOS window: if it contained a direct USB file writer, the conclusion would need revision. No audited code supports that; the USB functions delegate to Linux, and the recorder file API is DFS. The missing sink is in `dfs`, not in the host trigger. |
| S5 IIX rootfs/`dfs` | Not available | The IIX may have the USB-aware `dfs` the S5 II lacks. That is the main non-stock research path; it is not evidence that stock S5 II has it. |
| Runtime USB enumeration | Not observed in this session | Not needed: even if an SSD enumerates as `/dev/sda`, `dfs` has no path to it. |
| Custom code / firmware transplant | Not tested | Explicitly outside the stock claim. A USB-aware `dfs`/mount/RTOS patch could in principle add the sink, but it would be multi-component custom work, not a stock setting. |

### 9.1 The one genuinely open research path

If the goal is to **make** an S5 II record to a USB SSD, the only plausible route left is non-stock:

1. Obtain an S5 IIX rootfs (or a full IIX firmware extract) and diff its `dfs`, `uha`, `usbd`, `usbhoststart`, and `uhadev.ko` against the S5 II versions.
2. If the IIX has a USB-aware `dfs`, determine whether it can run on S5 II hardware (model checks, signatures, kernel ABI).
3. Otherwise, write a custom USB-aware file service or patch `dfs` to open `/dev/sda`/mount a USB filesystem and register a third DFS volume.
4. Add the recorder-side volume selection/handoff.

That is a research/engineering project, not a stock feature. The audited S5 II FW 3.7 does not contain it.

---

## 10. Claim ledger

| # | Claim | Status | Evidence |
|---:|---|---|---|
| 1 | The live rootfs1 dump is genuine and complete | `PROVEN-LIVE` | 3,541,669 B, `hsqs`, SquashFS 4.0 LZO, DFS statuses 0, marker `0x44444444` |
| 2 | `dfs` is the recorder’s Linux file service | `PROVEN-LIVE + STATIC` | `mediastart` starts `./dfs`; live `\HELLO.TXT` write/read; DFS API wrappers |
| 3 | `dfs` opens only sdd0, sdd1, exmem | `PROVEN-STATIC` | Three `open` sites; exhaustive string search |
| 4 | `dfs` has no mount/exec/plugin path | `PROVEN-STATIC` | No imports; one `system` call is `modprobe sdd` |
| 5 | `/dev/sdd0/1` are SD char devices | `PROVEN-STATIC` | `c 80,0`, `c 80,1`; static nodes |
| 6 | `/dev/sda` is the USB/SCSI block name | `PROVEN-STATIC` | `b 8,0`, `b 8,1`; kernel built-ins |
| 7 | `sdd.ko` is the V11 SD driver | `PROVEN-STATIC` | `modinfo`; 0 USB/SCSI/UAS; 520 `MD_SD` symbols; char cdev |
| 8 | No stock mount/hotplug consumer | `PROVEN-STATIC` | fstab; no udev/mdev/hotplug; no `/dev/sda` string |
| 9 | Kernel USB-storage/SCSI/exFAT support is present | `PROVEN-STATIC` | `modules.builtin`; `/dev/sda` nodes; host scripts; runtime enumeration not observed |
| 10 | USB gadget is opposite direction | `PROVEN-STATIC` | `ua`/`ua_p2` SCSI targets; `usbd`; `usb_mem` |
| 11 | `+0x6BF5` is not sufficient | `PROVEN-STATIC` | mode selector; no DFS USB volume; empty volume entries |
| 12 | Audited stock S5 II DFS path cannot record to USB SSD | `PROVEN-STATIC` for the path; `STRONGLY INFERRED` no un-dumped alternate | 1–11; §0.3 |
| 13 | `uhadev.ko` is not a `dfs` sink | `INFERRED` | `dfs` has no `/dev/uhadev`; `uha` char use; body `UNKNOWN` |
| 14 | S5 IIX has a different USB-aware file service | `UNKNOWN` | No IIX rootfs; IIX-only external statement |
| 15 | Custom patch could add the sink | `NON-STOCK` | Requires multi-component code; not tested |

---

## 11. Appendix A — artifact hashes and identities

```text
ROOTFS1.BIN
  size:      3,541,669 B
  SHA-256:   98d430b6c0394c9ffa7af6600d0e5bf86269045bc83d30ab7c5a76a4a962944f

sdd.ko
  path:      /lib/modules/4.19.124/extra/sdd.ko
  size:      459,896 B
  SHA-256:   ac8ed5fe3862b98f96a9884776cbeecb3c75a33b9354f7f178a23d5922f03fe8
  Build ID:  feda6ce8f236728c81ce26884d0bc8b6de944a59
  modinfo:   description "V11 SD device driver"; author Panasonic; name sdd

dfs
  path:      /usr/pvc/bin/dfs
  size:      477,648 B
  SHA-256:   fb8bcf3b3eb55f9b4904f6f394e79d0cf3216ffcc3807ea5cafd6f3c3d8dd115
  Build ID:  2632f889b2567020bce384280de23cba590e925c
  ELF:       AArch64, dynamically linked, stripped

rootfs1 dump payload
  size:      488 B
  SHA-256:   d6f5ca99038c1d853ce9d0431f84272dd6c8d70b1c504451b3df52b12ba18d94
```

Other recovered artifacts used in the gadget/direction audit:

```text
uha       10,328 B   Build ID 0a124a689119ccccc248582d1aa9e96d86ac14e4
ua        39,288 B
ua_p2     62,376 B
usbd      44,096 B   Build ID 194780e995c3fd1c505f5a362c716612c2a6d4ab
nwa       18,912 B
usb_mem.ko 7,328 B   description "USB memory device driver"
pvc_dfs_lock.ko 5,000 B  description "DFS Lock Device Driver for linux"
```

## 12. Appendix B — exact commands used

These are for an auditor who has the artifacts. Neon does not need to run them.

```sh
# rootfs identity
sha256sum ROOTFS1.BIN
unsquashfs -stat ROOTFS1.BIN
unsquashfs -ll ROOTFS1.BIN | rg '/dev/(sda|sda1|sdb|sdb1|sdd0|sdd1|uhadev|usb_mem0)$'

# dfs identity and paths
sha256sum s5ii_dfs.elf
readelf -hW s5ii_dfs.elf
readelf -sW s5ii_dfs.elf | awk '$7=="UND"{print $8}' | sort -u
strings -a -t x s5ii_dfs.elf | rg '/dev/sdd|modprobe sdd|FAT12|FAT16|FAT32|EXFAT|/dev/exmem|unix_sockstream'
strings -a s5ii_dfs.elf | rg -i 'usb|scsi|uas|/dev/sda|/dev/sdb|/mnt/usb|usb-storage|usb_storage'
llvm-objdump -d s5ii_dfs.elf | rg '\bbl\s+0x(401570|401540|4015f0)'

# sdd identity and negative checks
sha256sum sdd.ko
modinfo sdd.ko
readelf -sW sdd.ko | awk '$7=="UND"{print $8}' | sort -u
nm -a sdd.ko | rg -i 'usb|scsi|uas'
strings -a sdd.ko | rg -i 'usb|scsi|uas'
nm -a sdd.ko | rg 'register_chrdev_region|cdev_add|cdev_init|register_blkdev|add_disk|gendisk'

# rootfs mount/hotplug audit
cat rootfs/etc/fstab
cat rootfs/etc/init.d/mediastart
cat rootfs/etc/init.d/usbhoststart
cat rootfs/etc/init.d/usbhostinit
find rootfs \( -iname '*udev*' -o -iname '*mdev*' -o -iname '*hotplug*' -o -iname '*usbmount*' -o -iname '*autofs*' \)
grep -R -a -l '/dev/sda' rootfs
grep -R -a -o '/dev/sd[^[:space:]]*' rootfs | sort -u
```

## 13. Appendix C — exact kernel/module lines

```text
# modules.builtin
kernel/drivers/scsi/scsi_mod.ko
kernel/drivers/scsi/sd_mod.ko
kernel/drivers/staging/exfat/exfat.ko
kernel/drivers/usb/storage/uas.ko
kernel/drivers/usb/storage/usb-storage.ko

# modules.dep
extra/sdd.ko: extra/pvc_dfs_lock.ko
kernel/drivers/mmc/host/sdhci-milbeaut.ko:
kernel/drivers/usb/gadget/function/usb_f_mass_storage.ko: kernel/drivers/usb/gadget/libcomposite.ko
kernel/drivers/usb/gadget/legacy/g_pvc_mass_storage.ko: kernel/drivers/usb/gadget/libcomposite.ko
kernel/drivers/usb/gadget/legacy/g_pvc_mass_storage_p2.ko: kernel/drivers/usb/gadget/libcomposite.ko
extra/usb_mem.ko:
```

## 14. Appendix D — exact rootfs `/dev` node table

```text
brw-rw-rw- root/root   8,  0   /dev/sda
brw-rw-rw- root/root   8,  1   /dev/sda1
brw-rw-rw- root/root   8, 16   /dev/sdb
brw-rw-rw- root/root   8, 17   /dev/sdb1
crw-rw-rw- root/root  80,  0   /dev/sdd0
crw-rw-rw- root/root  80,  1   /dev/sdd1
crw-rw-rw- root/root 121,  0   /dev/uhadev
crw-rw-rw- root/root 240,  0   /dev/usb_mem0
crw-r--r-- root/root   1, 12   /dev/exmem
```

The `sdd` nodes are character devices. The USB/SCSI disk names are block devices. `dfs` opens the former, not the latter.

---

## 15. Final one-page answer

**Question:** Can a stock S5 II FW 3.7 record video to a USB-C SSD?

**Answer:** No stock camera-side path was found, and the decisive file-service path is SD-only.

**Why:**

1. The recorder writes through RTOS DFS to Linux `dfs`.
2. `dfs` opens only `/dev/sdd0` and `/dev/sdd1` (plus `/dev/exmem` for shared memory).
3. Those are static SD character devices `c 80,0`/`c 80,1`, not the USB block device `/dev/sda` `b 8,0`.
4. `sdd.ko` is the Panasonic V11 SD driver, a char driver with SD/SDIO/MMC code and no USB/SCSI/UAS imports or strings.
5. The kernel contains USB-storage/SCSI/exFAT support, but no stock mount/hotplug/file service consumes `/dev/sda`.
6. `+0x6BF5`, the media selector, and the `(USB-SSD)` UI string only select/display a mode; they do not create a USB DFS volume.

**What remains open:** an S5 IIX rootfs/`dfs` diff and custom code/firmware work. Those are non-stock. The stock S5 II FW 3.7 conclusion is **`PROVEN` for the audited DFS/`sdd.ko` path** and **`STRONGLY INFERRED`** for the absence of an alternate sink in the unrecovered `rootfs2` bytes and remaining un-dumped RTOS tasks. The `0x1FCE` service window is now dumped; its USB code is MSC target/gadget and `0x1FCE12F0` posts `0x10AB`, not ICC.

---

## 16. Appendix E — full undefined-symbol lists

These are the complete undefined-symbol sets, not filtered summaries.

### 16.1 `dfs` undefined symbols

```text
abort
accept
bind
calloc
close
connect
__ctype_toupper_loc
__errno_location
fclose
fgets
fopen
fputs
free
__gmon_start__
ioctl
_ITM_deregisterTMCloneTable
_ITM_registerTMCloneTable
__libc_start_main
listen
malloc
memcpy
memset
mmap
munmap
nanosleep
open
perror
printf
pthread_attr_init
pthread_cond_broadcast
pthread_cond_destroy
pthread_cond_init
pthread_cond_wait
pthread_create
pthread_exit
pthread_join
pthread_mutex_destroy
pthread_mutex_init
pthread_mutex_lock
pthread_mutex_unlock
pthread_self
puts
pvc_eeprom_exit
pvc_eeprom_init
pvc_eeprom_read
pvc_eeprom_write
PVC_NetEvt_sendFilter
rand
recv
select
sem_destroy
sem_init
sem_post
sem_trywait
sem_wait
send
snprintf
socket
sprintf
stpcpy
strcat
strcmp
strncpy
strrchr
strstr
system
usleep
```

There is no `mount`, `umount`, `popen`, `fork`, `vfork`, `exec*`, `dlopen`, `dlsym`, `openat`, `syscall`, or `mknod`.

### 16.2 `sdd.ko` undefined symbols

```text
add_timer
__arch_copy_from_user
__arch_copy_to_user
arm64_const_caps_ready
__arm_smccc_smc
cdev_add
cdev_del
cdev_init
__const_udelay
cpu_hwcap_keys
cpu_hwcaps
del_timer
down
finish_wait
free_irq
init_timer_key
init_wait_entry
__init_waitqueue_head
__ioremap
__iounmap
irq_to_desc
jiffies
kfree
kmalloc_caches
kmem_cache_alloc_trace
ktime_get_real_ts64
__ll_sc___cmpxchg_case_acq_4
memset
mod_timer
msleep
param_ops_uint
param_ops_ullong
prepare_to_wait_event
printk
pvc_dfs_lock
pvc_dfs_unlock
queued_spin_lock_slowpath
register_chrdev_region
request_threaded_irq
schedule_timeout
__stack_chk_fail
__stack_chk_guard
unregister_chrdev_region
up
__wake_up
```

There is no USB, SCSI, UAS, block-layer, or filesystem symbol in this list. The character-device registration APIs are present; block APIs are absent.

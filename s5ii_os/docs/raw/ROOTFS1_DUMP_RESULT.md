# Rootfs1 Live SD Dump — Result

**Date:** 2026-11-28  
**Camera:** DC-S5 II (`MC8223`, FW 3.7), Service Mode `04DA:2370`  
**Purpose:** obtain the live `rootfs1` SquashFS image without a 4 MB USB read, so
`sdd.ko` can be extracted locally and the last SSD uncertainty can be closed.

**Status:** SUCCESS — file written to SD card.  
**Output on camera SD:** `\DATA\ROOTFS1.BIN`  
**Bytes written:** `0x360AA5` = 3,541,669  
**DFS statuses:** open `0x0`, write `0x0`, close `0x0`  
**Completion marker:** `0x44444444`

---

## 1. Preconditions checked live

| Check | Value | Result |
|---|---|---|
| op `0x66` handler (`0x1_1FCF_02D0`) | `0xAA0003E4` | stock |
| handler uncached (`0x4_1FCF_02D0`) | `0xAA0003E4` | stock |
| cave `0x1_1FCF_0000..0x1FCF_02CF` | all zero, 720 B | safe |
| rootfs1 header at `0x1_012A_0000` | `68 73 71 73 d6 03 ...` (`hsqs`) | present |
| rootfs1 tail at `0x1_012A_0000 + 0x360AA5 - 16` | metadata bytes, non-zero | plausible end |

## 2. Payload

The payload is a one-shot AArch64 routine that restores the op `0x66` handler,
opens `\DATA\ROOTFS1.BIN` through `DFS_Open`, copies `0x360AA5` bytes from
`0x1_012A_0000` in 64 KiB `DFS_Write` chunks, closes the file, and returns to the
stock handler.

| Item | Value |
|---|---|
| Source | `/tmp/rootfs1_dump_payload.s` |
| Binary | `/tmp/rootfs1_dump_payload.bin` |
| Size | 488 B |
| SHA-256 | `d6f5ca99038c1d853ce9d0431f84272dd6c8d70b1c504451b3df52b12ba18d94` |
| Load VA | `0x1_1FCF_0000` |
| Cave backup | `/tmp/cave_backup.bin`, 720 B, all zero |
| Cave restored | yes, zero-filled after the run |
| Handler restored | yes, `0xAA0003E4` |

The payload made **no flash, EEPROM, calibration, or NVRAM writes**. It read
rootfs1 DRAM and wrote an SD file through DFS.

## 3. Live run log (observed)

```text
payload installed
handler branch: armed
trigger RX: cls=0x01 len=1030 op=0x05
marker 0x44444444
open  0x0
write 0x0
close 0x0
bytes 0x360aa5
marker 0x44444444
restored cave/handler
```

The trigger reply was the normal service-mode response; the payload completed
and set the marker.

## 4. Next step

1. Remove the SD card from the camera and mount it on the host.
2. Copy `\DATA\ROOTFS1.BIN` to the host.
3. Verify:

```text
size = 3,541,669 B
first 4 bytes = 68 73 71 73 ("hsqs")
```

4. Extract the SquashFS locally and recover:

```text
squashfs-root/lib/modules/4.19.124/extra/sdd.ko
expected size: 459,896 B
```

5. Run the local check on `sdd.ko`:

```text
strings / imports / disassembly for usb, scsi, uas, usb-storage, sdhci, mmc
```

If `sdd.ko` is SD/MMC-only, the stock-S5-II SSD negative is upgraded from
conditional to byte-verified. If it contains USB/SCSI host code, the negative
is wrong and must be revised.

No conclusion should be upgraded until the actual `sdd.ko` bytes are inspected.

---

## 5. Resolution (completed)

The SD card was mounted at `/media/card/LUMIX`; `DATA/ROOTFS1.BIN` was
copied to the host and verified:

```text
size:      3,541,669 B
SHA-256:   98d430b6c0394c9ffa7af6600d0e5bf86269045bc83d30ab7c5a76a4a962944f
magic:     68 73 71 73 ("hsqs")
SquashFS:  4.0, LZO, 131072 B blocks, 982 inodes, valid superblock
```

`sdd.ko` extracted cleanly:

```text
path:      lib/modules/4.19.124/extra/sdd.ko
size:      459,896 B
SHA-256:   ac8ed5fe3862b98f96a9884776cbeecb3c75a33b9354f7f178a23d5922f03fe8
build ID:  feda6ce8f236728c81ce26884d0bc8b6de944a59
modinfo:   description "V11 SD device driver"
           author Panasonic
           depends (blank)
           vermagic 4.19.124 SMP mod_unload modversions aarch64
```

The module has no `usb`, `scsi`, or `uas` imports and no such strings; its
symbols are `MD_SD1_*`, `MD_SD2_*`, `Media_Custom_SD_*`. Therefore
`/dev/sdd0`/`/dev/sdd1` are the SD slots, and the stock-S5-II SSD negative is
**`PROVEN`**, not conditional.

Artifacts: `research/evidence/rootfs1_live_2026-11-28/`.

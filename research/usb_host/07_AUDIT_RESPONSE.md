# Audit Response — S5 II USB-SSD Dossier

**Date:** 2026-11-28  
**Audit under response:** external review of `06_FULL_EVIDENCE_AND_FALSIFICATION.md`, including AArch64 instruction decoding, `dfs` open flags, `rtdump`/live cave comparison, and stale statements in `01`–`05`.

**Bottom line:** the audit did not break the core conclusion. It correctly identified one transcription error, several stale contradictions, and an over-strong absolute tag. The revised wording is:

> **`PROVEN` for the audited stock `dfs`/`sdd.ko`/rootfs1 path; `STRONGLY INFERRED` that no unrecovered `rootfs2` binary or remaining un-dumped RTOS task hides an alternate USB file writer; the `0x1FCE` service window is now dumped and is MSC target/gadget; `UNKNOWN`/`NON-STOCK` for IIX firmware and custom code.**

No new camera write or device experiment was performed for this response.

---

## 1. Audit points accepted and corrected

| # | Audit point | Action taken | Where |
|---:|---|---|---|
| 1 | `0x10001002` open flags looked wrong; `O_RDWR|O_SYNC` is `0x00101002` | **Accepted.** The disassembly is `mov w22,#0x1002`; `movk w22,#0x10,lsl#16`, yielding `0x00101002`. The `0x10001002` was a one-zero transcription error, now corrected with the instruction explanation. | `05` §1.3 |
| 2 | `05` said “Most are already addressed; the first is not” while F1 was marked CLOSED | **Accepted.** Replaced with “F1 is closed; F2–F6 remain the only residual channels.” | `05` §3 |
| 3 | `05` attributed USB/SCSI modules to `modules.dep` and still called built-in/module status unknown | **Accepted.** Added the live `modules.builtin` proof for `scsi_mod`, `sd_mod`, `exfat`, `uas`, `usb-storage`; removed the stale unknown. | `05` §1.6, §4 |
| 4 | `05` footer said “No write or device access was performed” despite the live cave/SD dump | **Accepted.** Replaced with the precise statement: no flash/EEPROM/NVRAM/calibration/sensor write; 488-byte volatile cave restored; only persistent output `\DATA\ROOTFS1.BIN` on SD. | `05` footer |
| 5 | `05` said the 720 B cave is non-zero, while `06` said live cave was all zero | **Accepted as a capture mismatch.** Clarified: archived `rtdump.bin` service dump has non-zero code/data; the 2026-11-28 live session found it zero and restored it. Full 720 B backup/restore remains mandatory. | `05` §6, `06` §1.1, `CONSOLIDATED` |
| 6 | Claim #12/`00` were tagged unconditionally `PROVEN` | **Accepted.** Added a confidence boundary: `PROVEN` for the DFS path; `STRONGLY INFERRED` for the two un-dumped alternate windows; `UNKNOWN`/`NON-STOCK` for IIX/custom code. | `06` §0.3, `00`, `05` §2, `SSD_RECORDING_FINAL_REPORT` |
| 7 | “Host partitions identical” vs “IIX rootfs not available” was ambiguous | **Accepted.** Added the exact `.UPD` partition comparison: identical host-related partitions vs differing `program`/`postboot*`/`osdover`, with the FW 3.7-vs-2.7 confound and the missing IIX rootfs explicitly separated. | `06` §7.1 |
| 8 | `01`/`02`/`03` still left end-to-end SSD and persistent ProRes fields `UNKNOWN` | **Accepted.** Updated `01` classification; `02` persistent fields and §10; `03` end-to-end and saved-field text. | `01`, `02`, `03` |
| 9 | `dfs` no-read/write import point was under-emphasized | **Accepted.** Added it to §3.2: `dfs` imports no `read`/`write`/`pread`/`pwrite`/`fread`/`fwrite`; it uses `ioctl` on the `sdd` character devices. | `06` §3.2, `05` §1.4 |

---

## 2. Decode checks reproduced

The audit’s decoder results are correct.

### 2.1 Length

```text
0x360AA5 = 3,541,669
```

Matches `ROOTFS1.BIN` exactly.

### 2.2 BL targets

| Call | Instruction PC | Encoded BL | Decoded target | Expected |
|---|---:|---:|---:|---:|
| `open("/dev/sdd0")` | `0x40F650` | `0x97FFC7C8` | `0x401570` | `0x401570` |
| `open("/dev/sdd1")` | `0x415C18` | `0x97FFAE56` | `0x401570` | `0x401570` |
| `open("/dev/exmem")` | `0x43DB40` | `0x97FF0E8C` | `0x401570` | `0x401570` |
| `sprintf` | `0x40F3D4` | `0x97FFC843` | `0x4014E0` | `0x4014E0` |
| `system` | `0x40F3DC` | `0x97FFC885` | `0x4015F0` | `0x4015F0` |
| `ioctl` #1 | `0x40F468` | `0x97FFC90A` | `0x401890` | `0x401890` |
| `ioctl` #2 | `0x40F4A8` | `0x97FFC8FA` | `0x401890` | `0x401890` |

### 2.3 ADRP + ADD

| String | ADRP | ADD | Computed VA | Expected |
|---|---|---|---|---:|
| `/dev/exmem` | `0x472000` | `+0x8F8` | `0x4728F8` | `0x4728F8` |
| `modprobe sdd ...` | `0x46C000` | `+0xB28` | `0x46CB28` | `0x46CB28` |

### 2.4 ioctl numbers

The `_IOC` decoding confirms custom Panasonic SD-driver commands:

```text
0xC0105D0E = _IOWR(']', 0x0E, 16)
0x80045D10 = _IOR(']', 0x10, 4)
0x40045D15 = _IOW(']', 0x15, 4)
```

Magic `0x5D` (`']'`) is custom, not a standard block/SCSI ioctl.

### 2.5 Open flags

The exact sequence is:

```asm
40f5f0: 52820056    mov  w22, #0x1002
40f5f8: 72a00216    movk w22, #0x10, lsl #16
...
40f648: 2a1603e1    mov  w1, w22
40f64c: aa1403e0    mov  x0, x20
40f650: 97ffc7c8    bl   0x401570 <open@plt>
```

`0x00101002` = `O_RDWR (0x2) | O_SYNC (0x101000)`, not `0x10001002`. Same sequence
at `0x415BBC`/`0x415C18` for `/dev/sdd1`.

---

## 3. Current confidence boundary

| Claim | Status |
|---|---|
| Stock `dfs` opens only `/dev/sdd0`/`/dev/sdd1` (plus `/dev/exmem`) | **`PROVEN-STATIC`** |
| Those nodes are static character devices `c 80,0`/`c 80,1`, not block `/dev/sda` `b 8,0` | **`PROVEN-STATIC`** |
| `sdd.ko` is the Panasonic V11 SD character driver; zero USB/SCSI/UAS imports/strings | **`PROVEN-STATIC`** |
| The live recorder path is RTOS DFS -> rootfs1 `dfs` | **`PROVEN-LIVE + PROVEN-STATIC`** |
| No mount/udev/mdev/hotplug consumer in recovered rootfs; fstab has no USB | **`PROVEN-STATIC` for recovered rootfs** |
| Kernel USB-storage/SCSI/exFAT support exists | **`PROVEN-STATIC`** (built-in list; runtime enumeration not observed) |
| No unrecovered `rootfs2` binary or remaining un-dumped RTOS task hides an alternate USB writer | **`STRONGLY INFERRED`**, not byte-proven; `0x1FCE` is now dumped and is not a host mount |
| S5 IIX rootfs/`dfs` behavior | **`UNKNOWN`** |
| Custom patch/firmware transplant could add a USB-aware sink | **`NON-STOCK`**, not tested |

The core operational answer remains: **the audited stock S5 II FW 3.7 DFS path cannot record video to a USB-C SSD.** The absolute “no alternate code anywhere on the device” claim is not made.

---

## 4. Remaining honest unknowns

1. **Unrecovered `rootfs2` bytes.** Rootfs2 has no `dfs`, no mount/hotplug agent, and `dfs` links no rootfs2 storage library, but not every binary byte was disassembled.
2. **`0x1FCE` message-consumer window.** The window is now dumped; `0x1FCE12F0` posts `0x10AB`, and the USB-storage code is MSC target/gadget. A later consumer could theoretically hide a direct writer; no audited code supports that, and the recorder file API is DFS.
3. **`uhadev.ko` body.** `dfs` never opens `/dev/uhadev`; `uha` treats it as a char ICC device. Even a hidden block bridge would not be used by the audited `dfs`.
4. **S5 IIX rootfs/`dfs`.** The IIX may have the USB-aware file service the S5 II lacks. That explains the IIX feature, not a stock S5 II path.
5. **Custom code / firmware transplant.** Multi-component and explicitly outside the stock claim.

---

## 5. Files changed in this response

- `05_SSD_LIMIT_VERIFICATION.md`
- `06_FULL_EVIDENCE_AND_FALSIFICATION.md` / `.txt`
- `00_START_HERE.md`
- `01_USB_HOST_MAP.md`
- `02_CORE_GATE_EVIDENCE.md`
- `03_ALLI_PRORES_EVIDENCE.md`
- `s5ii_os/SSD_RECORDING_FINAL_REPORT.md`
- `s5ii_os/CONSOLIDATED_FINDINGS_2026-11-28.md`
- `MANIFEST.sha256` (regenerated)

No camera flash/EEPROM/NVRAM/calibration/sensor write was made. The only persistent camera-side output remains `\DATA\ROOTFS1.BIN` on the SD card.

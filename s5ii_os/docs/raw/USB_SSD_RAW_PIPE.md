# USB-C SSD as the RAW pipe: research

**Date:** 2026-12-07
**Question:** can Lightbulb write RAW to a USB-C SSD instead of the SD card, how fast, and what has to be built?
**Companion to:** [`S5RAW2_SPECS.md`](S5RAW2_SPECS.md). The source tags are the same: **[M]** measured, **[F]** firmware or register evidence, **[X]** external, **[A]** assumption, **[?]** unknown (listed in §8).

---

## Status on 2026-12-13

The camera mounted a SanDisk Extreme 55AE with the RTOS driver in BULB.TXT.
The SD report `DATA/USBSSD.TXT` showed MOUNTED, RC=0, USB_SPEED=HS (3),
512-byte sectors and a GPT exFAT partition starting at LBA 2048 with
1 MiB clusters. No RAW clip appeared on the drive. The log stops after
settings saves and cannot identify the crash site. The Linux helper is
optional and was not involved in this mount.

USB high speed has a 60 MB/s line-rate ceiling before overhead. The
recorder warns about low fps and paces wide captures on this link.
A 5952×3968 packed 12-bit frame requires 35.43 MB before row padding.
A SuperSpeed link and measured encoder throughput are both important.

The next run with build `410d27dc` detected the same SanDisk five times at
high speed, but exFAT returned −22 each time. Linux reports GPT partition
start 2048 and length 1,953,455,521 sectors. The previous failure report
printed SUPERFLOPPY from an uninitialized result. The revised `USBSSD.TXT`
keeps the discovered partition, flags, filesystem geometry and last check.
Busy or unclean media must be safely ejected from the computer. If the
dirty flag persists, leave recording off and check the backed-up volume.
The specific condition that caused the five rejections remains unknown.

### Returned capture from build `690a2997`

LBLOG7 records a dirty-volume rejection followed by a successful mount
with flags zero. The recorder encoded three 2984×1992 LL12 frames. Its
first 4 MiB buffer submission failed with −5. The old SSDTEST.BYTES field
counted submissions. RAW145.TXT reported zero bytes written and the SSD
contained a zero-length RAW145.BIN. The available evidence does not
identify which USB transaction failed.

The writer now splits staging buffers into SCSI commands of at most
64 KiB on USB 2 and 512 KiB on faster links. On failure SSDTEST records
the stage, command, status, residue and available sense data. SUBMITTED
counts attempts, BYTES counts accepted buffers, and SCSI_WRITTEN includes
filesystem metadata. Only VERIFIED establishes successful file readback.
A failed three-frame diagnostic unmounts automatically. Wait for the
result before unplugging. No automatic formatting or repair is performed.

The last logged action before the reported Exit to Stock crash was the
SSDTEST report. Startup, unmount and exit checkpoints in LBLOG now
separate storage teardown, settings restoration, display and input release.
After the final access to the controller, the driver hands the port back
to the camera. The crash site is still unknown.

### Camera test

Use Studio to install the new OS. The SD capture works without an SSD.
The current USB 2 cable is suitable for testing storage at reduced speed.
Use a spare or backed-up exFAT test drive and safely eject it from the
computer first. The RTOS writes filesystem metadata directly. A crash or
unplug can leak allocations or corrupt the volume. Keep the drive attached
until unmount completes.

1. With the camera in 6K open gate, aim at a well-lit detailed scene with
   texture across the middle. In **Direct RAW Video → SET → DIAG**, choose
   **SEN DUAL 6K** and press SET. This saves `DATA/SENDUAL.TXT` and, on
   capture completion, a 36,569,088-byte `DATA/SENDUAL.BIN` on SD. The two
   consecutive HW12P regions each contain 3072×3968 samples at 4608 bytes
   per row. The second region starts at byte 18,284,544.
2. Connect the SSD and select **USB SSD MOUNT**. If it fails, keep
   `DATA/USBSSD.TXT` and skip the write tests. If successful, choose
   **SSD WRITE 3 FRAMES**. This records fixed LL12 from SRO0 with audio
   off. It leaves a new `RAWnnn.BIN` on the SSD, reads the directory
   and payload back through SCSI, and reports the result in
   `DATA/SSDTEST.TXT` on SD. Look for **SSD READBACK OK**.
3. Only after **SEN DUAL MATCH** and successful readback, try a short
   recording with **SEN DUAL (6K TEST)**, FULL, fixed 12-bit lossless
   and STREAM (USB SSD). Expect low fps. Stop the take and select
   **USB SSD UNMOUNT** before disconnecting. Retain the SD reports
   and SSD clip.

A separate wide recording attempt writes the latest startup stage to
`DATA/SSDREC.TXT`. The recorder checks both channel pairs for blank
rows, constant values, completion and a unique textured horizontal overlap
before creating a file. It checks the full overlap on every recorded frame.
A mismatch stops the take. The test assumes a horizontal split, an even
pixel offset and at least 16 shared columns. An unrecognized layout can
still supply useful data in SENDUAL.BIN. For a valid
wide input the writer checkpoints the first complete frame and then at
roughly two-second intervals on contiguous allocations. Closing an unfinished
frame trims it from the visible length. These measures cannot guarantee
recovery after a reset.

Host tests use a virtual disk with synthetic frames or a packed replay.
Replay the earlier single-pair camera buffer with `LB_RAW1X1=/path/to/RAW1X1.BIN make test` in s5ii_os.
The earlier RAW1X1 buffer fails the layout check before allocation.
For a read-only check from s5ii_os, run
`python3 tools/check_sen_pairs.py /path/to/DATA/SENDUAL.TXT`.
It also accepts the earlier `SENPAIRS.TXT` and `RAW1X1.TXT` reports. A passing layout cannot
establish full scene coverage, correct Bayer order or synchronization.

## Earlier Linux path research

### Evidence from the card

`tools/lxdump_check.py` validated all four regions of the Dec 8 dump against
the manifest CRCs. The kernel is Linux 4.19.124. CONFIG_USB_STORAGE,
CONFIG_USB_UAS, CONFIG_BLK_DEV_SD, CONFIG_SCSI, CONFIG_USB_XHCI_HCD
and CONFIG_EXFAT_FS are built in. The platform and dual-role glue are
modules. The root filesystem has static sda and sda1 nodes even with no drive.

The recovered uhadev.ko registers a USB notifier. Its functions at offsets
0x23C, 0x390 and 0x664 submit control, bulk and clear-halt operations. At
0x9A0 it collects device and configuration descriptors for the 0x81 attach
event. These USB transfers supply no file or directory operations.
Stock dfs still references sdd0 and sdd1 only. Normal MOV recording needs
an independent volume binding with open, seek, rewrite, close and media
status handling. The RAW writer is sequential. It never redirects DFS.
[Movie Mirror](SLOT2_SSD.md) follows a camera movie on SD and writes
the second copy through the RTOS exFAT backend. That note also covers
the separate Linux endpoint and read-only Slot 2 diagnostic.

### On-camera diagnostic

In RAW Video settings choose DIAG → USB HOST TRACE. Press SET with the
drive disconnected, then connect it during the countdown. SET ends the
trace early. The probe samples the stock host task's DRAM and writes
`DATA/USBHOST.TXT` to SD. It leaves power and controller registers alone.
The host task at 0x11CF63D00 loads its pointers at 0x11CF643C8 and after.
The December 13 card returned a 95-byte trace with two rows, at 0 and
13,882 ms. Both had event/state 0, role/previous 3 and zero for the setting
and writer. The first format captured changes only. It cannot establish
whether Linux enumerated the SSD.

The second December 13 run used usbhost-v2. It ended by key at 12,405 ms
after 241 samples. Only link_a changed, from 2 to 3 at 1,400 ms and to 0
at 1,705 ms. The host role remained 3, link_b remained 2, and the request,
setting and writer fields stayed zero. The Linux reader validated the ring
and found no new matching messages. This places the next investigation at
host role selection and the link transition. The trace cannot establish
cable status, VBUS voltage or the state of a device attached before the run.

#### Reading usbhost-v2

Let the countdown expire after 15 seconds. The trace samples at most once
per 50 ms, plus a final sample. It saves the first sample, changes and
the last sample. END distinguishes timer, key and a full buffer.

- `setting` replaces the old `power_flag` name. The setter at 0x11D01C020
  stores the same byte at 0x10F820DC1 in the settings shadow (`saved`) and
  0x1160937D5 in the UI state. Initialization at 0x11D013E6C can suppress
  the live value. Neither field measures VBUS.
- The policy at 0x11D0881E0 writes a role through its pointer argument.
  Other users have priority for roles 0 and 1. In their absence, setting
  1 requests role 2. Otherwise the role is 3. The inhibit byte `block`
  from 0x11D034120 forces 3. The function returns an enable flag.
  `policy`, `flags_a` and `flags_b` are hex byte pairs, high then low, at
  offsets 6A23/6A08, 6A25/6A0A and 6BFB/6BFA from 0x11608CBE0.
- `latch` is byte +BA. `request` is the command word at 0x1160B8890
  used by USB_StartHost. It can retain a previous value. `link_a`,
  `link_b` and `link_mask` are inputs to 0x11D0878B0. `gate` is the
  word at 0x115D70D84. These inputs alone cannot prove a mount.
- `LINUX=OK` reports counts of kernel messages during the interval. Read
  them in order from bus registration through device detection, storage
  transport, SCSI disk and sda1 partition. Root hub IDs are excluded from
  the device count. A single attachment can emit multiple messages.
  Zero means no matching messages were observed in the interval.
  `writer` is a separate helper readiness indicator. A normal Studio
  install leaves it at zero.
- `LINUX=UNAVAILABLE` gives the failed mapping, build, layout or cursor
  check. STALE, BAD_INDEX and BAD_RECORD discard an inconsistent sample.
  The probe never exports Linux message text or device identifiers.

The boot command decompresses Image at PA 0x403700000. The alignment code
at LXKERN.BIN +0x1CE0 and the image offset of 0x80000 predict a start at
PA 0x403880000, RTOS VA 0x103880000. The reader checks normal memory
translations, the exact banner, ring length and fixed pointer before
reading the 128 KiB log. It never dereferences a pointer read from Linux.
The mapping and cache visibility still need a camera test.

Run `python3 tools/verify_recording_paths.py /path/to/rtdump.elf --image /path/to/Image`
in s5ii_os with the decompressed Image from lxdump_check.py. The optional
Linux checks verify the seven symbol offsets, buffer relocation, build and
USB message formats.

### Developer build

From s5ii_os run `make ssd-helper audit test`. The two Linux files in
build are lb-ssd (a static AArch64 executable) and ssd-session.sh. The
session script is for a camera Linux development shell with the device
already enumerated. It checks the sysfs bus and partition, creates a
private mount point under the camera's tmpfs, mounts sda1 as exFAT, runs
the helper, and unmounts after it exits. No formatting or raw disk writes
are implemented. Keep the drive connected until unmount completes.

The helper locks the directory and uses /dev/exmem for the mailbox at
PA 0x4C8C10000 and a read-only 32 MiB staging window at 0x4C8D60000.
The dumped kernel's mmap_exmem at Image +0x3D670C passes the file page
offset to remap_pfn_range at +0x3D67F0. The address units match the
page-aligned byte offsets used by the helper. The RTOS submits one bounded offset and length at a time after a cache
clean. The Linux process uses a 256 KiB bounce buffer. A response releases
the slot. Each clip is exclusively created as RAWnnn.BIN at the SSD root.
Close calls fsync. The TXT and LOG remain on SD. The USB selection is
session-only, appears only after the handshake, and never falls back to SD
during a take. The test checks decoded LL12 frames, CRCs, file splitting,
name collisions, offset bounds and disconnect. It simulates the mailbox
and uses a temporary filesystem. Mapping attributes, device role transitions,
power, throughput and safe physical unplug remain untested.

The rest of this document records the original design options.

## 1. Answer

- **The hardware can do it.** The S5 II has a Synopsys DWC_usb31 dual-role controller with xHCI [F], on a USB 3.2 Gen 2 Type-C port [X]. The S5 IIX uses the same body and sensor [X] and almost certainly the same SoC [A]; 48 of the 58 firmware partitions are identical [F]. It writes up to **1.9 Gbps (≈ 238 MB/s)** to an SSD [X]. That is 2.2–2.6× the S5 II's SD ceiling (about 90–110 MB/s [X]).
- **The stock S5 II software cannot do it.** Its Linux file service (`dfs`) opens only the two SD slots [F]. The USB host stack exists, but it is used for tethering. No camera setting turns on an SSD sink.
- **So Lightbulb has to bring its own write path.** There are two options (§5):
  - **R:** a small polling xHCI + USB mass-storage driver on the RTOS cores, writing straight from our frame buffers.
  - **L:** a helper on the Linux core that uses Panasonic's own host stack.
- **Original proposal, path R.** We already run code on the RTOS. Path L needs Linux code execution, which we don't have yet. Path R costs almost no CPU per byte, and U-Boot's polling xHCI and mass-storage code is GPL-2.0+, so it can be reused in this GPL-2.0 project.
- **What an SSD changes for the format:**
  - **3K open gate 23.976/25p as plain 12-bit packed RAW:** 214–223 MB/s, inside the rate the IIX already sustains.
  - **No CPU work per pixel.** The tap's hardware 12-bit packing is already proven [F], so there's no encoder, no quantiser and no banding.
  - **Lossless 3K open gate:** 75–116 MB/s, on a drive that costs far less per GB than V90 cards [A].
  - **Direct offload:** the SSD plugs straight into the editing computer.
- **It doesn't replace the SD work.** Bring-up has real unknowns (§8): the USB glue and PHY setup, who switches VBUS, and how the Type-C orientation is handled. V60/V90 SD stays the near-term path, and the S5RAW 2 codec work still matters for SD and for long takes.

---

## 2. Hardware facts

| Fact | Value | Source |
|---|---|---|
| USB controller | `socionext,f_usb31drd_m20v` wrapper around `snps,dwc3` (DWC_usb31) at `0x1988_0000`, 64 KiB | [F] DTB `usb31@19880000` |
| Glue/PHY block | `reg-subsys` at `0x1BA6_0000`, 128 KiB; clock `apb_bus`; resets `reset` and `hif` | [F] DTB |
| Controller clocks | `ref`, `bus_early`, `suspend` | [F] DTB |
| Interrupt | GIC SPI `0xB9` (185), level; delivered to the Linux core | [F] DTB |
| Default role | `dr_mode = "peripheral"`; Linux switches it with `dwc3-milbeaut hostmode=1` | [F] DTB, `usbhoststart` |
| Speed cap | no `maximum-speed` property, so the IP maximum applies; port sold as USB 3.2 Gen 2 (10 Gbps) | [F] DTB / [X] Panasonic |
| DMA addressing | the `soc` bus `dma-ranges` maps `0x4_0000_0000` to itself, so the controller DMAs to CPU physical addresses directly, 64-bit | [F] DTB |
| DMA coherency | no `dma-coherent` property: caches must be cleaned before the controller reads, and invalidated after it writes | [F] DTB |
| Our buffers | frame pool VA `0x1_C8D6_0000` = PA `0x4_C8D6_0000`, 71 MiB, inside the shared video ring | [F] lantern_mem.h |
| Tap packing | hardware 12-bit packed output proven (P2MCTL `0x200`, PBSFT 4, PWDW 0) | [F] |
| Same body as the IIX | same body and sensor [X]; same SoC assumed [A]; 48 of 58 firmware partitions identical, all USB-related ones included [F] | [X] TechRadar / [F] SSD_RECORDING_FINAL_REPORT §6 |

---

## 3. Stock firmware: what exists and what is missing

| Layer | S5 II | Source |
|---|---|---|
| Linux host controller drivers | `xhci-plat-hcd.ko`, `dwc3.ko`, `dwc3-milbeaut.ko` in rootfs2 | [F] rootfs2 file list |
| Mass storage in the kernel | **built in:** `usb-storage`, `uas`, `scsi_mod`, `sd_mod`, `xhci-hcd`, `usbcore`, staging `exfat`, `vfat` | [F] `modules.builtin` from the live rootfs1 dump (2026-12-08) |
| When Linux holds the controller | `dwc3.ko` + `dwc3-milbeaut.ko` are modules: `usbgadget start` / `usbhoststart` load them, `usbgadget stop` / `usbhoststop` unload them. With nothing connected the controller is probably unbound [A] | [F] `/etc/init.d/usbgadget`, `usbhoststart` |
| Device nodes | `/dev/sda` exists as `b 8,0` | [F] |
| Host start | RTOS `USB_StartHost` / `M_SET_USB_HOST` → ICC `0xC003` → `uha` → `/etc/init.d/usbhoststart` | [F] |
| Why the host stack is there | USB tethering to a phone (`ipheth`, `rndis_host`, `libusbmuxd`), used for Frame.io upload since FW 3.0 | [F] / [X] |
| RTOS USB host request | `0x1_1D08_81E0` selects role 2 for `+0x6BF5 == 1` when other requests and inhibition are absent | [F] |
| RTOS strings | `(USB-SSD)`, `USB HOST`, `USB_PD`, `mov play … [slot0/slot1/ssd]` | [F] rtdump strings |
| **File service with a USB volume** | **absent:** `dfs` opens only `/dev/sdd0` and `/dev/sdd1` (`sdd.ko` = "V11 SD device driver") | [F] proven |
| Menu | no USB-SSD item, with an SSD plugged in | [M] user test 2026-11-28 |

How the IIX behaves, from Panasonic's documents (requirements the S5 II port is known to meet on that body):

| IIX behaviour | Source |
|---|---|
| SD is limited to 600 Mbps; anything above goes to the SSD | [X] Panasonic compatibility page |
| ProRes 422 HQ up to 1.9 Gbps to the SSD; above 60p cannot go to the SSD | [X] Panasonic S5IIX product pages and features article |
| The camera powers the SSD over the cable and drains the battery faster; some drives get "insufficient power" and don't run | [X] manual 0109 |
| No hubs, USB extension cables or adapters | [X] manual 0109 |
| `[USB-SSD] ON` turns off card recording, card playback, USB and streaming | [X] manual 0109 |
| Drives over 2 TB cannot be used; format in the camera first | [X] compatibility page |
| A hot SSD can slow down its writes | [X] compatibility page |
| Tested drives: Samsung T5, T7 Shield (camera FW ≥ 1.2), T9 (FW ≥ 1.5); SanDisk Extreme, Extreme PRO, PRO-BLADE TRANSPORT; Nextorage NX-P2SE; 500 GB–2 TB | [X] compatibility page |

The 2 TB limit matches the 2 TiB maximum of an MBR partition, and of 32-bit SCSI block addresses (`WRITE(10)`). The IIX probably uses one of the two [A]. Lightbulb should support GPT and `WRITE(16)` so the limit doesn't apply.

---

## 4. What an SSD unlocks

### 4.1 12-bit packed RAW, no compression (MB/s)

| Raster | 23.976 | 25 | 29.97 | 50 | 59.94 |
|---|---:|---:|---:|---:|---:|
| 3K open gate 2984×1992 | **213.8** | **222.9** | 267.2 | 445.8 | 534.4 |
| 3K 16:9 2984×1678 | 180.1 | 187.8 | 225.1 | 375.5 | 450.2 |
| 2K open gate 2008×1344 | 97.1 | 101.2 | 121.3 | **202.4** | 242.6 |
| 1080p crop | 74.6 | 77.8 | 93.2 | 155.5 | 186.4 |

Reading the table:
- **Bold:** inside the rate the IIX sustains to an SSD (237.5 MB/s) on the same chip [X].
- **Above it** (3K OG 29.97, 2K OG 59.94): plausible on a 10 Gbps link, but unproven.
- **50p and up at 3K:** beyond any USB 3.2 Gen 2 SSD path a camera has shown.
- Whether the tap even runs at 50/60p in 3K or 2K depends on the stock mode [?].

Lossless compression of 3K open gate at 23.976p:
- **4.23 bpp** (better coder, noisy test frame): **75.4 MB/s**.
- **5.67 bpp** (current block coder): **101 MB/s**.
- **About 6.5 bpp** (a busy scene) [A]: **116 MB/s**.

All three fit an SSD with room to spare. The CPU limit stays: compression needs all three cores at 24p (S5RAW2 §4.5). Plain 12-bit packed needs no CPU.

### 4.2 Recording time per drive (minutes)

| Drive | 75 MB/s | 101 MB/s | 214 MB/s | 267 MB/s |
|---|---:|---:|---:|---:|
| 1 TB | 221 | 165 | 78 | 62 |
| 2 TB | 442 | 330 | 156 | 125 |

For comparison, a 256 GB V90 card at 75 MB/s holds 57 min.

### 4.3 The real limit: how long a write stall we can ride out

Formula: buffered time = buffer ÷ data rate.

| Buffer | 75 MB/s | 101 MB/s | 214 MB/s | 267 MB/s |
|---|---:|---:|---:|---:|
| 76 MiB (the frame pool before the stable display took 5 MiB) | 1.06 s | 0.79 s | **0.37 s** | **0.30 s** |
| 180 MiB (whole video ring, if the stock recorder is idle) [?] | 2.5 s | 1.9 s | 0.88 s | 0.71 s |

SSDs pause for garbage collection, cache flushes and heat. At uncompressed rates the pool holds well under half a second, so:
- the longest write stall of each drive must be measured (§7);
- more DRAM is a requirement for uncompressed 3K (S5RAW2 §13 #11).

---

## 5. Two ways to build the write path

### Path R: our own USB host driver on the RTOS cores (recommended)

The recorder task, or a dedicated task, drives the xHCI controller by polling. The controller DMAs straight from the frame pool to the SSD.

| Piece | Work | Size estimate [A] |
|---|---|---|
| Glue + PHY bring-up | replay what `dwc3-milbeaut.ko` does: clocks, `reset`/`hif` resets, `reg-subsys` PHY setup, Type-C lane orientation | small, once the module is recovered (§8 S0-1) |
| DWC3 host mode | core soft reset, `GCTL.PRTCAPDIR = host`, USB2/USB3 PHY config (`GUSB2PHYCFG`, `GUSB3PIPECTL`), the usual DWC3 errata bits | ~200 lines |
| xHCI | one device, control + 2 bulk endpoints; command, event and transfer rings; 64-bit contexts (`AC64`); polling, no interrupts | ~1500 lines |
| Mass storage | Bulk-Only Transport (BOT); SCSI `INQUIRY`, `TEST UNIT READY`, `READ CAPACITY(16)`, `READ/WRITE(16)`, `SYNCHRONIZE CACHE`; UAS later if BOT is too slow | ~500 lines |
| File system | read MBR/GPT; exFAT: find a contiguous free run, allocate the clip file once (`NoFatChain`), stream into it, finish the directory entry at stop | ~800 lines |
| Coexistence | claim the controller only while Linux has no USB driver bound; give it back after recording | small |

Why this path:
- **No Linux dependency.** Lightbulb already runs on the RTOS cores.
- **Zero copy.** Plain 12-bit frames go tap DMA → DDR → USB DMA, and the CPU never touches the pixels. An xHCI transfer can chain several buffers, so the frame header and the frame data don't need to be copied together.
- **Deterministic.** We control queue depth, write size and flush points.
- **Reusable code.** U-Boot already has a polling xHCI driver, DWC3 host setup and BOT mass storage, made for bare metal without interrupts [X]. U-Boot is GPL-2.0+, so we can reuse it in this GPL-2.0 project.

Risks:
- Glue/PHY setup is unknown until the module is recovered.
- Who switches VBUS and the Type-C source role is unknown (§8).
- Bring-up without a debugger. All USB traffic goes through code that also owns the frame buffers.

### Path L: a helper on the Linux core

The stock host agent can run usbhoststart. Once Linux enumerates a USB
disk, a separate helper can use /dev/exmem and a mounted filesystem.
The camera's ptpip and nwa processes use shared mappings [F].

Why this path:
- It reuses Panasonic's tested host stack: PHY, xHCI, UAS, SCSI.
- Little low-level code.

Open issues

- A supported way to start the helper on the Linux core remains unknown.
- **CPU cost on the Linux core.** `/dev/exmem` mappings can't be used for `O_DIRECT`, so the helper must copy about 214 MB/s on a core that also runs `dfs` and networking.
- **Two operating systems in the data path.** A crash on the Linux core can take the whole take with it.
- **Power sequencing remains open.** The image contains usbvbus_on and usbvbus_off. usbhoststart itself only handles the storage quirk and module loading.

### Compared

| | Path R (RTOS driver) | Path L (Linux helper) |
|---|---|---|
| Needs Linux code execution | no | **yes (not available)** |
| CPU per byte | ~0 (DMA) | copy on the Linux core |
| New code | ~3–4k lines | ~1k lines + an exec primitive |
| Reuses Panasonic's tested USB stack | no | yes |
| Glue/PHY knowledge needed | yes | no |
| VBUS/role switching needed | yes | yes |
| Can also write proxies to SD at the same time | yes (DFS stays free) | yes |

---

## 6. Requirements for the SSD pipe

### 6.1 Data path
- Writes of **≥ 4 MiB**, sector-aligned. Each frame block is padded to 4 KiB. A 3K 12-bit frame is 8,916,192 B, which is not a multiple of 512, so it is padded to 8,916,992 B.
- **Keep the link busy.** BOT runs one SCSI command at a time, so the next command's descriptors are ready before the current one ends. With UAS, queue several commands.
- **BOT is fast enough for v1.** In Tom's Hardware's SSD test on a 5 Gbps link, BOT levelled off at about 315 MB/s [X]. That is above the 214–223 MB/s needed for 3K OG 24/25p.
- The pixels are never copied: transfer descriptors point at the tap buffers. Only the CPU-written headers need a cache clean.
- **Order of release:** a frame buffer goes back to the tap only after its write has completed (`CSW` status good).

### 6.2 Crash safety
- Use the S5RAW 2 container unchanged: tagged blocks, checkpoints, end index (S5RAW2 §7).
- `SYNCHRONIZE CACHE` at every checkpoint, about once a second. Pulling the cable cuts the SSD's power, and its own write cache dies with it.
- The clip file is allocated once at start, so a crash leaves a file of full allocated size with a stale valid length. Studio's recovery reads the checkpoints and the index.
- Allocation and directory entries are written only at start and at stop. Nothing on disk changes mid-take apart from data.

### 6.3 File system and drives
- exFAT on MBR or GPT; above 2 TB with GPT and 16-byte commands.
- A volume formatted on a computer is accepted. An optional "prepare drive" in camera writes a fresh exFAT with 1 MiB alignment and a large cluster size.
- One file per take. No 4 GiB splits needed on exFAT.
- Write to SD at the same time: metadata, proxies, a copy of the index.

### 6.4 Power, heat, safety
- VBUS is switched only through the stock firmware path, never by direct writes to the power controller.
- Before allowing SSD recording, check the battery: the IIX refuses some drives for lack of power [X]. The `+0x6BF5` setting alone cannot confirm adequate power.
- No hubs or extension cables. Start with Panasonic's tested drives.
- The HUD shows SSD temperature (SCSI log page or the bridge, if it reports it) and buffer fill. Stop cleanly before the buffer overflows.
- Everything stays in RAM: no flash, EEPROM or settings writes. Taking out the battery restores stock.

### 6.5 Quality modes this enables (add to S5RAW2 §6.3)
- **Uncompressed 12** (SSD only): 12-bit packed by the tap hardware, no CPU, no rate control.
- **Lossless 12** on SSD: the S5RAW 2 lossless mode without the card-budget limit.
- The noise-matched modes stay for SD.

---

## 7. SSD qualification (per drive model)

Third-party tests are thin and old:
- **Samsung T7 Touch:** fell to about 240 MB/s after 6 h of random-write stress [X StorageReview 2021].
- **SanDisk Extreme PRO (20 Gbps):** held about 1.79 GB/s over the same 6 h [X StorageReview 2021].
- **Samsung T7 Shield:** reported to have no cache-exhaustion cliff in a full-drive fill [X AnandTech, via search summary].

Every drive must therefore be tested in the camera:

| Test | Pass |
|---|---|
| 60 min constant-rate write at 1.25× the mode's rate (267 MB/s for 3K OG 24p), 4 MiB writes, full drive | no write ever slower than the buffer allows; p99.9 and maximum latency logged |
| The same test after the drive is 80% full | same |
| The same test hot (camera at its temperature warning) | same; drive temperature logged |
| Cable pull every 10 s for 50 cycles | every clip recovers up to the last checkpoint |
| Battery drain: 60 min with the SSD vs without | battery cost known for the UI |

---

## 8. Unknowns and the order to settle them

**S0: read-only, no USB traffic.**
1. **Built (2026-12-08): RAW > DIAG > LINUX DUMP.** It writes `\DATA\LXKERN.BIN`, `LXDTB.BIN`, `LXRFS1.BIN`, `LXRFS2.BIN` and the manifest `LXDUMP.TXT` (about 40 MB). On a computer, `python3 s5ii_os/tools/lxdump_check.py <card>/DATA --out <new folder>` checks sizes and CRC-32, unpacks the kernel and both file systems, and lists the USB files with SHA-256.
   What it is for: dump the RAM-backed **rootfs2** (18.18 MiB at PA `0x4_016A_0000`), the **Linux kernel** (`Image.gz` at PA `0x4_0020_0000`) and the **DTB** to SD with Lightbulb's dump tool. This recovers `dwc3-milbeaut.ko`, `dwc3.ko`, `xhci-plat-hcd.ko` and `uhadev.ko` (the old sparse image had holes), and shows whether `usb-storage`, `uas` and exFAT are built in. It answers the glue/PHY, orientation and Gen 2 questions.
2. Static: trace what turns VBUS on when tethering starts. Leads:
   - the `evm_UsbHost_ctrl` state machine (`0x1_1CF6_3D00`);
   - the `USB_PD` strings;
   - the sub-micon `sethosttrue` / `sethostfalse` commands (earlier read as diagnostic flags; they may be the power/role switch);
   - `M_SET_USB_POWERASSIST`.
3. Static: where Linux binds and unbinds the controller (`usbgadget`, `usbhoststop`), so Path R knows when it can claim it.

**S1: stock behaviour, no new USB code.**
4. With an SSD attached, start the stock tether host path. Use the menu if it starts host mode without a phone. Otherwise post `M_SET_USB_HOST`, as stock code does; that is a volatile RTOS write, so it needs its write class named under [`../status/RECOVERY.md`](../status/RECOVERY.md) first.
5. Observe:
   - does the SSD's activity light come on (VBUS)?
   - the RTOS host state words (`0x1_15D7_10F8/10FC`, `+0x6BF5`);
   - read-only xHCI `PORTSC`: link state U0, and speed Gen 1 or Gen 2.

   Read controller registers only while its clock is known to be on; a read of a gated block can hang the bus.

**S2: Path R bring-up.**
6. Stock host start for VBUS, then `usbhoststop` to unload Linux's drivers. Then our glue, DWC3 and xHCI init, then enumerate.
7. Read-only use of the drive: `INQUIRY`, `READ CAPACITY(16)`, read the MBR/GPT and the exFAT boot sector.
8. Writes only to a pre-allocated test file on a dedicated test SSD. Benchmark 1/4/16 MiB writes: MB/s, longest stall, CPU %.

**S3: recorder.**
9. "Uncompressed 12" and "Lossless 12" to SSD, plus the S5RAW 2 container with SSD flush rules.
10. Studio reads SSD clips directly (desktop; Android over USB OTG).

**S4: field.**
11. The §7 table for every recommended drive, plus 30-minute takes at 3K OG 24p.

| # | Unknown | Settled by |
|---|---|---|
| U1 | Glue/PHY init sequence and Type-C lane orientation | S0-1 |
| U2 | ~~Built-in `usb_storage` / `uas`~~ settled: built in [F]. Link Gen 1 or Gen 2: still open | S1-5 |
| U3 | VBUS / source role: which firmware path, how much current | S0-2, S1-4 |
| U4 | When Linux holds the controller: on demand through `usbgadget` / `usbhoststart` [F]; who calls `usbgadget` (probably `usbd`/`ua` in rootfs2) still open | S0-1, S0-3 |
| U5 | Real BOT write speed on this controller | S2-8 |
| U6 | Longest stall per drive; buffer needed | S2-8, §7 |
| U7 | More DRAM than 76 MiB for uncompressed 3K | S5RAW2 §13 #11 |
| U8 | Tap frame rate above 30p in each stock mode | S5RAW2 §13 #3 |

---

## 9. Not pursued

- **Flashing S5 IIX firmware onto the S5 II.** It would bring the IIX's SSD-capable `dfs`. But it is a permanent flash write with brick risk, the model data in `eep_fix` differs [F], and it would run Panasonic's recorder, not ours.
- **A raw block device with no file system.** Computers couldn't read the drive without our tool. Not professional.
- **HDMI RAW out** (paid DMW-SFU2 key) [X]. It already exists for external recorders (ProRes RAW / BRAW) at 5.9K, so it is not an internal-recording path.

---

## Sources

- Panasonic, DC-S5M2X manual, formatting the SSD: https://eww.pavc.panasonic.co.jp/dscoi/DC-S5M2X/html/DC-S5M2X_DVQP2992_eng/0108.html
- Panasonic, DC-S5M2X manual, notes about external SSDs: https://eww.pavc.panasonic.co.jp/dscoi/DC-S5M2X/html/DC-S5M2X_DVQP2992_eng/0109.html
- Panasonic, DC-S5M2X storage compatibility (2024-02-09): https://av.jpn.support.panasonic.com/support/global/cs/dsc/connect/sd/dc_s5m2x.html
- Panasonic, S5IIX features (1.9 Gbps ProRes 422 HQ, SSD resolutions, >60p not to SSD): https://www.panasonic.com/in/consumer/cameras-camcorders/camera-learn/article/lumix-s5iix-special-features/photographic-and-visual-expression-to-delight-creators.html
- Panasonic, S5II USB 3.2 Gen 2 Type-C: https://www.panasonic.com/au/consumer/lumix-cameras-video-cameras/lumix-s-series-full-frame-cameras-learn/article/lumix-s5ii-special-features/for-the-professionals-operability-and-reliability.html
- TechRadar, S5 II vs S5 IIX (same body): https://www.techradar.com/versus/panasonic-lumix-s5-ii-vs-s5-iix-key-differences-explained
- Panasonic, S5II / S5IIX firmware 3.0 (Frame.io over USB tethering): https://shop.panasonic.com/pages/lumix-firmware-update-april-2024
- Panasonic, DMW-SFU2 for DC-S5M2 (RAW over HDMI): https://av.jpn.support.panasonic.com/support/global/cs/dsc/download/ff/enhance/s5m2/index.html
- StorageReview, sustained portable SSD performance (2021): https://www.storagereview.com/review/the-best-portable-ssd-for-sustained-performance
- AnandTech, Samsung T7 Shield review: https://www.anandtech.com/show/17478/samsung-portable-ssd-t7-shield-review-flagship-pssd-gets-ip65-avatar/3
- Tom's Hardware, UASP vs BOT on USB 3.0: https://www.tomshardware.com/reviews/usb-3-uas-turbo,3215-6.html
- In-repo: [`../codec/SSD_RECORDING_FINAL_REPORT.md`](../codec/SSD_RECORDING_FINAL_REPORT.md), [`../codec/USB_HOST_LINUX_STACK_REPORT.md`](../codec/USB_HOST_LINUX_STACK_REPORT.md), [`../codec/SD_THROUGHPUT_VERDICT.md`](../codec/SD_THROUGHPUT_VERDICT.md), [`../boot/GATE0_NORMAL_MODE_AUDIT.md`](../boot/GATE0_NORMAL_MODE_AUDIT.md), `archive/s5iiresearch/s5ii_dtb.dts`

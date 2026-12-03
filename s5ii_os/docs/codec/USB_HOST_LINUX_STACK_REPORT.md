# S5 II Linux USB-Host / USB-SSD Stack — Static Evidence

**Date:** 2026-11-28  
**Scope:** host-side static analysis only; no camera, USB, PTP, or device writes.  
**Target:** DC-S5 II (`MC8223`, FW 3.7), live rootfs1/rootfs2 extracts and `rtdump.bin` (SHA-256 `b38ad07a5566b1ac523efb3ba98084da14d4e12da4cabe015d27d03acf1e44d2`).

Confidence tags: **PROVEN** = directly read from the cited bytes; **INFERRED** = follows from cited evidence but not directly observed; **UNKNOWN** = no sufficient artifact.

---

## 1. Bottom line

The S5 II is **not missing the USB host stack**. Its Linux rootfs contains a
complete host-start/host-stop path:

- `/etc/init.d/usbhostinit` starts the `uha` host agent and loads `uhadev`.
- `/etc/init.d/usbhoststart` loads `xhci-plat-hcd`, loads
  `dwc3-milbeaut hostmode=1`, and configures a `usb_storage` quirk.
- `/etc/init.d/usbhoststop` unloads the host controller.
- `uha` is the ICC-facing agent that executes those scripts on command and
  forwards requests to `/dev/uhadev`.

The RTOS side also has a real host-control path: `evm_UsbHost_ctrl.c` calls
the assert-bearing `USB_StartHost` function at `0x1_1D08_7FE0` in
`evm_usbif.c`. That function tail-calls the service function `0x1_FCE_12F0`,
which is now covered by `SVCWIN.BIN`: it posts message `0x10AB`
(`M_SET_USB_HOST`), not an ICC request. Whether a later consumer reaches `uha`
is **not proven**. This is not a UI-only stub.

The S5 II RTOS UI resources also contain the UTF-16 string **`(USB-SSD)`**
(`0x1_1F2B_74B0`), plus `USB HOST` (`0x1_1F20_A9D0`), `ProRes RAW`,
`ProRes RAW HQ`, `800Mbps`, and `600Mbps`. These are shared platform assets,
not proof that the stock S5 II menu exposes them.

**Stock recording is excluded by the Linux file service.** The S5 II `dfs`
binary exposes only `/dev/sdd0` and `/dev/sdd1` and contains no USB block-device
path (`§4`). The recorder writes through DFS, so there is no USB-backed volume to
write to. This is a **`PROVEN` structural negative**, not just a missing menu
trigger: no RTOS `+0x6BF5` or media-selector write can create a DFS USB volume.
`sdd.ko` was recovered from the live rootfs1 dump and is the **V11 SD device
driver**; it has no USB/SCSI/UAS imports or strings.

**What remains unproven:** whether the generic host stack enumerates an SSD and
how the now-dumped `0x1FCE` service module triggers it. `SVCWIN.BIN` shows that
`0x1FCE12F0` is a message poster (`0x10AB`), and the USB-storage code there is
MSC target/gadget, not a host-side SSD mount. That is no longer required to
answer the recording question; `sdd.ko` is verified SD, and the host path matters
only for a hypothetical custom `dfs`/mount implementation. The full argument is in
`SSD_RECORDING_FINAL_REPORT.md` §5.4 and §10.

**External stock statement:** Panasonic's public support answer
(`support-uk.panasonic.eu`, answer 14988) says USB-SSD recording is available
**only on the S5 IIX**, not the S5 II. That is consistent with the live
stock-menu negative and the `dfs` negative, and is the current stock baseline.
It does **not** prove the S5 II lacks the physical host path; the shared host
stack above shows it does have one. It does mean a stock S5 II is **not
supporting USB-SSD recording**; the static proof is the SD-only `dfs`.

---

## 2. Linux rootfs evidence

### 2.1 File inventory

The S5 II rootfs1 file list contains the complete host script set:

| File | Size | Evidence |
|---|---:|---|
| `/etc/init.d/usbhostinit` | 180 B | `s5ii_rootfs1_files.txt:255` |
| `/etc/init.d/usbhoststart` | 458 B | `s5ii_rootfs1_files.txt:256` |
| `/etc/init.d/usbhoststop` | 292 B | `s5ii_rootfs1_files.txt:257` |
| `/etc/init.d/usbhostterm` | 135 B | `s5ii_rootfs1_files.txt:258` |
| `/usr/pvc/bin/uha` | 10,328 B | `extracted/rfs2/uha`; rootfs2 list |
| `.../drivers/char/uha/uhadev.ko` | 16,352 B | `s5ii_rootfs2_files.txt:71` |
| `.../usb/host/xhci-plat-hcd.ko` | 19,448 B | `s5ii_rootfs2_files.txt:114` |
| `.../usb/dwc3/dwc3-milbeaut.ko` | 14,912 B | `s5ii_rootfs2_files.txt:100` |

The 45 recovered init scripts are contiguous in
`/tmp/rootfs1_frag7_dec.bin` (SHA-256 `cbf53417…e37d52`). Exact
decompressed offsets:

| Script | Offset range |
|---|---:|
| `usbhostinit` | `113186..113366` |
| `usbhoststart` | `113366..113824` |
| `usbhoststop` | `113824..114116` |
| `usbhostterm` | `114116..114251` |

### 2.2 `usbhoststart` content (`PROVEN`)

At `rootfs1_frag7_dec.bin` offset `113366`:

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

Three facts follow directly:

1. The camera kernel exposes a `usb_storage` module parameter. This is a
   **USB mass-storage host path**, not a gadget path.
2. The script switches the DWC3 controller to **host mode 1**.
3. The script loads `xhci-plat-hcd`, so the host controller is expected to be
   usable as an xHCI host.

`usbhoststop` (offset `113824`) reverses both module loads. `usbhostinit`
(offset `113186`) loads `usbcore`, loads `uhadev`, and starts `uha`.

### 2.3 `uha` is a real host agent (`PROVEN`)

`extracted/rfs2/uha` is a small AArch64 ELF. Its strings include:

| String | File offset |
|---|---:|
| `/etc/init.d/usbhoststart` | `0x1888` |
| `/etc/init.d/usbhoststop` | `0x18c0` |
| `/dev/uhadev` | `0x19b8` |
| `uha_dev_open` | `0x1978` |
| `uha_dev_read` | `0x1998` |
| `uha_dev_write` | `0x19a8` |

At `0x401038` it runs an ICC read loop:

- `CPU_Icc_Open(0xFFFFC003)` at `0x4013EC`
- reads a 128-byte request with `CPU_Icc_Read`
- command byte `[buf+1] == 1` calls `/etc/init.d/usbhoststart` via `system()`
  at `0x401198`
- command byte `[buf+1] == 2` calls `/etc/init.d/usbhoststop` via `system()`
  at `0x4010C8`
- forwards payloads to `/dev/uhadev` through `uha_dev_write` / `uha_dev_read`

**PROVEN:** `uha` is an ICC-controlled, privileged host-start agent. It is not
a dormant shell script.

### 2.4 Kernel module list — corrected

`extracted/rfs1/modules.dep` is a **trimmed/subset** list. A full
`modules.dep`/`modules.alias` block recovered from the rootfs1 fragment
`s5ii_rfs1_frag18.bin` explicitly lists:

```text
kernel/drivers/scsi/scsi_mod.ko
kernel/drivers/scsi/sd_mod.ko
kernel/drivers/staging/exfat/exfat.ko
kernel/drivers/usb/storage/uas.ko
kernel/drivers/usb/storage/usb-storage.ko
extra/sdd.ko: extra/pvc_dfs_lock.ko
```

So the kernel module set **does include USB mass-storage/SCSI/exFAT support**
(the `.ko` files may be built-in, or their files were not captured in the trimmed
list). This makes the generic host path *more* capable: an SSD could be
enumerated. It does **not** create a DFS volume.

The same block shows `extra/sdd.ko` depends only on `pvc_dfs_lock.ko`; it does
not depend on `scsi_mod`, `sd_mod`, `usb-storage`, or `uas`. That is strong
evidence `sdd.ko` is the SD device driver (a character driver).

**UNKNOWN:** the kernel config and the `uhadev.ko` body are not in the available
static artifacts, so the exact built-in/module split and `uhadev` semantics
cannot be read directly.

---

## 3. RTOS host-control evidence

### 3.1 `evm_UsbHost_ctrl.c` and `USB_StartHost`

The source string `evm_UsbHost_ctrl.c` is at `0x1_1E74_7A40`; its only
pointer reference is the literal at `0x1_1CF6_43E8` (`PROVEN`).

`0x1_1CF6_3D00` is a host-control state machine in the
`evm_UsbHost_ctrl.c` cluster. One branch calls `0x1_1D08_6D10`; when that
returns zero it writes a host state and calls `0x1_1D08_7FE0` (`PROVEN`).

`0x1_1D08_7FE0` is the `USB_StartHost` function in `evm_usbif.c`:

```asm
0x1_1D08_7FE0  and  w19, w0, #0xff
...
0x1_1D08_8000  cmp  w19, #1
0x1_1D08_8004  b.eq 0x1_1D08_8010
0x1_1D08_8008  cbz  w19, 0x1_1D08_8050
0x1_1D08_800C  cmp  w19, #2
...
0x1_1D08_8010  ldr  x1, [literal]       ; host-state pointer
0x1_1D08_8018  str  w19, [x1]
0x1_1D08_8024  b    0x1_FCE_12F0        ; post message 0x10AB
```

The function only accepts modes `0`, `1`, and `2`. Any other value hits the
assert string `USB_StartHost(Missing Param)` at `0x1_1E75_9740` and returns 0
(`PROVEN`). The final branch target `0x1_FCE_12F0` is inside the now-dumped
`SVCWIN.BIN` service window. It writes the host mode and posts message `0x10AB`
(`M_SET_USB_HOST`) via `0x1D3B3890`; it does **not** issue an ICC command.

**PROVEN:** the RTOS contains a real, parameterized `USB_StartHost` function,
and `0x1FCE12F0` posts `M_SET_USB_HOST` message `0x10AB`. **UNPROVEN:** that any
later consumer turns that message into the `uha` ICC host-start request. The
SSD track’s `SSD_RECORDING_FINAL_REPORT.md` reaches the same limit, but the old
“0x1FCE is an undumped ICC host request” inference is not supported.

### 3.2 `M_SET_USB_HOST` is a state layer

`0x1_1CF6_45C0` (`M_SET_USB_HOST`/`0x10AB`) writes `3` to state
`0x1_15D7_10FC`; `0x1_1CF6_4600` (`0x10AC`) writes `0`; `0x10AF` dispatches to
`0x1_1D08_6930` (power-assist state machine). The first two call
`0x1CB90650(0x2D3)` and `0x1CB8FEB0` for capability/status updates. They do
not themselves call `evm_usbif`, MMIO, or VBUS.

**PROVEN:** `M_SET_USB_HOST` is a host **state/notification** layer, not the
physical host start.

### 3.3 UI resources

`rtdump.bin` contains these UTF-16 strings (`PROVEN`):

| String | VA |
|---|---|
| `USB HOST` | `0x1_1F20_A9D0` |
| `(USB-SSD)` | `0x1_1F2B_74B0` |
| `ProRes RAW` | `0x1_1F20_9770` |
| `ProRes RAW HQ` | `0x1_1F20_97A0` |
| `800Mbps` | `0x1_1F20_97E0` |
| `600Mbps` | `0x1_1F20_97F0` |

The `(USB-SSD)` string sits in the same UTF-16 pool as Wi-Fi rate strings and
SD-speed strings, immediately before `SDALL→DSC`. It is an OSD resource, not a
Linux menu XML entry (`PROVEN` presence; **UNKNOWN** exact menu placement).

The S5 II Linux menu XMLs do not contain a `USB-SSD` item. `MC8223_allmenu.xml`
contains `65:24`, HDMI RAW modes, and standard USB modes, but no ProRes or
800Mbps Mode. This confirms that the **remote-control menu** is model-filtered
and is not the on-camera RTOS menu (`PROVEN` from the XML diff).

---

## 4. Decisive negative: `dfs` is SD-only (`sdd.ko` byte-verified)

The S5 II Linux file service `dfs` is the component that must expose a
recording volume to the RTOS recorder. The local S5 II `dfs` ELF
(`s5ii_dfs.elf`, 477,648 B, AArch64, stripped) contains only these storage
paths:

| String | File offset |
|---|---:|
| `modprobe sdd debug_log_addr=%lld debug_log_size=%d` | `0x6CB28` |
| `/dev/sdd0` | `0x6CB60` |
| `/dev/sdd1` | `0x6CE88` |
| `FAT12`, `FAT16`, `FAT32`, `EXFAT` | `0x6CDC0..0x6CE10` |

It contains **no** `/dev/sda`, `/dev/sdb`, `/dev/uhadev`, `/mnt/usb`,
`usb-storage`, or UAS path (`PROVEN` by exhaustive string search of the ELF).
`/dev/sdd0`/`/dev/sdd1` are the SD-card **character** devices (`c 80,0`/`c 80,1`), and `sdd` is the SD
device driver loaded by `dfs`. The live rootfs also has `/dev/sda` as block `b 8,0`
(the USB/SCSI disk name), but no recovered program or script opens it; the live
`/etc/fstab` has no USB entry. The distinction is visible in `unsquashfs -ll` and
is stronger than a name-based inference.

Consequences:

- The S5 II Linux file service has **no USB-SSD volume** to hand to the
  recorder. `uha` starts the host controller and forwards `/dev/uhadev`
  requests, but `dfs` never opens `/dev/uhadev` and never looks for a USB
  block device.
- The RTOS `+0x6BF5` gate and the UI strings are shared platform assets; they
  do not create a recording sink in the S5 II's `dfs`.
- This is a **structural, not merely menu, blocker** for stock S5 II USB-SSD
  recording. It matches Panasonic's public statement that USB-SSD recording is
  S5 IIX-only.

**What would be required for SSD recording on S5 II:** a `dfs`/mount path that
recognizes a USB block device, plus the recorder-side handoff. That is not
present in the S5 II `dfs` binary. It is not proven by any static artifact
that a simple `+0x6BF5`/menu change can add it.

---

## 5. Classification

| Question | Status |
|---|---|
| Does the S5 II rootfs contain a USB host start/stop path? | **Yes, PROVEN** |
| Does that path load `xhci-plat-hcd` and DWC3 host mode? | **Yes, PROVEN** |
| Does it configure `usb_storage`? | **Yes, PROVEN** |
| Does an ICC agent execute it on command? | **Yes, PROVEN** (`uha`) |
| Does the RTOS have a real `USB_StartHost` function? | **Yes, PROVEN** |
| Does the RTOS call the Linux host agent? | **INFERRED** (target outside dump) |
| Is the stock S5 II menu exposing USB-SSD recording? | **No live observation; absent from remote XML; official Panasonic says S5 IIX-only** |
| Does the stock S5 II `dfs` have a USB-SSD volume? | **No, `PROVEN`: only `/dev/sdd0`/`/dev/sdd1`; `sdd.ko` is the V11 SD driver** |
| Does the stock S5 II issue host-start for an SSD? | **UNKNOWN; host start is generic and also used for other USB host devices** |
| Does the kernel contain `usb-storage`/`sd_mod`/filesystem built-ins? | **INFERRED, not directly readable** |
| Is end-to-end SSD recording on stock S5 II proven? | **No; `PROVEN` structurally blocked by the audited `dfs` paths** |

---

## 6. What would settle it

### Read-only, no writes

1. **Live Linux enumeration observation:** boot normally, attach a known SSD,
   and read the kernel log, `/sys/bus/usb/devices`, `/sys/block`, and
   `/proc/mounts` through the existing read-only service channel. This would
   prove whether the port enumerates a USB mass-storage device. It would **not**
   prove recording, because the S5 II `dfs` is SD-only.
2. **Trace the `M_SET_USB_HOST` message 0x10AB consumer.** `SVCWIN.BIN` now
   covers `0x1FCE`; `0x1FCE12F0` posts 0x10AB and does not issue ICC. The
   remaining question is whether a later consumer invokes `uha`; read-only.
3. **Compare the S5 IIX `dfs`/rootfs against the S5 II `dfs`.** The IIX must
   have a USB-aware file service if it records to SSD. That comparison would
   identify the missing component without any camera access. It needs an IIX
   rootfs artifact that is not currently in the repo.

### Write-dependent limit

The S5 II `dfs` has no USB block-device path. A single `+0x6BF5` or menu-state
write cannot add one. Making the S5 II record to an SSD would require replacing
or extending the Linux file service / mount path, i.e. custom code and a
persistent or volatile code-loading experiment — not a one-field write. This
is the first genuine write-dependent limit on the SSD track.

No write is proposed or executed here.

---

## 7. Consequence for 800 Mbps / C4K–5.8K ProRes

The `+0x6BF5` gate is satisfied only when the RTOS believes USB-SSD recording
is active. The Linux host stack above is real, but the S5 II `dfs` is SD-only.
Therefore:

- **800 Mbps All-I** and **C4K/5.8K ProRes** are not blocked by an absent host
  controller. They are blocked by the absence of a USB-aware recording sink in
  the S5 II Linux file service, plus the model/menu state that would set
  `+0x6BF5`.
- A pure `+0x6BF5` write cannot create an enumeration, mount, or recording
  sink. The host-start request must occur **and** `dfs` must be able to use the
  USB block device.
- The next useful static target is the **S5 IIX `dfs`/mount path**, not more
  USB PHY register mapping.

---

## 8. Artifact references

- `s5ii_rootfs1_files.txt:255-258` — host script inventory.
- `s5ii_rootfs2_files.txt:71,100,114` — `uhadev.ko`, `dwc3-milbeaut.ko`,
  `xhci-plat-hcd.ko`.
- `/tmp/rootfs1_frag7_dec.bin:113186..114251` — host scripts.
- `extracted/rfs2/uha` — ICC host agent, strings and disassembly at
  `0x401038..0x4011D4`, `0x4013E8..0x401468`.
- `extracted/rfs1/modules.dep` — module dependency list.
- `rtdump.bin`:
  - `0x1_1CF6_3D00` — `evm_UsbHost_ctrl.c` state machine.
  - `0x1_1D08_7FE0` — `USB_StartHost`.
  - `0x1_1D08_8010..0x1_1D08_8024` — host-state write and 0x10AB message post.
  - `0x1_1F2B_74B0` — `(USB-SSD)` UTF-16.
  - `0x1_1F20_A9D0` — `USB HOST` UTF-16.

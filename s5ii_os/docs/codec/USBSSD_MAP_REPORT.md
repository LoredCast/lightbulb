# USB Host / `+0x6BF5` Static Map

**Date:** 2026-11-28  
**Scope:** host-side, read-only static analysis of `rtdump.bin`  
**Image SHA-256:** `b38ad07a5566b1ac523efb3ba98084da14d4e12da4cabe015d27d03acf1e44d2`

## 1. Correction to the earlier USB-SSD model

The previously labelled “USB-SSD stack” functions are **battery code**, not
USB storage code:

| Address | Referenced source string | Meaning |
|---|---|---|
| `0x1_1CF8_2970` | `evm_battery.c` at `0x1_1E74_85E0` | battery/charger state helper |
| `0x1_1CF8_1D90` | `evm_battery.c` | battery state mapping |
| `0x1_1CE7_4770` | `bat_main.c` at `0x1_1E71_7840` | battery main state helper |

So the earlier “USB-SSD stack” label was wrong. The flag is still real, but it
is a **USB host / power state flag**, not a mount-status flag.

## 2. `+0x6BF5` writers

The flag is at `0x1_1608_CBE0 + 0x6BF5` = `0x1_1609_37D5`.

### 2.1 Direct setter — `0x1_1D01_C020`

```asm
0x11d01c020  and  w0, w0, #0xff
0x11d01c024  adrp x1, 0x11d01c000
0x11d01c028  ldr  x1, [x1, #0x48]
0x11d01c02c  add  x1, x1, #0x10000
0x11d01c030  strb w0, [x1, #0xdc1]   ; shadow = 0x1_0F82_0DC1
0x11d01c034  adrp x1, 0x11d01c000
0x11d01c038  ldr  x1, [x1, #0x50]
0x11d01c03c  add  x1, x1, #0x6000
0x11d01c040  strb w0, [x1, #0xbf5]   ; <-- flag
0x11d01c044  b    0x11d0180a0
```

- **Writer:** `0x1_1D01_C020` `[PROVEN]`
- **Shadow:** `0x1_0F82_0DC1` (`0x1_0F81_0000 + 0x10000 + 0xDC1`) `[PROVEN]`
  as a code target. Its **content is `[UNKNOWN]`** from this dump: the address
  lies below `program` (`0x1_0F92_6000`) and outside the four dumped spans.
- **Source-file attribution:** inferred from the adjacent battery module; the
  `0x1_1D01_C04C` word is the upper half of the `0x1_0F81_0000` pointer, not a
  string literal.

Caller functions (BL into the setter):

BL sites are inside these functions; exact BL offsets are in the disassembly.

| Function entry | BL site | Likely role |
|---|---|---|
| not established | `0x1_1CC2_01C0` | UI/state path |
| `0x1_1CC2_5B80` | `0x1_1CC2_5BB4` | UI path, sets 1 |
| `0x1_1CC2_5C20` | `0x1_1CC2_5C48` | UI path, sets 1 |
| `0x1_1CC2_5C90` | `0x1_1CC2_5CBC` | UI path, sets 1 |
| `0x1_1CC2_5D30` | `0x1_1CC2_5D50` | UI path, sets 1 |
| `0x1_1CC2_5DA0` | `0x1_1CC2_5E08` | UI path, sets value from a state word |
| not established | `0x1_1CFC_0F3C` | mode/state path, clears 0 |

### 2.2 State-machine writer — `0x1_1D01_3E84`

In the large power/battery state update:

```asm
0x11d013e6c  ldrb w26, [x23, #0xdc1]
0x11d013e70  bl   0x11cf82970       ; battery/state helper
0x11d013e74  tst  w0, #0xff
0x11d013e78  b.ne 0x11d014068       ; clear path
0x11d013e7c  ldr  x2, [x19, #0x10]
0x11d013e80  add  x2, x2, #0x6000
0x11d013e84  strb w26, [x2, #0xbf5] ; <-- flag
```

- **Writer:** `0x1_1D01_3E84` `[PROVEN]`
- **Value source:** byte `[0x1_0F82_0DC1]` (same shadow) `[PROVEN]`
- **Clear path:** `0x1_1D01_4068` / `0x1_1D01_4070` writes zero `[PROVEN]`
- **State helper:** `0x1_1CF8_2970` → `0x1_1CF8_1D90` → `0x1_1CE7_4770`
  (battery/charger source strings) `[PROVEN]`

## 3. USB host control code is present

The S5 II image contains a USB host control and message path:

| String / symbol | VA | Evidence |
|---|---|---|
| `evm_UsbHost_ctrl.c` | `0x1_1E74_7A40` | referenced at `0x1_1CF6_43E8` `[PROVEN]` |
| `evm_usb_msg_handler.c` | `0x1_1E75_9680` | referenced at `0x1_1D08_6110` `[PROVEN]` |
| `evm_usbif.c` | `0x1_1E75_9730` | referenced at `0x1_1D08_6520`, `0x1_1D08_7628`, `0x1_1D08_7FD0`, `0x1_1D08_8070`, `0x1_1D08_82F8` `[PROVEN]` |
| `ucUSBPowerAssist` / `M_SET_USB_POWERASSIST` | `0x1_1DEF_A238` | referenced at `0x1_1CC3_0120` `[PROVEN]` |
| `ucUSBHost` / `M_SET_USB_HOST` | `0x1_1DEF_A2A8` | referenced at `0x1_1CC3_0128` `[PROVEN]` |

The USB message handler at `0x1_1D08_6000..` dispatches command IDs
`0x10AB`, `0x10AF`, `0x1000`, `0x10xx` and calls USB control functions.
This is a real RTOS-side USB host/message backend, not just a media-gate
constant.

## 4. What the flag means

- It is written by battery/power state code and by UI/state setters.
- It gates the five media checks that allow `mbps > 799` and ProRes `f2 > 4`.
- The evidence supports **USB host/power state active**, not “SSD mounted”.
- Setting the flag alone does **not** prove:
  - USB-C host-mode/VBUS switching,
  - SSD enumeration,
  - filesystem mount,
  - block-write handoff to the recorder,
  - sustained recording.

## 5. Updated classification

| Question | Status |
|---|---|
| Does the S5 II RTOS contain `+0x6BF5` writers? | **Yes** `[PROVEN]` |
| Is `+0x6BF5` an SSD-mount flag? | **No evidence**; it is a USB host/power state flag `[INFERRED]` |
| Does the S5 II contain USB host control/message code? | **Yes** `[PROVEN]` |
| Is the USB-SSD recording menu exposed in stock S5 II? | **No** (live observation) |
| Is the missing menu a model/menu gate over a present backend? | **Likely, INFERRED** |
| Is end-to-end SSD recording proven? | **No, UNKNOWN** |
| Are C4K/5.8K ProRes and 800M unblocked by setting the flag alone? | **No evidence; UNKNOWN** |

## 6. Next read-only steps

1. Map `evm_UsbHost_ctrl.c` command table and the `M_SET_USB_HOST` /
   `M_SET_USB_POWERASSIST` message sequence.
2. Trace the caller functions at `0x1_1CC2_5B80`, `0x1_1CC2_5C20`,
   `0x1_1CC2_5C90`, `0x1_1CC2_5D30`, `0x1_1CC2_5DA0`, the `0x1_1CC2_01C0`
   BL site, and `0x1_1CFC_0F3C` to identify the stock menu item or
   model gate that invokes USB host control.
3. Determine whether `+0x6BF5` is set by a Core-0 Linux mount event, an RTOS
   UI action, or both.
4. Only after the host-control sequence and mount path are mapped should a
   camera-attached SSD test be considered. Do not set `+0x6BF5` alone.

## 7. Bottom line

The earlier “USB-SSD stack” was actually battery code, but the correction is
useful: the S5 II has a real USB host control/message backend, and `+0x6BF5`
is a host/power state flag. The stock S5 II menu hides the USB-SSD path, but
the backend is not obviously absent. End-to-end SSD recording remains
unproven and requires the host-control/mount sequence, not just the flag.


## 8. Host-enable path — local follow-up findings

### 8.1 `M_SET_USB_HOST` / `M_SET_USB_POWERASSIST` handler

The USB message handler at `0x1_1D08_6000..` dispatches:

- `0x10AB` → `0x1_1CF6_45C0`
- `0x10AF` → `0x1_1CF6_4600`

`0x1_1CF6_45C0`:

```asm
ldr  x0, [literal]        ; state pointer = 0x1_15D7_10FC
mov  w1, #3
str  w1, [x0]             ; host state = 3
mov  w0, #0x2d3
bl   0x1_1CB9_0650        ; capability/status lookup
...
bl   0x1_1CB8_FEB0        ; state/notification update
```

`0x1_1CF6_4600` writes `0` to the same `0x1_15D7_10FC` state and calls the
same helpers.

**Proven:** these are real handlers, not stubs; they set/clear an RTOS state
variable and perform a capability/status lookup.

**Proven:** they do not call `evm_usbif`, any MMIO/VBUS routine, or a host-role
switch. They are a **state/notification layer**, not a physical host enable.

State variable: `0x1_15D7_10FC` (BSS), companion `0x1_15D7_10F8`.

Other readers/writers in the same module:

- `0x1_1CF6_3C10`, `0x1_1CF6_3C30` — read state
- `0x1_1CF6_4420` — checks `(state & ~4) == 3`, companion `== 2`, and
  `+0x6BF5 == 1`; then calls `0x1_1D04_01C0` / `0x1_1CF6_3CB0` to update a
  state/UI byte
- `0x1_1CF6_45A0` — reads state
- `0x1_1CF6_45C0` / `0x1_1CF6_4600` — set/clear state

No hardware/VBUS call appears in this cluster.

### 8.2 `0x1_1D01_80A0` tail-call

`0x1_1D01_C020` and `0x1_1D01_3E84` tail/flow into `0x1_1D01_80A0`, which is a
**general power/state-change notifier**:

- compares a state block at `0x1_1D01_82B8`
- calls `0x1_1D09_C4B0`, `0x1_1D0A_0540(7)`, `0x1_1D058_D90`,
  `0x1_1D27_A600`, `0x1_1D063_250`, and `0x1_1CF8_5210`
- does **not** call `evm_usbif`, MMIO, VBUS, or a host-role switch

**Proven:** setting `+0x6BF5` runs a general power/state notification, not a USB
host enable.

### 8.3 UI/state caller cluster

`0x1_1CC2_5B80`, `0x1_1CC2_5C20`, `0x1_1CC2_5C90`, `0x1_1CC2_5D30`,
`0x1_1CC2_5DA0`/`5E08`, `0x1_1CC2_01C0`, and `0x1_1CFC_0F3C` are small
UI/state functions. They read `+0x6BF5`, call the setter with `1`/`0`, and
update local state. No model-ID check (`0x1_0F93_601C` / `0x0157`) appears in
their immediate prologues.

**Inferred:** the model/menu gate, if present, is upstream of these functions
or in the Core-0 Linux/menu layer, not in the RTOS state setters themselves.

### 8.4 Consequence

- `+0x6BF5` is a **battery-qualified power/USB-host state flag**.
- The RTOS has a real USB host **state/message coordination** layer.
- The mapped handlers do **not** prove physical USB-C host/VBUS/SSD enable.
- Setting `+0x6BF5` alone cannot enable SSD recording; it only satisfies the
  five media checks.
- The remaining physical path is likely in `evm_usbif.c` and/or Core-0 Linux,
  or absent on this body. It is **UNKNOWN**.

### 8.5 Next read-only target

Map `evm_usbif.c` (`0x1_1D08_6520..0x1_1D08_82F8`) and the Core-0 Linux USB
host/mount path. The RTOS state variables `0x1_15D7_10FC` / `0x1_15D7_10F8`
should be traced to see whether any consumer issues a real host/VBUS command.

## 9. Linux host stack and the `dfs` negative (`sdd.ko` verified)

The separate [`USB_HOST_LINUX_STACK_REPORT.md`](USB_HOST_LINUX_STACK_REPORT.md)
maps the Linux side:

- `/etc/init.d/usbhoststart` loads `xhci-plat-hcd`, loads
  `dwc3-milbeaut hostmode=1`, and sets a `usb_storage` quirk.
- `/etc/init.d/usbhostinit` loads `uhadev` and starts `uha`.
- `uha` executes `usbhoststart`/`usbhoststop` on ICC command bytes 1/2.
- RTOS `USB_StartHost` (`0x1_1D08_7FE0`) is real and calls the ICC transport.

But the S5 II Linux file service `dfs` opens only `/dev/sdd0` and `/dev/sdd1`
(`PROVEN`). The live rootfs1 dump resolved `sdd.ko`: `modinfo` reports
**“V11 SD device driver”**, with no USB/SCSI/UAS imports or strings:

| String | `s5ii_dfs.elf` offset |
|---|---:|
| `modprobe sdd debug_log_addr=...` | `0x6CB28` |
| `/dev/sdd0` | `0x6CB60` |
| `/dev/sdd1` | `0x6CE88` |
| `FAT12`/`FAT16`/`FAT32`/`EXFAT` | `0x6CDC0..0x6CE10` |

`dfs` contains no `/dev/sda`, `/dev/uhadev`, `/mnt/usb`, `usb-storage`, or
UAS path. The live rootfs `/dev` shows `/dev/sdd0`/`/dev/sdd1` as character
devices `c 80,0`/`c 80,1`, while `/dev/sda` is the block device `b 8,0`; the live
`/etc/fstab` has no USB entry. `sdd` is now **byte-verified** as the Panasonic V11 SD device driver
(459,896 B, SHA-256
`ac8ed5fe3862b98f96a9884776cbeecb3c75a33b9354f7f178a23d5922f03fe8`); it
depends only on `pvc_dfs_lock` in `modules.dep`. The S5 II therefore has **no
USB-SSD recording sink** even though the generic host stack exists. This
matches Panasonic's public statement that USB-SSD recording is S5 IIX-only.

**Consequence:** `+0x6BF5` cannot enable 800 Mbps or C4K/5.8K ProRes on the
S5 II by itself. A host start plus a USB-aware `dfs`/mount path would be
required; that is not present in the S5 II rootfs. This is a structural block,
not a one-field menu gate.

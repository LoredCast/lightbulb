# Long Research Tracks — SSD, Boot Hook, XPAN/RAW, Persistence

**Status:** four read-only tracks running; no camera/USB/device writes
**Date:** 2026-11-28

## Rule

Each track runs host-side static analysis only. A track stops at the first
step that genuinely requires a live write experiment. At that point it must
produce:

- the exact target and stock bytes/state,
- the smallest proposed change,
- expected observation,
- restore procedure,
- stop conditions.

No track executes the write.

## Tracks

| Track | Question | Primary artifacts | Report | Status |
|---|---|---|---|---|
| **A. SSD recording** | Can the S5 II record to a USB-C SSD? If not, what is the exact blocker? | `rtdump.bin`, `USBSSD_MAP_REPORT.md`, full firmware images | `SSD_RECORDING_FINAL_REPORT.md` | **complete — stock NO (byte-verified; `sdd.ko` = V11 SD driver)** |
| **B. Boot hook** | Boot chain, verification, service-mode fork, SD autoload, candidate hook sites | boot/service docs, full images, `rtdump.bin` | `BOOT_HOOK_FINAL_REPORT.md` | **complete — no SD autoload; warm-resume marker experiment needed** |
| **C. XPAN / internal RAW** | 65:24 6K readout feasibility, RAW tap points, encoder/RAW backend | sensor/IMPRO/PWCH docs, `rtdump.bin`, menu XMLs | `XPAN_RAW_FINAL_REPORT.md` | **complete — 65:24 stills-only; no internal movie RAW** |
| **D. Persistent format** | Where `fmt=9`/`0x01EF` is stored and how it reloads after battery pull | Stage 3 results, eepfix window, full images, `rtdump.bin` | `PERSIST_SETTING_FINAL_REPORT.md` | **complete** |
| **E. Linux USB host** | Is the host stack real, and does it provide a recording sink? | S5 II rootfs, `s5ii_dfs.elf`, `uha`, scripts | `USB_HOST_LINUX_STACK_REPORT.md` | **complete — host real, sink absent** |

### Cross-cutting Linux USB-host report

`USB_HOST_LINUX_STACK_REPORT.md` is complete. It proves the RTOS has a real
`USB_StartHost` and the Linux rootfs has a real `usbhoststart`/`uha` path. The
remaining SSD unknown is whether stock issues the host-start request and
whether the kernel's built-in mass-storage/filesystem drivers complete the
mount.

## Current proven baseline

- 400 Mbps All-I C4K produced: `PS528801.MOV`, 195/195 I-frames.
- FHD ProRes 422 produced: `PS528802.MOV`, 480/480 I-frames.
- FHD ProRes 422 HQ produced: `PS528803.MOV`, 210/210 I-frames.
- `+0x6BF5` is a battery-qualified USB host/power state flag, not an SSD-mount
  flag.
- `M_SET_USB_HOST` handlers set RTOS state `0x1_15D7_10FC`; they do not call
  `evm_usbif`, VBUS, or host-role hardware.
- `0x1D01_80A0` is a general power/state notifier, not a host enable.
- Shadow `0x1_0F82_0DC1` is outside the four dumped spans; its content is
  unknown.
- Selecting ProRes saved a persistent format/quality setting; battery pull did
  not clear it, stock Reset did.
- The S5 II Linux rootfs has `/etc/init.d/usbhoststart` (loads
  `xhci-plat-hcd`, `dwc3-milbeaut hostmode=1`, sets a `usb_storage` quirk)
  and `/etc/init.d/usbhostinit` (loads `uhadev`, starts `uha`). This is a real
  host-storage stack, not a UI stub. See `USB_HOST_LINUX_STACK_REPORT.md`.
- RTOS `USB_StartHost` (`0x1_1D08_7FE0`) is real and branches to the ICC
  transport; the final target `0x1_FCE_12F0` is outside the dump.
- The S5 II RTOS UI resources contain `(USB-SSD)`, `USB HOST`, `ProRes RAW`,
  `ProRes RAW HQ`, `800Mbps`, and `600Mbps`.
- ProRes persistence is in `eep_ow`, not `eep_fix`/`menu_save`:
  `eep_ow+0xF0C6` (format) and `eep_ow+0xFB80` (ProRes quality), mirrored at
  `0x1_0F81_F0C6` / `0x1_0F81_FB80`. See
  `PERSIST_SETTING_FINAL_REPORT.md`.

## Known limits that may force a write experiment

1. **SSD:** physical USB-C host/VBUS/SSD enumeration and mount are not proven;
   Linux rootfs/mount scripts may be outside the RTOS dump.
2. **Boot hook:** boot-time verification and the service-mode fork may need
   loader1/full-flash analysis; candidate site validation may need a volatile
   marker run.
3. **XPAN:** sensor vertical-crop/line-count changes are register writes.
4. **Internal RAW:** RAW tap/compressor/writer may require custom code and
   sensor/ISP register changes.
5. **Persistence:** the exact NVRAM/menu-save field may be outside the RTOS
   dump; proving it may require a read-only settings dump or a controlled write.

## Write-experiment boundary

If a track reaches a write, the report must name the exact write class under
`RECOVERY.md` and why a read-only path cannot settle it.

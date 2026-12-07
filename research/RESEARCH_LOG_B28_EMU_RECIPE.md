# Research log — B28: reproducible emulator recipe, four sites live-verified

External report. **Not measured on our camera.** Independent RE on the same 3.7
dump plus a QEMU `-M s5m2` run on a second host. B26/B27 were verified once;
this one repeats the check from scratch with a minimal boot recipe and extends
it to the two re-meter sites, so anyone can reproduce the result.

## Why a second run mattered [PROVEN]

The first verification ran on a host that no longer exists (recycled mid-task).
Repeating it from zero turned up two boot dependencies that are nowhere in the
run script's documented defaults, and both look exactly like a wrong address if
you hit them:

| Symptom | Real cause |
|---|---|
| every target reads `0x00000000` | `S5M2_RTOS_PAYLOAD` not set — the RTOS code segment never lands |
| boot stalls at `NWA:…ASSERT!!nwa_terminate(0)111` | the `S5M2_EXTRA_MEM` / `…_HANDSHAKE` / `…_HIRAM` / `…_L2FIX` / `…_NOPSTART` group missing |

Both traps end with the same all-zero read. **All-zero means check the
environment, not the address arithmetic.**

## Minimum boot recipe [PROVEN]

Neither the 264 MB rebuilt NAND image nor the 4.1 GB SD image is needed to
resolve code in RAM. This set is sufficient:

| Input | Note |
|---|---|
| `kernel_13.8mb.bin`, `rfs1.image`, `rfs2.image`, `rtos.bin` | kernel + both rootfs + RTOS segment |
| `s5m2-camera.dtb` | single-CPU variant |
| `06_compress_pr.bin` (16 MB) | **mandatory**, see above |
| env `S5M2_RTOS`, `S5M2_RTOS_PAYLOAD` | paths to the two above |
| env `S5M2_EXTRA_MEM`, `S5M2_BOOT_AFF3`, `S5M2_RTOS_MPIDR`, `S5M2_RTOS_HANDSHAKE`, `S5M2_RTOS_NOPSTART`, `S5M2_RTOS_HIRAM`, `S5M2_RTOS_L2FIX`, `S5M2_RTOS_DELAY_MS=4000` | RTOS bring-up |
| env `S5M2_DISP`, `S5M2_GPU_VG=gc355`, `S5M2_MICON`, `S5M2_I2C`, `S5M2_KEYS`, `S5M2_BIS_SPI`, `S5M2_SENSOR_SYNC`, `S5M2_IPCU_SPI_QUIET` | peripheral models |

`-m 2G -smp 4 -display none` and the stock `-append` line are unchanged from the
first run. The boot log then reaches `icsm driver version 1.3.0` and stays there;
no `TDNR_SUBMIT` appears unless the ISP traces are enabled, and that is expected,
not a failure.

Second-host quirk worth writing down: the missing shared libraries are named
differently per release — 22.04 wants `libturbojpeg`, Ubuntu 26 (`resolute`)
wants `libturbojpeg0` plus `libjpeg-turbo8` and `libpixman-1-0`. Private sysroot
via `apt-get download` + `dpkg -x` avoids needing sudo.

## Four sites, stock bytes [PROVEN]

`PA = VA + 0x3_0000_0000`, read through QMP `human-monitor-command` → `xp`.

| PA | Words | What it is |
|---|---|---|
| `0x41CE7_0920` | `7100083F 54000520 540003C9 7100143F` | the shared mode switch from B27 |
| `0x41CE6_C010` | `D11E83FF A90053F3 A9015BF5 A90263F7` | TTL/burst handler prologue |
| `0x41CE6_C384` | `79401F20 3948FB26` | B26 site A, interval source |
| `0x41CE6_C394` | `52813885 6B05001F` | B26 site B, 250 ms floor |
| `0x41CE6_D204` | `39433320 9413C796` | site C, re-meter from frame 2 on |
| `0x41CE6_D250` | `540002CC F941C2A2` | site D, the out-of-tolerance branch |

All six match the static image, and the first four are identical to what B27
reported from the other host — two independent runs, two hosts, same bytes.

## Two things the surrounding window confirms [PROVEN]

**The units formula is real.** Immediately after the loop exit at
`0x1_1CE6_C390`, the code loads `0x2710` = **10000** at `0x1_1CE6_C3A0`. So the
interval field is divided into `10000 / x`, i.e. `units = 10000 / fps`: 1111 →
9.0 fps, 1000 → 10 fps, 833 → 12 fps. That is the encoding B26's `--burst-units`
produces, and it is confirmed against live code, not only against arithmetic.

**The re-meter branch is legal.** Replacing the load at site C with a branch
(`14000030`, +0xC0) lands at `0x1_1CE6_D2C4`, which reads `90000018` (`adrp x24`)
— a fresh basic-block head sitting right after the back-edge at
`0x1_1CE6_D2C0` (`17FFFF80` → loop head `0x1_1CE6_D0C0`). So the patch skips the
re-meter block and rejoins the following block at an instruction boundary. Had
that offset been off by one word, it would land mid-instruction; it does not.

## Live write, read-back, restore [PROVEN]

Monitor syntax is `pmemwrite <addr> <size> <hexdata>`; omitting the size fails
with `string expected`, and the data is byte-literal (ARM is little-endian, so
the word `52808AE0` is written as `e08a8052`).

| Site | Written | Read back |
|---|---|---|
| A | `e08a8052` | `52808AE0` |
| B | `e503002a` | `2A0003E5` |
| C | `30000014` | `14000030` |
| D | `1f2003d5` | `D503201F` |

All four take effect while the guest is running. The emulator then ran four
more minutes with no new assertion and no reboot, the four words unchanged —
i.e. the RTOS does not rewrite its own text. Restoring the stock words returned
the region byte-identical, site C included (`39433320`).

**Consequence for the patch plan [INFERRED]:** the write path is reversible
during runtime, with no reboot and no residue, which is the same guarantee the
hardware route needs (pull the battery, everything is stock again). Nothing here
suggests otherwise.

## What this still does not show [UNKNOWN]

- The emulator has no lamp, lens, aperture or shutter-completion model. It can
  prove that an address is right, an encoding is right, a branch lands legally
  and a write sticks. It cannot prove that 9 fps appears, in any AF mode.
- No fps, black-frame count or release lag has been measured on hardware. Every
  number above is an address or an encoding, not a measurement.
- Whether the AF-C downgrade gate that the older body has exists on 3.7 remains
  open, and it still outranks the interval work: if it fires, no interval patch
  ever runs in AF-C.

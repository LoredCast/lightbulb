# DC-S5 II Dual-Track Development Plan

**Target:** Panasonic Lumix DC-S5 II (`MC8223`), stock firmware 3.7  
**Prepared:** November 24, 2026  
**Status:** Planning document based on research through Step 16 of [`s5ii_firmware_research.md`](../../docs/s5ii_firmware_research.md), including the verified `op 0x76` scratch write/restoration  
**Superseded by:** [`s5ii_dual_track_plan_rev2.md`](s5ii_dual_track_plan_rev2.md) (reviewed November 25, 2026)

## 1. Program Goals

This project has two distinct goals that share a common reverse-engineering and runtime foundation.

### Goal 1 — S5 IIX Feature Parity

Enable the complete S5 IIX (`MC8223X`) feature set on the S5 II where technically possible.

A feature counts as working only when it produces correct, usable output. Exposing a menu item alone is not success. Acceptance requires the expected codec, resolution, frame rate, bitrate, storage target, metadata, playback behavior, and normal camera operation.

### Goal 2 — An S5 II “Lumix Lantern” Platform

Create an AArch64 homebrew runtime comparable in concept to Magic Lantern/Magic Lumix:

- Load custom code and modules from an SD card.
- Add or modify codecs, formats, frame rates, and sensor modes.
- Support custom applications such as Doom.
- Provide a foundation for XPAN/high-frame-rate and internal-RAW modules.
- Preserve a reliable route back to stock behavior.

Goal 1 may uncover simple dormant-feature patches. Goal 2 supplies the code-execution and integration platform needed when functionality is absent rather than merely disabled.

---

## 2. Evidence-Based Starting Point

### 2.1 Confirmed Capabilities and Assets

| Area | Confirmed progress | Principal artifacts |
|---|---|---|
| Service USB | `04DA:2370` works on FW 3.7 using PLAYBACK + AF ON; protocol and endpoint handling are implemented | [`s5ii_usb_check.py`](../../s5ii_usb_check.py) |
| Legacy memory reads | `0x5C` reads low 32-bit memory at approximately 373 KiB/s | Boot SRAM dumps |
| High-DRAM reads | `op 0x75` reads EL1 DRAM using `VA = 0x1_0000_0000 + 2 * index`; sustained, retry-safe dumping is approximately 306–372 B/s | `s5ii_usb_check.py --peek75/--dump75` |
| Address mapping | EL1 RTOS entry matched the SRAM copy byte-for-byte; cached LPDDR4 VA maps to `PA 0x4_0000_0000+` | `s5ii_08400000_64k.bin` |
| SoC and OS architecture | Milbeaut M20V (`SC2006`), quad-core Cortex-A53; Cores 0–2 run SMP T-Kernel and Core 3 runs AArch64 Linux 4.19.124 | `s5ii_dtb.dts` |
| RTOS inventory | All 127 static T-Kernel tasks and 308 Panasonic OSAL application tasks recovered; task entries, names, priorities, and core affinities mapped | `s5ii_tasks.bin`, `s5ii_osal_tasks.bin`, `s5ii_osal_names.bin` |
| Linux filesystems | Both SquashFS metadata sets recovered; 1,526 filesystem entries listed; selective extraction works without dumping complete images | `s5ii_rootfs1_files.txt`, `s5ii_rootfs2_files.txt` |
| Menu evidence | Both complete S5 II and S5 IIX menu XML schemas ship on the S5 II; the X schema adds 86 video modes | `MC8223_allmenu.xml`, `MC8223X_allmenu.xml` |
| USB/IPC architecture | Service USB traverses Linux FunctionFS → `usbd` → ICC → Core 0 RTOS; Linux uses channel `0xC002`, RTOS destination channel `0x0001` | `extracted/rfs2/usbd`, ICC modules |
| IPC task targets | Shared RTOS task entries are `IPCUR0..23 = 0x1_1D4D_FDB0` and `IPCUS0..23 = 0x1_1D4D_FEE0` | Static task table |
| PTP surface | `04DA:2382` DeviceInfo works; vendor operations `0x9102`–`0x9104` and vendor events match the S5 IIX | `s5ii_usb_check.py --ptp-list` |
| ISP reversing | Exact `SEN`, `SRO`, and `IPU` engine entries, pipeline graph layout, source filenames, function names, and line-number logging identified | `s5ii_isp_sen_6k.bin`, `s5ii_isp_sro_6k.bin`, `s5ii_isp_ipu_4k.bin` |

### 2.2 Important Negative Results

- `usb_mem.ko` is a contiguous DMA-buffer allocator, **not** an arbitrary-memory read/write interface.
- `ua` and `ua_p2` are mass-storage agents, not the service dispatcher.
- The service and PTP vendor dispatcher is in the Core 0 RTOS, not in Linux userland.
- High-address `0x5C`/`0x9B` access is not a valid substitute for `op 0x75`; one high `0x5C` request disconnected the camera.
- Both menu schemas contain no stock internal-RAW video mode or stock 6K 65:24 48p/60p mode.
- XML presence does not prove that the S5 II contains the corresponding ProRes or X-only ALL-I recording backend.

### 2.3 Critical Missing Primitives

The following are not yet established:

1. A block-oriented read operation for DRAM above 4 GiB.
2. A verified write primitive for high RTOS DRAM.
3. Controlled AArch64 code execution.
4. A minimal runtime for tasks, memory, SD I/O, display, input, timing, and clean exit.
5. An SD-card module loader and safe automatic-start mechanism.
6. Proof that each S5 IIX feature backend exists on the S5 II.
7. A decrypted S5 IIX runtime/reference for features whose code may be absent.

---

## 3. Shared Foundation — Required by Both Goals

## Phase A — Locate the Core 0 Service Dispatcher

### A1. Dump the IPC receive/send neighborhood

Dump one contiguous 16 KiB region covering both shared IPC task entries:

```bash
sudo python3 s5ii_usb_check.py \
  --dump75 0x11d4df000 0x4000 s5ii_ipc_16k.bin
```

### A2. Trace channel ownership and callbacks

In the disassembly:

1. Start at `0x1_1D4D_FDB0` (`IPCUR`) and `0x1_1D4D_FEE0` (`IPCUS`).
2. Determine how each task receives its channel index or channel object.
3. Follow RTOS channel `0x0001` to its message consumer/callback.
4. Follow replies directed to Linux channel `0xC002`.
5. Identify the function that parses service frames and PTP vendor operations.
6. Search the resulting code and nearby tables for `0x75`, `0x5C`, `0x9B`, `0x9C`, `0x9102`, `0x9103`, and `0x9104`.

### A3. Produce a dispatcher map

Document:

- Request and reply buffer ownership
- ICC message format
- Physical versus virtual address use
- Command jump/switch table
- Maximum transfer sizes
- Error handling and timeout behavior
- Service-mode and normal-PTP command routing

**Exit criterion:** the exact Core 0 function and table responsible for `op 0x75` are identified.

## Phase B — Establish Fast Read and Safe Write Primitives

### B1. Fast read investigation

Check the dispatcher for:

- A DRAM-relative block-read companion to `op 0x75`
- Large-buffer or class-2 transfer support
- Useful semantics in PTP `0x9102`–`0x9104`
- DMA into the existing zero-copy `usbd`/ICC buffers

Do not blindly enumerate opcodes or invoke unknown PTP operations. Derive operands and buffer requirements from the handler.

**Exit criterion:** either a faster high-DRAM read is validated with a byte-for-byte comparison, or its absence is established from the dispatcher implementation.

### B2. High-DRAM write investigation

Derive any write mechanism from actual code. Do not assume legacy `0x9C` supports RTOS VAs above 4 GiB.

Before any feature modification:

1. Identify a harmless, writable scratch location.
2. Verify the exact FW 3.7 build with multiple anchors.
3. Test the smallest possible write.
4. Read it back through an independent path where possible.
5. Restore the original value.
6. Confirm normal camera operation and battery-pull recovery.

**Exit criterion:** a reversible high-DRAM write is proven without touching flash, EEPROM, calibration, or recording state.

---

## 4. Track 1 — S5 IIX Feature Parity

## Phase C — Build the Complete Feature/Backend Matrix

Create a matrix covering every S5 IIX differentiator, not only XML entries:

| Feature | XML | Linux handler | RTOS quality ID/table | Encoder backend | Storage path | Reference evidence | Classification | Test result |
|---|---|---|---|---|---|---|---|---|

Include:

- ProRes 422/422 HQ variants
- ALL-Intra variants and bitrates
- USB-SSD recording behavior
- Streaming/network functions
- Resolution/frame-rate/sensor-readout combinations
- Playback, metadata, thumbnails, and UI behavior

Use one X-only ALL-I mode and one ProRes mode as initial end-to-end traces.

## Phase D — Trace Model and Menu Selection

1. Selectively extract `psm` and `picm` from `rootfs2`.
2. Search for `MC8223`, `MC8223X`, `allmenu`, `menuxml`, `videoquality`, `videoformat`, and ProRes/ALL-I identifiers.
3. Determine which component selects the active XML.
4. Follow an X-only `cmd_value` through Linux/IPC into the RTOS.
5. Locate the corresponding quality table, validation logic, and encoder setup.
6. Check whether the handler returns a real configuration or an unsupported-mode error.

Do not replace the active XML merely to expose X modes; that may advertise modes whose backends are absent.

## Phase E — Classify Each Feature

### Class A — Dormant implementation

All required code and tables exist, but a model check, menu filter, or validator disables the feature.

**Action:** make the smallest feature-specific volatile patch, verify anchors, and test real recordings.

### Class B — Shared engine with different configuration

The encoder/pipeline exists, but S5 IIX parameters differ.

**Action:** recover the X configuration from a reference runtime, check sensor/encoder/storage limits, and port the configuration without changing unrelated model identity.

### Class C — Backend absent

The S5 II contains only schema text or generic control handling.

**Action:** use Track 2 to implement the feature or investigate loading appropriate decrypted S5 IIX runtime modules in RAM. Do not treat this as a menu unlock.

## Phase F — Obtain Reference Evidence for Full Parity

For complete parity, obtain where possible:

- Read-only S5 IIX runtime dumps of corresponding task/object tables
- Quality and validation tables
- `compress_pr`/`postboot` runtime regions
- Model-specific configuration and EEPROM defaults, without copying calibration data
- Known-good recordings for comparison

Avoid cross-flashing S5 IIX firmware. Avoid a global `MC8223` → `MC8223X` identity patch because it may affect calibration, updates, networking, lenses, and unrelated safety behavior.

## Track 1 Delivery Order

1. One genuinely dormant ALL-I or bitrate mode
2. Remaining shared-code ALL-I/configuration variants
3. ProRes after proving its backend
4. Storage/network/model-specific functions
5. Full regression matrix and complete parity assessment

External-recorder RAW output remains separate from this homebrew/interoperability plan.

---

## 5. Track 2 — S5 II “Lumix Lantern” Runtime

## Phase G — One-Shot RAM Execution

1. Allocate or identify a noncritical executable RAM region.
2. Build a minimal position-correct AArch64 payload for exact FW 3.7 addresses.
3. Write it using the primitive established in Phase B.
4. Redirect a controlled, restorable hook.
5. Prove execution through USB logging or an SD-card marker.
6. Restore the hook and return to stock execution cleanly.

**Exit criterion:** a small payload runs repeatedly without persistent modification or camera instability.

## Phase H — Minimal Lantern Runtime

Implement a small runtime and host toolchain with:

- AArch64 cross-compilation and a FW-specific linker layout
- FW 3.7 symbol/anchor database
- Task creation, yielding, and clean termination
- Memory allocation
- Instruction/data cache maintenance
- Timing and delays
- USB and SD logging
- SD-card read/write APIs
- RTOS↔Linux IPC where useful
- Display/framebuffer access
- Button press/release events
- Module startup, shutdown, and hook restoration

Prefer a native T-Kernel module initially. Linux userland on Core 3 is a later option for storage, networking, or larger applications, but still requires startup and display/input integration.

## Phase I — Display, Input, and Application Shell

Validate in this order:

1. USB/SD `hello world`
2. Draw a test rectangle or text
3. Restore the Panasonic UI
4. Read directional, shutter, Q, Menu, and DISP events
5. Override stock key actions only while the app is active
6. Exit and relaunch repeatedly without resource leaks
7. Add a minimal app launcher

## Phase J — Doom as the Runtime Integration Test

Doom is a useful validation application because it exercises compiled C, SD files, display, input, timing, memory stability, and later audio.

1. Port a portable Doom engine with a small camera-specific platform layer.
2. Start with the engine's low internal resolution and scale into the camera framebuffer.
3. Use Freedoom or a other WAD loaded from SD.
4. Validate repeated start/exit and restoration of stock controls/display.
5. Add audio only after video/input are stable.

**Exit criterion:** Doom launches from SD, runs reliably, accepts camera controls, and exits cleanly to the stock UI.

## Phase K — SD Module Loader and Automatic Start

Target architecture:

```text
Small, FW-specific service-mode entry point (no boot hook found yet)
  → verify model/FW and load policy
  → detect SD card
  → load lantern.bin
  → initialize runtime
  → load selected modules
```

Required recovery behavior:

- No SD card boots stock firmware.
- Invalid or incompatible modules are rejected.
- A disable/rescue mechanism is available.
- Installation and module loading are blocked during recording.
- Battery removal clears all purely volatile changes.
- Any persistent installer has a separately tested uninstall/recovery path.

Persistence is a separate topic. Public Magic Lumix reports describe one-time USB provisioning involving a firmware write followed by SD loading; “runs from SD” does not necessarily mean “never writes firmware.”

## Phase L — Camera Feature Modules

### L1. Codecs, Formats, and Frame Rates

- Reuse existing encoder and writer implementations wherever possible.
- Patch quality/configuration tables before attempting new encoder code.
- Validate recorded bitstreams, containers, metadata, playback, and long takes.
- Check card/SSD throughput and thermal behavior.

### L2. XPAN / High-Frame-Rate Sensor Modes

- Dump and reverse the core `SEN`, `SRO`, and relevant string-pool regions.
- Recover vertical window, timing, DMA geometry, and encoder configuration.
- Change sensor readout and encoder/playback/UI state as one coherent mode.
- Test live view, recording, playback, dropped frames, and thermal stability.

### L3. Internal RAW

Proposed architecture:

```text
RTOS SEN/SRO/B2B Bayer buffer
  → shared memory / IPC
  → RTOS or Linux raw-frame receiver
  → SD or USB-SSD writer
  → host-side converter
```

Milestones:

1. Identify an existing Bayer buffer and its DMA descriptors.
2. Capture one frame without disrupting the stock pipeline.
3. Save and validate that frame offline.
4. Add double buffering and continuous storage.
5. Start with reduced resolution/frame rate or SSD output.
6. Investigate IPU compression only after determining its actual format and purpose.
7. Add UI integration last.

Full-sensor 12-bit RAW at 30 fps is roughly 1.1 GB/s before overhead, so compression, reduced modes, and storage bandwidth are primary design constraints.

---

## 6. Immediate Execution Queue

### Priority 0 — Shared unblock

- [ ] Dump `s5ii_ipc_16k.bin` from `0x1_1D4D_F000`.
- [ ] Trace ICC channel `0x0001` to the Core 0 service dispatcher.
- [ ] Map `op 0x75`, `0x5C`, `0x9B`, `0x9C`, and PTP `0x9102`–`0x9104` handlers.
- [ ] Determine whether a high-DRAM block read exists.
- [ ] Determine whether a safe high-DRAM write exists.

### Priority 1 — Goal 1 evidence

- [ ] Extract `psm` and `picm` selectively.
- [ ] Trace S5 II versus S5 IIX XML selection.
- [ ] Trace one X-only ALL-I mode and one ProRes mode end to end.
- [ ] Start the complete feature/backend matrix.
- [ ] Seek an S5 IIX runtime reference for missing-backend analysis.

### Priority 1 — Goal 2 foundation

- [ ] Prepare an AArch64 runtime/linker/stub layout for FW 3.7.
- [ ] Identify SD I/O, display, input, timing, and cache functions.
- [ ] After a write primitive is proven, implement the smallest one-shot RAM payload.
- [ ] Build up to display/input validation and then Doom.

### Priority 2 — Sensor/RAW research

- [ ] Dump the `SEN` core engine at `0x1_1D4B_A9C0`.
- [ ] Dump the `SRO` core engine at `0x1_1D4C_1EE0`.
- [ ] Dump the `IPU` core engine at `0x1_1D45_CD00`.
- [ ] Extract targeted `iefw` string-pool regions and annotate register/error names.
- [ ] Identify a safe single-frame Bayer capture path.

---

## 7. Validation Notes

1. Stay on the documented FW 3.7 baseline.
2. Keep all current investigation read-only until a write mechanism and target are both understood.
3. S5 Mark I/G97 addresses and patch files do not match.
4. Some opcodes and addresses are known to freeze the camera.
5. Runtime bring-up is volatile as of now.
6. S5 IIX firmware is built for a different model.
7. Preserve hardware thermal and power protections.
8. Use multi-anchor FW verification before every future write.
9. Keep original bytes, read-back logs, and a battery-pull recovery procedure for every volatile experiment.
10. Test new recording modes with short clips, long takes, playback, restart, card-full behavior, and thermal soak before considering them functional.

---

## 8. Milestones and Definitions of Done

| Milestone | Definition of done | Status |
|---|---|---|
| M0 — Read-only platform map | High-DRAM read, DTB, RTOS tasks, Linux tree, USB/IPC architecture, ISP entries | **Complete** |
| M1 — Dispatcher understood | Core 0 command parser and transfer buffers mapped | **Complete** |
| M2 — Fast acquisition | High-DRAM block read validated or conclusively ruled out | **Complete — `op 0x48`; no stock bulk opcode** |
| M3 — Controlled modification | Reversible high-DRAM write proven on scratch data | **Complete — `op 0x76`; cache research next** |
| M4 — One-shot execution | AArch64 payload runs and returns cleanly | Pending |
| M5 — Lantern runtime | SD I/O, display, input, timing, and clean app exit work | Pending |
| M6 — Homebrew proof | Doom or equivalent app runs from SD and exits cleanly | Pending |
| M7 — First parity feature | An X-only feature records valid output and passes regression tests | Pending |
| M8 — SD Lantern loader | Modules load automatically with stock-boot and rescue paths | Pending |
| M9 — Advanced modules | XPAN/high-fps and single-frame then continuous RAW milestones | Pending |
| M10 — Full parity assessment | Every S5 IIX feature is working or explicitly classified as blocked/missing | Pending |

### Goal 1 Definition of Done

Every S5 IIX feature has a recorded test result. “Whole feature set” means working output and normal camera integration, not merely matching menus. Any feature requiring absent proprietary code is explicitly identified rather than mislabeled as a simple unlock.

### Goal 2 Definition of Done

A firmware-specific runtime loads AArch64 modules from SD, provides stable display/input/storage APIs, supports clean exit and stock recovery, and has at least one camera feature module and one standalone application working.

---

## 9. External Reference Status

Public Magic Lumix posts report SD-card auto-execution, Quake at 60 fps, and 6K XPAN 48 fps on the S9, with the S5 II on the roadmap. The implementation was still described as closed-source in the reviewed November 2026 posts. These reports support the feasibility of the architecture but are not a portable implementation or a substitute for S5 II FW 3.7 validation.

- [Magic Lumix discussion — EOSHD](https://www.eoshd.com/comments/topic/90652-magic-lumix-panasonic-s9-and-gx80-officially-hacked/)
- [S9 6K XPAN 48 fps update — EOSHD](https://www.eoshd.com/featured/mighty-panasonic-s9-gets-full-frame-48fps-in-xpan-6k-mode-with-magic-lumix-hack/)

The detailed evidence and live-address inventory remain in [`s5ii_firmware_research.md`](../../docs/s5ii_firmware_research.md).

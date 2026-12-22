# research/notes

Analysis notes on the S5 II firmware (FW 3.7), grouped by topic. Most were written
before Lightbulb OS existed, from RAM dumps and disassembly. Where a later note or
the OS itself settled a question, the status column says so.

The dumps and disassembly they quote are [not published](../../README.md#not-in-this-repo).

**Status:** *current* = still describes how Lightbulb OS works · *done* = question answered,
kept for the evidence · *superseded* = replaced by the note named · *open* = not solved yet.

## Recording

| Note | What it says | Status |
| :--- | :--- | :--- |
| [Recording checks](recording/s5ii_recording_2026-12-12.md) | Bayer geometry of the RAW taps, clip quality, menu resources and the retired LogC3 experiment | current |
| [3K 120p smearing](recording/s5ii_3k120_smearing.md) | Why the 3K 95.90-120p modes smeared (motion search window 32 lines too low) | fixed |
| [Full HD 96p sensor timing](recording/s5ii_fhd_96p_sensor_timing.md) | Missing sensor records for Full HD 95.90p, new 96/100p timing, slices over 3 pipes, camera tests | open: 95.90p recordings shut the camera off |
| [All-Intra test plan](recording/s5ii_allintra_test_plan.md) | Can the stock USB property path select S5 IIX-only modes? No: the 400 and 800 Mbps modes are refused with `0x201D` (invalid parameter), a model gate in the RTOS | done |

## Display

How the camera shows Lightbulb's picture. The offline notes narrowed the search; the live
capture solved the geometry; the plane 0x15 note is what Lightbulb OS uses today.

| Note | What it says | Status |
| :--- | :--- | :--- |
| [Stable display on plane 0x15](display/s5ii_plane15_stable_display.md) | Layer votes, the plane API and the buffer layout behind Lightbulb's own display plane | current |
| [Port-2 geometry](display/s5ii_port2_geometry.md) | Live capture: port 2 is a 1280×960 CLUT8 plane, stride 1280, rows stored bottom-up | done |
| [Port-2 CLUT and clear](display/s5ii_port2_clut_clear_analysis.md) | The `+0x20` window is the scaled output size; rows run bottom-up; where the `IM_DISP` palette and the 2 Hz `0xFA` clear live | done |
| [Port-2 plane analysis](display/s5ii_port2_plane_analysis.md) | LCD 960×640 and EVF 1280×960 panel sizes from EEPROM; first offline search for the plane setup | superseded by port-2 geometry |
| [Address translation](display/s5ii_display_translation.md) | The real `addrconv` layer is in the T-Kernel image (93-entry table); slot 11 buffer lattice | done |
| [Translation probes](display/s5ii_next_probes.md) | Up to five read-only probes that followed the address-translation note | done |
| [OSD overlay map](display/s5ii_osd_overlay_map.md) | `IM_RSZ_Osd_Ctrl` has no code references in the dumps; where the OSD buffers are | done |
| [OSD probes](display/s5ii_osd_next_probes.md) | Read-only probes that followed the OSD note | done |
| [DISP port 5 trace](display/s5ii_disp_port5_analysis.md) | One 1.5 s trace of the display ports while the menu opens | done |

## Input

| Note | What it says | Status |
| :--- | :--- | :--- |
| [AF-ON passthrough](input/s5ii_afon_passthrough.md) | AF-ON hold switches between Lightbulb and the camera; button banks, timing and LCD recovery | current |
| [Key dumps audit](input/s5ii_key_dumps_audit.md) | Which dumped tasks handle keys: the buttons and dials are handled in the 311-task application layer, not in the 128 low-level SDK tasks | done |

## Tasks and messages (IPC)

| Note | What it says | Status |
| :--- | :--- | :--- |
| [OSAL task map](ipc/s5ii_osal_and_addrconv_analysis.md) | Fixes two bugs in the first task-map script; the 12 senders `TSK4302` dispatches | done |
| [`0x11F2xx` dispatch](ipc/s5ii_11f2_dispatch_sequence.md) | Path of the `0x11F202..0x11F214` events from the queue poster to `TSK4302` and `evm_usbif` | done |
| [`0x11F2xx` payloads](ipc/s5ii_11f2_payloads.md) | Payload layouts of the 19 events | done |
| [`event_type` 1 vs 0](ipc/s5ii_11f2_event_type1.md) | The two receive handlers in `evm_usbif`, side by side | done |
| [`psm` mode table](ipc/psm_mode_send.md) | The Linux `psm` video-mode table and how a mode change is sent; `0x11F2xx` events are not on this path | done |
| [`nwa` ICC header](ipc/nwa_icc_header.md) | How the 512-byte `psm` message reaches Core 2: shared-memory block plus a 32-byte ICC `0x8001` descriptor | done |

## SD card file access (DFS)

| Note | What it says | Status |
| :--- | :--- | :--- |
| [DFS opcode table](storage/s5ii_dfs_opcode_table.md) | All 42 DFS wrapper functions (open, read, write, seek, close and more) and their reply handling | current |
| [DFS API map](storage/s5ii_dfs_api_map.md) | Request layout of the DFS calls used to read and write the SD card | current |

## Plans

Early plans. They show how the project got here; the research logs and
[`s5ii_os/`](../../s5ii_os/) describe what was built.

| Note | What it says | Status |
| :--- | :--- | :--- |
| [OS design](plans/s5ii_lantern_os_design.md) | The original design of Lightbulb OS (then called Lantern): kernel, apps, display, input, file access | done; the OS was built from it |
| [Research program](plans/s5ii_lantern_osplan.md) | Part II of the OS design: research tracks A to F and the order to tackle them | done |
| [Persistence design](plans/persistence_design_s5ii.md) | Risk review of a persistent boot path: a stage-1 bootstrap written as one 128 KiB block; NAND access and recovery are unproven | open |
| [Dual-track plan, rev 2](plans/s5ii_dual_track_plan_rev2.md) | Reviewed plan for S5 IIX feature parity and a homebrew runtime | done |
| [Dual-track plan](plans/s5ii_dual_track_plan.md) | First version of that plan | superseded by rev 2 |
| [Next-steps runbook](plans/s5ii_next_steps_runbook.md) | Early read-only runbook, written before the first safe RAM write | done |

# Stock-Mode Boot Surface — Bounded Read-Only Task

**Status:** opened 2026-11-28, not started  
**Scope:** host-side static analysis only. No camera access, no USB/PTP/rig
execution, no writes.

## Goal

Determine whether a **stock-mode code-execution or persistence path** exists that
could run a payload at stock boot, or preserve a Service Mode patch/hook into
stock mode, while staying volatile.

## Why this task exists

The S5 IIX reference read confirms that the PTP `0x06000013` descriptor is a
**model capability allowlist**. Acting on that gate requires changing the
model/allowlist in **stock mode**. The current entry is Service Mode `op 0x66`;
stock-mode DRAM is cleared when power is removed. A stock-mode execution or
persistence path is therefore the missing enabler.

This task is **not** a codec task and does not design a patch. It only maps the
boot surface and the persistence behavior.

## Questions

### Q1 — SD / boot autoload

Does any unaudited stock surface read and execute a file from SD at boot?

Build on [`S5II_BOOT_AND_SERVICE_STUDY.md`](../../../docs/S5II_BOOT_AND_SERVICE_STUDY.md)
§6. Remaining surfaces include:

- RTOS 308 OSAL task start functions: search for `DFS_Open`/`DFS_Read` call
  sites and fixed SD paths.
- Linux daemons not fully disassembled: `usbd`, `ua`, `nwa`, `nws`, `psm`,
  `cam.fcgi`.
- `finit`, `rcS`, `rc.local`, `S02-mount`, `mediastart`, `usbgadget`.
- On-camera service-menu/UI handlers that might load a file.
- Firmware-updater boot probe: does the body check the SD root for a `.UPD` at
  every power-on, or only when the user opens the update menu? A prompt is not
  body-code autoload, but it is an SD-triggered boot path.

### Q2 — Power-switch persistence

Does a normal power switch (not battery pull) preserve DRAM/RTOS state or hooks?

- If yes, can a Service Mode payload or hook survive into stock mode?
- If no, confirm that only a stock-mode execution entry can solve the problem.
- Check [`RECOVERY.md`](../status/RECOVERY.md), the warm-boot notes, and any existing
  power-cycle experiments.
- Propose a **read-only** test plan if the existing evidence is insufficient.
  Do not execute it.

## Constraints

- Host-side static analysis only.
- No camera, USB, PTP, `rig`, or `rigctl` execution.
- No device writes in this task.
- No `op 0x9C`, no high-ring `op 0x48`, no raw DISP MMIO.
- This task covers a **stock-feature** SD autoload that only reads a file.
- Mark every claim **proven**, **inferred**, or **unknown**, with file/address
  citations.

## Inputs

- [`S5II_BOOT_AND_SERVICE_STUDY.md`](../../../docs/S5II_BOOT_AND_SERVICE_STUDY.md)
- [`s5ii_firmware_research.md`](../../../docs/s5ii_firmware_research.md)
- `s5ii_core2_nwa_8k.dis`, `s5ii_core2_nwa_missing_12k.dis`,
  `s5ii_core2_icc8001_8k.dis`
- `s5ii_core0_ptp_64k.dis`, `s5ii_svc_handlers_8k.dis`
- `extracted/rfs1/`, `extracted/rfs2/` (init scripts, daemons)
- `s5ii_dfs_opcode_table.md`, `psm_mode_send.md`
- [`RECOVERY.md`](../status/RECOVERY.md)
- [`RTOS_CODEC_GATE_REPORT.md`](../codec/RTOS_CODEC_GATE_REPORT.md)
- [`evidence/codec_parity_gate_2026-11-28.md`](../../../research/evidence/codec_parity_gate_2026-11-28.md)

## Deliverable

`STOCK_BOOT_SURFACE_REPORT.md` containing:

- An updated surface matrix: audited / unaudited / candidate.
- SD-autoload candidates with evidence for and against.
- Power-switch persistence analysis: what is proven, inferred, and unknown.
- Whether a stock-mode payload or patch path is plausible.
- A read-only test plan for any candidate, separated into host-side and
  live-read-only steps.
- Explicit unknowns and confidence levels.

## Acceptance

- Every claim cites a file/address or is marked unknown.
- No camera access and no writes.
- Docs-only change; `make -C s5ii_os audit test hil` remains green.

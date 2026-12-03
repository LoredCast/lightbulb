# S5 II Dormant Table / Suspend-to-RAM — Bounded Read-Only Task

**Status:** opened 2026-11-28, not started  
**Scope:** host-side static analysis first. No camera, USB, PTP, rig/rigctl
execution, no writes. Any Class V experiment is plan-only.

## Goal

Determine whether the S5 II can expose IIX-only quality modes through a
**volatile RAM table/menu patch that survives a normal power switch**
(suspend-to-RAM), following the S5-unlocker method but using S5 II addresses and
`op 0x76`.

## Why

The S5-unlocker did not use a boot hook. On the S5 Mark I it:

- entered temporary Service Mode (`04DA:2370`);
- read/wrote RAM with `op 0x9B`/`op 0x9C`;
- patched the live movie-quality table and four menu structures;
- relied on **suspend-to-RAM** across a normal power switch;
- restored 100% stock on battery removal.

The S5 II has 86 IIX-only All-Intra/ProRes modes and a model-specific PTP
allowlist. If the S5 II’s live tables contain those IDs and DRAM survives a
normal power switch, a menu/quality patch may expose them without a boot hook.

## Questions

1. What are the S5 II equivalents of the S5-unlocker structures?
   - live movie-quality table (`0x08AA45E0` on S5)
   - NTSC validator whitelist (`0x86F15E30`)
   - master ROM-in-RAM template (`0x87089524` / `0x87089614..2C`)
   - active MOV source template (`0x08A68B6C`)
   - live UI menu buffer (`0x08A6836C`)
   - recording-limit getter (`0x868261B6`)
2. Are the 86 IIX mode IDs present in the S5 II **RTOS** tables? What structure,
   width, and location? Do not rely on the Linux `psm` table alone.
3. Does a normal S5 II **power switch** preserve DRAM/RTOS state, or clear it
   like battery removal? Cite evidence; if unknown, propose a benign read-only
   test plan.
4. Is the model allowlist separate from the menu/quality table? Would a
   menu/table patch bypass it, or does the RTOS revalidate against the model
   table?
5. What is the minimal safe Class V experiment: a harmless scratch-word
   persistence test, then one menu/quality slot patch, with anchors, read-back,
   auto-restore, and battery-pull recovery?

## Constraints

- Host-side static analysis first; no camera/USB/PTP/rig/rigctl.
- No writes in this task.
- No `op 0x9C`; S5 II uses `op 0x76`. No high-ring `op 0x48`.
- Do **not** apply S5 Mark I addresses to the S5 II.
- Do not duplicate the boot-surface SD-autoload audit; reference
  [`STOCK_BOOT_SURFACE_NEXT.md`](../boot/STOCK_BOOT_SURFACE_NEXT.md) and its report.
- Mark every claim **proven**, **inferred**, or **unknown**, with citations.

## Inputs

### S5-unlocker (method template)
- `s5-unlocker/README.md`
- `s5-unlocker/UNLOCKABLE_FEATURES.md`
- `s5-unlocker/mac-cli/s5_59k_branch.c`
- `s5-unlocker/docs/index.html`
- `s5-unlocker/android/src/com/s5mod/unlocker/MainActivity.java`

### S5 II
- `s5ii_firmware_research.md`
- `s5ii_os/RTOS_CODEC_GATE_REPORT.md`
- `research/evidence/codec_parity_gate_2026-11-28.md`
- `psm_mode_send.md`, `/tmp/psm.dis`, `psm_mode_table.tsv`
- `MC8223_allmenu.xml`, `MC8223X_allmenu.xml`
- existing live dumps: `s5ii_p1_*`, `s5ii_core2_*`, app-region notes
- `RECOVERY.md`, `S5II_BOOT_AND_SERVICE_STUDY.md`
- power-switch vs battery-pull notes

## Deliverable

`S5II_DORMANT_TABLE_REPORT.md` containing:

- S5-unlocker method summary and a side-by-side S5 II mapping table.
- Candidate S5 II addresses/structures for each S5-unlocker structure, with
  evidence and confidence.
- Whether the 86 IIX IDs are present in the S5 II RTOS tables.
- Power-switch persistence analysis and a test plan.
- Gate interaction: menu/table patch vs model allowlist.
- Minimal safe Class V experiment plan (no execution).
- Explicit unknowns.

## Acceptance

- Every claim cites a file/address or is marked unknown.
- No camera access and no writes.
- No S5 Mark I address is applied to the S5 II.
- Docs-only change; `make -C s5ii_os audit test hil` remains green.

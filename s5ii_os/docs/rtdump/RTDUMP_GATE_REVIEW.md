# RTOS Gate & PTP Review — Staged Path

**Date:** 2026-11-28  
**Status:** review complete; no live work performed  
**Scope:** host-side, read-only review of the 261 MB RTOS image and the
generated gate/PTP artifacts

## Inputs

- [`RTDUMP_GATE_REPORT.md`](RTDUMP_GATE_REPORT.md)
- [`RTDUMP_PTP_REPORT.md`](RTDUMP_PTP_REPORT.md)
- [`dumps/full_ram_dump_261MB_2026-11-28/master_459.csv`](../../../research/tables/rtdump/master_459.csv)
- [`dumps/full_ram_dump_261MB_2026-11-28/iix_mode_map.csv`](../../../research/tables/rtdump/iix_mode_map.csv)
- [`dumps/full_ram_dump_261MB_2026-11-28/gate_map.json`](../../../research/tables/rtdump/gate_map.json)
- [`dumps/full_ram_dump_261MB_2026-11-28/gate_map_ptp.json`](../../../research/tables/rtdump/gate_map_ptp.json)
- Tools: `rtdump_gate.py`, `rtdump_ptp.py`

## Verification

- `rtdump.bin` SHA-256 is unchanged:
  `b38ad07a5566b1ac523efb3ba98084da14d4e12da4cabe015d27d03acf1e44d2`.
- `rtdump_gate.py --dry-run` reports:
  `master=459`, `IIX-86=86/86`, `whitelisted=1/86`,
  `in_ui_templates=42/86`, `bitrate_rows_matched=85/86`,
  `rcp_matched=86/86`.
- `rtdump_ptp.py --dry-run` reports:
  setter chain `0x1_1D29_9F90 → 0x1_1D29_8600 → 0x1_1D29_9428`;
  format buffer has 3 entries and no `0x09`; predictions
  `0x0296=REJECT`, `0x00A2=REJECT`, `0x01E6=REJECT`.
- Independent CSV checks:
  - 86 rows, 44 All-I and 42 ProRes; all IDs unique.
  - 1 whitelisted (`0x0296` → internal `0x0116`, group `P002`).
  - 0 / 44 All-I modes have a MOV UI-template entry.
  - 42 / 42 ProRes modes have a UI-template entry.
  - 85 / 86 have exact bitrate-table rows; 1 has a firmware table typo.
- Raw-byte and disassembly checks:
  - `P002` at VA `0x1_1E75_7230` contains `0x0116` at u16 index 100 and
    `0x8116` at index 101; the `0xFFFF` sentinel is at index 106.
  - The PAL MOV template `0x1_0FA0_0808` and the entire 16-byte UI-template
    region contain no `0x0116`.
  - `P001` at VA `0x1_1E75_70E0` contains no `0x00A2`; no UI template contains
    `0x00A2`.
  - Live MOV buffer `0x1_0F9F_F098`: 76 entries, **30 `vis=4`**, 8 `vis=2`,
    38 `vis=1`; no `0x0116`, `0x00A2`, or `0x01E6`.
  - Live Recording File Format buffer `0x1_0F9F_EF48`: 3 entries
    `{0x0B, 0x05, 0x06}` plus `0xFFFF`; no `0x09`.
  - `0x1_1CCD_0040` loads byte `[entry+2]`, compares to `4`, and returns
    `1` only on equality. This confirms Gate 3 is a visibility check.
  - `0x1_1D29_9428` calls Gate 1, Gate 2, and Gate 3 in sequence; any failure
    jumps to `0x1_1D298718`, which returns `2`.
- `make -C s5ii_os audit test hil` passes 13/13 gates.

## What the analysis establishes

1. **The master table is complete and decodable.** All 459 records are
   extracted; the 86 S5 IIX-only modes map one-to-one to internal IDs.
2. **The gate is not an absent table.** 85 / 86 IIX-only modes are excluded
   from the active whitelist; one is accepted by the whitelist but omitted from
   every UI template.
3. **All-I is present in firmware but not exposed in MOV.** All 44 All-I modes
   are in the master table and have bitrate/RCP evidence, but 0 / 44 have a MOV
   UI template. Six MP4 `f1=5` 400 Mbps All-I rows are whitelisted and
   template-present; runtime visibility is unverified.
4. **ProRes is present in firmware but not active.** All 42 ProRes modes are in
   the master table, all 42 have compiled UI templates, 0 / 42 are whitelisted.
   The ProRes code path is present; SoC IP enablement remains unknown.
5. **The compiled model number is not the codec gate.** The gate is the
   whitelist, live UI menu, and container/format layer.
6. **The remote property setter has three sequential gates.** For Movie Rec
   Quality (`group=0x8`, `prop_id ∈ {1,2}`):
   - Gate 1: master-table existence (`0x1_1D06_2F90`).
   - Gate 2: container match + whitelist (`0x1_1D00_1B20` → `0x1_1D00_1820`).
   - Gate 3: live UI buffer entry with `vis == 4` (`0x1_1CCD_0040` on
     `0x1_0F9F_F098`).
7. **The live UI buffer is a write allowlist, not just a display list.** A mode
   absent from the live buffer, or present with `vis != 4`, is rejected even if
   it passes the master and whitelist gates. This is why `0x0116`, although
   whitelisted in `P002`, is not settable.
8. **The external QID translation is outside the RTOS image.** No
   `0x06000013` literal, `0x9409` immediate, or external-QID→internal-ID table
   exists in the 261 MB RTOS dump or the six Core 0 captures. The RTOS setter
   consumes internal IDs directly; the wire-format translation lives on the
   Core-0 Linux side and remains unknown.

## Predicted stock outcomes

| External QID | Internal ID | Gate 1 | Gate 2 | Gate 3 | Result |
|---|---|---|---|---|---|
| `0x0296` | `0x0116` | PASS | PASS (`P002`) | FAIL (not in PAL MOV/UI buffer) | **REJECT `2`** |
| `0x017A` | `0x00A2` | PASS | FAIL (not in `P001`) | FAIL (not in NTSC MOV/UI buffer) | **REJECT `2`** |
| `0x01E6` | `0x01E6` | PASS | FAIL (`f1=9` vs MOV; not in `P001`) | FAIL (under MOV; ProRes entry hidden) | **REJECT `2`** |

The RTOS return is `2`. The external wire error is expected to be
`0x201D InvalidParameter`, but the final mapping is on the Core-0 Linux side
and is `[INFERRED]`.

## Corrections and limits

- The earlier plan’s “stock `0x0296` probe” is **predicted to be rejected** by
  the RTOS Gate 3. It is not a viable stock-only selection path.
- Whitelist membership is **necessary but not sufficient**. The live UI menu
  entry with `vis == 4` is also required.
- `0x0116` is absent from every compiled 16-byte UI template, not just the PAL
  MOV template. No stock camera context exposes it.
- The captured live MOV buffer is NTSC, not PAL. The `0x0296` Gate 3 failure is
  therefore **`[INFERRED]`** from the PAL template plus the builder copy path,
  not a direct observation of a PAL live buffer. The Gate 3 code itself is
  `[PROVEN]`; confidence in the PAL rejection is high but should be labeled
  inferred.
- ProRes is blocked by three separate layers: `0x09` is absent from the
  Recording File Format buffer, the `+0x5AD2` runtime flag is clear, and no
  ProRes ID is whitelisted.
- The six stock `f1=5` 400 Mbps All-I rows are statically whitelisted and
  template-present, but stock S5 II menu documentation lists only 100/72 Mbps
  MP4 modes. If they are not visible, an additional selector exists above this
  layer.
- The RTOS-vs-Linux menu authority finding is strong static evidence, not a
  live runtime trace.
- The 85 / 86 bitrate match is not a backend failure. `0x01D6` has a firmware
  table typo (`7361` for `761`), and `0x01D4` sits between `1522M`/`1524M`.

## Table-capacity audit (new)

The whitelist and UI tables are packed arrays, not expandable lists:

- `P001` has 83 pairs; `0xFFFF` is at u16 index 166. Index 167 is zero, but
  index 168 is the start of another table (`0x1F9, 0x81F9, ...`). There is no
  free pair slot.
- The PAL MOV template `0x1_0FA0_0808` has 42 entries; its sentinel is at index
  42, immediately followed by another table (`0x1F8, 0x81F8, 0xFFFF, ...`).
- The NTSC MOV template `0x1_0FA0_0338` has 76 entries; its sentinel is at index
  76, followed by `0x139, 0x8139, ...`.
- The live MOV buffer `0x1_0F9F_F098` has 76 entries; its sentinel is at index
  76, followed by `0x8088, 0x138, ...`.

Therefore “add one UI entry” is not a safe append. The smallest live change is
a **16-byte substitution** of an existing hidden/alternate entry, or a
validator/code change. The whitelist has the same constraint: adding `0x00A2`
to `P001` means replacing an existing entry, not appending one.

This also means the earlier Stage 2a/2b wording was too optimistic. The
revised ladder below reflects substitution, not insertion.

## Staged experiment ladder (plan only)

Stage 2b was executed on 2026-11-28; it passed.
Stages 2a and 3 were not run. Each live stage needs its own auto-restore plan.

### Stage 0 — zero-write backend check

If the stock MP4 menu exposes a 400 Mbps All-I mode (master IDs `0x0031`,
`0x0035`, `0x0037`, `0x003D`, `0x0040`, `0x0043`), record a short clip and run
the host-side stream validator. This tests whether the S5 II H.264 backend
already produces 400 Mbps All-I in MP4, with no RAM or property writes.

- Pass: actual All-I frames, 400 Mbps, 10-bit 4:2:2, clean stop.
- If the menu does not expose the mode, record “not observable” and continue.

### Stage 1 — stock property probe: closed

The stock `0x0296` write is predicted to fail Gate 3. Running it is not needed
for acceptance. It could only confirm the external `0x201D` mapping; that is a
wire-level diagnostic, not a capability test.

### Stage 2a — substitute one PAL UI slot for `0x0116`

`0x0116` already passes Gate 1 and Gate 2 (`P002`). Replace one hidden/alternate
16-byte entry in the PAL MOV template `0x1_0FA0_0808` with `0x0116`, then test
PAL FHD 25p 200 Mbps All-I.

- This is a **16-byte substitution**, not an append.
- Candidate slot: the bit15 alternate at template index 1 (`0x8139`), which is
  hidden in the current NTSC menu. The base `0x139` entry remains.
- The builder should stamp `vis=4` because `0x0116` passes Gate 2; Gate 3 then
  finds it.
- Requires PAL system frequency. Switch to PAL first (stock), then enter
  Service Mode, patch, and return to stock; otherwise the frequency-change
  reboot may discard the patch.
- The key unknown is whether the program/template patch survives the return to
  stock. The code-survival test is a prerequisite if that is unproven.
- Auto-restore the exact 16 bytes; battery pull remains the fallback.

### Stage 2b — NTSC 400 Mbps All-I: PASSED 2026-11-28

Executed with three substitutions:

- `P001` pair 0: `0x01F8/0x81F8` → `0x00A2/0x80A2`.
- NTSC template index 1: `0x8138` → `0x00A2`.
- Live buffer index 1: `0x8138/vis=1` → `0x00A2/vis=4`.

Result: the mode appeared in the stock menu and produced a validated clip —
**4096×2160, H.264 High 4:2:2 Intra, 10-bit, 29.97p, 399.9 Mbps,
195/195 I-frames**, clean container. The three regions were restored; the
active quality word still held `0x00A2`, so a battery pull is the clean final
reset.

Evidence: [`STAGE2B_RESULT.md`](../stages/STAGE2B_RESULT.md),
`evidence/clips/PS528801.MOV`,
[`evidence/stage2b_clip_validation_2026-11-28.json`](../../../research/evidence/stage2b_clip_validation_2026-11-28.json).

This is **produced under a volatile gate patch**, not stock availability.

### Stage 3 — 600M and ProRes

**600M All-I:** `0x009E` (C4K 59.94p 600M) is the next SD-eligible candidate.
It needs the same three substitutions and a **V90** card. 800M is hard-gated to
USB-SSD via `0x1_1D06_4EE0` and `+0x6BF5 == 1`; it is not an SD test.

**ProRes:** the `+0x5AD2` flag is Proxy Video Recording, and live value `0` is
already the permitted state. `0x09` can replace the MP4-Lite format slot, and
one `P001 pair[10]` substitution can whitelist a ProRes ID. C4K/5.8K ProRes is
hard-gated to USB-SSD via `0x1_1D06_4EA0` (`f2 > 4`); only FHD ProRes `0x01EF`
(`f2=4`) is SD-eligible. `doBootActivate()` waits with `TMO_FEVR` at
`0x1_1F59_3AA4`, so a fused-off ProRes block could hang until battery pull.

**Stage 3a menu/commit test (2026-11-28): PASS.** With the format slot
`0B→09` and `P001 pair[10] → 0x01EF`, ProRes was selectable and the FHD ProRes
422 151 Mbps entry appeared. After confirming, `active_fmt = 0x09` and active
quality = `0x01EF`; Proxy was OFF. The gate regions were restored, but the
format selection was saved as a **persistent camera setting**: battery pull did
not clear it. A stock menu Reset restored MOV (`active_fmt=6`, quality
`0x0138`). Evidence: [`STAGE3A_RESULT.md`](../stages/STAGE3A_RESULT.md).

**Stage 3b FHD ProRes recording (2026-11-28): PASS.** The S5 II booted the
ProRes codec and produced a valid FHD ProRes 422 clip: 1920×1080, 29.97p,
10-bit 4:2:2, 150.9 Mbps, 480/480 I-frames, 16.0 s, clean container. The ProRes
IP block is present/enabled on this body for FHD; `doBootActivate()` did not
hang. C4K/5.8K remain USB-SSD-gated. The saved ProRes format again survived
battery pull; stock reset restored MOV. Evidence:
[`STAGE3B_RESULT.md`](../stages/STAGE3B_RESULT.md),
`evidence/clips/PS528802.MOV`.

**Stage 3c FHD ProRes 422 HQ (2026-11-28): PASS.** The S5 II produced a valid
FHD ProRes 422 HQ clip: 1920×1080, 29.97p, 10-bit 4:2:2, 226.4 Mbps,
210/210 I-frames, 7.0 s, clean container. `0x0167` was already in
`prores_ntsc[28]`; only format slot + `P001 pair[10]` were patched. Evidence:
[`STAGE3C_RESULT.md`](../stages/STAGE3C_RESULT.md),
`evidence/clips/PS528803.MOV`.

## Next offline steps

1. Map the USB host control/message path (`evm_UsbHost_ctrl.c`,
   `evm_usb_msg_handler.c`, `evm_usbif.c`) and the `+0x6BF5` host/power flag.
   The three `0x1_1CF8_*` addresses are battery code, not the SSD stack. See
   [`USBSSD_MAP_REPORT.md`](../codec/USBSSD_MAP_REPORT.md).
2. Characterize longer-duration/thermal FHD ProRes and the 600M V90 path.
3. If a Core-0 Linux image becomes available, map the external QID translation
   and the exact wire error.

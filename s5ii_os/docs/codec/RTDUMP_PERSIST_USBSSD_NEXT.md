# Persistence & USB-SSD Next-Gate Map

**Status:** ready for handoff  
**Scope:** host-side, read-only static analysis of the existing 261 MB RTOS
image. No camera, USB, PTP, rig/rigctl execution, device writes, or patch
execution.

## Context

Two live results changed the picture:

1. **400 Mbps All-I works** under the three-region volatile patch
   (`PS528801.MOV`, 195/195 I-frames).
2. **FHD ProRes 422 works** under the two-region volatile patch
   (`PS528802.MOV`, 480/480 I-frames, ProRes Standard 422, 10-bit 4:2:2).

But selecting ProRes saved `fmt=9` as a **persistent camera setting**. A battery
pull did not clear it; the stock menu Reset did. This is a new safety/recovery
issue, not a gate-table issue.

The remaining higher-end targets share one blocker:

- **800 Mbps All-I:** `0x1_1D06_4EE0` → `+0x6BF5 == 1` (USB-SSD active).
- **C4K / 5.8K ProRes:** `0x1_1D06_4EA0` (`f2 > 4`) → same USB-SSD gate.

## Live observation (user-reported, 2026-11-28)

The SSD was connected directly to the camera’s USB-C port. The stock S5 II menu
showed **no USB-SSD selection option**. This is a camera-side, stock-menu
negative: the S5 II does not expose USB-SSD recording in stock firmware.

It does **not** prove the hardware/backend is absent. The firmware contains the
`+0x6BF5` gate and USB host-mode stack; the IIX feature may be a software/menu
gate. The S5 IIX may also auto-detect an SSD rather than expose an explicit
selector.

The task must distinguish:

- a menu/model gate over a present backend, versus
- an absent USB host/PHY or media backend on this body,
- versus a camera-side SSD that is present but not enumerated/formatted.

Do not treat the missing menu item as a final negative.

## Inputs

- `dumps/full_ram_dump_261MB_2026-11-28/rtdump.bin`
- [`STAGE2B_RESULT.md`](../stages/STAGE2B_RESULT.md)
- [`STAGE3A_RESULT.md`](../stages/STAGE3A_RESULT.md)
- [`STAGE3B_RESULT.md`](../stages/STAGE3B_RESULT.md)
- [`RTDUMP_NEXT_GATE_REPORT.md`](../rtdump/RTDUMP_NEXT_GATE_REPORT.md)
- `next_gate_candidates.csv`, `next_gate_map.json`
- `gate_map.json`, `gate_map_ptp.json`
- Existing tools: `rtdump_index.py`, `rtdump_tables.py`, `rtdump_xrefs.py`,
  `rtdump_gate.py`, `rtdump_ptp.py`, `rtdump_next_gates.py`

## Work package A — persistent format/quality setting

Goal: explain the battery-pull survival and define a safe per-test restore.

1. Locate where `fmt=9` and quality `0x01EF` are saved across a cold boot.
   Candidates: NVRAM shadow, menu-save structures, `eep_fix`-adjacent fields,
   or a boot-time settings restore path.
2. Map the boot path that reloads the saved format into
   `0x1_1609_1ADA` and the quality slots.
3. Determine whether selecting MOV in the stock menu is sufficient to rewrite
   the saved field, or whether only the stock Reset path clears it.
4. Map the format/quality save triggers and the exact fields written.
5. Define a **post-test reset requirement** for future volatile gate tests:
   - return format/quality to a stock value before power-off, or
   - use the stock Reset path, or
   - identify a bounded volatile/stock-safe restore.
6. Record exact VAs/file offsets and mark every claim proven/inferred/unknown.

## Work package B — USB-SSD activation and higher-end gates

Goal: determine whether a USB-C SSD can unlock 800 Mbps and C4K/5.8K ProRes,
and what firmware state is required.

1. **Correction:** the three addresses previously called the “USB-SSD stack”
   (`0x1_1CF8_2970`, `0x1_1CF8_1D90`, `0x1_1CE7_4770`) are **battery code**
   (`evm_battery.c`, `bat_main.c`). Do not treat them as USB storage.
   Map the actual USB host control/message path instead:
   - `evm_UsbHost_ctrl.c` string at `0x1_1E74_7A40`
   - `evm_usb_msg_handler.c` string at `0x1_1E75_9680`
   - `evm_usbif.c` string at `0x1_1E75_9730`
   - `ucUSBHost` / `M_SET_USB_HOST` at `0x1_1DEF_A2A8`
   - `ucUSBPowerAssist` / `M_SET_USB_POWERASSIST` at `0x1_1DEF_A238`
   - flag writers `0x1_1D01_C020` and `0x1_1D01_3E84`
   - `+0x6BF5` writers/readers
2. Determine whether stock S5 II exposes USB-SSD recording, or whether the
   path is dormant/model-gated.
3. Map the five callers that require `+0x6BF5 == 1` for 800 Mbps and
   C4K/5.8K ProRes.
4. Determine whether activating USB-SSD bypasses the `f2 > 4` / `>799` gates
   or only satisfies the media check.
5. Rank the next live targets:
   - 800 Mbps All-I `0x009A`
   - C4K ProRes `0x01E6`
   - 5.8K ProRes `0x01D0` / `0x01CC`
   with exact required state, risks, and pass/fail criteria.
6. State whether a USB-SSD test is possible without a V90 SD card.

## Deliverables

- `s5ii_os/RTDUMP_PERSIST_USBSSD_REPORT.md`
- `dumps/full_ram_dump_261MB_2026-11-28/gate_map_persist_usbssd.json`
- Optional `persist_fields.csv`

## Acceptance

- The saved ProRes format/quality field or boot-restore path is identified, or
  explicitly marked unknown with the exact search surface.
- A safe post-test reset procedure is defined.
- USB-SSD activation and the `+0x6BF5` gate are mapped.
- 800M and C4K/5.8K ProRes have a go/no-go verdict with exact required state.
- No camera/USB/PTP/rig execution; no device writes; no patch execution.
- Every claim marked proven / inferred / unknown.
- Existing `make -C s5ii_os audit test hil` remains green.

## Constraints

- Host-side static analysis only; do not modify `rtdump.bin`.
- Use chunked/mmap reads; do not reload the 261 MB image repeatedly.
- Address/byte tables are planning evidence, not an install recipe.
- Avoid “unlock/enable/bypass” framing; use “characterize/map/validate.”
- Keep the report strictly technical.

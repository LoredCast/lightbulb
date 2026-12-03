# Power-Switch DRAM Retention — Live Read-Only Evidence

**Date:** 2026-11-28  
**Body:** Panasonic DC-S5M2 (`MC8223`, FW 3.7)  
**Mode:** Temporary Service Mode (`04DA:2370`)  
**Scope:** read-only `op 0x75` reads of two known volatile pages; physical power
cycling only. No camera writes, no flash/EEPROM/calibration/boot-chain access.

## Method

Read two pages before and after each power state:

| Page | VA | Size |
|---|---|---:|
| Lightbulb status page | `0x1_C8C0_F000` | 96 B |
| Lightbulb log ring | `0x1_C8C0_0000` | 256 B |

Sequence:

1. **Baseline:** Service Mode, read both pages.
2. **Normal power switch:** power OFF normally, wait ~5 s, power ON with
   `PLAYBACK + AF ON` to re-enter Service Mode, re-read both pages.
3. **Battery pull:** open battery door / remove battery, wait ≥5 s, re-enter
   Service Mode, re-read both pages.

No writes were issued. The `0x1_C8C0_F000` page is the existing recovery/status
page; the `0x1_C8C0_0000` page is the existing log ring. Both are read with
`op 0x75`, which is the permitted high-ring read path.

## Results

| State | Status SHA-256 | Log SHA-256 | `cmp` vs baseline |
|---|---|---|---|
| Baseline | `544695cbedbe375b1154841220d25f2bcb6dbad3a2aea826ebc09bf4a2018707` | `a37157bcbd755aacb3e5a1286cd058a32799560218edfdf035dee1a981c945a5` | — |
| Normal power switch | `544695cbedbe375b1154841220d25f2bcb6dbad3a2aea826ebc09bf4a2018707` | `a37157bcbd755aacb3e5a1286cd058a32799560218edfdf035dee1a981c945a5` | **0 / 0 bytes differ** |
| Battery pull | `ce65609cc564ce3d8cb72d46bc44cd5495afbad7bc61b5edfa0799baa5063191` | `3d6876a0146de8576eb2395a858de1213d1b92c65b779df3a331cfd5a4584546` | 92 / 96 and 256 / 256 bytes differ; all `0xFF` |

Baseline decoded status:

- magic `0x4C424F02` (`CLEAN_EXIT`)
- heartbeat `13994`
- uptime `145983 ms`
- jobs `2` (active `0`)
- datasets `2`
- doom runs `2`
- log length `3855 B`

After the normal power switch, every status and log byte was identical. After
the battery pull, both pages read all `0xFF`; the decoded status fields were
`0xFFFFFFFF`.

## Conclusion

**A normal S5 II power switch preserves DRAM; a battery pull clears it.**

This is the suspend-to-RAM behavior the S5-unlocker relies on. It proves the
first condition for a volatile table/menu patch surviving a normal power switch.

## What this does not prove

- It does **not** prove that a Service Mode-installed hook or code patch survives
  into stock mode.
- The high-ring status/log page is not the RTOS `program`/`postboot` code region;
  the stock boot may reload code even when DRAM is retained.
- It does not prove that the S5 II RTOS contains the S5 IIX-only quality IDs or
  encoder path.
- It does not justify a write experiment by itself.

The remaining condition is code-region survival/reload behavior, which requires
a separate, volatile-hook experiment if pursued.

## Artifacts

Directory: [`power_switch_retention_2026-11-28/`](power_switch_retention_2026-11-28/)

- `baseline_status.bin`, `baseline_log.bin`
- `after_switch_status.bin`, `after_switch_log.bin`
- `after_battery_status.bin`, `after_battery_log.bin`
- `summary.json`

## Safety

No camera writes. The only physical actions were normal power cycling and a
battery pull. The camera is left in Service Mode after the test; return to stock
with a normal power cycle or battery pull as desired.

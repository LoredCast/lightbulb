# Stage 3a — ProRes Format/Quality Menu Test: Result

**Date:** 2026-11-28  
**Run ID:** `stage3a-prores-menu-2026-11-28`  
**Status:** **PASS — ProRes selectable, committed `fmt=9` and quality `0x01EF` observed; no recording performed**  
**Scope:** two volatile substitutions, no ProRes codec boot, no recording.

## Result

After the two substitutions, the camera menu showed **ProRes** as a selectable
Recording File Format, and the Rec Quality list showed the **FHD ProRes 422
151 Mbps** entry (`0x01EF`, 1920×1080 29.97p).

The user selected and confirmed ProRes + the FHD quality entry. Readback then
showed:

- `active_fmt` (`0x1_1609_1ADA`) = **`0x09` (ProRes)**
- active quality (`0x1_1609_258E` and `0x1_1609_2594`) = **`0x01EF`**
- Proxy (`0x1_1609_26B2`) low byte = **`0` (OFF)**

No recording was started. The ProRes codec was not booted.

## Volatile patch

| Target | Stock | Patch |
|---|---|---|
| Recording File Format buffer slot 0 `0x1_0F9F_EF48` | `0b 00 04 00 …` (MP4 Lite) | `09 00 04 00 …` (ProRes) |
| `P001 pair[10]` `0x1_1E75_7108` | `38 00 38 80` (`0x0038/0x8038`) | `ef 01 ef 81` (`0x01EF/0x81EF`) |

Preflight: model `0x0157`, NTSC (`sys_freq=0`), MOV (`fmt=6`), Proxy OFF
(`+0x5AD2=0`), format sentinels intact, ProRes template `0x1_0FA0_16C8`
contained `0x01EF`, all three stock anchors intact.

Apply log:
[`research/evidence/stage3a_prores_menu_2026-11-28.json`](../../../research/evidence/stage3a_prores_menu_2026-11-28.json)

## What is proven

- **The ProRes format slot substitution is accepted by the menu** `[PROVEN]`:
  replacing `0x0B` with `0x09` made ProRes selectable.
- **The ProRes whitelist substitution works** `[PROVEN]` for `0x01EF`: adding
  it to `P001` made the FHD ProRes quality entry available.
- **The committed format switch works** `[PROVEN]`: confirming ProRes set
  `active_fmt = 9`.
- **The quality fallback settles** `[PROVEN]`: active quality became `0x01EF`.
- **The existing ProRes UI template is used** `[PROVEN]`: `0x01EF` is already
  in `prores_ntsc` at `0x1_0FA0_16C8`.
- **No ProRes codec boot occurred** `[PROVEN]`: no recording was attempted.

## What is not proven

- **ProRes recording** `[UNKNOWN]`: not attempted.
- **ProRes silicon** `[UNKNOWN]`: the codec block was not booted.
- **Sustained/media behavior** `[UNKNOWN]`: no clip was produced.

## Restoration

Both gate regions were restored and verified:

| Region | Final readback |
|---|---|
| Format buffer slot 0 | `0b 00 04 00 …` |
| `P001 pair[10]` | `38 00 38 80` |

Final anchors:

- handler `0x1_1FCF_02D0` = `0xAA0003E4`
- TSK4302 site A `0x1_1D0A_BA10` = `0x97FFFCAC`
- TSK4302 site B `0x1_1D0A_BB80` = `0x97F09EBC`

The camera remained in the active ProRes state (`active_fmt=9`,
quality=`0x01EF`) after the gate regions were restored. A **battery pull did
not clear it**: the camera booted back into ProRes even though the format
buffer and `P001` were stock. This was a **persistent camera setting**, not the
volatile gate patch.

The stock menu **Reset / Reset All Settings** restored a clean state:

- `active_fmt` = `6` (MOV)
- active quality = `0x0138`
- format buffer = `0b 00 04 00 …` / `05` / `06`
- `P001 pair[10]` = `38 00 38 80`
- all three anchors intact

**Lesson:** a volatile gate patch can expose a mode that the camera then saves
as a persistent format/quality setting. Before a battery pull, return the
format/quality to a stock value, or be prepared to use the stock reset menu.

## Follow-up

**Stage 3b recording occurred after this test and passed.** The S5 II booted
the ProRes codec and produced a valid FHD ProRes 422 clip. See
[`STAGE3B_RESULT.md`](STAGE3B_RESULT.md). The menu/format/quality gate and the
FHD ProRes encoder are now both proven; C4K/5.8K ProRes remains USB-SSD-gated.

# W3 Settings Field — G0/G1 Read-Only Assessment

**Status:** G1 blocked for a custom persistent write; stock-menu rehearsal is
the safe next step  
**No writes performed**

## Candidate fields

| Candidate | Location | Behavior impact | Reversible? | Verdict |
|---|---|---|---|---|
| `eep_ow` destination/region | `0x1_0F82_5C26/5C28` (`0x0131 → 0x06`) | Region/menu/feature behavior | Only with full `eep_ow` backup + write mechanism | Candidate, but behavior-affecting |
| `menu_save` user settings | partition address not yet mapped | Normal camera settings | Stock menu can restore | Best rehearsal candidate |
| `history` / `lens_hist` | partition addresses not mapped | Last-used state | Stock menu can restore | Secondary |
| `eep_fix` defaults/model config | `0x1_0F87_0000` | Model/feature defaults; not a user setting | Full `eep_fix` backup required | Higher risk; not first |
| `eep_adj` / `eep_act` / `eep_exp` | calibration/active | Calibration | Needs a full backup | Not a candidate here |

## Write-mechanism assessment

Current proven primitives:

- `op 0x76` — DRAM writes only.
- `op 0x9C` — not used.
- `.UPD` firmware update — signed/encrypted; no unsigned path.
- No stock-mode code execution; cannot run a Linux flash/EEPROM driver from the
  host.
- Service Mode gives read-only RAM/telemetry access; it does not expose a
  flash/EEPROM write path.

**Conclusion:** there is no proven custom persistent write mechanism for W3.
Field identification is possible, but no custom write has been tried.

## What is still safe and useful

A **stock-menu settings rehearsal**:

1. Pick a benign, user-visible setting (e.g., beep volume or a display option).
2. Dump the relevant settings partition read-only before/after.
3. Change it through the stock camera menu (no custom write).
4. Battery pull; verify persistence.
5. Restore it through the stock menu; verify restoration.

This proves field identification, persistence observation, and the restore
path without introducing a custom write mechanism.

## What W3 would require

1. A proven flash/EEPROM write primitive, or a stock-mode execution path that
   can invoke the existing Linux flash driver.
2. A full golden dump of the target partition and a tested restore.
3. A single reversible field with no calibration impact.
4. A rehearsal on a disposable/redundant medium.

The write mechanism is the same enabler as W4 boot-hook/stock-mode execution.
W3 custom work is therefore not independent of W4.

## Recommendation

Do the **stock-menu rehearsal** first. As of now, all
project changes are volatile and no persistent write mechanism is proven.

# S5 II Code-Survival Test — Plan Only

**Status:** plan only, not executed  
**Date:** 2026-11-28  
**Scope:** determine whether a volatile Service Mode code patch survives a
normal power switch into stock mode and is reached there. This is **not** a
feature-enablement or model/allowlist experiment.

## 1. Question

After a normal power switch from Service Mode into stock mode:

1. Does the patched RTOS code page still contain the patch?
2. Is the patched code path reached in stock mode?

Both must be true for a Service Mode-installed volatile hook to be useful in
stock mode.

## 2. Proven preconditions

- A normal power switch preserves DRAM; battery pull clears it.
  Evidence: [`evidence/power_switch_retention_2026-11-28.md`](../../../research/evidence/power_switch_retention_2026-11-28.md).
- The op-0x66 cave and TSK4302 input hook are proven in Service Mode:
  - handler `0x1_1FCF_02D0`, stock word `0xAA0003E4`
  - site A `0x1_1D0A_BA10`, stock word `0x97FFFCAC`
  - site B `0x1_1D0A_BB80`, stock word `0x97F09EBC`
- The stock boot is documented as reloading `program`/`postboot` from flash;
  whether the retention/quickboot path skips that reload is unknown.
- The `0x1_C8C0_F100` page is a volatile scratch page readable via `op 0x75`
  and writable via `op 0x76`; it is not a menu or quality table.

## 3. Non-goals

- Volatile as of now.
- No model-number change.
- No quality/menu table change.
- No feature enablement.
- No persistent SD/USB payload.
- No `op 0x9C`, no high-ring `op 0x48`, no raw DISP MMIO.

## 4. Test design

Use a benign marker payload that writes a unique 64-bit value to
`0x1_C8C0_F100` when the patched path is reached. No camera behavior is
changed; the payload only stores a marker and returns.

### Stage 0 — Read-only audit

- Read and record:
  - handler `0x1_1FCF_02D0` (expect `0xAA0003E4`)
  - site A `0x1_1D0A_BA10` (expect `0x97FFFCAC`)
  - site B `0x1_1D0A_BB80` (expect `0x97F09EBC`)
  - marker page `0x1_C8C0_F100` (require idle `0x0000`/`0xFFFF`)
- Confirm the camera is in Service Mode (`04DA:2370`) and the USB link is
  stable.
- If any anchor or the marker page is not in the expected state, **stop**.

### Stage 1 — Service Mode self-test

- Install the existing op-0x66 cave/loader and a benign TSK4302 marker payload.
- Press the mapped button in Service Mode.
- Read `0x1_C8C0_F100`; require the unique marker.
- Restore the stock handler/trampoline/hook words; read back and verify.
- Battery pull or clean teardown; confirm stock.

This proves the marker payload and read/write path work before the stock-mode
test.

### Stage 2 — Stock-mode survival test

- Install the same cave/loader and marker payload; verify the hook words.
- **Normal power switch OFF/ON into stock mode** (no battery pull).
- Press the mapped button in stock mode; wait a few seconds.
- **Normal power switch OFF/ON into Service Mode** (`PLAYBACK + AF ON`).
- Read:
  - hook site A/B words
  - marker page `0x1_C8C0_F100`
  - handler `0x1_1FCF_02D0`
- Record all values before any restore.

### Stage 3 — Battery-pull control

- Battery pull ≥5 s.
- Re-enter Service Mode.
- Read the same addresses.
- Expect stock hook words and cleared marker.

## 5. Interpretation

| Hook site after stock→Service | Marker after stock→Service | Interpretation |
|---|---|---|
| patched | marker present | Code patch survived and was reached in stock mode. |
| patched | marker absent | Code patch survived but was not reached; choose a different stock-mode path. |
| stock | marker absent | Stock boot reloaded/overwrote the patched code; this route is closed for that region. |
| stock | marker present | Stale marker or test-sequencing error; invalidate the run and repeat with a fresh marker. |

The battery-pull control must show stock hook words and a cleared marker;
otherwise the marker page is not a valid volatile indicator.

## 6. Safety envelope

- Volatile `op 0x76` writes only; exact addresses and payload listed.
- Verify all three stock anchors before any write.
- Keep an in-memory restore image of every modified word; auto-restore on any
  mismatch, timeout, or abort.
- Battery pull is the final recovery.
- Stop immediately on USB wedge, display/OSD corruption, unexpected reboot,
  thermal warning, or anchor mismatch.
- No quality/menu/model changes; the marker payload is behavior-neutral.

## 7. Steps

1. **Read-only audit:** normal read-only access.
2. **Class V install/self-test:** exact payload and
   addresses listed.
3. **Stock-mode switch/button press:** a separate step.
4. **Any change to the plan:** new step.

## 8. Open questions before execution

- Which stock-mode button path is safest and most deterministic for TSK4302?
- Is `0x1_C8C0_F100` guaranteed idle in stock mode?
- Does the stock boot reload `program`/`postboot` before or after the TSK4302
  path could run?
- Is a second normal switch into Service Mode sufficient to observe the
  marker, or does it overwrite the evidence?
- What is the exact marker payload size and cave/stack budget?

## 9. Acceptance for this plan

This document is complete when it defines the read-only audit, the Service Mode
self-test, the stock-mode survival test, the battery-pull control, the
interpretation table, and the stop conditions. Execution is a separate
run.

# Lumix Lightbulb OS v0.4 — Recovery, Restoration Conditions & Write Classes

## 1. Write-Class Ladder

All Lightbulb OS v0.4 operations on **DC-S5M2 (`MC8223-FW3.7`)** use the 5-rung write-class ladder in `tools/instruments/write_ladder.py` and `tools/rigd.py`:

| Rung | Class | Scope | Tool flag |
|---|---|---|---|
| **1** | `read-only` | Host offline analysis, stock PTP/cam.cgi probes, `op 0x75` high-ring reads, 3× `op 0x48` anchor reads | Default |
| **2** | `volatile-scratch-auto-restore` | Stage-1 cave (`0x1_1FCF_0000..0x1_1FCF_02CF`; handler at `0x1FCF_02D0` is separate), `RIG!` CMD page (`0x1_F100_F100..0x1_F100_FFFF`; `0x1_C8C0_F100` up to nightly 1.9.0.25), idle video ring DRAM (`0x1_C27E_0000..0x1_CDBE_0000`) | Default (`--execute`) |
| **3** | `media-writes` | Disposable SD / USB-SSD artifacts (`\DATA\PWCHnn.TXT`, `\DATA\RUNnn\*`) | Documented separately as persistent media |
| **4** | `live-structure-volatile-writes` | Single volatile patch with stock-word check & automatic restore (`patch.run-volatile`) | `--approve-volatile` + `approval="explicit-volatile-ok"` |
| **5** | `sensor-control-writes` | Reserved for future live volatile sensor-register experiments with watchdog restore | Not implemented in v0.4 |

**“Volatile” means battery-pull-cleared, not normal-switch-cleared.** A normal power switch can preserve DRAM; H2/H3 patches may survive into stock mode until a battery pull. Do not treat a normal switch as a restore.

**As of now, everything Lightbulb changes in the camera is volatile.** See [VOLATILITY.md](VOLATILITY.md).

**Technical notes:**
- USB `op 0x9C` is a 32-bit legacy command and isn't used; `op 0x76` is.
- S5 Mark I / G97 addresses (`0x4000_0000`, etc.) don't apply to this camera.
- `0x1_1FCF_0400+` (including `0x1_1FCF_2230`) holds the live service handlers, so writes there can crash the USB link.
- High-ring reads (`>= 0x1_C000_0000`) use `op 0x75` instead of `op 0x48`.
- MMIO and raw `DISP` access go through the kernel, not modules or raw tasks.

---

## 2. Verified Restoration Conditions (Replaces Blanket "Battery Pull = 100% Stock")

Restoration is **only** reported as `verified_restoration.verified == true` when **every enumerated condition below is explicitly checked and confirmed**:

1. **Stock `op 0x66` handler word restored:** `*(u32 *)0x1_1FCF_02D0 == 0xAA0003E4`.
2. **Stage-1 trampoline slot zeroed:** `0x1_1FCF_0270..0x1_1FCF_027F == 0`.
3. **Stock `TSK4302` input hook sites restored:**
   - Site A: `*(u32 *)0x1_1D0A_BA10 == 0x97FFFCAC`
   - Site B: `*(u32 *)0x1_1D0A_BB80 == 0x97F09EBC`
4. **Display Pipe-0 GR1 HUD restored:** `status.gr1_hidden == 0`.
5. **Display Pipe-1 Port-2 overlay cleared transparent (`0xFA`)** and display game-owner lock released.
6. **Audio broker stopped & volume restored:** `status.audio_active == 0`, AVIO callback deregistered, speaker volume restored to original level.
7. **Status page exit magic written:** `status.magic == 0x4C424F02` (`CLEAN_EXIT`) and no `DEGRADED` runtime flag left active.

### Persistent Media vs Volatile Camera RAM Distinction
- **Camera volatile DRAM:** A **normal power switch preserves DRAM** (suspend-to-RAM); **battery removal for ≥5 s clears it**. Live evidence: [`evidence/power_switch_retention_2026-11-28.md`](../../../research/evidence/power_switch_retention_2026-11-28.md). A normal power switch is therefore **not** a stock-restore action.
- **SD card / USB-SSD media (`\DATA\PWCHnn.TXT`, `\DATA\RUNnn\*`):** **Persistent by design** (`verified_restoration.sd_artifacts_persistent = true`). Removing the battery does **not** erase exported SD artifacts; always use a dedicated disposable SD card / USB-SSD for experiments.

---

## 3. Software Recovery (`rigctl recover`)

If a live run times out (`result_vocab="indeterminate"`), stalls, or drops USB:

```bash
python3 s5ii_os/tools/rigctl.py recover --execute --json
```

Ordered sequence executed by `rigd`:
1. Preserves emergency status (`0x1_F100_F000`, 120 B) and incremental log (`0x1_F100_0000`) via `op 0x75` **before** resetting USB.
2. Resets the `04DA:2370` USB device and waits for Service Mode re-enumeration.
3. Writes stock `0xAA0003E4` to `0x1_1FCF_02D0` and clears the 16-byte trampoline at `0x1_1FCF_0270`.
4. Re-reads all 3 anchors and the post-reset status page, reporting `link_recovery`, `run_outcome`, and `verified_restoration` as separate JSON objects.

---

## 4. Cold Power-Cycle & Boot-Lab Recovery Protocol (`PWRCNT`)

When software recovery cannot reach Service Mode or a module left the runtime `DEGRADED`:
1. Switch camera power **OFF**.
2. Disconnect the battery / dummy battery for at least **5 seconds** to drain standby rails (`PWRCNT` cold latch reset).
3. Reinsert battery and power **ON** normally; verify normal stock FW 3.7 boot and lens/EVF responsiveness.
4. Confirm Service Mode re-entry if continuing research: hold **`PLAYBACK` + `AF-ON`** while switching power ON (`lsusb -d 04da:2370`), then run `rigctl up --execute --json` to re-verify all 3 stock anchors.
5. Inspect the disposable SD card separately if an export failed mid-write (`export_state="export-failed"` or `"captured-not-exported"`).

---

## 5. Read-Only Backup Checklist

Useful backups to keep:
1. Archive official Panasonic `S5M2__37.bin` + SHA-256.
2. Archive offline read-only Service Mode dumps of `eep_fix`, `ModelNumber`, and `MC8223_allmenu.xml`.
3. Verify cold recovery on a disposable SD card before testing.

---

## 6. Negative-Results Log Template

Record every rejected/failed/indeterminate experiment rather than discarding it:

```markdown
### Negative Result: <short title>
- **Run ID / Mode Tag:** `RUNnnn` (`service` | `stock`)
- **Write Class:** `1..4`
- **Target / Hypothesis:** <mode ID / VA / register>
- **Declared vs Accepted vs Produced:**
  - Declared: <XML / TSV / symbol>
  - Accepted: <PTP return code / RTOS rc / register check>
  - Produced: <NONE / PARTIAL / error>
- **Result Vocab:** `UNAVAILABLE` | `sensor-reject` | `pipeline-error` | `indeterminate` | `unsupported-transition`
- **Verified Restoration:** `verified=true` (anchors `0xaa0003e4` / `0x97fffcac` / `0x97f09ebc`)
- **Takeaway:** <why this path is closed or what precondition is missing>
```

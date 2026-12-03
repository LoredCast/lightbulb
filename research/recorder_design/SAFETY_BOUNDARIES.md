# SAFETY_BOUNDARIES — scope of the recorder work

**Starting point:** T1 volatile Service Mode payload only.

---

## Included

- Host-side code, mocks, tests, codecs, container work.
- Read-only PWCH/PRCH/P2M snapshot via the existing service path.
- Passive one-frame copy at PWF.
- Same-value register write/readback.
- `PWSAA[0]` write/read/restore on a **confirmed idle** channel, with `PWCHTRG=0`.
- One-frame takeover only after the passive copy and register tests pass.
- Volatile op-0x66 payloads; battery pull recovery.
- Disposable SD card, imaged before use.

## Not part of the recorder work so far

- Anything persistent: as of now, all changes are volatile.
- Sensor register write or sensor mode change.
- Repointing the stock DMA for sustained capture.
- Running the tap while the stock recorder is active.

## Stop conditions

- `PWEF/PWXF` set, or no PWF within timeout.
- Stock preview/recorder stops or shows corruption.
- Buffer-full or repeated write latency >100 ms.
- Card removal.
- Thermal warning.
- Unexpected reset or USB wedge.
- Any register value outside the snapshot.

## Recovery

| Failure | Recovery |
|---|---|
| RAM patch hang | battery pull |
| Bad register state | restore snapshot; battery pull if needed |
| Partial S5RAW file | `s5raw_container.py --recover` |
| `eep_ow` quality saved | stock Reset / Reset All Settings |
| NAND/boot failure | hardware programmer only; no software recipe |

## Data handling

- Image the SD card before each run.
- Keep the original card image and the generated clip hashes.
- Do not mix stock clips and test clips without labeling.
- Record the exact build/payload hash used for each camera run.

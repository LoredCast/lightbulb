# Stage B3b — minimal cumulative PWCH sampler, stock recording run

**Date:** 2026-11-29  
**Camera:** Panasonic DC-S5M2, `04DA:2370`, Temporary Service Mode  
**Host:** Linux, pyusb, `s5ii_usb_check.py` / `s5ii_poke76.py`  
**Run type:** volatile code cave + volatile TSK4302 hook; no hardware-register writes  
**Result:** the hook survived a stock recording and a still; **no PWCH channel met the active test at any of the 232 sampled instants** (45 immediately after recording, 232 after the still). This is still a 1-in-64 sample and does **not** rule out short PWCH bursts.

---

## 1. What changed from B3a

B3a read `PWINTFLG` for every channel and wedged the service endpoint after recording. B3b removes all of those reads and tests one variable at a time:

| Item | B3a | B3b |
| :--- | :--- | :--- |
| PWCH `TRG` / `PWLSIZE` | yes | yes |
| `PWINTFLG` / `PWBANKMONI` | every channel | **not read** |
| `PWSAA0` | when active | **not read** |
| P2M `VW/HW` | every sample | **not read** |
| `CNTVCT_EL0` | not read (B3a); read in B3 | **not read** |
| Rate | every 64th TSK4302 call | every 64th TSK4302 call |
| Cumulative fields | yes | yes |
| Seqlock | yes | yes |
| Snapshot | 60 B at `0x4_1FCF0264` | 60 B at `0x4_1FCF0264` |
| Hook address | `0x1_1FCF0134` | `0x1_1FCF0138` |

The hook's last instruction is at `0x1_1FCF0220` (it ends at `0x1_1FCF0224`), so it no longer overlaps the snapshot at `0x1FCF0264`. An earlier B3b build used hook `0x1FCF0180`; its 60-byte snapshot initialization overwrote the hook's final `br x16`, and the camera reset when the hook was first called. That build is **not** evidence and is not included.

## 2. Exact install

```bash
cd .
python3 camera_probe_stage_a/stage_b3b_probe.py --execute --timeout 5000
```

Preconditions checked by the installer:

- op-0x66 handler = `0xAA0003E4`
- TSK4302 site = `0x97FFFCAC`
- trampoline = zero
- first 64 bytes of the code cave = zero

Install output:

```text
payload sha256 daed821d2229c6f1853572e82fd8dc0823412bd520e246719990f5f0c396204c
trigger cls=0x01 ok=True 0100ff050000...
marker = 0xC0DE5A5A
handler = 0xAA0003E4 (stock)
site = 0x94B11228 (hook)
tramp0 = 0x58000050
tramp1 = 0xD61F0200
snapshot.samples = 0
snapshot.last_ch = 0xFF
RESULT: PASS
```

The full log is `evidence/stage_b3b_install.log`.

## 3. Operator action

The operator recorded a short stock clip, pressed **DISP once** during recording, and stopped. The clip was not independently read from the SD card; capture success is operator-reported. No camera power cycle was performed before the readback.

## 4. Readback

```bash
python3 camera_probe_stage_a/stage_b3b_probe.py --check --timeout 5000
```

### First readback (immediately after the recording)

```text
counter         = 2893
marker          = 0xC0DE5A5A
handler         = 0xAA0003E4
site            = 0x94B11228
trampoline      = 0x58000050 / 0xD61F0200
seq             = 90
samples         = 45
active_mask     = 0
active_hits     = 0
last_ch         = 0xFF
last_trg        = 0
last_lsize      = 0
max_lsize       = 0
first_ch        = 0xFF
first_lsize     = 0
live idle PWCH  = all ch TRG=2, PWLSIZE=0
VERDICT: NO_ACTIVE
HOOK: INSTALLED
```

### Second readback (about one minute later, camera idle)

```text
counter         = 5124
samples         = 80
active_mask     = 0
active_hits     = 0
max_lsize       = 0
VERDICT: NO_ACTIVE
HOOK: INSTALLED
```

The second readback proves that TSK4302 calls, and therefore samples, continue while the camera is idle in live view. `samples` is **not** a recording-only counter, so the first readback's 45 samples include an unknown amount of post-recording idle sampling.

### Third readback (after one still)

The operator then took one still without reinstalling the hook. Readback:

```text
counter         = 14876
samples         = 232
active_mask     = 0
active_hits     = 0
last_ch         = 0xFF
last_trg        = 0
last_lsize      = 0
max_lsize       = 0
first_ch        = 0xFF
first_lsize     = 0
live idle PWCH  = all ch TRG=2, PWLSIZE=0
VERDICT: NO_ACTIVE
HOOK: INSTALLED
```

The delta from the second readback is 152 samples. That delta spans the still plus an unknown amount of idle time before and after it. No active channel appeared. The still's RAW+JPEG setting and SD write were not independently verified.

Logs: `evidence/stage_b3b_check_record.log`, `evidence/stage_b3b_check_record_2.log`, `evidence/stage_b3b_check_still.log`.

## 5. What this establishes

Established:

- B3b installs and survives a stock recording without wedging the service endpoint.
- The hook ran at least 2893 TSK4302 calls before the first readback.
- All PWCH0..7 `TRG=2` / `PWLSIZE=0` at every one of the 45 sampled instants immediately after the recording.
- No active channel was recorded in the later 152-sample still/idle interval either; `max_lsize` stayed zero.
- The cumulative readback after the still was `samples=232`, `active_mask=0`, `active_hits=0`.
- The runtime path read only `TRG`/`PWLSIZE`; it did not touch `PWINTFLG`, `PWBANKMONI`, `PWSAA0`, P2M, or `CNTVCT`.

Not established:

- That the 45 samples fall inside the recording interval. Idle sampling is included.
- That the 152-sample still/idle delta is still-only. Idle sampling is included.
- That a short PWCH burst did not occur between the 1-in-64 samples.
- PWF / `PWINTFLG` behavior. B3b intentionally does not read it.
- That the clip was actually written to SD. No independent file check was performed.
- Any conclusion about the passive RAW tap.

## 6. Interpretation

This is the first clean read-only camera result after B3a: the minimal `TRG`/`PWLSIZE` hook survives recording and a still. The result is **NO_ACTIVE at 45 recording samples and 232 total samples**, not “PWCH is inactive.” The remaining gaps are exactly Astra's objections: rate, recording-gated sampling, and independent PWF monitoring.

## 7. Next run (B3c)

After a true battery pull:

1. Boot `PLAYBACK + AF ON` and verify the TSK4302 site is stock.
2. Install B3c at **1-in-8** (same minimal `TRG`/`PWLSIZE` reads, cumulative fields, seqlock).
3. Take an immediate baseline readback (`samples0`) before the operator starts recording.
4. Record a short clip, press DISP once, stop.
5. Read back immediately and report `samples1 - samples0`, `active_mask`, `active_hits`, `max_lsize`, and first/last active channel.
6. Only after that, add independent `PWINTFLG` monitoring.

Do not write sensor, P2M, or PWCH registers.

## 8. Files

```
stage_b3b/
  stage_b3b_probe.S        source
  stage_b3b_probe.bin      payload
  stage_b3b_probe.py       installer/checker
  stage_b3b_backup.json    pre-install metadata
disasm/
  stage_b3b_probe.disasm.txt
evidence/
  stage_b3b_install.log
  stage_b3b_check_record.log
  stage_b3b_check_record_2.log
  stage_b3b_check_still.log
  pwch0_231926.txt         earlier raw idle dump
  p2m_231926.txt
  prch0_231926.txt
reference/
  CAMERA_PROBE_2026-11-28.md
  README_RESPONSE_TO_ASTRA.md
  README_B3A_FAILURE.md
  stage_b2_*.log
s5ii_usb_check.py
s5ii_poke76.py
MANIFEST.json
SHA256SUMS
```

## 9. Hashes

```text
20329c05de70897b0dd223d9e6e464cafae45d2ef005e039bbbf45b48881b635  stage_b3b_probe.S
daed821d2229c6f1853572e82fd8dc0823412bd520e246719990f5f0c396204c  stage_b3b_probe.bin
e8d380a1d164f4b76d5b76d283a5387db6b32aab864424bc188a3bc6b96587dc  stage_b3b_probe.py
```

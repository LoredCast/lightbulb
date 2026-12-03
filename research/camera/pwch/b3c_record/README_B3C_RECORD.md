# Stage B3c — 1-in-8 cumulative PWCH sampler, stock recording run

**Date:** 2026-11-29  
**Camera:** Panasonic DC-S5M2, `04DA:2370`, Temporary Service Mode  
**Run type:** volatile code cave + volatile TSK4302 hook; no hardware-register writes  
**Result:** after a live-view baseline of `active_hits=4216`, a stock recording added **828 samples and 0 new active hits**. This is a substantially stronger result than B3b's 1-in-64 run, but it is still not capture-gated and still does not test PWF.

---

## 1. What B3c changes

B3c is B3b with the decimation changed from one sample every 64 TSK4302 calls to one every 8 calls:

```text
B3b: and w10, w10, #0x3F
B3c: and w10, w10, #0x07
```

Everything else is deliberately identical:

- reads only PWCH0..7 `TRG` (`+0x00`) and `PWLSIZE` (`+0x80`);
- no `PWINTFLG`, `PWBANKMONI`, `PWSAA0`, P2M, or `CNTVCT`;
- cumulative `active_mask`, `active_hits`, `max_lsize`;
- first/last active channel and size;
- 60-byte seqlock snapshot at `0x4_1FCF0264`;
- hook at `0x1_1FCF0138`, ending at `0x1_1FCF0224`, safely before the snapshot;
- snapshot is **not** initialized while the hook is live.

## 2. Exact install

```bash
cd .
python3 camera_probe_stage_a/stage_b3c_probe.py --execute --timeout 5000
```

Preconditions checked:

- op-0x66 handler = `0xAA0003E4`
- TSK4302 site = `0x97FFFCAC`
- trampoline = zero
- first 64 bytes of the code cave = zero

Install output:

```text
payload sha256 5aad317e07c0382bddf1e40ad910b15d02c44b9573f8aa1ca3d889c5458faf5c
trigger cls=0x01 ok=True 0100ff050000...
marker = 0xC0DE5A5A
handler = 0xAA0003E4
site = 0x94B11228
tramp0 = 0x58000050
tramp1 = 0xD61F0200
RESULT: PASS
```

Full log: `evidence/stage_b3c_install.log`.

## 3. Playback sentinel and contaminated baseline

The camera was booted with `PLAYBACK + AF ON` for service mode and was still on the playback screen when B3c was installed. In that state all eight PWCH channels read:

```text
TRG      = 2
PWLSIZE  = 0xFFFFFFF8  (-8)
```

The active test (`TRG != 2 || PWLSIZE != 0`) therefore marked every channel active on every sample during playback. The install readback was:

```text
samples      = 24
active_mask  = 255
active_hits  = 192
first_ch     = 0
first_lsize  = 0xFFFFFFF8
last_lsize   = 0xFFFFFFF8
max_lsize    = 0xFFFFFFF8
```

After the operator switched the camera to the shooting/live-view screen, live PWCH returned to:

```text
TRG      = 2
PWLSIZE  = 0
```

The hook was not reinstalled. The cumulative `active_mask`/`max_lsize` fields remained contaminated by the playback sentinel, so this run uses the **delta in `active_hits`** as the clean metric.

Live-view baseline (13:17:30 local):

```text
counter      = 4929
samples      = 690
active_hits  = 4216
active_mask  = 255
max_lsize    = 0xFFFFFFF8
```

Baseline log: `evidence/stage_b3c_live_baseline_contaminated.log`.

## 4. Operator action

With the camera on the live-view screen, the operator recorded a short stock clip, pressed **DISP once** during recording, and stopped. The clip duration and SD write were not independently measured.

## 5. Readback and delta

```bash
python3 camera_probe_stage_a/stage_b3c_probe.py --check --timeout 5000
python3 analyze_b3c.py \
  /tmp/stage_b3c_live_baseline_contaminated.log \
  /tmp/stage_b3c_check_record.log
```

Delta from live-view baseline to post-recording readback:

```text
field              baseline        after        delta
counter                4929        11976         7047
samples                 690         1518          828
active_hits            4216         4216            0
active_mask             255          255            0
max_lsize        4294967288   4294967288            0
last_ch                   7            7            0
last_lsize       4294967288   4294967288            0
VERDICT: NO_NEW_ACTIVE
```

Second readback about one minute later, while idle in live view:

```text
field              baseline        after        delta
counter               11976        13655         1679
samples                1518         1729          211
active_hits            4216         4216            0
active_mask             255          255            0
max_lsize        4294967288   4294967288            0
last_ch                   7            7            0
last_lsize       4294967288   4294967288            0
VERDICT: NO_NEW_ACTIVE
```

The first delta spans **83 seconds** of wall time and **828 samples** (about 10 samples/second). That interval contains the recording plus an unknown amount of idle time before and after it. The second delta adds 211 idle samples and still shows 0 new active hits.

Logs:

- `evidence/stage_b3c_check_record.log`
- `evidence/stage_b3c_check_record_2.log`
- `evidence/b3c_delta_baseline_to_record.txt`
- `evidence/b3c_delta_record_to_idle.txt`

The checker's own `VERDICT: ACTIVE` line is not meaningful for this run because it looks at the contaminated cumulative `active_mask`/`max_lsize`. The delta analysis is the authoritative interpretation.

## 6. What this establishes

Established:

- B3c at 1-in-8 installs and survives a stock recording without wedging the service endpoint.
- Live-view baseline: 690 samples, 4216 active hits inherited from playback.
- After the recording: 1518 samples, **4216 active hits** — exactly zero new hits.
- One minute later: 1729 samples, still **4216 active hits**.
- No PWCH channel met `TRG != 2 || PWLSIZE != 0` in 828 post-baseline samples.
- Live PWCH in shooting/live view is `TRG=2`, `PWLSIZE=0`.

Not established:

- That all 828 samples fall inside the recording interval. The interval contains unknown idle time.
- That a PWCH burst shorter than the ~100 ms sample spacing did not occur.
- PWF / `PWINTFLG` behavior. B3c deliberately does not read it.
- That the clip was written to SD. No independent file check was performed.
- Any conclusion about the passive RAW tap.

## 7. Interpretation

The 1-in-8 run is the strongest PWCH activity test so far: 828 post-baseline samples, zero new active hits, and the hook survived recording. The cumulative fields are contaminated only by the known playback sentinel, not by the recording run.

This still does **not** prove “PWCH is inactive.” It proves “no active PWCH channel was observed at 1-in-8 sampling during the recording-plus-idle interval.” The next step is either:

1. a 1-in-1 run with a clean live-view install and a recording-start marker; or
2. a capture-gated sampler that only counts during the actual recording state; or
3. a parallel read-only probe of PRCH/SRO if PWCH remains silent.

Do not write sensor, P2M, or PWCH registers.

## 8. Files

```
stage_b3c/
  stage_b3c_probe.S
  stage_b3c_probe.bin
  stage_b3c_probe.py
  stage_b3c_backup.json
disasm/
  stage_b3c_probe.disasm.txt
evidence/
  stage_b3c_install.log
  stage_b3c_live_baseline_contaminated.log
  stage_b3c_check_record.log
  stage_b3c_check_record_2.log
  b3c_delta_baseline_to_record.txt
  b3c_delta_record_to_idle.txt
analyze_b3c.py
reference/
  README_B3B_RECORD.md
  README_B3A_FAILURE.md
  CAMERA_PROBE_2026-11-28.md
  README_RESPONSE_TO_ASTRA.md
s5ii_usb_check.py
s5ii_poke76.py
MANIFEST.json
SHA256SUMS
```

## 9. Hashes

```text
77ba2b48e6fd0ca1393998bf789072b921b64781aa8d922c20e119607a2512b7  stage_b3c_probe.S
5aad317e07c0382bddf1e40ad910b15d02c44b9573f8aa1ca3d889c5458faf5c  stage_b3c_probe.bin
50d660a708b83ff0ba266b72960b30161910047fddaa7549a24785965e38db65  stage_b3c_probe.py
```

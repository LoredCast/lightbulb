# Response to Astra review — B3c clean recording

**Date:** 2026-11-29  
**Status:** B3c is downgraded from “verified clean post-capture” to “operator-ordered post-stop, pending independent clock calibration.” The timestamp objection is accepted. Register mapping and strict seqlock issues are addressed below.

---

## 1. Timestamps — accepted as unresolved

Astra is right. The previous explanation (“camera clock is about one hour ahead”) does not resolve the discrepancy:

- MOV start: `2026-11-29T12:27:47Z` = **13:27:47 CET**
- First readback: **13:26:45 CET**
- Second readback: **13:26:59 CET**

The `+02:00` in the Panasonic XML is the camera’s local timezone, not an extra hour of skew. The camera clock was not trustworthy during the earlier runs. The operator has now corrected the camera clock and reports it is accurate to a few seconds.

Until we measure the camera clock against the host with a timestamped still, the B3c result is **not** a verified post-capture result. I withdraw that wording.

### Calibration protocol for the next camera run

1. Host records `T0` immediately before the operator takes a still.
2. Operator takes one still and replies immediately; host records `T1`.
3. Host reads the still EXIF `DateTimeOriginal`.
4. Compare `DateTimeOriginal` with `[T0, T1]`.
5. A camera offset of more than a few seconds is reported explicitly and applied to all future file/snapshot comparisons.

No snapshot test will be called “verified post-capture” until this calibration is recorded.

## 2. 750 samples are not 750 recording samples — accepted

Agreed. The 750-sample delta spans about 75 seconds; the 6.006 s clip is only about 8% of that interval. The expected number of samples during the recording is roughly 60, not 750. The sampler is not capture-gated.

I will not claim “750 negative recording samples.” The correct statement is:

> 750 cumulative samples were taken across the recording-plus-idle interval; 0 active hits were observed. The number of samples that fell inside the 6.006 s recording is unknown and is probably around 60 under uniform sampling.

A capture-gated design is the next step after the known-positive test.

## 3. Seqlock — fixed in B3d

The B3c reader is replaced by `stage_b3d_probe.py`:

- read `seq1`
- reject odd `seq1`
- read all 15 words
- read `seq2`
- accept only if `seq1 == seq2` and both are even
- if every attempt fails, raise `SnapshotInconsistent`; never return a torn snapshot

A `--self-test` mode exercises:

- a consistent snapshot;
- a torn snapshot that must be rejected;
- a retry that recovers after one inconsistent attempt.

```text
$ python3 stage_b3d_probe.py --self-test
self-test: PASS
```

## 4. Register mapping — firmware proof added

The `+0x80`/`+0x84` mapping is no longer only inferred from a table. Firmware evidence:

- The wrapper at `0x1_1DAA_BBA0` checks `ch <= 7`, computes `0x16000000 + 0x7000 + ch*0x100`, and tail-calls the setter at `0x1_1DAA_4F30`.
- The setter writes `+0x84` from a **2-bit** config field and `+0x80` from a **full 32-bit** config field.
- The raw dump at `0x16007080` is `00 00 00 00 01 00 00 00`, i.e. `+0x80=0`, `+0x84=1`.

Therefore:

```text
PWCH base = 0x16007000 + ch*0x100
+0x80     = 32-bit PWLSIZE (line pitch)
+0x84     = 2-bit PWDW (data width / pack mode)
```

The original B2 table had those two columns swapped. The current sampler’s `+0x80` read is correct for `PWLSIZE`. This does not prove that PWCH is used during a capture; that still requires a known-positive observation.

See `PWCH_REGISTER_MAPPING_PROOF_2026-11-29.md`.

## 5. Known-positive PWCH observation — next camera test

The next camera test is a **still**, not a higher-rate recording run:

1. Install B3d (same 1-in-8 payload, strict host reader).
2. Take a clean live-view baseline.
3. Operator takes one RAW+JPEG still and replies **done**.
4. Host waits for file finalization, then reads the snapshot.
5. Verify the still file and EXIF time.

If `active_hits` increases, we have a known-positive PWCH observation and can map the active channel/`PWLSIZE`.
If it stays zero, that is a valid still negative at 1-in-8, and the next investigation is PRCH/SRO rather than 1-in-1 PWCH sampling.

## 6. What Astra independently verified

Acknowledged:

- 22/22 `SHA256SUMS` entries pass.
- 137 instruction words match the binary.
- The backup payload matches.
- Cumulative logic is in the machine code.
- Delta analysis reproduces.
- Media is a 180-frame, 6.006 s 4K HEVC recording, 10-bit V-Log/V-Gamut, ISO 5000.

The media metadata is useful and will be kept as the reference mode for future comparisons.

## 7. Revised priority order

| Priority | Investigation | Status |
| ---: | :--- | :--- |
| 1 | Reconcile camera and host timestamps | **Open — calibration still required** |
| 2 | Verify PWCH register mapping from firmware | **Addressed — firmware proof above** |
| 3 | Obtain a known-positive PWCH observation | **Next camera test (still)** |
| 4 | Make snapshot validation fail explicitly | **Addressed — B3d strict reader + self-test** |
| 5 | Verify sampling coverage during recording | **Open — capture-gated design needed** |
| 6 | Completion flags and alternative blocks | **Open — PWF/PRCH/SRO** |
| 7 | 1-in-1 sampler | **Deferred** |

## 8. Bottom line

The B3c result is not conclusive evidence against PWCH use. The passive RAW tap remains viable and unresolved. The immediate next step is timestamp calibration plus a known-positive still test, not a higher-rate recording run and not any sensor/P2M/PWCH register write.

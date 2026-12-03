# Response to Astra's PWCH probe review

**Package:** `camera_probe_review_r2_2026-11-29.zip`  
**Scope:** static/analysis response; no camera was connected during this repack. No new camera experiment was run.

---

## Verdict

Astra is right that the definitive “PWCH inactive during stock recording/still” conclusion was not supported. The corrected conclusion is:

> Volatile on-camera instrumentation executed and observed a change in P2M0 geometry after a still-capture attempt. No PWCH channel satisfied the implemented activity criterion at the sampled instants. Register-mapping uncertainties, sparse sampling, non-atomic readback, and unverified capture states prevent a definitive conclusion about PWCH usage in stock recording or still capture. The passive RAW-tap hypothesis remains unresolved.

The `+0x80` discrepancy was a **documentation error**, not a sampler offset error. The raw log has `+0x80=0` (`PWLSIZE`) and `+0x84=1` (`PWDW`); the earlier document table had them swapped.

---

## Point-by-point

### 1. PWCH offset — resolved as documentation error

Raw `pwch0_231926.txt`:

```text
+0x80: 00 00 00 00   (PWLSIZE = 0)
+0x84: 01 00 00 00   (PWDW = 1)
```

The B2 assembly reads `+0x80` as `LSIZE`; that is consistent with the raw log. The table in the first handoff was wrong. The corrected table is in `CAMERA_PROBE_2026-11-28.md` in this package.

### 2. Sampling too infrequent — accepted

B2 samples every 64th TSK4302 call; 35/38 samples over a capture is not a time base and can miss a short PWCH burst. B3 must sample every call or every 8 calls and store `CNTVCT`/a known interval.

### 3. Activity mask not cumulative — accepted

B2 resets `active_mask` and `max_lsize` each sample. They are latest-scan values, not historical maxima. `last_ch=255` is cumulative at sampled instants (it starts 0xFF and is only changed on an active classification), so it is the only field that supports “no sampled instant was active.” B3 must keep cumulative `active_seen`, `max_lsize`, and `pwf_seen`.

### 4. Sample count mismatch — accepted

The script reads the call counter and snapshot separately; the hook can advance between reads. The 38 vs 33 discrepancy is expected. B3 must use a seqlock or duplicate-snapshot equality check.

### 5. PWF not independent — accepted

B2 reads `PWINTFLG`/`PWBANKMONI` only inside the active branch. “No PWF” is unsupported. B3 must read flags for all channels regardless of TRG/LSIZE.

### 6. Success condition — fixed in this package

The old script’s `last_trg != 2` condition was true at initialization (`last_trg=0`). The corrected `--check` uses `last_ch != 0xFF` (cumulative activity) and returns 0 only when a channel was actually classified active. The B2 binary was already executed; this is a script/analysis fix, not a new camera result.

### 7. Capture state unverified — accepted

No independent proof that REC produced a clip or that the still was RAW+JPEG. B3 must inspect the SD file and still quality.

### 8. Slot 26 `LSIZE=2008` — preserved as a lead

The ring header later corrupted, so the record is not proof. It is retained in the first ring dump and noted as a lead, not dismissed.

### 9. What Astra verified

Astra’s independent checks of the BL/branch arithmetic and all 32 manifest hashes are accepted. The Stage B2 hook/snapshot/trampoline layout has no obvious overlap.

---

## B3 protocol

1. Confirm `PWLSIZE=+0x80`, `PWDW=+0x84`, and `TRG=2` = stop against
   `s5ii_impro_p2m_pwch_reg_2k.dis` and record instruction addresses.
2. Sample every call or every 8 calls; store a stable timestamp/interval.
3. Always read `PWINTFLG` and `PWBANKMONI` for all eight channels; keep
   cumulative `active_seen`, `pwf_seen`, `max_lsize`, first active details.
4. Make the snapshot seqlock-protected or duplicate and compare; read the call
   counter in the same snapshot.
5. Verify the camera wrote a clip/still; test RAW+JPEG still and HDMI RAW
   output; record file name, size, and still quality.
6. Only then consider a PWF IRQ hook or explicit PWCH enable/route. No sensor
   or P2M/PWCH register writes yet.

## Files

This package contains the corrected `CAMERA_PROBE` document, the Stage A/B/B2
source and evidence, the corrected B2 check script, Astra’s feedback response,
and the raw ring/log data. The original r1 package remains available.

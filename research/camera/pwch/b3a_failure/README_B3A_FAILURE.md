# B3a PWCH sampler — failure report

**Date:** 2026-11-29  
**Camera:** DC-S5M2 `04DA:2370` service mode  
**Status:** experiment failed; no snapshot read; camera endpoint wedged. No result about PWCH should be inferred.

---

## What happened

### B3 (first attempt)

- Hook installed; site `0x94B11228`; marker `0xC0DE5A5A`.
- After trigger, the op-0x66 handler read `0x1800000C` instead of stock `0xAA0003E4`.
- Camera disconnected/re-enumerated.
- No snapshot was read.

### B3a (safer retry)

Changes from B2/B3:

- sample every 64th TSK4302 call (same as B2);
- remove the `CNTVCT_EL0` read;
- read `PWINTFLG` for **every** channel (independent PWF monitoring);
- cumulative `active_seen` / `pwf_seen` / `max_lsize`;
- seqlock snapshot.

Install output:

```text
marker = 0xC0DE5A5A
handler = 0xAA0003E4 (stock)
site = 0x94B11228
snapshot samples = 0
last_ch = 0xFF
```

This install looked clean. The hook was alive at idle.

The user then recorded a short stock clip with one DISP press. The subsequent
`--check` failed with a USB bulk-write timeout. The camera remained enumerated
as `04DA:2370`, but the service endpoint did not recover after waiting, and a
USB configuration reset did not restore it. No snapshot could be read.

A battery pull is required. The snapshot was in DRAM and is lost on that reset.

---

## What is and is not established

Established:

- B3a installer restored the op-0x66 handler and installed the TSK4302 hook.
- B3a hook ran at idle (snapshot initialized, `last_ch=0xFF`).
- The camera service endpoint wedged during/after recording.
- B2 (previous, simpler hook) also showed endpoint timeouts after recording,
  but recovered after a USB configuration reset; B3a did not.

Not established:

- Whether PWCH was active during B3a recording.
- Whether B3a hook ran during recording.
- Whether the crash was caused by the hook, the `PWINTFLG` reads, high-rate
  MMIO, a code bug, or the service endpoint itself.
- Any new conclusion about the passive RAW tap.

---

## Likely causes to check

1. **`PWINTFLG` read side effect.** B3a reads `PWINTFLG` for all channels every
   sample; B2 only read it when a channel passed the active test. If the flag
   is clear-on-read or otherwise not safe to read while the stock recorder is
   active, this could disrupt the pipeline.
2. **Register-read timing.** B3a reads `PWCH0..7` every 64th TSK4302 call
   (same as B2) but adds flag reads for all channels. B2 did not crash the
   camera; B3a did.
3. **B3 first attempt** sampled every 8 calls and read `CNTVCT_EL0`; the
   handler ended up corrupted and the camera reset. Either the higher rate or
   the counter read is a suspect.
4. **Code/register clobber.** Review the B3a hook for caller-saved register
   assumptions. It uses x9–x17 and leaves x0–x8 untouched.
5. **Service endpoint independent failure.** B2 also timed out after recording;
   the endpoint may be fragile regardless of the hook.

---

## Next safe test

Before another camera hook:

1. Verify `PWINTFLG` (+0x20) semantics in
   `s5ii_impro_p2m_pwch_reg_2k.dis` and the PWCH IRQ handler: read-only or
   clear-on-read? Is it safe while active?
2. Build B3b with **TRG/PWLSIZE reads only** (no flags, no CNTVCT, every 64
   calls). Confirm the camera survives a short recording and the snapshot is
   readable.
3. Then add one new element at a time: cumulative fields, then PWF reads, then
   higher rate.
4. Confirm the camera actually wrote a clip; record file name/size.
5. Battery-pull after every volatile run.

Do not modify sensor/P2M/PWCH registers.

---

## Files

- `stage_b3_probe.S/.bin/.py` — first high-rate attempt (crashed install)
- `stage_b3a_probe.S/.bin/.py` — safe-rate attempt (endpoint wedged after recording)
- `disasm/` — disassembly of both hooks
- `evidence/stage_b3_install.log` — handler `0x1800000C`, camera reset
- `evidence/stage_b3a_install.log` — clean install
- `evidence/stage_b3a_check_record.log` — post-recording USB timeout
- `reference/` — corrected r2 camera probe documents and B2 evidence

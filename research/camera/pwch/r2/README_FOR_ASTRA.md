# Camera PWCH probe — R2 review package

**Read first:** `README_RESPONSE_TO_ASTRA.md`

This package corrects the over-strong conclusion in the first handoff and
responds point-by-point to Astra's review.

Short version:

- The `+0x80`/`+0x84` discrepancy was a documentation table error. Raw:
  `+0x80=0` (`PWLSIZE`), `+0x84=1` (`PWDW`).
- The sampler offset was correct.
- Stage B2 sampled too sparsely, was non-atomic, and did not independently
  monitor PWF.
- `last_ch=255` is cumulative at sampled instants, but that is weaker than
  “no PWCH activity during the whole capture.”
- The still changed P2M0 geometry to `2012 x 3072`.
- The passive RAW-tap hypothesis remains unresolved.
- The fixed B2 `--check` now uses `last_ch != 0xFF`, not the buggy
  `last_trg != 2`.

No new camera experiment was run for this package; the camera was disconnected
during repackaging. The original r1 package and evidence are still included.

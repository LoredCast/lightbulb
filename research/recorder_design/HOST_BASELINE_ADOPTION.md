# Host baseline adoption — Neon recorder

**Status:** adopted as the host-side recorder baseline, 2026-11-28.  
**Not adopted for camera execution.** No camera adapter, PWCH lease, or real Bayer
frame exists yet.

---

## Why this baseline

`neon_host` is the strongest available host implementation:

- bounded C producer/consumer recorder;
- verified S5RAW container and recovery;
- short-write and stall behavior that is byte-identical to the normal file;
- independent lossless codec with exact round-trip;
- deterministic DNG export with TIFF pixel readback;
- explicit separation of host status from live status.

It remains research code. It has not been run as a camera payload.

---

## Changes in this adoption pass

| Change | Reason |
|---|---|
| `recorder.c` rejects non-12-bit packing, `f.bytes < payload`, and `f.stride < width*3/2` | prevent encoder overread or misinterpretation from a malformed source |
| host scenarios 5/6/7 exercise short extent, short stride, and wrong packing | prove the recorder fails closed before the encoder |
| `requirements.txt` + `NEON_REQUIRE_DNG` | make dependency handling explicit; DNG can no longer fail silently |
| `MANIFEST.json` + `SHA256SUMS` | cover source/tests, not only generated outputs |
| UI control block zero-initializes the full status | no uninitialized status fields on first snapshot |

The frame checks are recorder-level, not merely encoder-level. The test encoder
also validates, but a third-party encoder cannot be trusted to do so.

---

## Re-run results

Command:

```bash
PYTHONPATH=/tmp/pydeps NEON_REQUIRE_DNG=1 ./run_tests.sh /tmp/neon-adopt
```

| Check | Result |
|---|---|
| 1080p 24 frames | 74,818,304 B, `ba248514…ddfc` |
| 2K 24 frames | 79,733,504 B, `1e1b45b5…7235` |
| 1080p 144 frames | `afe3a107…1f3` |
| normal / short-write / 300 ms stall | identical hash |
| short extent | `NEON_ERR_CORRUPT`, 0 frames in |
| short stride | `NEON_ERR_CORRUPT`, 0 frames in |
| wrong packing | `NEON_ERR_CORRUPT`, 0 frames in |
| container selftest | PASS |
| codec round-trip | PASS |
| DNG export + readback | PASS |
| source manifest | PASS |

These are host results only. They do not establish camera timing, DFS
throughput, thermal behavior, or buffer ownership.

---

## Still blocking camera work

1. **Completed-buffer lease.** PWF can arrive after `PWSAA[0]` advances. A bare
   post-PWF read is not ownership.
2. **Real PWCH frame.** No live `0x16007000` MMIO, geometry, stride, packing,
   Bayer order, or coherency measurement.
3. **Camera task context.** Only op-0x66 `TSK1155` is a proven DFS context;
   concurrent UI + writer needs a dedicated OSAL task gate.
4. **Codec rate.** Noisy 12-bit input misses 2:1 and the 41.67 ms budget; use
   uncompressed S5RAW first.
5. **No camera adapter, segmentation, free-space, thermal, or on-device
   recovery.**

The next camera experiment is read-only: snapshot `PWSAA[0]` and `PWBANKMONI`
before and after PWF, with no copy assumption. Do not write a camera adapter
until a lease is proved.

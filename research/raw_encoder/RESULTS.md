# Verification results (final release)

## Passed

- Both revised source archives: 223/223 and 326/326 checksum entries. Original full RAM dump hash independently matched; full static verifier returned `ok: true`, packer checks passed, 6-page lite evidence passed. Exact 392-byte patch rebuild SHA-256 `bff993cd0ca05b68e508b1fcc0807e52e06a1b687ed8d1aa9629f829cd1e3727`. No runtime proof; no camera connected.
- Freestanding Clang ARM64 build + relocatable link with zero undefined symbols. Native Linux test build. ARM64 object not executed; no emulator installed.
- 14+ fault/normal scenarios: one-byte short writes (38,182 short operations), simulated 300 ms stall with 500 ms test-only deadline, zero progress, removal, full card, timeout, health warning, queue overflow, lease invalidation; strict validator, segmentation (4 segments), producer/consumer 240-frame threaded test. 300 ms case is small-geometry cooperative mock, not full-rate concurrent hardware stall. Original legacy 1080p stall evidence remains in legacy/evidence.
- Queue high-water ≤ capacity; linked allocator wrappers detected no explicit allocation in tested core paths (not system-wide malloc tracking). 28 MiB workspace guard. AddressSanitizer/UBSan on selected threaded/fault/codec cases. No TSan run; atomics were not tested on camera.
- Recovery: every record boundary cut in small synthetic file, corrupt begin, mid-file CRC failure with gap retained, malformed metadata, 300 mutations, exclusive repair. These are host truncations/mutations, not power-loss or filesystem-reordering proof.
- 1,200 randomized small codec round trips with independent Python decoder, truncation/capacity/determinism; 400 full 2K encodes (100 per codec, five synthetic scene classes). All lossless cases exact; lossy cases within declared limits. See `evidence/codec_results.json` for measured maximum latency per pattern and minimum compression ratio. No actual camera frames in test corpus.
- 48 synthetic 2048×1080 12-bit 48p frames: validator accepted, exact timestamps 0..979,166,666 ns, byte-identical across optimized raw builds. Final host workload wall time 0.61 s, earlier 1.42/0.92/0.72 s. Not paced live acquisition, not real-time guarantee, not SD throughput. Mock clock in fault tests is simulated; wall time separately measured.
- 24 full-size DNG frames TIFF-level pixel exact; FFV1 mosaic archival exact SHA-256 after independent FFmpeg decode; actual RAW16 replay through portable core byte-identical; legacy S5RAW v1 self-test; v1 migration exact pixels and original timestamps for tested five-frame source.

## Codec results at 2K12

| Pattern | Lossless block min ratio | Adaptive4 ratio | Adaptive4 min PSNR (dB) |
|---|---:|---:|---:|
| Smooth | 4.00 | 2.40 | 74.07 |
| Noise σ=4 | 2.03 | 2.40 | 74.04 |
| Noise σ=16 | 1.53 | 2.40 | 68.13 |
| Noise σ=64 | 1.25 | 2.40 | 57.75 |
| Uniform 12-bit random | ~1.00 | 2.40 | 35.10 |

Final maximum encode-only host times across patterns: raw 8.94 ms, lossless block 11.65 ms, scalar lossy 1.59 ms, adaptive4 16.35 ms (rounded upward). Earlier adaptive version exceeded 20.83 ms on one pattern. Timing is non-deterministic and actual ARM core is unknown. Adaptive4 max possible absolute error 136 DN; PSNR does not establish visual quality, particularly after grading. Lossless compression cannot guarantee 2:1 on arbitrary 12-bit input. Fixed rate has a different quality trade-off.

## Failed / not completed

- FFmpeg DNG decoder opens the file and reports Bayer 16LE, but returns transformed sample values, not original code values. `evidence/dng_compatibility.txt` records the failure; TIFF-level readback is exact. Professional DNG application compatibility, color matrix from Panasonic, calibration, true hardware timecode and audio remain unverified. FFV1 is a separate archival mosaic option, not equivalent to CinemaDNG.
- Capstone unavailable; exact rebuild and LLVM disassembly used, not a full symbolic execution of a changed payload. Full dump FNV mismatch history remains; no proof of live cave ownership or multicore quiescence. ProRes path unchanged and not execution-approved.
- Final suite command timeout after core suite and replay; last comparison and camera-evidence rejection rerun separately and passed. Intermediate logs retained to make evolution transparent. This is not exhaustive formal verification of every code path or future codec.
- Camera-specific backend, task integration, DMA cache/ownership, readout, actual memory map, calibration, target performance, physical throughput and recovery remain unimplemented/unverified pending hardware evidence. Some future offline tasks (ARM emulator, professional DNG application tests, more extensive fuzzing/TSan, additional container plugins, actual hardware-driven backend coding) remain. No guarantee that every future codec or format can be supported without changes.

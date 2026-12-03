# Remaining physical-camera gates — staged, fail closed

## Current hard boundary

The full original 261,100,784-byte RAM dump matches its archive hash, and the original register packer instruction checks pass. The dump has 22/64 recorded acquisition FNV mismatches and omits the live PWCH MMIO region. The latest 392-byte ProRes candidate matches the rebuilt binary. These facts do not establish buffer ownership, raster, bit depth, coherence, readout rate, thread context, sustained write speed or patch synchronization. Do not infer completion-buffer identity from a current PWSAA pointer after PWF. Do not use the ARM64 object as a standalone injection. No active register or persistent-storage modifications are added here.

## Integration contract

The first physical integration should use the portable recorder's source/sink boundaries. Adapter must supply a verified completed-frame lease (buffer identity + nonrecycled generation), actual dimensions/stride/CFA/significant bits/shift, source sequence and monotonic timestamp; retain the buffer until `n_submit()` returns, with appropriate CPU/DMA cache coherence and ordering before read. Lease check before/after copy must detect any invalidation/recycle, including rapid reuse; checking only a bank address is insufficient. Core copies to caller-owned normalized sample pool and never writes to the source. It checks geometry, range, flags, sequence and timestamp, then publishes via release/acquire atomic queue. Source callback must be measured and cannot be presumed nonblocking if adapter's lease check blocks. Stop on any uncertainty. Do not acquire while stock recording is active.

Consumer needs the known-safe DFS execution context verified for sustained usage, exclusive create, bounded 64 KiB writes with actual-byte return, monotonic clock, real flush/close, free-space and thermal/preview/ISP status, safe memory/cache handling. If firmware doesn't offer a bounded callback or true durable flush, the adapter must report unsupported rather than pretend. A C object cannot force a nonreturning firmware call to return; hardware watchdog/recovery handling must be designed and tested. No hardcoded task addresses or guessed allocator APIs in the new core. Core's health monitor is a callback, not a camera thermal sensor driver. Segment directory creation and fsync on Linux are tested; DFS equivalent needs proof.

## Ordered gates (reconciles differing C-number conventions in the supplied docs)

| Gate | Physical evidence required | Acceptance / stop |
|---|---|---|
| G0 baseline | Exact model/FW, stock preview, known clean state, before snapshot, disposable imaged card | No unexpected stock differences. |
| G1 readout | Read-only PWCH/PRCH/P2M snapshots and actual cadence for each mode | Stable actual geometry and format. No sensor-register changes. Do not infer FHD or 2K from encoder menu. |
| G2 lease | Establish completed-buffer identity, generation lifetime and coherence from trace; one passive frame | No reuse during copy; original preview intact; identify actual sample shift, CFA, bit depth and row stride. Stop if uncertain. |
| G3 storage | Verified DFS thread + 64 KiB write/readback; then sustained synthetic writer | Confirm exact bytes, free-space/thermal/status, measured latency and duration; no unbounded blocking. |
| G4 C2/C3 | One real frame then 24 real frames through raw codec | Valid exact geometry, sequence and timestamps, no ISP errors. Calibrate color against actual RAW evidence. |
| G5 C4 | 10 seconds, FHD then 2K at 23.976/24 first | Valid files, no drops, measured storage ≥1.2× peak payload with 3% overhead, timing margin, thermal/preview OK. |
| G6 C5 | 60 seconds and repeated starts/stops, segment rollover | Real target CPU, total memory, queue high-water, sustained rate, thermal stable, no regressions. |
| G7 faults | Disposable card; controlled interruptions/card removal per the physical procedure | Recovery of complete surviving frames, known-safe stop and restoration. Host truncation tests do not establish SD durability. |
| G8 expansion | Repeat G1–G7 for 25/30/47.952/48/50/59.94/60 and new geometries/bit depths | Each mode/codec independent. Lossless actual scene max-rate and target timing; lossy modes require separate image quality/gradeability review. |
| Parallel ProRes | Exact 392-byte identity, full cave and live stock preflight, demonstrated global reader quiescence/cache synchronization, real input/encoder validation | Do not execute based on static identity alone. No persistent installation. |

`camera_run_template.json` and `tools/camera_evidence.py` check consistency of supplied C2–C5 NRF2 files, hashes, metadata and measured telemetry. They never automatically promote a mode or authenticate camera provenance. Preserve exact logs, model/FW, build hash, card, camera temperature, before/after snapshots, source timing and actual clip hashes. The tool rejects synthetic and untested evidence. An operator must review physical evidence and authorize experimental work under the supplied safety policy.

## 2K48 gate in numbers

2048×1080, 12 significant bits, 48 fps: 212.33664 MB/s from 16-bit source containers (before extra copies); 159.25248 MB/s packed payload; 159.257088 MB/s incl. 96-byte frame headers; ~196.84 MB/s required for 3% overhead and 20% headroom. At a *measured* 90 MB/s, ratio needs ~2.187:1. The lossless block codec falls near 1:1 on noise. Adaptive4 (lossy) yields 66.36 MB/s with header, ~82.02 MB/s gate, but actual image quality, timing, memory and readout must be verified. No high-rate mode is promoted. 20.833 ms per frame; encode-only timings exclude copies, CRC, sink and scheduling. A 300 ms real stall consumes 14.4 frame periods at 48 fps, exceeding the 28 MiB normalized queue at 2K. Stop-on-overflow is correct; do not promise transparent stall absorption at all rates.

## Not part of this work so far

As of now, everything is volatile. No sensor-register changes and no DMA retargeting. Original research archive scripts remain historical inputs. No direct in-camera DNG, MOV, audio/timecode or professional application interoperability claim. Once physical measurements arrive, a thin backend and platform/linker integration remain actual coding work: static information cannot supply their correct implementations in advance. ARM64 execution/emulation and application interoperability can still be checked offline in another environment; not mislabeled as camera-only blockers.

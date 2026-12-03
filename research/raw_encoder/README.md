# Neon offline integration release — S5 II FW 3.7

**Status: offline research implementation; NOT a camera firmware release.** This package integrates the revised Neon handoff, verification-core-lite and the hardened host recorder. No USB camera commands were issued. All candidate camera modes are UNTESTED. Do not copy the ARM64 object or original experimental payloads to a camera as a deployable application.

## Start here

- `CAMERA_INTEGRATION.md`: remaining physical evidence gates, adapter contract, ordered test plan, no guessed DMA ownership.
- `NRF2_FORMAT.md`: new versioned, append-only research capture format. It is not the original S5RAW v1 and has a distinct magic and extension.
- `RESULTS.md`: measured results, failures, scope and limitations.
- `portable/`: C11 freestanding core, codecs, container writer and adapter ABI (`neon.h`).
- `build/neon_portable_aarch64.o`: relocatable AArch64 link, no undefined symbols; not a runnable firmware payload. `build/neon_replay_linux_host` and `neon2_linux_host.so` are optional x86-64 Linux artifacts.
- `tools/`: independent parser/recovery, RAW16 replay, v1 migration, DNG/FFV1/RAW16 exports, mode generator, camera evidence checker, firmware verification.
- `legacy/`: hardened S5RAW v1 reader/writer, original POSIX recorder, Rice codec and original tests. Maintained as a compatibility/reference layer, not the new camera architecture.
- `research/`: unchanged copies of both latest source archives (223 and 326 checksum entries, all passed). They contain historical experimental code, not deployment code. The original 261 MB full RAM dump is not repackaged; use the earlier user-supplied tar.zst for full verification.
- `evidence/`: actual commands' outputs, original checksum verification, full firmware plan and disassembly, codec measurements, migration and compatibility findings. Older logs are explicitly intermediate iterations; `release.log` and `codec_results.json` are final code results.
- `samples/`: tiny synthetic clips for all four codecs, not Panasonic imagery.
- `modes.json`: 280 data-driven candidates (7 geometries × 4 depths × 10 fps settings); no actual readout implied. All marked UNTESTED.

## Reproduce

Linux with a C11 compiler, Clang/LLVM cross tools (`clang`, `ld.lld`, `llvm-objcopy`, `llvm-objdump`), Python 3, numpy, tifffile, FFmpeg, pthread for host tests and ASan/UBSan support. Legacy tests also use zlib. Use a fresh destination with at least 1 GB of free space.

```sh
./run_offline.sh /tmp/neon-fresh-run
python3 legacy/s5raw_container.py --selftest
python3 tools/verify_firmware.py --full-archive /path/to/s5ii_verification_core_2026-11-28.tar.zst --out /tmp/firmware-check
python3 tools/neon2.py validate samples/block.nr2 --deep
python3 tools/neon2.py repair damaged.nr2 new-recovery-directory
python3 tools/export.py new-dng-dir samples/raw.nr2 --synthetic-test
python3 tools/export.py new-archive-dir samples/raw.nr2 --format ffv1
python3 tools/mode_registry.py --out /tmp/modes.json
```

Replay actual already-exported RAW16LE files using `tools/replay.c` (build with `cc -std=c11 -O3 portable/*.c tools/replay.c -o replay`). The timeline is text, one original sequence number and timestamp in nanoseconds per line. Explicit width, height, significant bits, CFA order, exact frame rate and shift are required. No fabricated timecode or inferred alignment. For example, with a known 12-bit right-aligned 2048×1080 48p capture, CFA RGGB and session ID 123:

```sh
./replay capture.raw16le capture.tsv new-session-dir 2048 1080 12 0 48 1 0 1 0 123
python3 tools/import_v1.py existing.s5r new-v2-dir --session 123 --codec 2
```

All replay outputs are exclusive-create; no existing recording is overwritten. Input file must contain exactly the number of frames described by the timeline. Codec 1 = packed lossless, 2 = lossless block, 3 = explicitly lossy fixed scalar truncation, 4 = explicitly lossy adaptive blocks. Codec 3 parameter is number of discarded low bits; codec 4 parameter is bits per sample code (2–8, below source bit depth). Use codec 1 as the reference. Codec 4 at parameter 4 yields 2.4:1 at 2K12 but is not visually lossless by assumption.

DNG requires actual calibration JSON or explicitly synthetic test calibration. The exporter produces one uncompressed CFA TIFF/DNG per frame and a timestamp/hash manifest. FFV1 is an archival grayscale mosaic, not a demosaiced delivery video; retains pixel codes and sidecar geometry/CFA, only accepts exact CFR and contiguous frames. Direct CinemaDNG in firmware, compressed DNG, MOV muxers, audio synchronization and genuine hardware timecode remain future format integrations, not implemented promises.

## Design decisions

Use a new append-only format rather than silently extending the fixed-record S5RAW v1 schema. Separate producer and consumer, lease ownership and normalized samples, pluggable codec and append-only container prefix, and sink with monotonic clock/health/timeout contracts. C code does not allocate in the record path. Caller supplies nonoverlapping aligned storage and must meet platform coherency requirements. A 28 MiB combined pool+scratch+prefix+slot budget is enforced; input lease, stack, code, adapter buffers and OS allocations are additional. For 2K12 raw, five slots is the approximate theoretical maximum with output scratch, before other memory. Core uses C11 atomics; platform scheduler/interrupt binding and actual ARM64 memory attributes are not established by cross-compilation.

The writer creates ~2 GiB independent segments (configurable), uses 64 KiB maximum calls, records per-frame CRC and original timestamps, and appends a completion record. Format is sequential; recovery can scan after a damaged begin record or corrupt frame. It rejects malformed metadata and never silently compacts missing frame time. Segment finalization uses flush and close, not NAND or SD durability claims. Physical power loss, actual DFS flush semantics and nonreturning firmware callbacks cannot be simulated conclusively. The portable core fails closed on queue overflow, invalid lease, health failure, zero-progress/failed write and deadline violations when callbacks return.

## Reproducibility caveats

`evidence/release.log` records a command timeout after the final replay; the last two checks were rerun separately and passed. Final binaries are from that completed build. Test wall time varies by host/load. The 48-frame 2K48 synthetic workload completed in 0.61 s on this host; this is not sensor pacing, ARM target performance or SD throughput. FFmpeg DNG decode transforms sample values; TIFF-level sample readback is exact, professional RAW applications not available. No rawpy, Resolve, Capstone, or ARM64 emulator was available. All physical verification remains open. See RESULTS.md for more.

## R2.1 distribution correction — current offline baseline
Read [R2_1_RELEASE.md](R2_1_RELEASE.md) first; it supersedes earlier packaging, UI and audit claims. [R2_CHANGES.md](R2_CHANGES.md) records the historical R2 implementation changes. The active UI is `ui/src/s5ii_os/`, the bridge is `ui/bridge/`, and the recorder is `portable/`. The `ui/handoff/` subtree is a reference snapshot with an active ABI-2 control header/test; other design contracts are historical. Run `./run_ui_offline.sh /tmp/neon-r21-ui` (includes module test) or `./check_ui_abi.sh` for header consistency only. The standalone `./run_module_test.sh /tmp/neon-r21-module` is also available. All retained ARM64 recorder objects link without unresolved symbols; none has been executed on ARM64. The included WAD supports fresh host regression. Full layout audit requires the omitted golden standalone DOOM.TXT. Historical external logs live in `evidence/historical_external/`. All camera modes remain unverified.

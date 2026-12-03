# Neon R2.1 — offline distribution correction

**Offline development baseline only. Not a camera baseline or deployment release.**

Parent R2 archive SHA-256: `67d07ef3876b49c22f349f7771e3862ffc801b971161690b96f7affebd306387` (all 1087 manifest entries verified before changes). Independent correction archive SHA-256: `380e56b3862714843aef224b0d526fa7ff78a8357912a10901b86310f95f410e` (all seven manifest entries verified). Original archives remain unchanged. No recorder, codec, mode table, camera probe or firmware patch logic was changed by this correction.

## Review findings resolved

1. Applied the supplied ABI-2 handoff patch, added a compile-time ABI-2 assertion and a consistency test compiling the same contract test against each endpoint's header. All three are byte-identical. Handoff README points to the actual portable/bridge/UI source. Other design headers are historical, not the current recorder interface.
2. The old 496-entry checksum log belongs to the external original Lightbulb handoff, not this subtree. It is retained under `evidence/historical_external/`. The top-level SHA256SUMS is authoritative for R2.1.
3. UI and module test scripts now preflight dependencies. With a clean Python venv missing numpy/tifffile, the UI suite exits 1 before creating its output directory or building. With dependencies, both suites pass.
4. Removed `build/neon_bridge_scalar_aarch64.o` (had unresolved memcpy/memset). Both retained recorder ARM64 objects have zero undefined symbols. The main bridge object was rebuilt byte-identically. No ARM64 execution claim.
5. External historical regression/audit logs moved into `evidence/historical_external/`. Contrary to the earlier description, the WAD is included at `ui/src/freedoom1.wad`, SHA-256 `7323bcc168c5a45ff10749b339960e98314740a734c30d4b9f3337001f9e703d`. Fresh `make test` passed with that WAD, no external golden required for host regression. Fresh package-only `verify_layout.py` passes structural/instruction/size/WAD checks but exits 1 for the missing golden DOOM.TXT. An additional audit with the external golden temporarily supplied passes; the golden was then removed and is NOT shipped. See `evidence/r21_fresh_audit.log` and `evidence/r21_external_golden_audit.log` respectively. The required golden hash is `fdbea99df64e5808770f684092b83435f2f5b6d7cf2d50637b5720dd99765d04`.
6. Shipped unbound Lightbulb image is exactly **433,968 bytes** (limit 3,145,728). Fresh Clang 17.0.0 / LLD 17.0.0 build reproduced both image and ELF byte-for-byte; see `evidence/r21_artifacts.log`. Independent review's Clang 23.1.5 build was 432,080 bytes. Different toolchains may change bytes; environment is not hermetically pinned.

## Reproduction

```
sha256sum -c SHA256SUMS
./check_ui_abi.sh
./run_ui_offline.sh /tmp/r21-ui-new
./run_module_test.sh /tmp/r21-module-new # optional standalone rerun
./run_offline.sh /tmp/r21-core-new
cd ui/src/s5ii_lantern
make -j4 build/BULB.TXT build/lantern_loader_payload.bin build/lantern_host_test
make test
python3 tools/verify_layout.py # expected exit 1 without external golden
```

Full audit requires a separately supplied, hash-verified golden at `ui/src/s5ii_doom/build/DOOM.TXT` (relative to release root); do not generate or substitute it from the current source. No camera access is needed for these host commands.

## Fresh results

- ABI tests (three endpoints), bridge, 100,000 concurrent publishes, DNG crop/CFA pixel test, freestanding ARM64 link and module UI → bridge → 24-frame NRF2 passed. Module output SHA-256 `92467c945237ee71d8d73261c3e5b24871d05fe5168853a69f1621343094b564`. Mock geometry 64×32; not a sensor recording.
- Clean UI source build and historical host regression passed. Loader 496 B; image+BSS 961 KiB; no FP/NEON/LSE in audited UI image. Full golden audit remains external-input-dependent.
- Fresh full core regression passed (exit 0; `evidence/r21_core.log`), including 2K48 synthetic recording, codec tests, sanitizer cases, replay byte identity and rejection of the unverified camera evidence template. Previous regression evidence is retained. Portable core, codecs and camera gates unchanged.

## Open gates

ARM64 execution, professional DNG application compatibility, hermetic toolchain, real UI/task scheduling, real Bayer frames, completed-buffer ownership/lifetime, live geometry/CFA/shift/stride, DMA coherency, sustained DFS throughput/latency, thermals and physical interruption recovery remain open. 2K48 adaptive encoding has exceeded its host frame budget in prior evidence; no worst-case guarantee. All 280 camera modes remain unverified. Next physical milestone is the read-only PWCH lease observation before/after PWF, not proof of ownership by itself. No persistent installation or camera patch is approved by this release.

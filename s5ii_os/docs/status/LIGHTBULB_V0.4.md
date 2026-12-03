# Lumix Lightbulb OS v0.4 — Engineering Spec & Verification Report

**Target Hardware:** Panasonic Lumix DC-S5M2 (`MC8223`, pinned to `MC8223-FW3.7`)
**Architecture:** Bare-metal AArch64 (`BULB.TXT`) + 496 B Stage-1 cave loader + Host `rigd`/`rigctl` research automation
**Baseline:** Upgraded from live-verified v0.3 (`BULB.TXT` 405,728 B `3bf84da9…ba1d`, loader 496 B `ce622522…c33e`), preserving all carry-forward contract fixes and keeping standalone `s5ii_doom/build/DOOM.TXT` byte-identical.

---

## 1. Built Artifact Checksums

| Artifact | Size | SHA-256 | Notes |
|---|---:|---|---|
| `build/BULB.TXT` | 407,520 B | `54b09833ef3a7b1ab1617e3faa39c1a36a0b57961867f7b0cfda82fd9c64f349` | 0 undefs, 0 FP/NEON, 0 LSE, 736 KiB total ELF+BSS |
| `build/lantern_loader_payload.bin` | 496 B | `ce622522630a93bfd9fd9d781b4d5e0c26fd911baa66138f1f6d6d8874e4c33e` | Unchanged from live-verified v0.3 loader (`\BULB.TXT`) |
| `../s5ii_doom/build/DOOM.TXT` | Golden | `fdbea99df64e5808770f684092b83435f2f5b6d7cf2d50637b5720dd99765d04` | **Unchanged** — verified automatically by `verify_layout.py` |

---

## 2. Workstreams Implemented

### Workstream A — Kernel Hardening, Module ABI & Display/Audio Contracts
- **A1 Versioned Service Table ABI (`v0.4`):** `lantern_svc_table_t` carries `abi_major=0`, `abi_minor=4`, `struct_size`, and `runtime_caps = LANTERN_SVC_ALL_KNOWN`. `lantern_module_t` declares `min_abi_major` / `min_abi_minor`. `kern_validate_module_contract()` validates major/minor ABI and required service bits **before** any focus, display, or audio acquisition (`rc=-38` ABI mismatch, `rc=-95` missing service).
- **A2 Bounded Lifecycle & `DEGRADED` State:** Added `MOD_SETTLED`, `MOD_RECLAIMABLE`, and `MOD_DEGRADED`. `kern_stop_active_module()` / `kern_launch_module_adhoc()` enforce a bounded settle window; modules failing to settle transition the runtime to `DEGRADED` (`status.runtime_degraded = 1`), blocking further launches until explicit recovery.
- **A3/A4 View Generation & Late-Completion Isolation:** `kern_view_generation()` advances on every module/view exit without cancelling active capture/export jobs. Async jobs track `generation_id` and `owner_view_gen`; late completions after view exit mark `late_completed=1` and drop the departed-view callback without touching departed-view memory.
- **A5/B3 Session-Owner Shutdown Ownership:** `shutdown` inside an on-camera recipe logs `deferred-to-session-owner` rather than tearing down mid-run.
- **A6 Layout & WAD Headroom Gate:** `tools/verify_layout.py` enforces pairwise-disjoint DRAM regions inside `0x1_C27E_0000..0x1_CDBE_0000`, 0 FP/NEON, 0 LSE, explicit WAD headroom (`565,052 B = 551.8 KiB >= 512 KiB` vs `freedoom1.wad`), and frozen standalone `DOOM.TXT` SHA-256 parity.
- **A7 Display Full-Frame & Audio Dual-ABI Carry-Forward:** `kern_disp_acquire()` sets `g_force_full = true` and `kern_disp_set_game_owner(true)` inhibits Home anti-clear while Doom owns the display; `lantern_audio_dma_cb` accepts both direct PCM ring pointers and `info` fallback, exporting `audio_cb_hits` on the 120 B status page.
- **A8 Stale CMD Page Scrub:** `lantern_kernel_boot_common()` unconditionally clears retained `RIG!` `seq`/`ack_seq`/`cmd`/`payload_len`/`result_len`/`result_rc` on every boot.
- **A9 Home Active / Idle Thermal Budget:** Home transitions to idle after `>= 3,000 ms` without input, stepping down sleep `5 ms -> 25 ms` (5× fewer wakeups) and exporting `home_active_ms` & `home_idle_ms` in `lantern_status_page_t` (measured in host release test: `active=500 ms, idle=4250 ms, audio_cb_hits=70`).

### Workstream B — Canonical Experiment Engine, Result Vocab & Independent Verification
- **B1 Canonical Manifest Parity (`lightbulb-manifest-v0.4`):** Both C (`kern_recipe_format_canonical_manifest` in `kernel/kern_recipe.c`) and Python (`format_canonical_manifest` in `tools/instruments/experiment_engine.py`) emit byte-identical 19-key sorted JSON.
- **B4/B5/B8 First-Class Vocabulary & Evidence Triad:** Result vocab (`OK | UNAVAILABLE | sensor-reject | pipeline-error | indeterminate | unsupported-transition`), export state (`not-applicable | captured-not-exported | exported | export-failed`), and `declared` / `accepted` / `produced` evidence separation.
- **B6/Gate #6 Separated Reporting:** Every `rigctl run` and `manifest.json` reports `link_recovery`, `run_outcome`, and `verified_restoration` as distinct objects.
- **B7 Idempotent Deduplication:** `rigd.py` tracks `request_id` via `RequestDeduplicator` so retries after dropped-ACK timeouts (`indeterminate`) suppress duplicate execution cleanly.
- **Gate #7 Independent Artifact Consumer:** `tools/instruments/artifact_consumer.py` imports stdlib only (zero `rigctl`/`rigd`/`run_manager` imports), independently validating `RUNnn/` file completeness, `checksums.txt` SHA-256s, canonical manifest byte formatting, separated restoration fields, and CSV schemas.

### Workstream C — Stock Baseline & Read-Only Research Instruments
- **C9 Stock-Mode Baseline (`stock-baseline`):** `tools/instruments/stock_baseline.py` runs read-only (`write_class=1`, `mode_tag="stock"`), separating stock PTP/cam.cgi evidence (`0x01E6` OK vs `0x01E4`/`0x00E5`/`0x017A` `0x201D InvalidParameter`) from Service Mode runs.
- **C10 Read-Only Dial & DFS Readdir Probe (`dial-probe`):** `tools/instruments/dial_readdir_probe.py` specifies strictly read-only (`write_class=1`) T2 rotary dial (`0x0E00_4000`) and `DFS_FindFirst`/`DFS_FindNext` enumeration targets.

### Workstream D — Write-Class Ladder & Honest Recovery Documentation
- **D1 Write-Class Ladder:** `tools/instruments/write_ladder.py` enforces rungs `1..5`, permanently blocking flash/EEPROM/calibration/boot-chain writes, `op 0x9C`, S5 Mark I addresses, and out-of-window writes.
- **D2–D6 Recovery:** Updated `RECOVERY.md` with exact enumerated restoration conditions, SD persistence separation, cold `PWRCNT` recovery protocol, and negative-results template.

---

## 3. Verification Proofs

### 3.1 Gate Results (`make -C s5ii_os audit test hil`)
- **`audit` (`verify_layout.py`):** PASS (`failures=0`) — all 14 DRAM regions disjoint inside proven ring, WAD headroom `551.8 KiB >= 512 KiB`, 0 FP/NEON, 0 LSE, standalone `DOOM.TXT` `fdbea99d…5d04` unchanged.
- **`test` (`build/lantern_host_test`):** PASS (`failures=0`) — covers all 4 modules, A1 ABI + missing-service pre-grab rejection, A2 `DEGRADED` lock + recovery, A3/A4 late-completion sentinel `0xA5A5A5A5` untouched, A5/B3 recipe shutdown deferral, A7 Doom full-frame 720×480 + `cb_hits > 0` + non-zero SFX peak, A8 stale CMD page scrub, A9 Home idle/active budget, and B1 canonical C manifest.
- **`hil` (`tools/hil_test.py`):** PASS (`failures=0`) — verifies all 13 v0.4 Acceptance Gates offline with `MockCamera`.

### 3.2 ABI Compatibility Test Report
| Test Case | Module Contract | Expected Result | Observed |
|---|---|---|---|
| Older module on newer runtime | `LegacyV01` (`min_abi=0.1`) on v0.4 runtime | Launches cleanly, receives `abi=0.4`, `struct_size` valid | **PASS** (`rc=0`) |
| Built-in Doom module | `Doom` (`min_abi=0.1`) on v0.4 runtime | Launches cleanly, full-frame 720×480, audio `cb_hits=70` | **PASS** (`rc=0`) |
| Future ABI module | `FutureV09` (`min_abi=0.9`) on v0.4 runtime | Rejected before `start()` / display / focus grab | **PASS** (`rc=-38`, 0 display commits) |
| Missing required service | `NeedsUnknownSvc` (`1<<28`) on v0.4 runtime | Rejected before `start()` / display / focus grab | **PASS** (`rc=-95`, 0 display commits) |
| Non-settling worker | `StuckWorker` ignores `request_stop()` | Runtime marked `DEGRADED`, relaunch refused until cleared | **PASS** (`rc=-110`, relaunch `-11`) |
| Late async completion | Job completes after `view_generation` advances | Callback dropped, departed-view sentinel `0xA5A5A5A5` untouched | **PASS** (`late_completed=1`) |

### 3.3 Manifest Byte-for-Byte Parity Proof (Gate #3)
Comparing on-camera C (`kern_recipe_format_canonical_manifest`) vs host Python (`experiment_engine.format_canonical_manifest`) on identical `RUN01` / `pwch-diff` inputs:
- **C SHA-256:**      `f204f6b5ef188a513cd5f8f9ba0c253c97c46fc44bc651f01ceff9421f718eff`
- **Python SHA-256:** `f204f6b5ef188a513cd5f8f9ba0c253c97c46fc44bc651f01ceff9421f718eff`
- **Result:** Exact byte-for-byte match (`diff = 0 bytes`).

### 3.4 Doom Golden Parity vs Frozen Standalone (`fdbea99d`)
- Standalone `s5ii_doom/build/DOOM.TXT` remains byte-identical (`fdbea99df64e5808770f684092b83435f2f5b6d7cf2d50637b5720dd99765d04`).
- `mod_doom.c` shares the exact `s5ii_sound.c` DMX SFX mixer, `doomgeneric` 320×200 CLUT8 core, full 720×480 Port-2 blit (`kern_disp_is_full_mode() == true`), game-owner anti-clear inhibition, 2ch 48 kHz 24-bit audio broker with dual-ABI DMA callback, and RAM-cached WAD relaunch (`0` SD reads on Run #2).

### 3.5 Sample Research DB Report Artifact (`rigctl report --format md`)
```markdown
# Lumix Lightbulb OS v0.4 — Research Run Summary

- **Runs aggregated:** 5
- **All checksums valid:** PASS
- **All restorations verified:** PASS

| Run | Recipe | Mode | WC | Result | Link Resets | Restoration | Checksums |
|---|---|---|---|---|---|---|---|
| RUN000 | `codec-inventory` | `service` | 1 | PASS (`OK`) | 0 | VERIFIED | OK |
| RUN001 | `stock-baseline` | `stock` | 1 | PASS (`OK`) | 0 | VERIFIED | OK |
| RUN002 | `frame-probe` | `service` | 2 | PASS (`OK`) | 0 | VERIFIED | OK |
| RUN003 | `reg-sweep` | `service` | 2 | PASS (`OK`) | 0 | VERIFIED | OK |
| RUN004 | `dial-probe` | `service` | 1 | PASS (`OK`) | 0 | VERIFIED | OK |
```

---

## 4. Live smoke (2026-11-27)

- `BULB.TXT` `407,520 B` (SHA `54b09833…f349`) booted to Home on the camera.
- Doom ran with audible SFX and no heavy tearing.
- `DISP+Q` returned Home; `SHUTDOWN` returned the stock OSD.
- v0.3 carry-forward audio, display, command-page, transport, and warm-boot behavior remained intact.

Camera changes are volatile as of now. SD exports remain persistent by design.

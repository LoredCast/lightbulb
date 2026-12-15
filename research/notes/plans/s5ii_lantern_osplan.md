# Research program (Part II of the OS design)

Part II of [the Lightbulb OS design](s5ii_lantern_os_design.md). It binds the OS to the research goals. K-gates build the platform; the program below is what the platform is for.

## II.1 Program goals and tracks

| Track | Goal | Mechanism | Feasibility posture |
|---|---|---|---|
| A. Platform | Lantern OS mini-OS (this document) | op 0x66 volatile chain, kernel + apps | Proven primitives; K-gates in §9 |
| B. All-I / S5 IIX parity | Answer whether any X-only mode works via stock control paths | Read-only Wi-Fi cam.cgi probe + stock-mode differential | USB PTP path already rejected 400/800 Mbps (`0x201D`); Wi-Fi probe untested; X-only modes stay out of scope |
| C. 65:24 XPAN video | Stock-cadence 65:24 via downstream crop (processed pipeline / encoder raster), no new sensor timing | hookcap recipe → single-reg poke in processed pipeline | Most useful shooting deliverable; surgical plan Track B |
| D. 6K XPAN 48/60p | Vertical-crop sensor readout + custom encoder setup | cesensorctrl tables → vdtime margins → register work | Medium long-term; needs a partial-height (~2200-line) sensor readout mode |
| E. Internal RAW | Single frame → short sequence → sustained, via SEN PWCH tap | framegrab → P2M/PWCH geometry → custom writer | Hardest; first pass is one valid decoded frame, not recording |
| F. Doom polish | Close T2/T3/T5; T8 done; audio T13 done | Luauncher app + shim | Small, independent |

**Post-All-Intra/ProRes order (recorded 2026-11-28):** qualify the parity modes
(recorded streams, playback, long takes, thermals, storage) → Track C 65:24 at
24/25/30p → Track D 6K XPAN 48/60p → Track E internal RAW (one frame first) →
HDMI RAW as a side path → document hardware-limited closures → optional
bitrate/encoder tuning. If the All-Intra/ProRes gate is unpatchable, close Track
B as model-gated and go directly to Track C. Full sequence and pass conditions:
[`research/evidence/codec_unlock_gap_2026-11-28.md`](../../evidence/codec_unlock_gap_2026-11-28.md).

## II.2 Baseline closures (do first, cheap, unblocks later work)

1. **T8 — 60 s Class V timing run.** Confirms CNTVCT = 24.0 MHz (two EVTSCAN datasets say so; durations are currently 12.5% long). Gates all `vdtime` math and Doom's exact 35 Hz tic pacing.
2. **T2 — dials.** Joystick is done (K19 Bank2, live-verified); Front/Rear/Control dials need the TSK2265/TSK4283 `0xEE000` stream decode. Improves shell UX; not blocking.
3. **T3 — REC weapon-cycle + DISPQ clean exit**, and **T5 — auto-WAD cold-boot timing** (largely moot once the broker loads the WAD, but verify once).
4. **Housekeeping:** the ring WAD copy was corrupted by LUT/scratch reuse; with the broker this becomes a first-launch reload, no host choreography.

## II.3 Phased research plan (mapped onto K-gates)

**Phase 0 — offline, zero camera time**
- T8 24 MHz confirmation — **done** (5 s/10 s runs matched wall clock).
- Full disassembly of `cesensorctrl.c` (`0x11D4F2000..0x11D4F5FFF`) → per-mode sensor register tables (line counts, rates, bit depth).
- Complete PWCH/P2M driver annotation (offsets already extracted: `TRG/PAEN/PWLINE/PWBFCTL/PWINTFLG(PWF|PWEF|PWXF)/PWSA0..7/PWLSIZE`; P2M `VTRG/HTRG/VW/HW` crop geometry).
- Feasibility math on paper: readout time × lines vs frame period for 2200-line 48/60p; DRAM/storage budget (full-sensor 12-bit 30p ≈ 1.08 GB/s before overhead — compression or reduced modes are design constraints).
- Kernel skeleton (`kern_main`, sys table, broker mailbox) for K0.

**Phase 1 — service-mode capability survey (needs K2/K4)**
One read-only session answering: Is PWCH streaming during service-mode live view (`PWSA` rotating, `PWF` advancing)? Does REC in service mode produce any SEN activity? Can service mode record at all? — This decides which later phases are observable live, since stock-mode recording behavior is unreachable through the op 0x66 entry, and the Linux pivot is still an open audit.

**Phase 2 — passive characterization (K4/K5)**
`regsnap` descriptor sweeps across every state change service mode allows; `regdiff` isolates mode-specific registers; if PWCH is live, `framegrab` one post-PWF frame, exfiltrate, decode offline (dimensions, packing, Bayer — one frame proves a path, never sustained capture).

**Phase 3 — recipe capture (K5)**
`hookcap` on config-frequency paths only (`ceimgpipesenmainprocess`, `ceimgpipesen.setconfig`, `ceimgpipesrosetconfigfix`, cesenctrl callbacks); `vdtime` minimal-timestamp margins measurement. Per-frame HAL writers stay unhooked.

**Phase 4 — first perturbation (K6)**
Double-gated `poke`: for Track C, processed-pipeline/encoder raster (NOT P2M — P2M crop is the RAW-path experiment, a different goal); monitor `PWEF/PWXF`, auto-restore, verify clean stock return, repeat before escalating scope.

## II.4 Feasibility gates — what "it works" means per track

- **All-I (B):** closed when the Wi-Fi cam.cgi probe with exact `User-Agent: LUMIX Sync` is run and the stock-mode read-only differential (getstate, allmenu/curmenu vs both XMLs) is captured. Any outcome closes the question with read-only evidence; `errcritical` from earlier runs was a session gate, not a codec verdict.
- **65:24 (C):** pass = recorded/observed raster within stated tolerance of 65:24 at a stock cadence with intact timestamps and clean rollback. A UI overlay is not a pass.
- **48/60p (D):** pass conditions staged — (1) offline tables show the timing budget fits, (2) vddtime margin measured live, (3) sensor re-timing experiment with health monitoring. Hardware full-height 4K/6K 60p is a known sensor ceiling and not software-unlockable — this track is explicitly the vertical-crop route.
- **RAW (E):** staged — one validated frame → short ordered sequence (monotonic timestamps, no drops, stock still works after) → sustained only with measured bytes/s vs storage headroom.
- **Dormant-feature realism:** XML presence never proves a backend; the RTOS `0x201D` rejection already shows a model/feature filter. Class A/B/C classification per feature before any patch.

## II.5 Strategic forks (decision points, explicit)

1. **After Phase 1:** if service mode can't record → recording-recipe work routes to offline table extraction + design-from-tables; keep the Linux pivot audit as the path to stock-mode observation, or accept service-mode-level evidence.
2. **After All-I closure:** if rejected via both stock control paths → Track B documented as model-gated; effort shifts to tracks C–E rather than control-path retries; model-config analysis (compiled-in `ModelNumber 0x0157`, eepfix defaults) stays read-only background.
3. **After vdtime:** if frame budget doesn't fit 48/60p even vertically cropped → Track D documented as hardware-bound (like full-height 60p), effort consolidates on C and E.
4. **M8 persistence:** no boot hook has been found yet, sadly; the volatile USB trigger remains the safe maximum unless a service-mode SD workflow is found and documented.

## II.6 Invariants (unchanged, restated for the integrated plan)

; baseline: `op 0x76`, S5 II addresses, FW 3.7; everything volatile with battery-pull recovery; one change per trial with recorded intent, fixed settings, expected output, rollback, and stop conditions; stock→changed→stock without reboot plus fresh-boot verification; stop on hang, thermal warning, corrupt output, missing frames, or failed rollback — preserve evidence, understand first, escalate later; packaging (menus, loaders) only after a validated operation exists.

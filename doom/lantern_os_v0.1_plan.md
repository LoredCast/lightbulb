# Lumix Lantern OS — v0.1 Plan
## Shell with two first-class modules: Research Workbench + Doom

**Target:** Panasonic Lumix DC-S5 II (`MC8223`), stock FW 3.7, Temporary Service Mode (`04DA2370`)
**Basis:** proven native-Doom execution chain, definitive memory map (T9), OSAL context rule (T10/T11), Port-2 CLUT8 display path, TSK4302 input hook, DFS file I/O
**Principle:** everything is volatile as of now. Battery pull restores 100% stock. A normal power switch preserves DRAM (suspend-to-RAM), so it is **not** a stock-restore action.
**One-line concept:** a small shell OS for the camera — kernel services, a Home launcher, and two statically linked modules: the Research Workbench (the product) and Doom (the proof the shell hosts more than research tools).

**v0.1 scope rule:** cut feature breadth, never one of the two halves. There is no app loader, no public ABI, no RegEdit/Console/Settings apps in this release. What ships is the shell, its ownership rules, and the two modules exercising them.

### Lightbulb OS v0.4 status (2026-11-27)

- `make -C s5ii_os audit test hil` **PASS**, all 13 gates (`failures=0`); layout/binary audit **PASS**.
- Current build: `BULB.TXT` **407,520 B**, SHA-256 `54b09833…f349`; loader **496 B**, SHA-256 `ce622522…c33e`.
- Live smoke: Home stable, Doom audio and display good, `DISP+Q` and SHUTDOWN returned the stock OSD.
- v0.4 adds versioned service ABI, bounded module lifecycle/`DEGRADED` state, view-generation late-completion isolation, canonical C/Python manifest parity, separated link/outcome/restoration reporting, independent artifact consumer, stock-mode baseline, dial/readdir probe, and the write-class ladder.
- v0.3 carry-forward fixes remain: audio-enabled research boots, full-frame module display commits, stale CMD-page scrub, paced upload, op-0x75 high-ring reads, guarded warm boot.
- Reports: `s5ii_os/LIGHTBULB_V0.4.md`, `lightbulb_os_v0.3_success.txt`, `lightbulb_os_v0.2_success.txt`.

---

## 1. What v0.1 Is and Is Not

| In v0.1 | Deferred after v0.1 |
|---|---|
| Home shell + module registry | Public/stable ABI (frozen only after a third module exercises the interfaces) |
| Research Workbench module (PWCH workflow) | Dynamic `.TXT` module loading (`LAPP` format, `APPS/INDEX.TXT`) |
| Doom module, launched from Home | RegEdit / Console / Captures / Settings as separate apps |
| Small internal module contract | Concurrent measurement while Doom runs |
| File broker, display owner, input manager, timer | Dials (blocked on T2), windowed multitasking |
| One integrated release test | Third tool (timing viewer / capture browser) — the ABI-shaping exercise |

The internal sys interface is versioned per build and **explicitly not stable**. Freezing it now would encode guesses; the third module is the instrument that tells us what's actually missing.

---

## 2. Architecture

```
+------------------- statically linked modules --------------------+
|  Home (shell UI)   Research Workbench   Doom (Freedoom)          |
+------------------------------------------------------------------+
|        module contract: start / request_stop / status / release  |
|  per-module service masks: display input time log file capture   |
+------------------------------------------------------------------+
|                Lantern kernel (OSAL ctx, Core 0)                 |
|  module registry  file broker (DFS)  display owner (Port 2)      |
|  input manager (TSK4302)  timer (CNTVCT)  job table              |
|  safety shell (anchors, gates, auto-restore)  USB cmd channel    |
+------------------------------------------------------------------+
|           instrument services (kernel-resident)                  |
|  regsnap  regdiff  hookcap  framegrab  vdtime  health            |
+------------------------------------------------------------------+
| Stage-1 loader (cave, 720 B) -> op 0x66 trigger                  |
+------------------------------------------------------------------+
```

OSAL context rule unchanged: only the kernel calls DFS, DISP mailboxes, and other OSAL APIs. Modules run as raw T-Kernel tasks and reach privileged context only through services. Instrument services move from "apps-to-be" to kernel-resident services in v0.1 — they are how the Workbench captures, not things the user launches.

Boot chain is unchanged from the proven draft (anchor verify, op 0x76 stage-1 write, op 0x66 operand 0x01, `LANTERN.TXT` into the kernel slot, OSD hidden via OSAL DISP mailbox, input hook installed, Home spawned). `rig.py quit` performs the ordered shutdown; battery pull is instant full stock at any time. A normal power switch preserves DRAM and is not a stock-restore action.

---

## 3. Module Model

### 3.1 Registration, not loading

Both modules are statically linked into `LANTERN.TXT` and registered in a build-time table. Home's navigation is fully data-driven: it lists registry entries, opens, and closes. Home contains zero PWCH knowledge and zero WAD knowledge. Adding a module means adding a table entry and recompiling — no loader work, and no launcher edits.

```c
enum svc_mask { SVC_DISPLAY, SVC_INPUT, SVC_TIME, SVC_LOG,
                SVC_FILE_READ, SVC_FILE_WRITE, SVC_CAPTURE, SVC_DATASET };

enum mod_status { MOD_IDLE, MOD_RUNNING, MOD_JOB_ACTIVE,
                  MOD_RESULT_READY, MOD_FAILED };

struct lantern_module {
    const char *name;              /* "workbench", "doom"          */
    const char *title;             /* Home tile label              */
    uint32_t    category;          /* 1 = research, 2 = other      */
    uint32_t    svc_mask;          /* declared needs, enforced     */
    int  (*start)(const struct svc_table *);
    int  (*request_stop)(void);    /* cooperative; module parks    */
    int  (*get_status)(struct mod_status_out *);
    void (*release)(void);         /* free arena, drop handles     */
};
```

The contract is four verbs: **start**, **request stop**, **report status/result**, **release resources**. Home calls exactly these and nothing else.

### 3.2 Service masks — least privilege by construction

| Service | Workbench | Doom |
|---|---|---|
| Display (acquire surface / commit / release) | ✓ | ✓ |
| Input (open / poll / close) | ✓ | ✓ |
| Time (ticks, sleep) | ✓ | ✓ |
| Log, heartbeat | ✓ | ✓ |
| File broker — read | ✓ | ✓ (WAD, assets) |
| File broker — write | ✓ (export) | — |
| Capture control (`regsnap`/`regdiff` jobs) | ✓ | — |
| Dataset inspect | ✓ | — |

There is no `sys_mmio_*` in the module interface at all. Poke stays behind the double gate inside the safety shell, reachable only from the USB command channel — a module can never reach arbitrary registers through the shell. The kernel fills each module's `svc_table` with only the masked entries; a call outside the mask is a link-time absence, not a runtime error.

### 3.3 Foreground views vs background jobs

The structural distinction that survives past v0.1:

- A **view** is a foreground, display+input-owning module instance. One at a time. Home is a view.
- A **job** is a unit of work with its own state and result: `QUEUED / RUNNING / DONE / FAILED / CANCELLED`. Captures and exports are jobs. Jobs live in a kernel job table, independent of any view.

Consequences:

- Closing a view never silently discards a completed run — results live in the dataset store, referenced by the job table, and Home surfaces them (`Workbench — capture DONE`).
- A view may never exit with a live job unaccounted for: `request_stop` while a job is `RUNNING` must resolve it (finish, or cancel with the result marked cancelled) before `release`.
- **v0.1 concurrency policy:** capture jobs run only while the Workbench is the foreground view. Launching Doom with a capture `RUNNING` is refused with a prompt (stop-and-save or keep capturing). No concurrent sampling and gameplay — that experiment is for a later release, and the job table is already the shape it will need.
- Export jobs are short; they may complete during a switch but the completed dataset is available either way.

### 3.4 The two modules

**Research Workbench** (research, category 1) — one predefined experiment in v0.1, the PWCH question, as a complete workflow:

1. Select experiment `PWCH-BASELINE` → capture job: baseline sample set.
2. Prompt the camera transition → capture job: transition + follow-up samples.
3. Diff view: baseline vs follow-up with changed-byte highlighting.
4. Export: one `PWCHnn.TXT` artifact carrying firmware identity, timing basis (24 MHz CNTVCT), per-sample capture status, and job IDs.

Data-integrity rule: a capture is `COMPLETE`, `PARTIAL` (missing-sample bitmap included), or `INVALID` (unsupported transition attempted) — all three render distinctly in the diff view and export. A missing sample must never be representable as "no change"; zero-delta and absent data are different bytes in the dataset and different colors in the UI.

**Doom** (category 2) — the standalone build's functionality, reached only through the shell:

- Launch from Home (its tile next to the Workbench), Freedoom WAD broker-read from `GAMES/FREEDOOM.TXT`, play untethered, `sys_exit`-equivalent returns to Home, relaunch without reboot.
- Its private TSK4302 hook and direct DFS calls are gone — replaced by the input manager and file broker (same underlying hook, same DFS context, so behavior is identical).
- The standalone direct-op-0x66 build stays in the tree as the **comparison point only** — the golden-test baseline and minimal-boot fallback, never the shell's launch path.

---

## 4. Memory Plan (v0.1, overlap-free, build-time checked)

Static linking removes both app slots; the layout below replaces the draft's. Sizes are reservations, checked pairwise-disjoint and in-bounds at build time by a script over the linker map + a static-assert region table in the kernel. Placement still respects the first-boot compositor-recycled-band probe; any collision is a boot abort, never a relocation guess.

| Cached VA | Size | Purpose | Lifetime |
|---|---|---|---|
| `0x1C0000000` | 32 MiB | WAD window (Freedoom IWAD + slack) | Doom session; reclaimed on Doom exit |
| `0x1C4400000` | 8 MiB | Kernel + statically linked modules | resident |
| `0x1C4C00000` | 1 MiB | Kernel + module stacks | resident |
| `0x1C4D00000` | 8 MiB | Kernel heap (registry, job table, UI state) | resident |
| `0x1C5500000` | 16 MiB | **Persistent dataset store** — last completed run + metadata (FW ID, timing basis, capture status) | **survives module switches**; overwritten only by a new run or explicit clear |
| `0x1C6500000` | 4 MiB | Sample ring (active capture job buffers) | capture job; foldable into dataset store on job completion |
| `0x1C6900000` | 8 MiB | Export staging (artifact assembly) | export job |
| `0x1C8000000` | 32 MiB | Doom arena (zone memory, heap) | Doom session; reclaimed on exit |
| `0x1CA000000` | 4 MiB | Display surface, triple-buffered (3 × 1280×960 CLUT8) | resident; ownership passes Home ↔ foreground module |
| `0x1CB000000` | 64 KiB | Log ring (TLV) | resident |
| `0x1CB010000` | 4 KiB | Status page (host-readable) | resident |
| `0x1CB011000` | 4 KiB | Command page (host-writable, `RIG!` magic) | resident |
| `0x1CB020000` | 256 KiB | Cross-context structures (broker mailboxes, input queues) | resident |

Residency contract, stated once and enforced by the table:

- **Always resident:** kernel + module images, stacks, kernel heap (incl. job table), dataset store, display surface, log/status/command/IPC pages.
- **Survives a module switch:** the completed dataset and its job-table entries — reopening the Workbench after Doom must find the previous run intact.
- **Reclaimed on Doom exit:** Doom arena and WAD window (re-brokered from card on relaunch — this is also what makes relaunch-without-reboot meaningful to test).
- A sampling capture and Doom can therefore never alias: Doom's reclaimable regions overlap nothing the Workbench owns, by construction.

---

## 5. Home Shell

- Status bar: FW ID, monotonic clock, heartbeat, USB link state, active-job badge per module.
- Module grid: one tile per registry entry (v0.1: Research Workbench, Doom), letter-tile fallback, status line under each (`IDLE` / `RUNNING` / `RESULT READY` / `FAILED`).
- Input: joystick/D-pad navigate, AF-ON or shutter-half launch, `Q` long-press = reserved return-to-Home chord; Home owns focus whenever no module is foreground.
- Home verbs only: list, open, request-stop, release. Refuses Doom launch while a capture job is `RUNNING`; otherwise switches are unconditional.
- Shutdown entry (Settings-free, it's a Home action): ordered teardown — request-stop foreground module, resolve jobs, unhook input, restore OSD (`0x07 -> 0x17`), flush log ring, exit to stock Service Mode.

Failsafes: module heartbeat stall → kernel kills it, runs `release`, Home reacquires display and input, health entry logged. The camera is never left without a route to Home or stock.

## 6. Kernel Services (deltas from the draft)

Unchanged: task broker, timer (CNTVCT, 24 MHz), command channel (extended with `mod.list`, `mod.launch`, `mod.stop`, `job.list`, `job.result`), safety shell, file broker (`.TXT` visibility, friendly-name mapping). Changed:

- **Display owner** now arbitrate between exactly two surface holders (Home, foreground module) with a reacquire-on-crash path — no general GUI-exclusive app concept.
- **Input manager** fans out per-subscriber queues but guarantees the return chord and focus reversion to Home on any module exit path, clean or crashed — this is what "no stale input from Doom" in the release test leans on.
- **Job table** is new: the only cross-module state besides the dataset store; every capture/export enters it at `QUEUED` and leaves it only via terminal state.

## 7. SD Layout

```
/ (SD root)
  LANTERN.TXT          kernel + modules (loader path, ≤ 8 MiB)
  GAMES/FREEDOOM.TXT   WAD (28,795,076 B)
  DATA/RIGCFG.TXT      clock_hz, descriptors, experiment definitions
  DATA/PWCHnn.TXT      Workbench exports
  LOGS/RIGLOGnn.TXT    log flushes
```

No `APPS/` hierarchy, no `INDEX.TXT` — nothing is discovered or loaded from the card except assets and data.

## 8. The v0.1 Release Test (single, integrated)

One scripted session; pass = all steps in order, on one boot:

1. Boot to Home. Open the Workbench. Run the PWCH baseline/transition/follow-up experiment, inspect the diff (verify a `PARTIAL` sample renders as missing, not zero-change), export the run.
2. Return Home. Launch Doom. Play untethered (E1M1, full button map, golden parity with the standalone build's behavior). Return Home. Relaunch Doom — no reboot required.
3. Return Home. Reopen the Workbench: the previous run and its export record are still available. Run a second capture and verify no stale input events, pending Doom work, or arena residue alter it.
4. Failure isolation: repeat with the WAD renamed (Doom reports the missing asset; the Workbench still runs and exports) and with an induced export failure (export `FAILED`; Doom still launches and exits cleanly).
5. Shutdown check, run separately: ordered exit restores the stock UI, verified against the known-good Service Mode screen.

The memory-layout build check is a precondition: the integrated test only counts as evidence once the region table passes its disjointness proof.

## 9. Milestones

| Gate | Deliverable | Pass condition |
|---|---|---|
| L0 | Kernel services + Home + registry with two stub modules; build-time memory check | Boots to Home, stubs open/close, layout proof green, ordered exit to stock |
| L1 | Doom module through the shell | Golden parity vs the standalone build, relaunch without reboot, missing-WAD path handled |
| L2 | Workbench module: PWCH experiment, diff, capture-status semantics | Complete run with correct COMPLETE/PARTIAL/INVALID rendering; dataset survives a Doom round-trip |
| L3 | Export + job table + failure injection | Full integrated release test passes on one boot; shutdown restores stock UI |

One capability per gate, restore-verify discipline, battery-pull fallback throughout.

## 10. After v0.1: Earning the ABI

The test of whether Lantern becomes the common interface: add a **third tool** — a timing viewer or capture browser — without touching Home's navigation or Doom's build. That module will request things the current services don't offer (read access to the dataset store from outside the Workbench, richer file listing, perhaps a second surface region). Those requests are the measured requirements list for the public ABI. Freeze only then, and only what's been exercised.

---

*Baseline: `op 0x76`, S5 II addresses, FW 3.7; all writes volatile, anchored, and restored; `stp` never targets Device-nGnRnE memory; the video ring is never USB-read; stop on error flags, corrupt output, or failed rollback — preserve evidence before escalating.*

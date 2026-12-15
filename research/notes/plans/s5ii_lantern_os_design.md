# Lumix Lantern OS — Mini-OS Design Specification
## (supersedes the LL-RIG harness draft; LL-RIG instruments become system services)

**Target:** Panasonic Lumix DC-S5 II (`MC8223`), stock FW 3.7, Temporary Service Mode (`04DA2370`)
**Basis:** proven native-Doom execution chain, definitive memory map (T9), OSAL context rule (T10/T11), Port-2 CLUT8 display path, TSK4302 input hook, DFS file I/O
**Principle:** everything is volatile as of now. Battery pull restores 100% stock.
**One-line concept:** a small single-user OS for the camera: a kernel with devices and services, an app ABI, a graphical launcher, and Doom as a first-class app — bootable in one shot from the existing op 0x66 chain.

---

## 1. Architecture Overview

```
+---------------------- apps ----------------------+
|  Launcher (home UI)   Doom/Freedoom   RegEdit     |
|  Console    Captures    Settings    (user .TXT)   |
+--------------------------------------------------+
|                  app ABI (sys table)              |
|  display  input  file-broker  timer  log  health  |
+--------------------------------------------------+
|                Lantern kernel (OSAL ctx)          |
|  task broker  VFS/DFS  OSD owner  cmd channel     |
|  safety shell (anchors, gates, auto-restore)      |
+--------------------------------------------------+
|        instrument services (background)           |
|  regsnap  regdiff  hookcap  framegrab  vdtime     |
|  poke (Class V)  health                          |
+--------------------------------------------------+
| Stage-1 loader (cave, 720 B) -> op 0x66 trigger   |
+--------------------------------------------------+
```

Layering rules mirror the proven OSAL context rule: **only the kernel (op 0x66 / TSK1155, Core 0) calls DFS, DISP masks, and other OSAL APIs.** Apps and services run as raw T-Kernel tasks and talk to the kernel through the ABI — this is the generalization of the BG-task DFS-hang root cause, not a workaround bolted on later.

---

## 2. Boot Chain (unchanged, proven)

1. Host verifies anchors: handler stock word `0xAA0003E4` at `0x11FCF02D0`, cave zeroed, TSK4302 trampoline zeroed, FW identity at `0x10F926000` (`a0 00 38 d5 ...`).
2. Host writes Stage-1 loader + param0 + path via op 0x76 (paced fire-and-forget, verify via uncached `0x4...` alias).
3. Host arms branch `0x17FFFF4C`, sends op `0x66` operand `0x01`.
4. Loader DFS-reads `LANTERN.TXT` (≤3 MiB) into `0x1C4400000`, `dc ivac` + `ic iallu`, stack `0x1C4BFFFF0`, calls `kern_main(size, param0)`, self-restores the handler, resumes stock op 0x66.
5. Kernel boots services, hides camera OSD (OSAL DISP mailbox `0x11DA3ED30`), installs the input hook, and spawns the Launcher. Camera is usable untethered from here.

`rig.py quit` (or the on-camera power-off gesture) performs an ordered shutdown: kill apps, unhook, restore OSD (`0x07 -> 0x17`), flush logs, delete tasks, exit to stock Service Mode. Battery pull = instant full stock at any time.

---

## 3. Memory Map

The entire user-space footprint lives in the 180 MiB shared video ring (idle in Service Mode), respecting the known scratch-map rules (no USB reads of the ring; compositor-recycled slots avoided).

| Cached VA | Size | Purpose |
|---|---|---|
| `0x1C4400000` | 3 MiB | Lantern kernel (loader-fixed base) |
| `0x1C4B00000` | 1 MiB | Kernel + loader stacks (top `0x1C4BFFFF0`) |
| `0x1C4C00000` | 16 MiB | Kernel heap (module data, UI state) |
| `0x1C5800000` | 8 MiB | **App exec slot A** (loaded `.TXT` app image; only one GUI app resident) |
| `0x1C6000000` | 8 MiB | App heap slot A |
| `0x1C8000000` | 4 MiB | Sample ring (instrument services) |
| `0x1C8800000` | 24 MiB | App file-staging / WAD window |
| `0x1C8C00000` | 56 KiB | Kernel + app log ring (TLV) |
| `0x1C8C0F000` | 4 KiB | **Status page** (host-readable) |
| `0x1C8C0F100` | 4 KiB | **Command page** (host-writable, magic `0x52494721`) |
| `0x1C8C10000` | 256 KiB | Sys-ABI shared structures (input queues, broker mailboxes) |
| `0x1C27E0000` | 28.8 MiB | Freedoom WAD window (preloaded or broker-loaded) |

Notes: exact app-slot placement is validated against the compositor-recycling map at first boot probe; anything in the `0x123F2E000`-style recycled bands is not used. All cross-context structures are accessed via uncached `0x4...` aliases or explicit `dc cvac`/`dc ivac`; cached VA = PA + `0x300000000`.

---

## 4. Kernel Services

### 4.1 Task broker
Spawn/kill of raw `tkcretsk` tasks (apps, services) with priority, stack, and affinity settings; raw tasks use `tkslptsk` yields only. Kernel tracks every spawned task and guarantees cleanup on app exit or panic.

### 4.2 VFS / file broker
The single most important service. Apps never call DFS directly; they `sys_file_*` into a mailbox the kernel drains in OSAL context:

- `sys_file_read(path, off, buf, len)`, `sys_file_write`, `sys_file_stat`, `sys_file_list(dir)` — synchronous from the app's perspective; the broker blocking-wakes the requester on completion.
- Visibility constraint inherited from DFS: only `.TXT` is visible, so all artifacts are `*.TXT`; the VFS maps friendly names (`APPS/DOOM`) to on-card paths (`/APPS/DOOM.TXT`).
- This broker is what makes Doom-from-launcher clean: the WAD and saves are just broker calls, instead of the preload choreography the standalone build needed.

### 4.3 Display server
Owns the Port-2 CLUT8 surface: 1280×960, stride 1280, 720×480 visible window, triple-buffered, cached-alias writes + `dc cvac`, ≥4 Hz repaint budget to outrun the 2 Hz `0xFA` clear. A focused GUI app gets an exclusive surface descriptor (base, geometry, palette anchors: `0xE0` black, `0xFF` white, `0xF8` yellow, `0x8F` red, `0x8D` green — the full photo-LUT stays banned). Camera OSD is hidden/shown by the kernel from OSAL context only; raw DISP MMIO latches are banned (bit-21 crash precedent).

### 4.4 Input manager
Owns the single TSK4302 hook (Site A `0x11D0ABA10` / Site B `0x11D0ABB80` stock-word verification, edge-word driven — never skipping `0x1D0AACC0`, the stale-held regression). Produces press/held/release events into per-subscriber queues. Focus arbitration: Launcher owns input at the home screen; a running app gets exclusive input; `Q` long-press is the reserved "return to Launcher" chord. Dials arrive when T2 (TSK2265/TSK4283 `0xEE000` decode) closes.

### 4.5 Timer and clock
CNTVCTEL0-based monotonic clock; rate comes from `clock_hz` in config (**24,000,000**, T8 confirmed live 2026-11-27). Services: `sys_ticks`, `sys_sleep_ms`, periodic timers for UI repaint and health.

### 4.6 Command channel (USB)
Same 64 B command page (`0x1C8C0F100`, `RIG!` magic, seq, CRC) + mirrored status page as the harness draft, extended with OS verbs: `app.list`, `app.launch DOOM`, `app.kill`, `svc.enable regsnap`, `fs.pull manifest`, plus the existing instrument verbs. `rig.py` keeps dry-run/`--execute` gating and `dev.reset()` recovery.

### 4.7 Safety shell
Boot-time anchor audit; stock-word checks for every hook; `poke` remains double-gated (expected-stock match, whitelist, auto-restore); health service watches `PWEF/PWXF`, IRQ error blocks, heartbeat, and ring overruns; on trip: kill experiment, global unhook, emergency log flush, freeze heartbeat with diagnostic in the status page for `rig.py recover`.

---

## 5. App Model and ABI

### 5.1 App image format

Apps are `.TXT` files in `/APPS/` with a 64 B manifest header prepended:

```
+0x00 u32 magic       'LAPP'
+0x04 u32 abi_ver     1
+0x08 u32 entry_off   code entry relative to image base
+0x0C u32 flags       bit0 GUI-exclusive, bit1 wants-WAD, bits8-15 category (1=games, 2=tools)
+0x10 u32 image_len
+0x14 u64 sha256[4]   (truncated)
+0x24 char name[32]
+0x44 char desc[...]  (to 64 B... extended header allowed, padded to 256 B)
```

`sys_file_list("/APPS")` enumerates apps. **OPEN:** a true DFS readdir depends on one unprobed opcode in the `dfsapiex.c` 90-entry jump table — until verified, an on-card `APPS/INDEX.TXT` (name per line) is the launcher source.

### 5.2 Sys ABI

Fixed jump table at kernel base + `0x100`, `bl`-callable, ABI-stable per `abi_ver`:

```
sys_yield()                      raw tkslptsk short yield
sys_ticks() -> u64               CNTVCT
sys_clock_hz() -> u32
sys_log(tag, fmt...)             -> log ring
sys_disp_acquire() -> surf*      GUI-exclusive apps
sys_disp_commit(rect)            dc cvac the dirty region
sys_disp_release()
sys_input_open/qeuepoll/close
sys_file_read/write/stat/list    brokered (kernel OSAL ctx)
sys_mmio_read32(addr)            whitelisted ranges
sys_mmio_write32(addr, val)      Class V gate inside (lauuncher never exposes)
sys_heartbeat()                  app liveness to health svc
sys_exit(code)                   ordered return to Launcher
```

### 5.3 App lifecycle

`Launcher select -> kernel validates manifest + SHA -> broker loads image to app slot A -> dc ivac + ic iallu -> spawn raw task at entry -> app runs (exclusive display/input if flagged) -> sys_exit: kernel unhooks app resources, reclaims slot and heap, re-arms Launcher display/input, re-renders home.` One GUI app at a time; background services are unaffected. App crashing (heartbeat stall) triggers the same cleanup path plus health report; the camera is never left without a route back to the Launcher or stock.

### 5.4 Doom as an app (keeps all current functionality)

- `DOOM.TXT` is adapted with a thin shim: its direct DFS calls become `sys_file_*` (this also retires the BG-task DFS workaround), its own TSK4302 hook is replaced by `sys_input_*` (the kernel hook is the same one, so behavior is identical), its display writes go through the acquired surface, and `sys_exit` replaces the DISPQ-to-service-mode path with return-to-Launcher.
- The WAD is broker-loaded into the WAD window on first launch (no more host-side 28-chunk preload), validated (`IWAD`, 3,163 lumps), and Freedoom runs exactly as the standalone build: 720×480 render path, native buttons, GR1 AF-box hide inherited from the kernel's OSD owner, clean exit.
- **Golden regression test:** launching Freedoom from the Launcher and playing untethered must behave identically to the standalone 358,000-byte build — E1M1, D-pad/AF-ON/Shutter/MENU/Q/PLAY/DISP all working, OSD restore on quit.
- The standalone launch path (direct op 0x66 -> DOOM.TXT) stays in the tree for A/B debugging, documented as the minimal-boot fallback.

---

## 6. The Shell UI

### 6.1 Home screen (Launcher)

- **Top status bar:** FW ID, monotonic clock, heartbeat dot, active services as small glyphs, USB link state.
- **App grid:** icons (24×24 CLUT8 sprites from a shared sheet, or letter-tiles fallback) with name under each; category tabs — **Games** (Doom/Freedoom first), **Tools** (RegEdit, Console, Captures, Settings). Info panel for the highlighted app (size, SHA, description from manifest).
- **Footer:** key hints (`◆ select / Q back / DISP osd / PLAY console`).
- Navigation: joystick or D-pad; AF-ON/shutter-half to launch; Q from anywhere unwinds to home (or exits an app to home via the reserved chord).

### 6.2 Built-in tool apps

- **RegEdit:** the register browser from the harness spec — descriptor tree (SEN/SRO/PWCH/P2M/DISP), live hex+bitfield views, changed-byte highlighting, 16-entry watch list.
- **Console:** tail of the log ring; service event filter.
- **Captures:** frame grabs, hook captures, vdtime datasets with SHA and flush state.
- **Settings:** clock rate, UI scale, service toggles, shutdown/exit-to-stock.

Screens render with the embedded 8×8 font and verified palette anchors; repaint logic is centralized in the display server so apps can't forget `dc cvac`.

---

## 7. Instrument Services (unchanged specs, now kernel-resident)

`regsnap`, `regdiff`, `hookcap` (config-frequency targets only), `framegrab`, `vdtime`, `poke` (double-gated), `health` — same whitelists, sample-record format, and target policy as the LL-RIG draft, but registered as always-available services controlled from USB (`svc.*`), the Console app, or scripted experiments. Service data lands in the sample ring and exfils via the broker as `RIG*.TXT` artifacts.

---

## 8. Config and SD Layout

```
/ (SD root)
  LANTERN.TXT          kernel (loader path)
  APPS/INDEX.TXT       app index until DFS readdir is proven
  APPS/DOOM.TXT        Freedoom build (ABI-shimmed)
  APPS/REGEDIT.TXT, CONSOLE.TXT, ...   (later; may ship inside kernel first)
  GAMES/FREEDOOM.TXT   WAD (28,795,076 B)
  DATA/RIGCFG.TXT      clock_hz, descriptors, watch lists, experiments
  LOGS/RIGLOGnn.TXT, CAPTURES/RIGFRMnn.TXT ...
```

`RIGCFG.TXT` keeps the descriptor/experiment mini-language from the harness draft.

---

## 9. Milestones

| Gate | Deliverable | Pass condition |
|---|---|---|
| K0 | Kernel + display/input services + Launcher | Boots to home screen, 10 min stable, ordered exit to stock with OSD restored |
| K1 | File broker + app loader | A hello-app `.TXT` loads, draws, exits to Launcher; broker read/write verified against card contents |
| K2 | **Doom from Launcher** — golden test | Freedoom launches from the Games tab, plays untethered identically to the standalone build, exits to Launcher, relaunches without reboot |
| K3 | ABI freeze + RegEdit/Console | Live register browsing untethered; log console working |
| K4 | Instrument services on kernel | regsnap survey answers the PWCH-live question; regdiff across a state change |
| K5 | hookcap + framegrab + vdtime | Config-path recipe capture; one decoded frame; timing dataset (post-T8) |
| K6 | USB parity | Every shell function also scriptable from `rig.py`, incl. induced `dev.reset()` mid-session |

Each gate is one capability at a time, restore-verify discipline, battery-pull fallback — as with the M-gates.

---

## 10. Constraints and Honest Limits

- One GUI app resident; no multitasking window system (single-owner display is deliberate — the plane is a scarce, compositor-managed resource).
- Apps run on Cores 0/2 with the RTOS; the Core-3 Linux side remains untouched (the Linux pivot is a separate, open research thread).
- No persistence found yet: every boot is service-mode + USB trigger; no SD autoload exists yet sadly.
- Dials unresolved until T2; timing precision is fixed at 24 MHz (T8 complete); audio T13 is complete (2ch clean SFX).
- Service-mode ceiling for recording-path observation unchanged: if the Phase-1 REC probe shows recording is impossible in service mode, recording-mode register recipes come from offline table extraction, not live tracing.

---

*Baseline: `op 0x76`, S5 II addresses, FW 3.7; all writes volatile, anchored, and restored; `stp` never targets Device-nGnRnE memory; the video ring is never USB-read; stop on error flags, corrupt output, or failed rollback — preserve evidence before escalating.*

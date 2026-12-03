# Lightbulb Recorder UI — build plan

**Scope:** a Lightbulb module that controls and displays the Neon recorder core.  
**Non-goal:** stock-camera menu integration or a persistent boot UI.

---

## 1. Why a UI at all

The recorder can run headless. The UI adds:

- mode selection without rebuilding the payload;
- clear start/stop and error state;
- live rate/frame/queue visibility during bring-up;
- a way to validate that the recorder is actually writing;
- a safe post-run summary for tests.

It is a **control surface**, not a frame sink.

---

## 2. Architecture

```text
Lightbulb kernel / home shell
        │
        ├── mod_recorder (UI)
        │      │ commands / snapshot
        │      ▼
        │   recorder_control (seqlock + command bits)
        │      ▲
        │      │ status
        └── recorder task (OSAL / op-0x66)
               │
               ├── frame source (mock or PWCH lease)
               ├── encoder (uncompressed S5RAW first)
               ├── container (S5RAW)
               └── DFS sink (64 KiB chunks)
```

### Ownership

| Component | Owner |
|---|---|
| Display, input, module lifecycle | Lightbulb |
| Control block | shared, fixed memory |
| Frame path, encoder, container, DFS | recorder task |
| Mode registry | shared, immutable |
| Status/log file | UI or recorder, small writes only |

The UI never owns the frame pool or `DFS_Write` for payloads.

---

## 3. Control block

`contracts/recorder_control.h`:

- `neon_ui_status` — state, mode, file, elapsed, frames, bytes, drops, queue,
  write rate, last error, free/valid, flags.
- `neon_ui_control` — seqlock, command bits, requested mode.
- UI: `neon_ui_submit`, `neon_ui_request_mode`, `neon_ui_snapshot`.
- Recorder: `neon_ui_take_commands`, `neon_ui_take_mode`,
  `neon_ui_status_begin/end`.

Seqlock rules:

- writer increments `seq` to odd, writes, increments to even;
- UI retries `neon_ui_snapshot` a bounded number of times;
- command bits are `__atomic_fetch_or` / `__atomic_exchange_n`;
- no pointers in the status block.

---

## 4. Module design

### `mod_recorder.c`

Use `mod_settings.c` as the template:

- `.start`: acquire display/input; init local view; render.
- `.tick`: poll input; update local state; refresh at 5–10 Hz; no blocking DFS.
- `.request_stop`: send STOP; do not allocate/free in the path.
- `.get_status` / `.get_summary`: state and current mode.
- `.release`: release display; do not kill the recorder task.

Services: `SVC_DISP | SVC_INPUT | SVC_FILE_WRITE` (small status log only).
Do not request `SVC_CAPTURE`; the UI does not touch registers.

### Registry

Add to `kernel/kern_main.c`:

```c
&g_mod_recorder,
```

and declare it in `include/lantern_mod.h`.

### Home screen

The existing home card will show:

- name: `RECORDER`
- category: `SYSTEM`
- status: READY / REC / ERROR
- summary: mode + rate + time

No home-shell rewrite needed.

---

## 5. Screens

### 5.1 Main status

Header: `RECORDER` + state badge (`READY`, `ARMED`, `REC`, `STOP`, `ERROR`).

Cards:

1. **Mode** — `1080p12 23.98`, `2K12 23.98`, etc.
2. **Time** — elapsed, frames, file name.
3. **Rate** — measured MB/s, queue depth, dropped, short writes.
4. **Storage** — bytes written, free/unknown, segment, card present.
5. **Error** — last error text, recovery hint.

Footer: `SET: Start/Stop  L/R: Mode  U/D: Select  Q: Back  DISP+Q: Home`.

When recording: red `REC` block, blinking at 1 Hz; a large elapsed timer.

### 5.2 Mode select

List every `neon_mode` with:

- id, raster, fps, codec, host status, live status;
- only `PASS` host modes are selectable for the first camera test;
- `UNTESTED` modes show a warning and require a second confirm;
- never show a mode as live-proven unless the registry says `PASS`.

Controls: Up/Down select, SET choose, Q cancel.

### 5.3 Diagnostics

- queue depth / capacity;
- max write latency;
- dropped/short writes;
- last 8 errors;
- card speed test (small 4 MiB file; optional);
- recorder core version and file format version;
- no raw MMIO, no register writes.

### 5.4 Stop / error

- STOP requires a confirm if recording.
- ERROR shows: code, text, frames written, file name, “battery pull safe” note.
- RECOVER sends `NEON_UI_CMD_RECOVER`; implementation may be unsupported on camera;
  the UI must display `UNSUPPORTED`, not fake success.

---

## 6. Task model

### Phase A — sequential, safe

1. UI selects mode, arms, starts.
2. UI requests recorder start.
3. Recorder runs in the proven op-0x66/OSAL context for a bounded run.
4. UI may be unavailable during the run; it can display a “recording” screen
   only if the recorder yields, otherwise it must not pretend to be live.
5. After stop, UI reads status and shows the result.

This is the first implementation. It is enough to validate mode/start/stop and
the status block.

### Phase B — concurrent, gated

Requirements:

- a dedicated OSAL task or a proven existing idle task;
- 64 KiB write/readback from that task;
- 24-frame recording from that task;
- no DFS from UI;
- watchdog and stop path.

If the task gate fails, keep Phase A. Do not use `TSK4302` or raw `tk_cre_tsk`.

---

## 7. Status/log file

Optional small file:

```text
\RECSTAT.TXT
```

Written at start and stop only, one short block. Use `file_write`, not a
high-rate fd. Do not write per frame. If the file service blocks, the UI must
show `LOG FAIL`, not hang.

The authoritative recorder output remains the S5RAW file; the status file is
diagnostic only.

---

## 8. Input map

| Input | Action |
|---|---|
| Up/Down | select row / mode |
| Left/Right | change mode |
| SET | arm / start / stop / confirm |
| PLAY | optional: mark / diagnostics |
| Q | back / cancel |
| DISP+Q | home chord (existing shell) |
| REC | optional: direct start/stop, after a confirm |

Do not map REC to start without a confirmation; accidental recording is worse
than an extra keypress.

---

## 9. Display and theme

Reuse the existing `lantern_theme_t` and `kern_disp_*` calls. Do not hardcode
colors or use direct port-2 writes.

Screen is 720×480-class; existing modules use:
- header 720×46;
- body cards;
- footer 720×46.

Use `disp_draw_text_ex` 1×2 for labels and 2×2 for the state/timer.

---

## 10. Error handling

The UI must treat these as terminal until cleared:

- `NEON_ERR_IO` — card/write failure;
- `NEON_ERR_TIMEOUT` — no progress;
- `NEON_ERR_OVERFLOW` — queue full;
- `NEON_ERR_CORRUPT` — source metadata;
- `NEON_ERR_UNSUPPORTED` — recover/mode.

Display:

```text
ERROR 0xFFFFFFFD
write timeout
frames 12  file \REC00003.BIN
Battery pull is safe. Recover the file on host.
```

Never auto-restart after an error.

---

## 11. Build integration

Add:

```text
modules/mod_recorder.c
kernel/kern_recorder.c        (control implementation / glue)
include/lantern_recorder.h    (optional local header)
```

Update:

```text
include/lantern_mod.h         extern g_mod_recorder
kernel/kern_main.c            registry entry
Makefile                      object list
host_test/lantern_host_test.c  mock control/UI test
```

Build:

```bash
cd src/s5ii_lantern
make build/BULB.TXT
```

`make test` needs `freedoom1.wad`, which is not in this zip.

---

## 12. Milestones

| Milestone | Deliverable | Pass |
|---|---|---|
| U0 | Control header + mock state machine | host unit test passes |
| U1 | `mod_recorder` status screen with mock backend | renders, input works, no blocking |
| U2 | Sequential arm/start/stop with real recorder | 24 frames + status after stop |
| U3 | Mode selector + registry status | no unproven mode selectable as PASS |
| U4 | Error/diagnostics screen | forced I/O timeout displays safely |
| U5 | Concurrent live UI gate | OSAL task writes 24 frames while UI ticks |
| U6 | Camera integration | real 1080p/2K file + UI status |

Do not merge U5 into U2. It is a separate task-context proof.

---

## 13. Non-goals

- stock camera menu / physical REC integration;
- persistent boot autoload;
- NAND/EEPROM/sensor writes;
- frame data through the UI/broker;
- 4K/5.7K RAW to SD;
- a production CinemaDNG viewer.

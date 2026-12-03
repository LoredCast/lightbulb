# UI test plan

---

## H0 — Host control block

- [ ] `recorder_control.h` compiles C99 with `-Wall -Wextra`.
- [ ] Mock state machine: OFF→ARMED→RECORDING→DONE.
- [ ] Snapshot is never torn under a writer loop.
- [ ] Command bits are consumed exactly once.
- [ ] Error latch survives until `CLEAR_ERR`.

## H1 — Module render/input

- [ ] `mod_recorder` starts and draws the status screen.
- [ ] Up/Down changes selection.
- [ ] Left/Right changes mode.
- [ ] SET starts/stops with mock backend.
- [ ] Q returns home; DISP+Q still works.
- [ ] No display commit longer than one frame period.
- [ ] No file/DFS call from `tick`.

## H2 — Mock recorder

- [ ] REC blink at 1 Hz.
- [ ] elapsed timer increments.
- [ ] frames/MB/s/queue update from status.
- [ ] forced `NEON_ERR_TIMEOUT` shows ERROR and a safe message.
- [ ] STOP during recording reaches DONE, not a hang.
- [ ] `RECOVER` unsupported is displayed honestly.

## H3 — Mode selector

- [ ] Only `PASS` host modes are selectable as first camera candidates.
- [ ] `UNTESTED` modes show a warning and require confirm.
- [ ] `FAIL`/`DEGRADED` cannot be armed.
- [ ] Mode id/rate match `modes.json`.

## C0 — Sequential camera UI

- [ ] UI arm/start with fixed mode.
- [ ] Recorder runs headless for 24 frames.
- [ ] UI shows correct post-run frames/bytes/file.
- [ ] No display/input interaction with DFS during the run.

## C1 — Sequential 10 s

- [ ] 10 s 1080p/2K file validates on host.
- [ ] UI post-run status matches host validator.
- [ ] error/stop path recovers.

## C2 — Concurrent live UI gate (only after OSAL task proof)

- [ ] dedicated OSAL task writes 64 KiB + readback.
- [ ] 24 frames while UI ticks.
- [ ] UI snapshot never blocks > one frame period.
- [ ] no DFS call from UI.
- [ ] if the gate hangs, abandon concurrent mode; do not ship it.

## C3 — Fault display

- [ ] card removal / zero progress shows ERROR.
- [ ] no auto-restart.
- [ ] battery pull safe.
- [ ] status file, if written, is optional and does not block.

## C4 — Build

- [ ] `make build/BULB.TXT` succeeds.
- [ ] payload size fits the H1 cave/loader limit.
- [ ] host regression test passes (WAD provided externally).

## Pass rule

A UI feature is not PASS unless the recorder produces a file with a validator
hash. A pretty screen with no file is not a recording.

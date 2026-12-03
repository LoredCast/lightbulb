# `mov_test mov rec start raw` — Safety Plan (Planning Only)

**Status:** read-only planning task. No camera, USB, PTP, service command, or write was performed. No repo files were modified.

**Body:** Panasonic DC-S5 II / DC-S5M2 (`MC8223`), firmware 3.7.

**Command under test:** `mov_test mov rec start raw`; stop with `mov_test mov rec stop`.

**What it does:** real `RecStart` with recorder mode `0x3E5` (RAW-class, `+0x14 = 5`, 1989 Mbps, 29.97p). The traced REC_FS path is DFS/SD-oriented, but the event-4 consumer and exact output volume are not fully traced. The event-4 handler `0x1F84A090` dispatches on mode `+0x90`; the `raw` branch leaves it at 0, so it takes the default codec path, not the explicit RAW branch. The raster is C4K/UHD-class or 5.7K-class, unresolved; recorder acceptance is unproven.

**Scope:** a full 1989 Mbps recording is a NO-GO on SD (248.6 MB/s vs ~90–110 MB/s camera path). This plan is for a short recorder-acceptance probe only, and only after Gate S.

**Recorder behavior:** `RecStart` return 0 means **queued**, not accepted; `[success] Rec Start complete` is not acceptance evidence. The media path requires a **10-second reserve (~2.49 GB)** and a **~374–520 MB buffer margin**. On a slow card, expect backpressure, then `Buffer Full!!!` and a controlled `Layer Stop!!!`; a blocking `DFS_Write` or the 100 ms × 10000 open-retry loop can hang. There is no preallocation; an interrupted file can lack the final `moov`. `0x3E5` has **no master quality record**, so a recorder lookup may assert. `doBootActivate` waits with `TMO_FEVR` (infinite); a failed RAW codec boot could hang the camera.

---

## 0. Bottom line and hard stop

This is a real recording test, not a log-only command. It starts an untested recorder mode at **1989 Mbps = 248.6 MB/s**, which is **2.76×** the V90 minimum sustained-write floor. The card, recorder, service-mode RTOS, and filesystem are all in the blast radius. The test can be made *bounded* and *recoverable*, but it cannot be made absolutely safe.

### Gate S — mandatory shell-transport gate (NO-GO if failed)

`mov_test` is an **HJ Shell command**, not a USB PTP property. The shell transport is **not proven**:

- UART (possibly `serial1` at 115200 8N1, via test points) is one possibility.
- CDC-ACM (`/dev/ttyGS` on the camera side; a host-side `/dev/ttyACM*` is not automatically the shell) is another.
- 04DA:2370 FunctionFS/vendor framed ops (`ff/a0/b0`) are what the existing host tooling uses; those carry framed vendor opcodes, **not** an interactive text shell.

**Hard stop:** do not send `mov_test` until the exact transport is identified and a harmless read-only shell command has returned a prompt, with output captured, and with no camera-state change. At minimum:

1. `help` returns the command list and the prompt returns.
2. `echo PREFLIGHT_OK` echoes and the prompt returns.
3. `ls` (optional, read-only) lists a directory and the prompt returns.

If the only host-visible channel is the 04DA:2370 FunctionFS/vendor-op interface, and no interactive HJ Shell prompt can be demonstrated, **`mov_test` may be unreachable**. That is a NO-GO — not a reason to guess, tunnel ASCII into a bulk endpoint, or install a volatile shell bridge. Bridging to the shell through `op 0x66`/a cave is a different code-execution experiment with higher risk.

---

## 1. Preflight checklist

Use this as a gate list. Record the measured value and initials for every line. Any unchecked or failed item is a NO-GO.

### 1.1 Authority, scope, and loss acceptance

- [ ] One run of the exact command on the exact body, with date/time, operator, safety watcher, and card serial.
- [ ] Two-person rule: operator plus a safety watcher who can call STOP and who controls the stopwatch/power.
- [ ] The body is owned or the owner has accepted the risk; it is not a rental/loaner.
- [ ] The card is expendable and contains **no important data**.
- [ ] The operator accepts that service mode and an unsupported recording mode may affect warranty.
- [ ] No other experiment, code patch, firmware update, or menu exploration is planned in the same session.
- [ ] One raw attempt per session; no “just one more” retry after any anomaly.

### 1.2 Shell transport (Gate S — hard stop)

- [ ] The exact host interface is identified: UART, CDC-ACM, or FunctionFS/vendor framed ops.
- [ ] Evidence is recorded: `lsusb -v -d 04da:2370`, `ls -l /dev/ttyACM* /dev/ttyUSB*`, `dmesg | tail -50`, interface class, driver, baud/line settings.
- [ ] An interactive prompt is visible.
- [ ] `help` succeeds and returns to the prompt.
- [ ] `echo PREFLIGHT_OK` succeeds and returns to the prompt.
- [ ] `ls` (read-only) succeeds and returns to the prompt, if available.
- [ ] The command terminator is proven (CR vs LF; no stray characters).
- [ ] Transcript is captured with timestamps; `help` is repeated twice and remains stable.
- [ ] No state change: anchors and EEPROM mirror unchanged; no new file; no recorder event; no settings change.
- [ ] If only PTP-like framed ops are available and no text prompt exists: **STOP. NO-GO.** `mov_test` is not a PTP property and must not be guessed at.

Do **not** use `rd`, `wr`, `script`, `xmodem`, `keytest`, `sfwmode`, `smu`, `dfs`, `rec_test`, `rec_mode_ctrl`, `hdmi_raw`, `sethosttrue/false`, or any `mov_test ... start` command during the shell proof. Use only `help`, `echo`, and `ls`.

### 1.3 Camera identity, firmware, and service state

- [ ] Model is DC-S5 II / DC-S5M2 (`MC8223`), not S5 IIX or another body.
- [ ] Serial number recorded from the label and/or `lsusb -v`; matches the body.
- [ ] Firmware is 3.7. Verify in stock mode with read-only PTP `GetDeviceInfo` (`python3 s5ii_usb_check.py --ptp-list`, 04DA:2382) or the camera’s version display; record `DeviceVersion`.
- [ ] Service mode is `04DA:2370`; `lsusb -d 04da:2370` is stable across three checks over 30 s; `dmesg` has no USB errors.
- [ ] Direct USB-C port, known-good cable, no hub, strain relief; no repeated hot-plug.
- [ ] Service link and shell transport are independent, or the plan explicitly accepts that a shell hang may also kill the service link.

### 1.4 Restoration state (do not assume “it was restored earlier”)

- [ ] Stock handler word: `*(u32 *)0x1_1FCF_02D0 == 0xAA0003E4`.
- [ ] TSK4302 site A: `*(u32 *)0x1_1D0A_BA10 == 0x97FFFCAC`.
- [ ] TSK4302 site B: `*(u32 *)0x1_1D0A_BB80 == 0x97F09EBC`.
- [ ] Cave `0x1_1FCF_0000..0x1FCF_02CF` matches the 720 B baseline hash. **Zero is not a stock oracle:** clean `SVCWIN.BIN` is zero, but `SVCWIN_raw.BIN` has 495/720 nonzero bytes. If clean stock bytes are unknown, do not install a hook; for a recording probe, do not touch the cave.
- [ ] Service link works for read-only anchor reads (same three 4-byte op-0x48 reads used by the project’s `rig.py` preflight).
- [ ] If any anchor or cave check fails: battery pull ≥5 s, re-enter clean service mode, re-check. Do not proceed on a mismatch.

### 1.5 EEPROM baseline (read-only comparison only)

- [ ] Baseline `EEPOW.BIN` is available: `research/evidence/readonly_dumps_2026-11-28/EEPOW.BIN`, SHA-256 `41f253139e1993acc13fa8e623b657bc3933e1af154794f47903ccebd96f523a`.
- [ ] Choose **one** baseline and record it:
  - **As-found baseline:** `0x1_0F81_F0C6 = 0x0006` (MOV), `0x1_0F81_FB7E = 0x013A`, `0x1_0F81_FB80 = 0x0167` (ProRes HQ residue).
  - **Stock-reset target:** if you first run the stock menu Reset, verify `active_fmt=6`/quality `0x0138`. Clearing `0xFB80` by stock Reset is `[INFERRED/UNKNOWN]`; record whatever value remains as the new baseline.
- [ ] Do not require both `0x0167` and `0x0138` simultaneously. The mirror must match the chosen baseline exactly.
- [ ] The baseline is for comparison, not for restore-by-write.

### 1.6 Power and charger

- [ ] Genuine DMW-BLK22 battery, ≥90%, no swelling, no damage, clean contacts; record percentage.
- [ ] Battery is known-good and has previously powered a normal movie recording.
- [ ] Charger is disconnected during the test. Prefer battery-only.
- [ ] If using a dummy battery/AC adapter: official model for the S5 II, correct polarity/voltage, secure strain relief, and no improvisation. Do not combine an unknown dummy battery with the USB data link.
- [ ] Power save, sleep, auto power-off, and economy modes are OFF.
- [ ] Spare known-good battery is available but not hot-swapped during the run.

### 1.7 Thermal and environment

- [ ] Ambient 18–25 °C; humidity <70%; no condensation.
- [ ] Camera has idled ≥30 min since the last recording; body and card are at room temperature.
- [ ] Fan intake/exhaust unobstructed; camera not on a soft surface; no direct sun.
- [ ] IR thermometer or hand check: body/card <35 °C at start.
- [ ] Abort thresholds stated: card/body noticeably hot, camera temperature warning, or card >45 °C.
- [ ] No flammable clutter; a small dry-powder/CO2 extinguisher is within reach if the battery is suspect.
- [ ] Camera on a sturdy tripod/table; plate locked; strap removed or secured; cables strain-relieved; card/battery doors closed.

### 1.8 SD card

- [ ] SDXC, 64 GB minimum (128 GB preferred), UHS-II, V90, exFAT.
- [ ] Measured sustained write ≥250 MB/s for a 2 GB test (≥260–280 MB/s preferred), using a UHS-II reader on a USB 3.x port. A short burst or a “read up to 300 MB/s” label is not enough.
- [ ] Known-good: has previously recorded and read back a normal clip in this camera.
- [ ] Expendable: no important data; serial/label photographed.
- [ ] Counterfeit check: authorized source, capacity verified with `f3probe`/`h2testw` or a full-card write/read verify; no marketplace “bargain” card.
- [ ] Full format in the camera (not the host), exFAT; record format type and free space.
- [ ] Free space ≥32 GB after format; one card only, in slot 1; slot 2 empty.
- [ ] Camera recognizes the card with no error; a normal baseline clip plays back.

### 1.9 Card reader, host, and imaging

- [ ] UHS-II card reader (not a UHS-I reader), USB 3.x, known-good cable/port.
- [ ] Host tools present: `lsusb`, `dmesg`, `python3` + pyusb, `dd`, `sha256sum`, `losetup`, `mount`, `fsck.exfat`, `ffprobe`, `mediainfo`.
- [ ] Desktop auto-mount/auto-repair is disabled before inserting the test card.
- [ ] Imaging destination has free space ≥ card capacity + 10%; if not, attach a dedicated drive. Do not image a 64 GB card onto a 57 GB free filesystem.
- [ ] `fsck.exfat -n` works on a loop device; read-only mount policy is understood.
- [ ] Host is on battery/UPS, sleep disabled, clock synchronized; logs go to a scratch directory outside the repo.

### 1.10 Camera settings

- [ ] Movie mode: MOV, 29.97p, stock 4K/150 Mbps profile (or another stock MOV profile).
- [ ] Quality is a stock value; no ProRes/RAW setting left over from earlier work.
- [ ] Focus: MF; stabilizer OFF; lens/body cap on; OIS OFF if a lens is fitted.
- [ ] Fan: AUTO; HDMI OFF; Wi-Fi OFF; Bluetooth OFF; proxy OFF; no tethering/live-view stream.
- [ ] Audio: OFF or internal only; no external mic/headphone cable.
- [ ] Card slot: slot 1 only; relay/backup recording OFF.
- [ ] Date/time/time zone correct for log correlation.
- [ ] Baseline settings recorded in the run log.

### 1.11 Baseline recording (strongly recommended)

- [ ] One still photo succeeds.
- [ ] One 5 s stock 4K/29.97p MOV clip starts and stops normally.
- [ ] Playback on camera succeeds; file appears on host; `ffprobe` parses it; clean stop/finalize.
- [ ] Card reader path, imaging command, and hash command are rehearsed on this baseline file.
- [ ] If the baseline fails, NO-GO; fix the card/reader/settings before any raw test.

### 1.12 Recovery kit and time limit

- [ ] Stopwatch/phone timer; phone screen recording of camera + host clock (optional but useful).
- [ ] Battery-pull access rehearsed with camera OFF; battery door works; no tools required under pressure.
- [ ] Known-good spare battery, known-good card, UHS-II reader, external imaging drive.
- [ ] `fsck.exfat`, `dd`/`ddrescue`, and a second copy destination available.
- [ ] Recovery tree printed/visible; safety watcher briefed.
- [ ] Time limit: target recording **3.0 s**; hard cap **5.0 s**; total service session ≤10 min; one raw attempt only.

---

## 2. Exact test sequence

All commands below are **planned**; none were executed for this plan.

### Phase A — Setup and proof (no recording)

1. **Stock-mode identity check.** With the camera in stock mode, connect USB and run read-only `python3 s5ii_usb_check.py --ptp-list` (04DA:2382). Record model, `DeviceVersion` (must be 3.7), and serial. Disconnect.
2. **Prepare card.** Insert the expendable card in slot 1; format in camera to exFAT; record free space; run the baseline still + 5 s stock clip; verify playback and host read. Leave the baseline file on the card.
3. **Enter service mode.** Power OFF. Hold **PLAYBACK + AF-ON** while switching power ON. Confirm `lsusb -d 04da:2370`; wait 10 s; repeat three times over 30 s. Check `dmesg`.
4. **Verify service anchors.** Use the project’s read-only anchor path (`rigctl up`/`rig.py` preflight reads, or the verified op-0x48 reads) to confirm `0xAA0003E4`, `0x97FFFCAC`, `0x97F09EBC`, and zero cave. If mismatch: battery pull, clean service mode, repeat; if still mismatched, STOP.
5. **Verify EEPROM baseline.** Read-only peek `0x1_0F81_F0C6`, `0x1_0F81_FB7E`, `0x1_0F81_FB80`; compare to baseline. Do not write.
6. **Prove the shell (Gate S).** Open the exact shell transport. Send a newline; confirm prompt. Send `help`; capture output and prompt. Send `echo PREFLIGHT_OK`; capture. Send `ls` (optional); capture. Repeat `help` once. If the prompt does not return, or the transport is only 04DA:2370 framed vendor ops, **STOP — NO-GO**.
7. **Re-check state after shell proof.** Anchors and EEPROM mirror unchanged; no new file; no recorder event; no settings change. If anything changed, STOP.
8. **Final go/no-go read-back.** Operator and watcher read the exact command aloud: `mov_test mov rec start raw`. Confirm spelling, spaces, lower case, and line terminator. Confirm stop command: `mov_test mov rec stop`. Start the timer/phone recording.

### Phase B — Raw run (timed)

9. **T0: send start once.** Type exactly `mov_test mov rec start raw` and send. Record the wall-clock time and shell echo.
10. **T0 + 1.5 s: verify start.** Expect a shell prompt/return, recorder event ID(s) from the callback, a REC indicator, and card-access activity. If there is an error return, no indicator, or no event by 2.0 s: **ABORT A1/A2**.
11. **T0 + 1.0–2.0 s: verify growth proxy.** If recorder telemetry reports bytes, require >0 by 1.0 s and growth by 2.0 s. Otherwise use REC indicator + card-access LED. Do **not** run `ls`/`df` on the camera during recording.
12. **T0 + 3.0 s: send stop once.** Type exactly `mov_test mov rec stop`. Record time.
13. **Stop + 2.0 s: verify stop.** Expect stop event/prompt, REC indicator off, and card-access LED eventually idle. If no acknowledgement by 2.0 s: resend stop once; if still no stop, go to **R2**.
14. **Stop + 20 s: wait for finalization.** Do not power off while the card LED is active. Wait at least 20 s after stop, and at least 10 s after the LED goes idle. Do not send other commands.
15. **Power off normally.** Move the power switch OFF; wait for screen off and lens retract. Do not remove the card while the LED is active.
16. **Remove card.** Only after full power-off. Photograph the card and camera state.

### Phase C — Evidence and recovery check

17. **Image the card before mounting or repairing.** Connect the UHS-II reader; `lsblk`; unmount any auto-mount; `blockdev --setro /dev/sdX`; `dd if=/dev/sdX of=/scratch/card.img bs=4M conv=noerror,sync status=progress`; `sha256sum`. If read errors: use `ddrescue` and keep the log. Never repair the original card.
18. **Filesystem check on the image copy.** `losetup -r -f --show card.img`; `fsck.exfat -n /dev/loopX`. If errors: make a second copy and repair only the copy (`fsck.exfat -y`). Mount the copy read-only; never mount the original read-write.
19. **Check the file.** `stat -c '%n %s' CLIP.MOV`; expected ~746 MB for 3.0 s (range 600–900 MB; 0 or tiny = fail). `ffprobe`/`mediainfo` for duration (~3 s), streams, codec tag, raster, frame count. `grep -aboE 'ftyp|moov|mdat|aprn|aprh' CLIP.MOV` to confirm container boxes. `sha256sum` the clip. A 750 MB `mdat` with no `moov` is a partial file.
20. **Check camera boot.** Remove the card; battery pull ≥5 s; reinsert battery; power ON stock with no card. Verify normal boot, menu, lens/EVF, no error. Then insert the card; verify recognition and playback; do not format if prompted. If the camera boots oddly, go to **R5/R7**.
21. **Check settings/EEPROM/service state.** Confirm MOV/stock quality; read-only compare EEPROM mirror to baseline. If service-mode anchors are needed, re-enter service mode only after stock boot and re-read; do not write. Any mismatch: STOP and document.
22. **Document.** Save transcript, timestamps, serials, card image hash, clip hash, ffprobe output, photos, battery/temps. One run only.

---

## 3. Abort criteria

**Rule: one anomaly = stop. Do not “try once more” in the same session.**

| ID | Trigger | Immediate action |
|---|---|---|
| A1 | Start command returns an error, exception, or no prompt within 2.0 s | Stop sending; note time; go to **R1**. |
| A2 | No REC indicator and no recorder event by 2.0 s | Send stop once; if no change, power off; go to **R2**. |
| A3 | No card-access activity by 3.0 s, or file size remains 0 | Send stop; power off; image card; treat as failed start. |
| A4 | Recording exceeds 5.0 s hard cap | Send stop once; if no stop, power off; **R2**. |
| A5 | Camera/card noticeably hot, temperature warning, or card >45 °C | Stop immediately; power off; cool; no retry. |
| A6 | Battery <30% or drops >10 points during the run | Stop; power off; replace battery; no retry. |
| A7 | UI freeze >2 s, garbled OSD, unexpected reboot, or repeated beeping | Power off; if unresponsive, **R3**. |
| A8 | USB disconnect/re-enumeration, `lsusb` loses 04DA:2370 | Stop; do not hot-plug repeatedly; power off; **R1**. |
| A9 | Smell, smoke, ozone, unusual noise, or swelling battery | Power off if safe; disconnect; isolate; **R10**. |
| A10 | Card door opens, cable pulls, camera bumped, or tripod unstable | Stop; stabilize; inspect; no retry if the card was disturbed. |
| A11 | Two consecutive timeouts/errors anywhere | Stop the session; power down; document. |
| A12 | Operator or watcher has any doubt | STOP. No explanation needed. |
| A13 | Shell gate cannot be proven (no prompt/help/echo, or PTP-only link) | **NO-GO before any recording.** Do not attempt a workaround. |

---

## 4. Recovery tree

```
START
├─ Gate S fails (no proven shell / PTP-only link)
│  └─ NO-GO. Power down. If service mode was entered only for the gate,
│     battery pull ≥5 s, boot stock, document. Do NOT install a shell bridge.
│
├─ During the test
│  ├─ R1: Shell hangs / prompt lost
│  │  ├─ Stop sending. Note time. Wait 10 s.
│  │  ├─ Check service link (lsusb / read-only anchors) if independent.
│  │  ├─ Try one Enter only. If no prompt: power switch OFF.
│  │  ├─ If no power-off: battery pull ≥5 s.
│  │  └─ Boot stock with no card; verify; re-enter service mode only if needed.
│  │
│  ├─ R2: Recording will not stop
│  │  ├─ Send `mov_test mov rec stop` once more after 2 s.
│  │  ├─ Try the physical REC button once.
│  │  ├─ If still recording: power switch OFF; wait 10 s.
│  │  ├─ If unresponsive: battery pull ≥5 s. Accept card may be corrupt.
│  │  └─ Image the card before mounting; never format in camera.
│  │
│  ├─ R3: Camera will not power off
│  │  ├─ Move power switch fully OFF; wait 10 s.
│  │  ├─ Remove battery / disconnect dummy battery or AC; wait ≥5 s.
│  │  ├─ Do not repeatedly toggle or hold the switch halfway.
│  │  └─ If battery is hot/swollen: isolate, do not recharge, inspect.
│  │
│  ├─ R4: Card error / suspected corruption
│  │  ├─ Do NOT format or repair the original.
│  │  ├─ Image with dd/ddrescue; hash; work only on copies.
│  │  ├─ `fsck.exfat -n` on a read-only loop; repair a second copy only.
│  │  ├─ Mount copy read-only; recover the clip; retire the card if errors.
│  │  └─ If the camera also errors with a known-good card: R5.
│  │
│  ├─ R5: Camera will not boot
│  │  ├─ Remove card; battery pull ≥5 s; known-good battery; no lens.
│  │  ├─ Power on stock. If it boots: card issue — image card, use a known-good card.
│  │  ├─ If it still does not boot: STOP.
│  │  └─ Contact service; document the last command/time.
│  │
│  ├─ R6: Service-mode state / anchors wrong
│  │  ├─ STOP. Battery pull ≥5 s; re-enter service mode.
│  │  ├─ Read anchors/cave. If mismatch persists, do not write anything.
│  │  ├─ Use a documented restore if its exact write set is known;
│  │  │  otherwise service.
│  │  └─ This plan has no EEPROM restore step.
│  │
│  ├─ R7: Persistent settings changed (format/quality)
│  │  ├─ Stock menu Reset / Reset All Settings.
│  │  ├─ Verify active_fmt=6, quality 0x0138; compare EEPROM mirror to baseline.
│  │  └─ If still different: STOP.
│  │
│  ├─ R8: Reader/host cannot read the card
│  │  ├─ Try a second UHS-II reader/cable/port; do not insert into camera and format.
│  │  ├─ Keep the card as evidence; image on another host.
│  │  └─ If unreadable, treat as card loss; do not attempt camera repair.
│  │
│  └─ R9/R10: Heat, smell, smoke, battery event
│     ├─ Power off if safe; disconnect power; isolate the battery.
│     ├─ Use extinguisher if needed; do not inhale smoke.
│     └─ Do not continue; replace/inspect body and battery.
│
└─ After a normal run
   ├─ Boot stock with no card → insert card → playback → settings/EEPROM.
   ├─ Re-enter service mode only if needed → read anchors → no writes.
   └─ Any mismatch or doubt: STOP; no second run.
```

**When to stop permanently:** any smoke/smell, swollen battery, camera that will not boot stock after a battery pull, persistent anchor mismatch, or a second card corrupted by the same body. At that point the experiment is over; do not “debug” with more recordings.

---

## 5. Risk matrix

### 5.1 Reversible / volatile / card-only risks

| Hazard | Likelihood | Impact | Class | Mitigation | Residual |
|---|---|---|---|---|---|
| Shell transport misidentified; ASCII sent to wrong parser | High if guessed | Medium–High | Volatile | **Gate S hard stop**; identify UART/CDC/FunctionFS; require prompt + `help`/`echo`/`ls`; never guess or tunnel | Test not run; no camera risk |
| Recorder rejects mode `0x3E5` | Medium | Low | Volatile | Read return/event; no retry; document rejection layer | Inconclusive lead |
| Recorder hang | Medium | Medium | Volatile | 3 s target/5 s cap; stop once; power off; battery pull | Power cycle; card may be partial |
| Partial/empty file | High | Low | Card-only | Expendable card; wait for finalize; image; ffprobe/moov check | Clip lost |
| SD filesystem corruption | Medium | Medium | Card-only | Image before mount/repair; fsck copy only; retire card on errors | Card lost |
| Card too slow / overrun at 248.6 MB/s | High | Medium | Volatile/card | Measured ≥250 MB/s (prefer 260–280); 3 s; abort on no activity | Recorder may stop/hang |
| Thermal / battery drain | Medium | Low | Reversible | 90%+ battery; 18–25 °C; 3 s; abort thresholds | Session aborted |
| USB disconnect | Medium | Low | Volatile | Direct port; known cable; strain relief; no hub | Restart required |
| Camera fall / cable pull | Low | High | Physical | Tripod; strap off; cable relief; card/battery doors closed | Body/lens damage |
| Service-mode RTOS crash | Low–Medium | Medium | Volatile | Verify anchors; battery pull; stock boot check | Power cycle |
| Wrong command typed | Low | High | Volatile | Two-person read-back; exact string; no autocomplete; transcript | Unintended mode |
| Card/battery door opened during write | Low | Medium | Volatile/card | Close/latch; keep hands away; watcher | Abort; image card |

### 5.2 Persistent / brick / financial risks

| Hazard | Likelihood | Impact | Class | Mitigation | Residual |
|---|---|---|---|---|---|
| Saved movie format/quality changes in `eep_ow` | Medium | Medium | Persistent, usually reversible | Baseline mirror; stock menu Reset; re-check | Camera may boot in odd mode until reset |
| EEPROM corruption | Very low | High | Persistent | No direct write path in command; no ROM BACKUP; stop on anomaly | Service |
| Flash/boot-chain corruption | Very low | Critical | Brick | Avoid power loss during boot; battery pull only after OFF | Service/body loss |
| Warranty denial | Medium | High (financial) | Persistent/non-physical | Written acceptance; use expendable body if possible | Financial loss |
| Counterfeit/defective card | Medium | Medium | Card-only | Authorized source; full capacity/speed verify | Data loss |
| Unknown mode stresses sensor/ISP/recorder | Low | High | Unknown | Short run; abort on heat/error; no retry | Possible service |
| Recorder/file-number/counter changes | High | Low | Persistent/low | Document; accept; no attempt to clear counters | Minor |
| Service mode left active / volatile state retained | Medium | Low | Volatile | Power off; battery pull ≥5 s; boot stock; verify | Recoverable |

**Important distinction:** the command path itself does not contain a flash or EEPROM write. The persistent risks are indirect: the recorder may save a last-used format/quality, update counters, or leave state that survives a normal power switch. A battery pull clears volatile DRAM but does **not** undo saved settings; use the stock reset menu and compare the EEPROM mirror.

---

## 6. SD card specification and why V90 alone is insufficient

### Required

- **SDXC, 64 GB minimum** (128 GB preferred), **UHS-II**, **V90**, **exFAT**.
- **Measured sustained write ≥250 MB/s for 2 GB**; 260–280 MB/s preferred. Measure with a UHS-II reader on a USB 3.x port, not a short burst.
- **Known-good and expendable:** previously recorded/read back in this camera; no important data.
- **Full format in the camera**, one card, slot 1 only; ≥32 GB free.
- **Authorized source / counterfeit check:** verify capacity with `f3probe`/`h2testw` or a full-card write/read compare.

### Why V90 is not enough

`1989 Mbps ÷ 8 = 248.6 MB/s`. V90 guarantees only **90 MB/s** minimum sustained write. That is **2.76× below** the required rate. A V90 badge is a floor, not a measurement; many V90 cards sustain 200–250 MB/s, and some fall below 250 MB/s after cache exhaustion. The camera’s UHS-II bus, the card’s controller, and the reader also matter. A card labeled “up to 300 MB/s” may be quoting read speed. For this mode, the card must be tested for **sustained write**, not burst or read.

If no card meets the measured ≥250 MB/s requirement, the minimum-risk configuration is a **NO-GO**. Running anyway means accepting a high chance of recorder overrun, stop failure, or card corruption.

---

## 7. Minimum-risk configuration (recommended)

- One body, one card, one run: DC-S5 II `MC8223`, FW 3.7, verified service mode `04DA:2370`.
- Shell transport proven with a prompt + `help` + `echo PREFLIGHT_OK` + optional `ls`; PTP-only link = NO-GO.
- Anchors and cave verified clean; EEPROM mirror matches baseline.
- Genuine 90%+ battery, no charger; 18–25 °C room; tripod; body cap/lens cap; no HDMI/Wi-Fi/BT.
- 64 GB UHS-II V90 card, measured ≥260 MB/s sustained for 2 GB, freshly formatted exFAT, slot 1 only, no important data.
- UHS-II reader, external imaging space, read-only image before any mount/repair.
- Baseline 5 s stock clip verified end-to-end.
- Target **3.0 s**; hard cap **5.0 s**; one attempt; stop on first anomaly.
- Two trained people; stopwatch; transcript; recovery kit; battery-pull access rehearsed.

---

## 8. Go/no-go sign-off

**Gate S is first and absolute. If Gate S is not PASS, the answer is NO-GO.**

**Commands in this session:** only `mov_test mov rec start raw` and `mov_test mov rec stop`. Not part of this plan: `wr`, `rd`, `op 0x9C`, `op 0x76`, `op 0x66`, `set_capture_param`, `rec_mode_ctrl`, `rec_test`, `hdmi_raw`, `sethosttrue/false`, `sfwmode`, `smu`, `dfs`, `script`, `xmodem`, `keytest`, or sensor writes.

| Gate | Requirement | Evidence / measured value | PASS? | Initials / time |
|---|---|---|---|---|
| G0 | One exact run; body/card serials |  |  |  |
| **G1** | **Shell transport identified; prompt + `help` + `echo` (and optional `ls`) succeed; no state change** |  |  |  |
| G2 | Model `MC8223`, FW 3.7, serial matches; service mode stable |  |  |  |
| G3 | Anchors `0xAA0003E4` / `0x97FFFCAC` / `0x97F09EBC`; cave matches the 720 B baseline (zero alone is not a stock oracle) |  |  |  |
| G4 | EEPROM mirror matches the **chosen** baseline: as-found `0x06/0x013A/0x0167`, or stock-reset `0x06/0x013A/0x0138` with `0xFB80` recorded (clearing unproven) |  |  |  |
| G5 | Battery ≥90%, no charger, temps in range, tripod secure |  |  |  |
| G6 | Card 64 GB+ UHS-II V90, exFAT, measured ≥250 MB/s, free ≥32 GB |  |  |  |
| G7 | UHS-II reader, imaging space, fsck/ffprobe tools, auto-mount off |  |  |  |
| G8 | Baseline still + 5 s stock clip verified on camera and host |  |  |  |
| G9 | Stopwatch, transcript, two-person read-back, recovery kit ready |  |  |  |
| G3b | Command-path bytes match: `0x1D204210` handler, `0x1D202C44 == mov w0,#0x3E5`, mode row 466 ID/bitrate/tag, `0x1CE509F0 -> 0x1F83FA10`. **Codec field `+0x90` is 0 in the stock `raw` branch**; if an explicit RAW codec type is required, the stock command fails this gate. |  |  |
| G3c | Output-sink trace: event-4 consumer/volume identified read-only, or explicit acceptance that SD is unproven |  |  |
| G10 | Exact command read-back: `mov_test mov rec start raw` / stop `mov_test mov rec stop` |  |  |  |

**Operator:** ____________________  **Safety watcher:** ____________________

**Date/time:** ____________________

**Statement:** I understand that this is an untested recorder mode and that no test is absolutely safe. I will stop on the first anomaly.

---

## 9. Do not proceed if

1. The only host interface is 04DA:2370 FunctionFS/vendor framed ops and no interactive HJ Shell prompt has been demonstrated.
2. `help`, `echo`, or `ls` does not return a prompt, or the shell changes camera state.
3. The shell transport is unknown, guessed, or requires opening the camera for a new UART modification.
4. Camera identity is not `MC8223` / DC-S5 II, or firmware is not 3.7.
5. Service mode link is unstable, anchors mismatch, or cave is not zero.
6. EEPROM baseline is missing or the current mirror differs and cannot be explained.
7. Card is not UHS-II V90, has not measured ≥250 MB/s sustained, is counterfeit/unknown, contains important data, or was not formatted in the camera.
8. Free space is <32 GB, or the card is in slot 2 / relay mode is on.
9. Reader is UHS-I, host imaging space is insufficient, or auto-mount/auto-repair cannot be disabled.
10. Battery is <90%, damaged/swollen, or the charger/dummy battery is improvised.
11. Camera, lens, or card is hot; ambient is >25 °C; fan is blocked; direct sun.
12. Camera is not on a secure tripod/table, or cables/card doors are not secured.
13. No second person, no stopwatch, no transcript, or no recovery kit.
14. The body is a rental/loaner, or you cannot accept a service bill or card loss.
15. Any prior experiment was not verified restored, or the camera has unknown state.
16. You feel rushed, pressured, or are tempted to “just try it once.”

---

## 10. Residual risk

Even with every gate passed, this remains a first-run, unvalidated recorder mode at **1989 Mbps** — near or beyond the practical sustained-write limit of UHS-II SD, and far above the V90 floor. The recorder can reject, stall, or hang; the RTOS can crash; the card can corrupt; the only recovery may be a battery pull. A small but non-zero chance remains of a persistent format/quality change, service-mode state trouble, or a body that needs service. The shell-transport gate prevents sending `mov_test` into the wrong parser, but it does not validate the recorder path, the exact output volume, or the card’s ability to keep up. The plan reduces the probability and blast radius; it cannot make the test absolutely safe. The only zero-risk choice is not to run it.

---

*Planning only. No camera, USB, PTP, service command, or write was performed. No repo files were modified.*

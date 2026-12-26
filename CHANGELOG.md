# Changelog

## Unreleased

**Update Studio and Lightbulb OS together.** Use this Studio build to open the new compressed RAW profiles. The S5 II on firmware 3.7 remains the default. The S5 IIX on firmware 2.7 has an experimental build pending hardware validation.

**Known camera shutdowns** have been reported at 95.90p in 3K modes and at 50p in 3K Open Gate with the combined 50/60p patch. Avoid those combinations. Use 48p for Open Gate testing. Back up your card and use expendable footage.

### Changes since nightly 1.9.0.33

- **SD to SSD Copy** shows a small embedded image while scrolling, then sharpens it after the cursor settles. Fullscreen navigation skips intermediate queued selections and reuses recent previews. JPEG and RW2 portraits follow their orientation tags. The fullscreen bars are opaque. Original files are copied unchanged.
- **S5 IIX testing** is opt-in and still needs hardware validation. Start with a spare card and stock settings. Check startup, menu visibility, AF-ON toggling and Exit to Stock before trying a short recording. Include both build versions and the last action in any report.
- **S5 IIX diagnostics** disables Full 4 GiB in Studio (UI and core dumper): `TTBR0_EL1` blanket-maps 512 MiB blocks, so scanning past RTOS crosses unbacked/bus-firewalled addresses and hangs `op 0x66`. Use Smoke (4 MiB) or RTOS (280 MiB); the `op 0x66` trigger wait was raised to 120 s so slower cards finish RTOS cleanly without premature polling. If a previous capture timed out, wait for card activity to stop before power-cycling. Keep partial files separate.
- **S5 IIX live telemetry & hardware checks** — Remapped the S5 IIX FW 2.7 live ISO/shutter/aperture `.bss` offsets (`+0x10`, verified against the FW 2.7 RTOS dump) and RCM resource-ID lookups for accurate RAW HUD exposure readouts and hardware encoder probes.
- **Experimental cameras** — Opt in under Settings → Developer for S5 IIX firmware 2.7. Studio keeps the two builds, USB choices and backups separate. Both builds can share a card. The card still uses one settings file. See [camera profiles](studio/docs/camera-profiles.md).
- **RAW metadata** — New body identifiers travel with clips through compact masters, CinemaDNG, Virtual DNG, MOV and Broadcast WAV export. Existing clips keep their original S5 II identity.

### Changes since nightly 1.9.0.32

- **S5 IIX firmware 2.7** — Fixed Studio’s standalone RAM dumper calling the SD file reader instead of the writer. This caused error `0xa407` with zero completed bytes on both USB pacing settings. Studio now checks the file operation before starting and reports SD errors separately from cleanup. The supplied 280 MiB capture has 11 unverified chunks out of 70.

### Changes since nightly 1.9.0.30

#### Compressed RAW

- In **Direct RAW Video → SET**, choose **HW RCM 12-Bit** and use the new **Compression** row. Lossless preserves the 12-bit input. Enable **Settings → Experimental** for Fine, Balanced, Compact and Economy. These four presets are lossy. Rates vary with ISO, detail and motion.
- Use binned 3K for internal SD testing and a USB 3 SSD for full-width 6K. Check the estimated data rate against your media benchmark and watch the dropped-frame counter.
- Studio now matches the camera’s rounding when decoding compressed samples. This reduces brightness bias and removes synthetic noise without increasing file size. The optional **Anti-alias → Low-pass** filter is available for paused inspection and export.
- A 6K Open Gate Balanced take stopped after the encoder reported an impossible stripe length. The recorder now retries once after confirming the encoder is idle. A second invalid result stops the take. Long recordings still need camera testing. Please include the matching RAW sidecar and session log with any report.

#### Recording and offload

- **SD → SSD Copy** lets you select files on the camera. Press **RIGHT** for a larger JPEG or RW2 preview. Stable Display now renders previews in full colour. Interrupted copies no longer publish an incomplete file.
- **Movie Mirror** can detect the next SD movie automatically. **Direct Movie** can stay armed across takes. SSD filenames are checked for collisions. Test both modes with expendable clips.
- **Comp. Photo** captures two to five frames for a focus stack or HDR merge. Keep the source frames to merge again in Studio and export a 16-bit TIFF.
- **Audio Studio** adds a gate, EQ, compression and normalization. RAW recording supports audio LTC and jam sync. Studio can use LTC for export and mute the timecode channel. A lost LTC signal now releases the live mute.

#### Startup and diagnostics

- Choose **Home Menu**, **RAW Live** or **Hidden** in **Settings → Startup View**. Settings save after a pause or on exit. Warm startup now checks for USB activity and suppresses repeated startup attempts after a failed boot.
- **Fixed warm-resume power-cycle persistence:** Warm startup now handles `DFS_Read` end-of-file (`0xA407`), avoids premature USB-busy aborts during settle, and accepts S5 II domain-1 task IDs so Lightbulb stays armed across consecutive normal OFF → ON power cycles.
- Restoring sharpening also updates the active image pipeline (#23). Crash logging filters routine firmware messages to reduce overhead.
- **S5 IIX firmware 2.7** — Studio’s RAM dumper was skipping USB delays on Android and desktop. **Dev → USB pacing** now defaults to 8 ms on this camera, with a 16 ms Slow option and 1 KiB read windows. Physical verification is pending. Move old dump files off the card and try **Smoke** before **RTOS**. After a timeout, wait for card activity to stop and power-cycle before retrying.

## Earlier nightlies through 1.9.0.30

### Changes since nightly 1.9.0.29

- **Known problem: 95.90p recordings shut the camera off** in every 3K mode. Use 119.88p until this is solved. 100p isn't tested yet.
- **Fixed: smearing in the 3K 119.88p modes.** The encoder searched for motion 32 lines too low, so it couldn't even copy areas that stand still. The modes used the motion search setup of Full HD with a wider picture. They now use the one of 4K 100/120p. Confirmed on a camera.
- **New: crash details in the log.** While a recording mode is on, Lightbulb records the camera's internal error reports. After a shutdown, the next start writes them to the session log (`FWERR`).
- **New in Studio: dump the camera's RAM to the SD card** without Lightbulb OS, on the S5 II (firmware 3.7), S5 IIX (firmware 2.7) and S9 (firmware 2.1). For research and porting. Turn on *Settings → Developer mode*, open the new *Dev* tab and connect the camera in Service Mode. The S9 also needs its USB serial console, so it works only with Studio on a computer. Changes to the camera are in RAM only. Tested with simulated cameras only, not on a real one yet.
- The *Stability testing* tab is now part of the *Dev* tab.
- **Modes Follow Quality:** after a change to another picture size, a mode's settings now stay for 2 seconds while the camera switches over. A crash was reported when changing from a 3K mode back to 6K; whether this fixes it isn't known yet.
- **New: 3K Open Gate 96/100p** (2880×1920, full sensor). The camera had no sensor timing for these rates. 119.88p isn't possible at full height, so the menu shows 95.90p in its place. Select it after turning the mode on. Turn E-Stabilization off.
- **New: 3K XPan 96/100/120p** (2880×1056), and 95.90p for 3K CinemaScope (3 pipes) and 3K UltraScope. UltraScope now uses 3 encoder pipes too.
- **6K XPan 50/60p** splits the picture between the 3 encoder pipes like stock 4K 60p. The first pipe used to get up to 12% more.
- **Settings → Modes Follow Quality (#24, off by default).** A recording mode changes the tables of a whole picture size, so normal 4K or Full HD recordings could fail or not stop while one was on. With this setting on, a mode's settings are only in memory while one of its own qualities is selected.
- The *XPan sensor baseline* comparison mode is gone from the list. The camera can keep track of 32 modes.

### Changes since nightly 1.9.0.27

- **6K Open Gate `HW_RCM12` high-ISO & cold-start reliability (#26).** Added a high-ISO `Bounded12High` RCM profile (`profile=3`) in Lightbulb OS and Studio to prevent bitstream overflows at high ISO, hardened DMA prefix cache maintenance (`DC CIVAC`) with detailed Studio decode diagnostics, and fixed cold-start `PRCH1` preflight refusals via `TRG==2` teardown wait and full ISP replay power-cycle recovery.
- **RAW Live View ISO/dial stability & HUD polish.** Prevented Live View crashes when adjusting ISO via the control dial or dials by pausing standby `SRO0` monitor preview immediately inside `TSK4302`, aborting cleanly if `B2B0` or ISO transitions mid-capture, waiting for `SRO0` `TRG==2` before `PAEN=0`, and settling after takes. Added an `800 ms` HUD hold on transient `ISO 0` reads so dial turns no longer flash `ISO Auto`.
- **Studio 1×1 RAW hot/dead pixel correction (DPC).** Added automatic Bayer defect pixel correction (`s5rv_correct_hot_pixels`) for unbinned 1×1 `SEN` and `6K→3K` taps (which bypass the camera's hardware `SRO DPC`) with a cross-channel optical-PSF guard and edge-directed interpolation across playback, Virtual DNG, and CinemaDNG/ProRes export.
- **Stable Display recovery, 3K 120p smearing, sharpening & anamorphic patches (#26, #23, #16).** Added bounded Stable Display auto-recovery after temporary LCD sleep, updated 3K CinemaScope 100/120p 3-pipe encoder settings to reduce motion smearing, completed `r2y_edge` sharpening restore across both ISP pipes (#23), and added the in-camera 1.6× anamorphic desqueeze patch (#16).
- **Hardware 6K & 4K 48p RAW (`HW_RCM12` / `HW_RCM14`).** Added 0% CPU hardware-compressed 12-bit RAW recording for 6K Open Gate (5952×3968) and all 6K/5K/4K crops to a USB 3 SSD, hardened stripe polling and HUD cadence against single-frame scheduler spikes, and fixed the live `STATTOP` base address so live `HW_RCM12`/`14` works at 4K 48p and 3K binned.
- **RAW menu cleanup & HUD fixes (#19, #9).** Enforced tap-aware codec and crop filtering (hiding incompatible CPU S5RAW 2 profiles on 6K readout and redundant crop entries on Live 3K/4K and Oversampled, automatically switching to a valid combination when changing tap), promoted 6K `HW_RCM12` out of Experimental, compacted the live HUD top row to prevent text overlap, synced the live HUD goal frame rate to the actual sensor cadence (fixing `/24p` in 48p and `/19p` in CinemaScope), and added an optional Red REC Frame (`Off / Full 3:2 / Crop`).
- **Studio RAW player & folder browser.** Added full-scale `1:1` zoom/pan inspection (`Z`), an animated folder-scan progress bar with cancel button, and faster multi-threaded HW RCM playback.
- **Stability & patch fixes (#23, #22, #3).** Restoring `Sharpening (H / M / L)` (`r2y_edge`) now reliably restores stock opcodes and shadow bits even after warm resume (#23). Background ringwatch markers are no longer written on normal hide unless Memory Survey is active (#22). Updated All-Intra C4K/4K 400/600/800 catalog notes (#3).
- **Studio RAW export.** Save and restore byte-verified compact LBR masters from uncompressed recordings, including dual-plane 6K. Export CinemaDNG, full-resolution V-Log / V-Gamut ProRes and LUT-baked 2K proxies together. MOV export uses FFmpeg. Repeated frames now have distinct timecodes for relinking.
- **6K standby readout (#18).** When MOV 6K is selected but both sensor requests are binned, the RAW screen can suggest **Video → Focus → Continuous AF → MODE2**. With MODE2, the 23.98p camera test captured a full 5952×3968 frame in standby. The 25p result on the affected camera still needs confirmation. Reports now show both drive requests and the saved and effective setting. Lightbulb leaves camera settings unchanged.

### Changes since nightly 1.9.0.22

- **6K standby readout (#18, diagnostics).** On FW 3.7 the camera can choose a binned live view at twice the frame rate (3032×2012, 50 Hz at 25p) while idle and switch to the full 6K readout only during a take. Sensor Probe, 6K Dual Tap Test and Trace Live Sensor now report the initial drive selection inputs (`STANDBY_SETTING`, `STANDBY_FLAG12`, `STANDBY_FORCE`, `STANDBY_DRIVE`). Working cameras hold setting 2. This build still does not change any camera setting.
- **Freeze during stock recording (#13, diagnostics).** All of Lightbulb's memory sits in the camera's shared video ring, which is idle in our tests. While Lightbulb is hidden it now places a marker every 256 KiB in ring memory it is not using and checks them every 20 ms. The log names the first overwritten address and the REC presses before it. After a freeze, the next session reports what changed before the restart. On return the original words are put back. On the development camera, stock recording does write into this ring. Each take changed markers from the WAD window to the end of the frame pool. The writes missed Lightbulb's code, stacks and heap there, but they likely reach them on the affected camera. The guard now also covers the dataset, sample, export and display regions and logs the changed address ranges. The markers record what happened but cannot prevent a freeze.
- **Crash log recovery.** If Lightbulb stops without an Exit, the next start (after the power switch) saves the log lines that never reached the card to `DATA/LBLAST.TXT`, and logs when and where the last session ended.
- **Fix for freezes during stock capture while Lightbulb is hidden (#13).** Stock High Resolution mode and video use the camera's shared video memory as a work buffer, and Lightbulb used to live there. Its code, stacks, heap and status pages now live in memory the camera was never seen to use. Anything Lightbulb keeps in the shared memory is checked when it comes back: a damaged Doom WAD is loaded again from the card, and damaged Workbench datasets are cleared. **Update Studio together with this build.** Older Studio versions cannot start it, and the new Studio still works with older builds.
- **Exit with Memory Markers (#13).** Direct RAW Video → Diagnostics → Exit with Memory Markers quits Lightbulb and leaves marker words in the video ring and in two blank memory regions above it. The next Lightbulb start reports which of them the stock camera overwrote meanwhile, for example during High Resolution mode. While the Memory Survey runs, each hide also tests the top 375 MiB the same way.
- **Standby drive state (#18).** SENDUAL.TXT and the status export list selected inputs to the standby drive decision, as a few hundred bytes of hex. Any text is masked. This lets an affected camera be compared field by field with a working one without sharing a memory snapshot.
- **Memory Survey (#13).** Direct RAW Video → Diagnostics → Memory Survey samples all of DRAM in 1 MiB blocks while you use the camera, then saves `DATA/MEMSURV.TXT`: a map of which blocks changed while visible, hidden, or after a stock REC, and the largest blocks that stayed blank. It only reads. It will find memory where Lightbulb can live safely during stock recording.

### Changes since nightly 1.9.0.21

- **RAW controls and monitoring (#19, partial).** Direct RAW Video shows shutter, aperture and ISO. The camera handles exposure dials during a take. Adjust ISO in standby. If the dials stop responding after AF-ON, half-press the shutter once. LEFT toggles the waveform. RIGHT selects false colour in standby. False colour pauses during recording to protect frame time. Standby flags USB 2 and estimates SSD time left alongside the rate. RAW list filtering and a separate standby clipping warning remain open.
- **Recording speed (#11, #12).** Oversampled RAW keeps the fast conversion path at odd offsets, splits work into smaller jobs and parallelizes compressed copies. Reports distinguish late sensor polls from overlap failures. Drops are still possible. Previous 6K to 3K Open Gate tests recorded about 9–12 fps. This build needs fresh timing measurements.
- **Camera Patches and stock recording (#13, partial).** Q clears stale data when replacing a longer settings file. Lightbulb defers routine SD logging after REC or shutter input while hidden. Test two consecutive stock takes and verify saved settings after reboot. The freeze remains under investigation.
- **6K sensor detection (#18, diagnostics).** The RAW HUD explains incompatible live readouts. Trace Live Sensor, Sensor Probe and 6K Dual Tap Test report the MOV quality, requested sensor drives and active readout. The trace saves a baseline and keeps the stock display in control during recording. This does not force a 6K readout.
- **Recording controls and sleep.** Short REC presses are latched during encoding. The HUD highlights dropped frames and warns about mismatched codec ISO. The overlay releases the display after sustained loss of both LCD video layers.
- **Menu research.** Tools → Workbench → Flow → GUI Resource Dump saves or resumes a separate 17.2 MiB capture on the card. Camera Patches → Rec Modes → 3K 48p Row Badge (test) now tries a separate icon for the 3K donor. The original shared 4K artwork stays intact. The stock description and live view can still say APS-C. The new selector needs a camera test.

### Included from earlier nightlies

- Studio added fractional frame-rate estimation (#9), dual-illuminant CinemaDNG matrices (#14), crop-aware PDAF correction (#15) and 1.6× preview de-squeeze with D (#16). USB connection guidance covers #6.
- SSD recovery checkpoints (#10), Direct Movie queue draining (#8) and the original 6K Direct crop and copy changes (#12) carry over. Recovery and Direct Movie still need repeated hardware tests.
- The 6K bitrate and FHD All-I warnings (#3) remain. The autofocus requests (#5, #7) have no changes in this build. The experimental LogC3 feature remains removed.

## Studio 2.6.0, OS 1.9

**6K RAW to a USB-C SSD** (experimental)
- *Direct 12-Bit (SSD)* writes uncompressed 12-bit RAW from the full 6K readout. Tested at 24p, in takes of 3 to 9 seconds: full-width 6K CinemaScope (5952×2496), 5K 2.39:1 (5120×2144), 4K DCI (4096×2160) and 4K 2.39:1 (4096×1712) with no dropped frames; full-width 6K 16:9 (5952×3348) at 23.6 fps with 3 of 213 frames dropped.
- At full width the camera writes both halves of the sensor readout as they are and Studio puts them together. That cut the camera's work per frame from 41 ms to 0.3 ms. These clips need Studio 2.6.
- New *Crop* choices for 6K Full Readout: 5K 2.39:1, 4K DCI and 4K 2.39:1, all 1:1 sensor pixels.
- *Fast 10-Bit Log* and *Fast 8-Bit Log* (SSD): smaller log-encoded RAW. They reached 9 to 20 fps so far.
- *SSD Speed Test* writes 2 GiB and shows the speed. The SanDisk Extreme took about 690 MB/s; with closing the file the average was about 300 MB/s.
- The SSD driver pauses briefly between large transfers, so recording keeps all three processor cores: 5K 2.39:1 went from 21.8 back to 24 fps.

**Studio**
- Firmware dump for developers: *Settings → Developer → Developer mode*, then *Diagnostics → Firmware dump*. Saves the running RTOS (261 MB) to the camera's card or over USB to a folder, with checksums, or checks and imports an existing dump. Live capture needs Lightbulb OS on the S5 II.

**USB-C SSD** (experimental, tested with a SanDisk Extreme)
- Lightbulb mounts an exFAT USB-C SSD with its own driver, now at USB 3 speed, from *Direct RAW Video* or the new *SSD Recording* screen.
- RAW to the SSD: 3K Binned full 3:2 Open Gate (2984×1992) held 24 fps with no dropped frames, lossless and V30. 6K → 3K Oversampled 2.39:1 reached 24 fps lossless with 0 or 1 dropped frame; 16:9 oversampled 13 to 18 fps; 6K Full Readout 8 to 10 fps. Takes of 4 to 10 seconds; longer ones not measured yet.
- *Direct Movie* records the camera's own MOV/MP4 straight to the SSD. Four short 6K Open Gate takes worked; earlier failed tries left unfinished `.mvd`/`.mdt` files on the card.
- *Movie Mirror* (copy a take from the card to the SSD) doesn't work yet: the copies were cancelled.
- *SSD 3-Frame Test*, *USB Host Trace* and *Slot 2 Probe* write their reports to `DATA/` on the card.

**Menu**
- New look: a proportional UI font, bigger rows and tabs under the title.
- Hold AF-ON for half a second to switch to the camera with Lightbulb still running; a yellow dot at the left of the live view shows it. On the first return, *Stable Display* keeps camera redraws from erasing the menu for the session.
- *LogC3 Style* in Settings, and a V-Log to LogC3 LUT that Studio can save to the card.
- Camera Patches rows show the recorded size and frame rates; the camera's recording quality texts show the real output size.

**RAW**
- *Sensor Tap*: 3K Binned, 6K → 3K Oversampled and 6K Full Readout.
- 12-bit AUTO starts lossless and can step down to HQ; Studio shows how many frames stayed lossless.

**3K CinemaScope 100/120p**
- Fast motion still smears in the recorded file. The 3-pipe mode now also loosens the rate control and raises the HEVC level, but the smearing isn't fixed yet.
- The Full HD 100/120p rate control the mode uses still differs from every 4K 3-pipe mode in its likely motion search range, reference frames, bit weights and keyframe interval (48 or 60 frames, so a smear lasts up to 0.4 s). Four test patches under Experimental, *3K 120p Test: Search*, *Refs*, *Bits* and *GOP*, each copy one of these groups from stock 4K 59.94p. They can be combined. Not tested on the camera yet.

**Studio for macOS**
- macOS (Apple Silicon): GitHub now builds `lightbulb-studio-macos-arm64.zip` with SDL3 and libusb built in. The app is signed ad hoc, so the first start needs right-click → *Open*. On macOS the update bar opens the download page. Not yet run on a real Mac.

**Bitrates** (issue #3)
- The encoder caps each mode at 96 Mbps per pipe (slice), so 2-pipe modes top out at 192 Mbps and 1-pipe modes at 96. Asking for more doesn't raise the bitrate, and 6K Open Gate at "300M" recorded about 140, below stock.
- 6K Open Gate 300M now spreads the picture over 3 encoder pipes, laid out like the S5 IIX's 5888×3312 300M mode: 3 tile columns of 1920, 2016 and 2016 px, 3-column rate control and larger stream buffers. Column edges sit on multiples of 96 px: the first layout (1984-px columns) left thin seams at x=1984 (4 px) and x=3968 (8 px), because the encoder reads its input in groups of 12 pixels. Tested at 23.98p: the 1920/2016/2016 columns record without seams. The bitrate still stays at about 200 Mbps; the 200 comes from somewhere not found yet.
- Patch changes to the encoder layout take effect only from a clean start: the camera keeps the layout it set up for the mode. One test that mixed an old layout left on by Studio with a new one hung the camera until the battery was pulled.
- Choices that can't reach the encoder say so: the other 300M choices read *300M [NOT WORKING]*, and 3.84K Open Gate 200M/150M read *[GETS ~96M]*.

**Menus**
- Camera Patches now saves your choices when you leave it with Q, if anything changed. Before, a patch or mode switched off there came back at the next start unless you pressed Save to SD.

**All-Intra**
- Full HD All-Intra records a green picture at 50p and 25p, but a clean one at 23.98p, 29.97p and 59.94p. The encoder settings are the stock S5 IIX ones and look right; the cause isn't found yet, and the mode note says so.
- Tested by a user: 4K 400 at 25p, and 4K/C4K 600 and 800 at 59.94p, all decoding cleanly. These modes are marked tested.

## Studio 2.5.0, OS 1.8

**RAW video recorded in the camera**
- *RAW VIDEO* on the camera records the sensor's Bayer data to the SD card in S5RAW 2: 12-bit lossless or noise-matched compression, with sound in the clip, timecode, histogram and frame lines. 3K 2.39:1 holds 24p; full 3:2 Open Gate reaches 15 to 22 fps.
- AUTO codecs fall back to compressed frames when the card can't keep up; a card speed test shows which codecs a card holds.
- The report (`RAWnnn.TXT`) counts dropped frames from the frame times, so frames skipped while the recorder was busy show up too. The HUD marks a take that lost frames.
- The red REC button starts and stops RAW recording (*Settings → REC Button* learns it if needed).
- Studio's RAW tab plays clips with sound, grades them and exports CinemaDNG (lossless LJ92 or uncompressed) that keeps real time; the virtual CinemaDNG drive serves clips to DaVinci Resolve without exporting.

**Recording modes**
- 3K CinemaScope 100/120p records at about 150 Mbps instead of about 100: the encoder's bit budget now gets the real picture size per pipe. The same fix applies to 3K UltraScope, 2K Open Gate 120p and the 2400×1600 mode.
- New: 3K CinemaScope 100/120p over 3 encoder pipes, like stock 4K 60p. Tested at 119.88p.
- Picking the 4:2:2 entry while a size-changing mode is on no longer records a broken green file.
- Playing 3K at 120p on a computer needs hardware decoding; VLC smears without it.

**Studio and the camera menu**
- Monochrome is the default look on the camera and in Studio.
- Windows setup program, besides the single-file exe.
- Android: SD cards, phone layout, sound.

## OS 1.7.2

**Safe clean-unload by default (boot hook disabled)**
- Disabled the exit `AF-ON + DISP` boot hook in Lightbulb OS so exiting (including *Exit to Record* and `RIG_CMD_QUIT`) never leaves a hook armed in `TSK4302` or code cave `0x1_1FCF_0000`.
- Hardened shutdown to unconditionally restore `TSK4302` Site A (`0x97FFFCAC`) and Site B (`0x97F09EBC`), restore `op 0x66` (`0xAA0003E4`), zero trampoline `0x1_1FCF_0270`, scrub stale boot-hook magic, and flush SMP I-cache.
- Legacy `keep_boot_hook=1` entries in saved `\DATA\BULBCFG.TXT` files are safely ignored.

## Studio 2.4.1, OS 1.7.1

**True Live View aspect ratio for non-16:9 recording modes** ([B25](research/RESEARCH_LOG_B25.md))
- Fixed stretched live view across all custom off-aspect modes (Open Gate 3:2, Full Height 4:3, 6K XPan 2.40:1 & 8:3, CinemaScope 2.37:1, UltraScope 2.67:1) in both Lightbulb Studio and Lightbulb OS.
- Bundled two live-view display-aspect hooks directly with each non-16:9 mode (`0x1_1D36_3B20` aspect-entry override and in-place `0x1_1D32_5444..5474` `disp_letterbox_wrapper` remap), verified on camera in nightly `2.4.0.5` alongside unstretched off-aspect recordings.

## Studio 2.4.0, OS 1.7

**True-proportion 6K XPan 48p modes promoted to Tested** ([B25](research/RESEARCH_LOG_B25.md))
- **6K XPan 2.40:1 crop, 48p** (`3840×1600` & `4096×1728`, cropping `5536×2304` / `5456×2304`, ~93% sensor width) and **6K XPan full width 8:3, 48p** (`3840×1440` & `4096×1536`, full `5952×2232` sensor width) are verified on camera within `< 1%` of 6K Open Gate proportions and move from Experimental to Tested in Studio and Lightbulb OS.
- Fixed C4K (`4096`, `0x0094`) XPan 48p zoom/stretch: firmware `0x1_1D2A_C3C0` bypassed `ISP_CROP[grp=5][4]` with hardcoded `4128×2176` (`0x1_1D2A_C41C`/`C424`). Patching those two instructions fixed C4K `W/H` from `1.270`/`1.340` to `0.994`/`0.998`.
- Retired the old 12%-stretched `6k_xpan_48p` and `6k_xpan_60p` modes from Studio and Lightbulb OS (now 30 extra recording modes). **6K XPan 2.40:1 crop, 50/60p** and **6K XPan full width 8:3, 50/60p** replace `6k_xpan_60p` in Experimental (same verified crop math; 59.94p pixel-rate caveat still applies, 50p untested).
- Saved configs referencing removed mode IDs are safely ignored on load.

**Nightly prereleases**
- Added a `nightly` branch release workflow publishing prerelease builds (`BULB.TXT` + Linux/Windows/Android Studio) for testing fixes before `main` releases.

## Studio 2.3.4, OS 1.6.2

**Sharpening (R2Y edge) no longer fails its read-back** ([B25](research/RESEARCH_LOG_B25.md))
- "ALL 3 OFF" clears bit 0 of three words the camera also uses for its own settings: flags, a strength and more. The camera rewrites those other bits whenever it sets up the image pipe, so Studio's whole-word read-back often failed even though the patch worked.
- Studio and Lightbulb OS now check and restore only the bits a patch owns. Going back to stock puts back the enable bit and keeps the camera's current values for the rest, instead of values from when the backup was made.

## Studio 2.3.3, OS 1.6.1

**6K XPan 50/60p moves to Experimental** ([B25](research/RESEARCH_LOG_B25.md))
- At 59.94p a recording ran a few seconds, then the camera asked to be switched off and on. The earlier test clip had recorded and stopped cleanly.
- Probably more than the image pipe can take: the mode reads 6064×2360 pixels at 59.94p, about 858 million a second, 17% more than stock 6K 30p. 50p (about 715 million) and 48p stay below that; neither is tested yet.
- Its id, writes and place in the mode order stay the same, so saved choices and a camera set up by Studio 2.3.2 still match.

**Website** at [loredcast.github.io/lightbulb](https://loredcast.github.io/lightbulb/): install guide, use, quirks and docs, built from `site/`. With a Liberapay donate button, also in the README and on GitHub's Sponsor button.

## Studio 2.3.2, OS 1.6

**Recording modes that can't be on together** (not tested on a camera yet)
- 6K XPan 50/60p together with 3K Open Gate 50/60p kept recording after Stop. Both rebuild the 4K 59.94p/50p entries at different sizes. Studio and Lightbulb OS let both be on: XPan won the shared settings, but 3K Open Gate still set the 4K picture width to 2880 and the tile columns, while XPan's encoder settings expected 3840.
- Such modes can no longer be on together, in Studio and in Lightbulb OS. Switching one on switches the other off and says so. Apply, Save to SD card and the camera refuse a set that has both, before anything is written.
- 12 modes are affected, mostly the 4K-based ones (XPan 48p and 50/60p, 3K Open Gate 48p and 50/60p, full-frame 12-bit 48p) and the Full HD-based ones (2K Open Gate, 3K CinemaScope and UltraScope). Full height 48p, All-Intra and ProRes go with everything.
- 6K XPan 48p and the Full HD-based modes (2K Open Gate, 3K CinemaScope, UltraScope) could be on together. They need different full-frame 16:9 sensor crops, and the one that lost recorded the other's crop. The sensor crop table no longer counts as a live view setting; only the live view cells do.
- Patches too: a patch that changes the same camera settings as a mode, or as another patch, to other values can't be on with it. In Studio, picking one switches the other off and the list says so; in Lightbulb OS the menu shows which one went off. Affected: CinemaScope 4K 48/60p (2.37:1) with 3K Open Gate 48p, 3K Open Gate 50/60p and 6K XPan 50/60p; 6K CinemaScope with 6K XPan 24p; Open Gate Size with 3K Open Gate 24p; 6K CinemaScope FAST with Sensor Lab (except its first choice). Before, the mode won the shared settings and the patch still wrote the rest.
- The processing patches (noise reduction and sharpening) share nothing with the modes or other patches. They change the code that sets the image pipe's registers, and each place exists once in the firmware, so they also act in the extra modes.

**Recording modes tested on the camera, one at a time** ([B25](research/RESEARCH_LOG_B25.md))
- 3K Open Gate 50/60p (2880×1920, 59.94p), 6K XPan 50/60p (3840×1600, 59.94p), Full height 48p (2560×1920), full-frame 12-bit 4K 48p and 2K Open Gate 120p (1920×1280, 119.88p) record and stop. Every frame decodes, no frame is missing.
- Full height 48p still has an 8-pixel strip at x=1280 to 1287, in every clip since 2 December. It repeats the picture 32 pixels to its right, and the right half sits 8 pixels too far right. Its description said it was fixed; it now says it isn't.

## Studio 2.3.1, OS 1.5

**Recording modes: live view crash fixed** ([B25](research/RESEARCH_LOG_B25.md)) (the fix is not tested on a camera yet)
- 3K Open Gate 50/60p crashed the camera when selected, in live view. Studio 2.2.0 and Lightbulb OS 1.4 added an untested patch to the display aspect code for all Open Gate and XPan modes. It is removed again, and the camera can no longer be patched there.
- 6K XPan 50/60p and Full height 48p did not crash. XPan live view stayed stretched with that patch, so it did not help.
- Live view in the Open Gate and XPan modes looks stretched, as in the tested versions. Recordings are not stretched.

**Lightbulb OS 1.5: processing patches** from Studio 2.3.0 (B25): sharpening and color suppression also off in the pipeline setup code, and the new 3DNR Weight Max (code). Not tested on a camera.

**Lightbulb OS: easier to trace**
- Log lines start with the time since boot, e.g. `[   12.345]`. A full log says so instead of stopping silently.
- Each patch change logs how many values were written, already set, blocked or not as expected.
- A patch that could not be applied stays at stock. The menu shows why in red, with the address and the value found. Before, it showed as on.
- A start screen shows while settings and patches load from the card. A saved patch that fails at boot shows on Home.
- Module starts log how long they took.

## Studio 2.3.0

**Studio: faster USB patching** (not tested on a camera yet)
- Applying a small patch takes about 0.2 s instead of 1.1 s, a recording mode about 10 s instead of 25 s (emulated camera, with the measured 1 in 700 USB timeouts).
- Memory reads below bit 31 use op `0x48` on the uncached alias: 4 bytes per command instead of 2. Addresses with bit 31 set still use op `0x75`.
- A USB command times out after 500 ms instead of 2 s. After a timeout, a block write sends that halfword again and carries on instead of starting the block over.
- The 496-byte camera program is read back in full after it is uploaded and once per USB connection, not before every apply. The list of writes is still read back in full before each run; a halfword that comes back wrong is written again, one that stays wrong stops the run.
- Stock values are read once and compared with the known firmware value; a value that matches nothing is read again. Only cells with no known value are read twice.
- Only code and read-modify-write cells are read before they are written. Every write is read back once, restores in Apply too.
- Values that are already set are not staged again, so adding a recording mode to one that is on takes about 9 s instead of 35 s.
- Model, firmware and noise tables are checked once per USB connection.
- On Windows, the pauses between USB commands are timed exactly. Before, they could take 15 ms instead of 1-2 ms.

**Processing patches** ([B25](research/RESEARCH_LOG_B25.md)): in Studio now, in Lightbulb OS from 1.5
- Sharpening and color suppression are now also switched off in the pipeline setup code. Before, a mode change could turn them back on. Not tested on a camera.
- New, experimental: **3DNR Weight Max (code)**. One instruction gives every temporal NR weight its maximum at any NR setting. It replaces the removed eep_fix patch and writes only code in RAM. Not tested on a camera.
- Three labels were wrong: "Softening Filters" is skin smoothing and R2Y color NR; "Edge Detail and Curve" is the edge dot-noise filter and color-reference edge adjust; "Post-R2Y Chroma NR" also covers offline chroma NR. The ISP audit uses the new names too.
- The all-off preset now covers 10 patches. Tests check that no patch and no allowed address touches the RAM copies the camera can save (0x1_0F81_0000 to 0x1_0F91_63FF).

**Studio: easier to trace**
- The activity log is also written to `logs/studio.log` in the app's data folder, with date and milliseconds. "Copy log" and "Show log file" are above the list; a click on a line copies it.
- Each task logs its start, each new step, and how long it took. A failure names the step it failed in.
- Failures have a Copy button with time, task, last step, duration and full error. Results, camera log and card log can be copied too.
- Long tasks show how long they have been running. If a step takes more than 8 seconds, it says so and whether Cancel is safe.
- The first camera check shows which step it is on.
- `mode_lab.py verify-nr` no longer checks the removed eep_fix patches and checks the new code sites.

## Studio 2.2.0, OS 1.4

**Lightbulb OS 1.4**
- New **Experimental** tab in Camera Patches.
- 28 extra recording modes, All-Intra and ProRes included. They add up and can be saved to the SD card.
- **Removed for safety:** temporal noise reduction weight and blend floor, and the RAW noise filter. They changed a copy of the fixed settings that the camera can save permanently.
- All-off preset now turns 9 processing steps off. New are spatial noise reduction, color suppression, softening filters, edge detail and curve.
- 5.9K/6K time limit can be taken away (experimental).
- The demosaic high-pass patch is gone; the filter is already 0.

**Studio**
- Downloads Lightbulb OS from GitHub by itself.
- Finds its own updates. Release builds can install them.
- 28 extra recording modes, applied like `mode_lab.py`. Picked modes add up.
- All-Intra (Full HD to C4K, 200 to 800 Mbps) and ProRes (Full HD, C4K, 3.3K) as experimental modes.
- Recording modes can be saved to the SD card; Lightbulb OS 1.4 switches them on.
- One button sets all noise reduction and sharpening to off.
- Patches has a Tested and an Experimental page. Demo mode is off at first start.
- Patch data and the camera program are read back in full before they run.
- Backups are read twice and compared with known stock values. Restore keeps a value's backup until it reads back correctly.
- After a USB timeout, the reply queue is emptied and known values are checked.
- The start hook stays on until the battery is out, so a second patch no longer fails.
- Progress for each step. SD cards are found and removed more reliably.
- None of these USB changes has been tested on a camera yet.
- The processing audit reads the right registers and shows 12 stages.

**Recording modes**
- Fixed: 3K CinemaScope and UltraScope used a sensor mode without 120p timing. Not tested again yet.
- Fixed: missing sensor timing for 2K Open Gate 100p, 6K XPan 24p and 3K Open Gate 24p. Not tested yet.
- Removed: 3K Open Gate 100p, which has no sensor timing.
- Changed, not tested: live view shape for Open Gate and XPan, and the crop of the 4:3 48p mode (strip in the middle).

**Tools**
- New: `s5ii_os/dump_tool` copies camera memory to the SD card. Run once on a camera; the file hasn't been compared yet.

## Studio 2.1.1, OS 1.3
- **Studio:** Linux, Windows and Android apps. Android app is 1.9 MB, down from 14 MB; fixed a crash on touch.
- **Lightbulb OS:** 20 patches, module menu, on-camera settings, Doom.
- **Research:** all notes and measurements up to stage B22.

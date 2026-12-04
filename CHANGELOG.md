# Changelog

## Unreleased

**Recording modes that can't be on together** (not tested on a camera yet)
- 6K XPan 50/60p together with 3K Open Gate 50/60p kept recording after Stop. Both rebuild the 4K 59.94p/50p entries at different sizes. Studio and Lightbulb OS let both be on: XPan won the shared settings, but 3K Open Gate still set the 4K picture width to 2880 and the tile columns, while XPan's encoder settings expected 3840.
- Such modes can no longer be on together, in Studio and in Lightbulb OS. Switching one on switches the other off and says so. Apply, Save to SD card and the camera refuse a set that has both, before anything is written.
- 12 modes are affected, mostly the 4K-based ones (XPan 48p and 50/60p, 3K Open Gate 48p and 50/60p, full-frame 12-bit 48p) and the Full HD-based ones (2K Open Gate, 3K CinemaScope and UltraScope). Full height 48p, All-Intra and ProRes go with everything.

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

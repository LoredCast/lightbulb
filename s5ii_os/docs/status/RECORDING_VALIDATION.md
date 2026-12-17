# Recording and Studio validation

The issue numbers below refer to [Lightbulb on GitHub](https://github.com/LoredCast/lightbulb/issues). The tests here apply to the current working tree. Host tests use memory-backed storage and cannot reproduce camera scheduling or USB power loss.

## First priority — repeated recording

### #13 · Internal SD freeze and patch persistence

Patch selection and the freeze have separate failure modes. Studio wrote version 9 while the OS gates stable display at 10 and warm start at 11. Legacy patch keys could also compete with explicit Stock choices. Both sides now use version 11 and prioritize explicit `patch.*` values. The reported log also shows a card without a `DATA` folder: every Lightbulb file went to the card root, while boot read settings only from `DATA`. The camera cannot create folders. It now saves and loads `\BULBCFG.TXT` in the root when `DATA` has no settings file, and a Studio install creates `DATA` and copies a root file into it. Check `DATA/BULBCFG.TXT` after saving one patch and again after restoring Stock. On a card without `DATA`, check the root file instead. The OS checks its own write by reading it back. Confirm the choice in Studio and again after a cold launch.

For a freeze with all patches stock, leave Direct Movie and Mirror disarmed. The hidden overlay still updates the ready dot and can flush logs to SD. Either activity could overlap a stock recording transition. Neither has been established as the cause.

1. With the same settings, lens and SD card, try three short recordings on stock alone. Repeat with Lightbulb hidden using AF-ON and **Settings → Background Test → Normal**.
2. If only the second run fails, save **Both off**, restart the camera and launch again. This skips starting the dot and defers routine SD log flushes while hidden. AF-ON stays active. A lockup can lose buffered log messages.
3. If that helps, try **No dot** and **Defer SD log** separately from fresh starts. Reboot between trials so a display hook installed earlier cannot skew the result. Return to **Normal** afterward.
4. A dot-only failure points to the display callback during mode changes. A logging-only failure points to file access during stock recording. If both off still fails, compare cold and warm starts and trace the input callback next. Record the last successful take and whether live view, REC and AF-ON still respond.

### #4 and #8 · Direct Movie and Mirror

The queue previously released its final slot before the disk write completed. A close or seek could overtake it. The writer now retains ownership through completion and reports drain failures. An offline test wraps a 9 MiB write across the buffer end, immediately closes and checks callback count, movie offsets and payload. This exercises the race window without proving the cause of the camera error.

Try consecutive stock 4K HEVC clips first. Check each file through its final frame and confirm AF-ON returns. Repeat separately with Direct Movie and Mirror. Only then change to 48p or All-I. Save the first failing write, byte count and close result in the log. A failure confined to one encoder calls for comparing buffer sizes and callback timing before changing storage timeouts.

## SSD RAW and throughput

### #10 · Recovery

Sequential writes track complete frames only after the containing write succeeds. Contiguous files can publish a flushed prefix about every five seconds. Fragmented files wait for close to publish the complete chain. Close batches neighboring FAT entries and attempts to trim a failed recording to its last complete frame. A drive that stops accepting metadata writes can prevent recovery. A stopped worker cannot safely release a live DMA buffer merely because a timer expired.

The simulated error test checks the exact recovered size and checksum, plus the first failed command status. For a hardware check, use spare media and stop normally after at least two checkpoint intervals. Check the last frame and audio, then record another take. Compare frame gaps near five-second boundaries. For a natural failure keep the BIN, matching TXT and LBLOG. Look for `FIRST_ERROR`, `CSW` and `writer stalled`. Avoid unplugging a writing drive.

### #11 and #12 · Throughput and crop alignment

A noisy row could shift the detected edge to 3072 and send an odd byte offset through a slow copy loop. The detector now samples multiple rows and the AArch64 copy handles odd offsets without shifting the crop. Repeat 4K DCI 25p and full-width 2.39 at 23.98p on the same drive, scene and exposure. Compare `SEN_RIGHT_VALID`, encode time, storage waits, dropped frames and timestamp gaps. Inspect both edges and the center seam. The binary audit checks instructions, not on-camera speed. Short clean runs cannot establish sustained limits.

## Studio checks

- **#9** Compare a minute of 23.98p with 24.00p and 25p. Check Auto export rate, final frame and end-of-take audio sync. The first streaming header is provisional. Final reports and later split headers can use the longer measurement. Studio rescans old clips without rewriting them.
- **#14 and #15** Export a tungsten and a daylight chart. Check both DNG illuminants and matrices. Compare dark motion and flat shadows at several crops for recurring blue stripes. In one saved 5952×2496 frame, mean blue on the affected rows fell from 49.89 to 41.58 in 12-bit codes, within the 41.57–41.60 range of the other phases. This single frame cannot establish temporal stability.
- **#16** Use a circle chart to check Studio's 1.6× preview. A native monitor option still needs a verified selector and checks of live view, playback and recorded geometry.
- **#6** Normal USB mode reports `04DA:2372`. Desktop Studio explains how to enter the expected mode and opens only `04DA:2370`. Verify the Windows driver against that ID.

## Changes requiring camera evidence

- **#3** The older 6K bitrate report and newer three-pipe setting differ. The latter reached about 200 Mbps at 23.98p. Compare actual stream bitrate, HEVC HRD and menu label on a matched stock and patched scene. If HRD stays fixed, trace the encoder's active rate-control block. FHD All-I 25/50p selects existing quality IDs 0xEE and 0x116. Compare the selected encoder and buffer layout with working 59.94p before changing those entries. Avoid 25/50p All-I meanwhile.
- **#5 and #7** Firmware strings identify phase detection and tracking tasks. They do not establish an accessible, signed focus error with a non-contact lens. Before implementing focus confirmation, sweep through a fixed target in both directions and check for a repeatable sign change, confidence and invalid readings. For AF tracking, compare focus acquisition and loss separately under low light and backlight with one lens. RAW row correction provides no focus-distance measurement.

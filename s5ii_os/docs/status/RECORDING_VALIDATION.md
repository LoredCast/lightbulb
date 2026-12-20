# Recording and Studio validation

The issue numbers below refer to [Lightbulb on GitHub](https://github.com/LoredCast/lightbulb/issues). The tests here apply to the current working tree. Host tests use memory-backed storage and cannot reproduce camera scheduling or USB power loss.

## #13 · Freeze during stock recording while hidden

The December 18 support bundle (nightly 1.9.0.22, Studio on Windows) has three sessions. Each ends at `OS: HIDDEN`, because SD logging is deferred during stock takes. Sessions 1 and 2 start with `WARM: resumed via stage-1 warm auto-start`: the camera restarted after the freeze and Lightbulb came back hidden. Patches were on this time (NR, sharpening and TDNR); the first report had them all on stock. On December 15 one session stayed hidden for 119 s without a freeze, so a REC press is the trigger, not passthrough itself. The tester reports a freeze within 1–2 s of REC, sometimes on the first take. After a factory reset of the camera, eight takes worked.

All of Lightbulb's DRAM (image at `0x1_C440_0000`, stacks, heap, frame pool, display buffers) sits in the 180 MiB RTOS↔Linux shared video ring, `0x1_C27E_0000..0x1_CDBE_0000`. It was proven idle in service mode and stays idle on the development camera. If a stock feature passes video through this ring during REC, the image follows the 28 MiB WAD window, which fills in about 1.2 s at 200 Mbps. That matches the timing. A factory reset clears network and streaming settings, which would explain the eight good takes. This is a hypothesis.

`kern_ringwatch.c` tests it. When Lightbulb hides, it writes a marker word every 256 KiB of the WAD window (unless a WAD is cached), the Doom arena (unless Doom ran) and the frame pool (unless a movie mode is armed), and every 16 KiB of the two guard gaps: about 520 words. It reads them through the uncached alias every 20 ms while hidden. The first change is logged as `RING: camera wrote guarded memory ...`. A 48-byte record in the zero cave at `0x1_0F93_7F00`, after the warm stub, survives the warm restart. The next boot then logs `RING: last session ended while hidden` and how many markers changed, with counts of all-FF and zero words. A boot-time fill would show as all-FF or zero; video data would not. On return the original words are restored. A hidden period with REC presses logs `intact` or the change summary.

### December 18 · First guard test (development camera)

Two stock takes to SD while hidden, then a power cycle while hidden, then Direct RAW (RAW381):

| Log | Result |
| :--- | :--- |
| LBLOG5 | First change 2215 ms after hide, 1 REC press, at `0x1_CAAA_0000`. On return: 167 of 520 markers changed, `0x1_CAAA_0000..0x1_CD42_0000`, no all-FF, no zero |
| LBLOG6, boot | `last session ended while hidden`; `after restart: 520 guard words intact`. A warm restart keeps the ring, so the after-restart report works |
| LBLOG6, second hide | First change 2398 ms after hide at `0x1_CC52_0000`. On return: 68 of 520 changed, `0x1_C336_8000..0x1_CD42_0000`, 4 zero words |
| LBLOG6, RAW381 | Direct RAW after the return recorded normally |

**The ring is not idle during stock recording.** The camera writes what looks like encoded data into it, from the WAD window to the end of the frame pool. On this camera the writes have so far missed the image, stacks and heap (`0x1_C440_0000..0x1_C540_0000`). The start position moves between takes, as a circular buffer would. How far it fills probably depends on bitrate against card speed. A camera whose buffer reaches the image freezes. This fits #13.

The guard now also covers the dataset, sample ring, export and scanout regions (662 markers) and logs the changed ranges (`RING: changed (N runs): start-end,...`). That maps where the camera writes.

**Consequence.** Lightbulb cannot keep its resident code, stacks and heap in this ring while stock recording runs. The fix is to move them to memory the camera never uses during recording, or to keep Lightbulb visible-only (unloaded) for stock takes. Data in the ring regions (frame pool, WAD cache, datasets) must be treated as lost after a hidden stock take.

### Finding memory outside the ring

The device tree does not fix the ring: the RTOS publishes `video-addr` and `video-size` at runtime in the `shared_commem` table (`0x4_AC00_0028`). The RTOS dump does not hold the address as a constant either, so the layout has to be measured.

**Diagnostics → Memory Survey** (Direct RAW Video, SET to start, SET again to save `DATA/MEMSURV.TXT`) reads 64 words from every 1 MiB block of `0x1_0000_0000..0x1_FFFF_FFFF` through the uncached alias. It never writes. Each loop step reads 48 blocks, visible or hidden; a full pass takes about 86 steps. For each block it notes the content at the start (all zero, all 0xFF, one repeated value, data) and whether it changed while visible, while hidden, or while hidden after a REC press. The file holds a 64 × 64 character map and the largest runs of at least 8 MiB that started blank and never changed.

A read of memory the controller protects could fault. Before each batch the survey stores the next block in a record at `0x1_0F93_7F70`, in the zero cave after the ring record. A session that ends with that record active is reported at boot (`MEMSURV: last session ended during a survey near ...`), and the next survey stops before that block.

Procedure: start the survey, then use the camera normally for several minutes. Hide Lightbulb and record stock takes in the heaviest modes, play back clips, open the menus, and connect HDMI and Wi-Fi if possible. Return, save. A `FREE` run that stays free across several sessions and modes is a candidate for Lightbulb's resident memory. Confirm it with a marker test before moving anything.

### December 18 · First Memory Survey (development camera)

117 s, 111 s of it hidden, 2 stock REC presses, 61 passes. The ring guard in the same session found 607 of 662 markers changed, from `0x1_C27E_8000` to `0x1_CDBA_0000`: one long take filled nearly the whole ring, everywhere except Lightbulb's unguarded live regions. The image block `0x1_C440_0000` was not hit in this session.

The survey shows large regions that started as all 0xFF and never changed, the largest `0x1_D960_0000..0x1_FFFF_FFFF` (618 MiB), then `0x1_2730_0000` (65 MiB), `0x1_1960_0000` (52 MiB) and `0x1_0480_0000` (44 MiB). Blocks that stay blank through video use may still be photo buffers (High Resolution mode, SH burst, pre-burst) or HDMI, Wi-Fi and playback memory. They must be surveyed in those modes and given a write test before Lightbulb moves there.

Second session (nightly build, 145 s, 140 s hidden, 4 REC presses, 72 passes; 4 RAW stills and 2 clips on the card, no High Resolution file): the ring guard saw 621 of 662 markers change. Above the ring, `0x1_E800_0000..0x1_E890_0000` (9 MiB) and one block at `0x1_E7B0_0000` changed after REC, so the top region is not entirely unused. `0x1_E890_0000..0x1_FFFF_FFFF` (375 MiB) and `0x1_D960_0000..0x1_E7B0_0000` (229 MiB) stayed blank in both sessions. The 52 MiB at `0x1_1960_0000` and 44 MiB at `0x1_0480_0000` also stayed blank twice. The 65 MiB at `0x1_2730_0000` shrank to 41 MiB.

**Top-memory write test.** While the Memory Survey runs, each hide also places one marker per MiB in `0x1_E890_0000..0x1_FFFF_FFFF` (375 words, at +8 KiB in each block, between survey sample points). They are checked every 20 ms with the ring markers and reported separately (`RING: camera wrote top memory ...`, `RING: top ...: n of 375 guard words changed`). Before writing, the record is marked as arming, so a write fault would be reported at the next boot (`RING: last session ended while placing guard words`). Lightbulb moves there only if the markers stay intact through High Resolution mode, burst, playback, HDMI, Wi-Fi and the heaviest video modes.

### December 18 · High Resolution mode freezes the development camera

With Lightbulb hidden, a High Resolution shot froze the camera completely; it needed a power-off. It happened twice, once with the Memory Survey and top-memory markers on and once with both off. An earlier High Resolution shot in the same session went through. Without Lightbulb started, High Resolution works normally. This is #13 reproduced: High Resolution compositing reaches the part of the video ring where Lightbulb's code, stacks and heap stay resident while its hooks and loop keep running. The ring guard's record does not survive the power-off, so the overwritten address is unknown.

**Exit with Memory Markers** (Direct RAW Video → Diagnostics) maps what the stock camera writes without any Lightbulb code running. At the end of the exit, after the display, input and pools are released, it places markers every 256 KiB in the free parts of the ring, plus one per MiB in both blank regions above it (`0x1_D960_0000..0x1_E7B0_0000` and `0x1_E890_0000..0x1_FFFF_FFFF`), 1266 words in all. The next Lightbulb start reads them before any pool is initialised and logs `RING: since exit: ...` for the ring and `RING: top since exit: ...` for the two regions above it. Then it sets the untouched blank words back to 0xFFFFFFFF. Start Lightbulb again from Studio in the same camera session, without powering off, so DRAM is certainly kept.

**Result, three High Resolution shots after Exit with Memory Markers** (each 100 MB RW2 plus a normal frame, all saved): 649 of 662 ring markers changed, `0x1_C27E_8000..0x1_CD92_0000`. The changed runs end at `0x1_C43F_C000` and resume at `0x1_C540_0000`, right next to Lightbulb's image, stacks and heap, and again on both sides of the log, status and back buffer pages. High Resolution uses the whole ring as a work buffer. All 604 markers above the ring (`0x1_D960_0000..0x1_E7B0_0000` and `0x1_E890_0000..0x1_FFFF_FFFF`) stayed intact, as they did through video, bursts and playback in both surveys.

Consequence: Lightbulb's resident memory has to move out of the ring, to `0x1_E890_0000..0x1_FFFF_FFFF`. Anything left in the ring must be treated as lost after any hidden period with stock capture.

### Relocation of the resident memory

Lightbulb's image, stacks, heap, log, status, command and IPC pages and the display shadow now sit in a 32 MiB resident block at `0x1_F000_0000` (see `docs/S5II_MEMORY_MAP.md`). The loader, the warm and button stubs, Studio and the developer tools all moved with it. What stays in the ring is handled like this while Lightbulb is hidden:

- **On hide:** Lightbulb writes back and drops its cache lines for the whole ring (`RING: released the ring's cache lines in N ms`), so nothing of its own can be written back onto camera data later. It also fingerprints the cached Doom WAD and the dataset store.
- **On return:** if a fingerprint changed, the WAD header is cleared, so Doom loads the WAD from the card, or the datasets are cleared. Each is logged.
- **Exit:** the cache lines are released before the input hook is removed. The exit's last log lines now reach the card.
- **Ring guard:** it now also covers the vacated 16 MiB slot at `0x1_C440_0000`, which brings the ring to 722 words. The top-memory markers skip the resident block, leaving 343 words.

**First camera test of the relocated build (development camera).** Lightbulb was hidden for 70 s through a High Resolution shot and four stock video takes. The ring guard saw 651 of 722 words overwritten, `0x1_C27E_8000..0x1_CDBA_0000`, including the slot that used to hold Lightbulb's code. The camera did not freeze. On return the datasets were cleared as designed, and Doom loaded the WAD from the card and ran with sound. Settings saves, the USB SSD (Linux helper and xHCI DMA through the new IPC page), and three RAW takes with audio all worked. So did a power-switch warm restart (the warm stub loads the new address). Releasing the ring's cache lines takes 16 to 19 ms per hide.

## #18 · 6K selection with 3K live view

### December 18 · On-camera check at 23.98p

After testing both Continuous AF settings on FW 3.7, the final 6K Dual Tap Test saved a complete frame in standby. The saved, camera and sensor copies all read 2. MOV quality `0x013A` requested slot 36 in both contexts at 23.98 Hz. Sensor mode 1 delivered 6064×4040 at 1×1 with a 5952×3968 ISP crop. The capture took 38 ms and returned `RC=0` and `MATCH=1`. An independent read of the 36,569,088-byte file verified CRC32 `c66761ac` and the 84-pixel overlap on all 3,968 rows.

The session log records two writes to `SENDUAL.TXT`. Only the second report survived, so it establishes the MODE2 result. The original reporter's 25p setup still needs a MODE2 check. This test measures one frame and does not establish sustained recording speed.

### Comparing the settings on firmware 3.7

On the affected camera, use Creative Video M, MOV 6K 3:2 FULL 25p. Disconnect HDMI for the comparison. In **Video → Focus → [Continuous AF](https://eww.pavc.panasonic.co.jp/dscoi/DC-S5M2/html/DC-S5M2_DVQP2839_eng/0079.html)** try **MODE1** and then **MODE2**. Return to live view and let it settle after each change. Panasonic documents that MODE2 keeps AF active in standby and uses more battery. HDMI output can switch MODE1 to MODE2 automatically. Restore your original preference after testing.

Run **Direct RAW Video → SET → Diagnostics → 6K Dual Tap Test** in each state. Save each `DATA/SENDUAL.TXT` before repeating the test. The next test replaces it. This comparison works on 1.9.0.27 using the sensor and drive fields alone. No stock recording or memory snapshot is needed.

| Expected at 25p | MODE1 | MODE2 |
| --- | --- | --- |
| Both drive slots | 47 | 35 |
| Sensor mode | 12 | 1 |
| Active raster | 3032×2012, 2×2 | 6064×4040, 1×1 |
| ISP crop | 2976×1984 | 5952×3968 |

Only a stable full readout with the correct crop enables the 6K tap. If the second test passes, try a short RAW clip. If it stays binned, compare the two reports. A failure after reaching mode 1 with the correct crop needs separate investigation.

### Additional checks

The [reported 3032×2012 descriptor and approximately 20 ms intervals](https://github.com/LoredCast/lightbulb/issues/18) fit a 50 Hz binned standby path. A 2976×1984 ISP crop is consistent with that. A 4K scope crop from the full readout and 6K → 3K oversampling both need the unbinned source. The HUD checks the actual sensor, crop, codec and recording destination. The recorder waits up to 300 ms for stable geometry before it touches the tap. It never forces a sensor switch.

1. Select [Creative Video](https://eww.pavc.panasonic.co.jp/dscoi/DC-S5M2/html/DC-S5M2_DVQP2839_eng/0078.html) on the dial. Try MOV, 6K 3:2, FULL, 25p or 23.98p. Return to live view. This is a test of standby behavior. A matching quality label alone cannot confirm the live readout.
2. In **Direct RAW Video → SET**, choose **6K Full Readout**. If the HUD says **WAIT**, run **Diagnostics → 6K Dual Tap Test** first. A rejected capture still saves the drive chain in `DATA/SENDUAL.TXT`. Save this file before testing another mode. This is the lowest-impact diagnostic if tracing previously caused a freeze. For a test with stock recording, disarm Direct Movie and Mirror. Choose **Diagnostics → Trace Live Sensor → SET**. This immediately saves a baseline in `DATA/SENTRACE.TXT` with `STATUS=ARMED`. Save any earlier trace first. The yellow dot and Lightbulb's display callback are off during this test. AF-ON still works.
3. Hold AF-ON to hide Lightbulb. Wait two seconds, record a short stock clip to SD, stop and wait for the card activity to finish. Hold AF-ON again. Press **SET** to reopen settings, then **SET** on **Save Sensor Trace**. Look for `STATUS=SAVED` in the same file. If the camera crashes before the save, the initial snapshot only describes the state before hiding Lightbulb. No trace samples are written during the stock take.
4. **6K live now** means the full readout is available at save time. Try **6K Dual Tap Test** on a detailed scene. Then mount the SSD and test **Stream (USB SSD) → Direct 12-Bit → 4K 2.39**. If 6K appeared only while hidden, compare the timestamps with the REC presses. If 6K never appeared, compare the dial position and the two drive columns with a known working setup. Change one camera setting per run.

The trace samples RAM about every 100 ms and saves up to 40 distinct states. Shorter changes may be missed. The button counters mark physical presses, including shutter half-presses. They cannot establish that recording actually started. A value of 1 in the `ready` column means mode 1, 6064×4040, 1×1 and a 5952×3968 crop. The two drive indices are diagnostic only. On FW 3.7 the code at `0x11D25C9E0` reads context offset `0x1C`. Call sites at `0x11CE9D9DC` and `0x11CD7D300` supply the two contexts. The rate table at `0x11EAB8470` gives nominal hundredths of a hertz. An invalid index produces zero.

### Reading the FW 3.7 drive chain

The initial December 18 card contained 237 RAW reports with a sensor mode, all mode 1. In MEMSN05 through MEMSN08 the MOV quality was `0x013A`, both drive contexts held 36, and the live descriptor and ISP crop matched unbinned 6K. These are working-camera observations. The affected camera’s trace arrived later.

`SENTRACE.TXT` v3 records the format, MOV slot, area flag and both dispatch lookups at sample time. `RAWPROBE.TXT` and `SENDUAL.TXT` also report these fields. For MOV, `fmt=6`, read the QID at `0x116092592`. The old mode lab read the AVCHD slot at `0x11609258E`. A saved MOV QID remains in RAM even when a different container is active.

| Observation | Interpretation |
| --- | --- |
| MOV `0x0139`, slot 23, 27 or 47, dispatch 7, requested and live mode 12 | 6K25 selection with a stock 50 Hz binned drive. This fits the report. |
| Slot 11 or 35, dispatch 1, requested mode 1 | Stock 25 Hz full readout requested. Check live mode and crop separately. |
| Dispatch 1 maps to mode 12 | The full-readout mapping has changed. Check active overrides before blaming standby selection. |
| Requested 1, live 12 | Could be a transition, a pending context or a stale value. Compare both contexts over several samples. |
| Live 12 → 1 → 12 with a 5952×3968 crop during mode 1 | Evidence of a temporary full readout. Check REC edges and the actual clip duration. |
| Requested mode or dispatch equals −1 | Invalid table index, entry or descriptor. No inferred mode. |

The trace resolves each bounded drive slot through `0x11EAB4C30` and each dispatch through `0x11EADA6B0`. It validates the descriptor address against the fixed mode table. The recorder still requires a stable full-resolution live path. No sensor setting is forced. The Sensor Lab stock choice means no override. It does not report the active mode.

### December 18 · Standby drive choice on FW 3.7

Nightly 1.9.0.22's trace from the affected camera (Creative Video M, MOV 6K 3:2 FULL 25p, all patches stock) shows slot 47 (dispatch 7, mode 12, 3032×2012 2×2, 50 Hz) in standby. 104 ms after REC the camera switches to slot 35 (dispatch 1, mode 1, 6064×4040 1×1, 25 Hz). 728 ms after the stop it returns to slot 47. The MOV quality stays `0x0139` throughout. The camera can do the full readout; it chooses not to while idle.

The firmware picks the drive from per-frequency tables of 24-byte entries `{drive id, group, slot, fps, descriptor}`. `0x11d25d4e0` selects the table from a 64-bit key, and the low 16 bits index the entry. In the 25 Hz table (`0x11EAB6928`, 70 entries), the 6K entries (ids 84–100) use slot 35. Ids 114 and 115, appended at entries 68 and 69, use slot 47. In the 29.97/23.98 table, ids 114–117 use slots 46 and 48.

`0x11d259a40` builds the key. At `0x11d259cd0` it replaces the drive id with `0x72` (114) when state byte `+0xC` is set and `+0x8` is clear. `0x11d25b2f0` fills that state:

- `+0x8` means "recording": the caller's flag AND `0x11d375920()`. When it is set, standby is not involved.
- `+0xC` = (`0x11d375b20()` == 0).

`0x11d375b20` returns:

| Condition | Result |
| :--- | :--- |
| run flag 12 set (u32 `0x10FA5D7E0` + 0x30, either check) | 2 |
| `0x11d363d10()`: settings byte `+0x22`, byte `+0x4F4`, u16 `+0x4FC`, or u16 `0x115D5A5C4` (with two more checks) non-zero | 0 |
| otherwise | settings byte `0x1172B9820 + 0x110` = `0x1172B9930` |

This is the first selector only. In nightlies through 1.9.0.27, `STANDBY_DRIVE` could report `FULL` here even when both sensor requests were binned. The early selector fields remain available for comparison.

### December 18 · Nightly 1.9.0.23 report from the affected camera

SENDUAL and SENTRACE v4 from the affected camera show `STANDBY_SETTING=2`, `STANDBY_FLAG12=0`, `STANDBY_FORCE=0,0,0,0`, the same values as the working camera, while both contexts still request slot 47 (dispatch 7, mode 12, 50 Hz). The getter path through `0x11d375b20` therefore does not explain the difference. Drive id `0x72` is also produced by `0x11d25a3d0` (jump table at `0x11d25a650` on an id up to `0x247`, `mov w23, #0x72` at `0x11d25a664`), which builds the key from a request struct with other flags (`0x11d25e070`, `0x11d25e0c0`, `0x11d25da20`). Both key builders read only a few hundred bytes. The getters at `0x11d375780..0x11d375c50` all read the settings block `0x1172B9820` (`+0x8`, `+0x22`, `+0x10C..+0x117`, `+0x1B3..+0x206`, `+0x250..+0x264`, `+0x4F4..+0x50F`). The rest comes from the run flags at `0x10FA5D7E0`, the status word at `0x1172BE1A8` and the two drive contexts. `0x11d25a3d0` also tests bit 0 of the EEPROM mirror u16 at `0x10F888830` and then takes a separate key path. That is a per-unit adjustment value and a candidate for a difference between production batches.

From the next nightly, SENDUAL.TXT and the status export end with `DRV_*` lines: these windows as hex, with any run of 4 or more printable bytes masked as `..`. No full memory snapshot is needed. Reference values from the working camera (MEMSN00 and MEMSN04 identical, 6K standby on slot 34):

```
DRV_SET000=12010000040104000000000000007c1500002c02000003515118201800000500010000000000f0006400000000000000
DRV_SET100=0016000101000101010101000600000002020000000000000000180f00000000
DRV_SET1B0=505f5f001e00000000000000010000000000000000000000000000000000000000000400000000010000a00078000000000000000000000000000000000000000100000000000000000300020a03050001000001010002000101000000000002
DRV_SET250=00000001a20355000000000000003f020000000100006400
DRV_SET4F0=6900460000291300000000000000010104000101000000003c00000000000000
DRV_RUNFLAGS=0100000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000100000000000000000000000000000000000000000000000700000000000000f094251d010000007090251d010000007090251d01000000
DRV_STATUS=00000000
DRV_CTX_A=0e000000000000000100000000000000010000000300000003000000220000001e00000001000000a041ab1e010000005014c8000d00000003000000010101010c000000000000006400000000000000
DRV_CTX_B=0e000000000000000100000000000000010000000300000003000000220000001e00000001000000a041ab1e01000000b8642b170100000080642b1701000000b0642b17010000001200000000000000
DRV_EE8820=0000000000000000000000000010000000000000010000000000000000000000
DRV_A400=0000000000000000000000000000000000000000000000000000000000000000
```


### December 18 · Affected camera compared with the working camera

The reporter sent a standby Memory Snapshot from nightly 1.9.0.23. Compared with MEMSN00 from the working camera, the initial survey found differences in the camera settings and drive contexts. Identical inputs: the run flags, the status word, `0x115D5A5C4`, and the EEPROM word `0x10F888830` (`0x1000` on both, so no per-unit path). The contexts show frame rate 25 (`+0x20 = 0x19`) against 30 (`0x1e`) and slot 47 against 34. The settings differ at `+0x000`, `+0x016..+0x01e`, `+0x109`, `+0x111`, `+0x11a`, `+0x1f9` (2 against 3; `0x11d3757a0` copies it into the drive state), `+0x263` and `+0x4f0..+0x4fb`. The working camera's snapshot was taken at 29.97p and the reporter's at 25p, so the comparison mixes two system frequencies. In the 25 Hz table, drives 114 and 115 both use slot 47. The working camera, set to 50 Hz and 6K 3:2 25p, idles on slot 35 (`DRIVE_A=35`, 25.00 Hz, `STANDBY_DRIVE=FULL`). So 25p alone does not select slot 47. With the frequency equal, the settings still differ at `+0x000`, `+0x016..+0x01e`, `+0x109`, `+0x111` (1 against 2), `+0x11a`, `+0x263` (0 against 1) and `+0x4f0..+0x4fb` (`+0x4fb` 1 against 0); `+0x1f9` is now equal. Of these, only `+0x111`, `+0x263` and `+0x4fb` lie in what the drive getters read. In the contexts, `+0x1c` holds the slot (`0x2f` = 47 against `0x23` = 35), and `+0x30` holds a width of 3072 against 6144, so the reporter's camera idles on a binned readout.

### Second standby decision and offline replay

In the affected snapshot the active request is 18 (`0x12`). The 25p request reaching `0x11D25A3D0` is `[18, 1, 0, 1, 84, 2, 0, 0]`. At `0x11D25A598` the firmware calls `0x11D262440`. In this state the decision requires both `0x11D376530() == 2` (settings **+0x111**) and `0x11CF2F270() == 0` (bit 1 of the mirror at `0x10F88882E` clear). The earlier selector reads **+0x110**. Both cameras have 2 there.

A local instruction replay of `0x11D25B6F0(18)` on read-only snapshots, with the input byte varied in the simulator, gave the following results. This checks firmware selection only. It cannot verify the menu label or perform a sensor transition.

| Snapshot | +0x111 | Drive ID | Key | Slot | Drive rate | Dispatch → mode |
| --- | --- | --- | --- | --- | --- | --- |
| Affected 25p | 1 as captured, or 0 | 115 | `0x1120000045` | 47 | 50 Hz | 7 → 12 |
| Affected 25p | 2 | 85 | `0x1120000001` | 35 | 25 Hz | 1 → 1 |
| Working 23.98p | 2 as captured | 91 | `0x3020000003` | 36 | 23.98 Hz | 1 → 1 |
| Working 23.98p | 1 or 0 | 116 | `0x302000006F` | 48 | 47.95 Hz | 7 → 12 |

On the affected snapshot, varying +0x110, +0x263 or +0x4FB individually left slot 47 selected. At 25p the fallback indexes `0x11EAB3AD0[2]` for ID 115. The other branch maps 84 to 85 through the jump table at `0x11EAB31B0`. The two entries at indices 69 and 1 of `0x11EAB6928` both specify 25 fps. Slot 47 runs the sensor at 50 Hz, so looking up the table by rate alone misidentifies the entry as ID 114.

Menu item `0x114E` offers values 1, 2 and 0 in that order. Its setter at `0x11D01B470` updates the saved mirror at `0x10F81FF3E` and the camera byte at `0x116092952`. The camera also computes an effective value at `0x11D0108A0`, including a path from 1 to 2. `0x11CB2E340` copies the value to offset +0x111 of the state passed to the sensor task. The drive getter reads it at `0x1172B9931`. All three values are 1 on the affected snapshot and 2 on the working snapshot. The value order, standby behavior and conditional promotion match Panasonic's Continuous AF setting. The 23.98p MODE2 test above agrees with this mapping.

In the new reports, `STANDBY_DRIVE` summarizes the two resolved requests (`FULL`, `BINNED`, `OTHER`, `MIXED` or `UNKNOWN`). Check the live descriptor and crop separately. `CONT_AF_SAVED`, `CONT_AF_CAMERA` and `CONT_AF_SENSOR` show the three copies. `STANDBY_INHIBIT` reports the final bit check. SENTRACE v5 appends these four fields to each sample. Lightbulb only reads these values.

## Exposure keys and scopes in Direct RAW Video

FW 3.7's key table at `0x11E74B298` lists ISO as bank 0 bit 23. Half-press is bit 8 and full shutter is bit 9. The front and rear dials are bank 1 bits 0 to 3. Bank 1 reaches the camera whenever Lightbulb owns the buttons; only a learned REC bit is held back. The first build of this feature narrowed bank 1 to the four dial bits; that is reverted. In the ready view the ISO key also reaches the camera, plus one half-press within 5 s to confirm. During a take, ISO is held back.

### December 17 · First camera test

The memory snapshots MEMSN05, 06 and 07 were taken at 1/50 f/2.8, 1/100 f/2.8 and 1/50 f/5.6. All carry the Workbench label ISO 640. The exposure block next to the known ISO words holds the following:

| Address | Meaning | 1/50 f/2.8 | 1/100 f/2.8 | 1/50 f/5.6 |
| --- | --- | --- | --- | --- |
| `0x115CA5D00`, `5D04` | shutter, 1/s × 10 | 500 | 1000 | 500 |
| `0x115CA5D34` | APEX Tv × 256 | 1445 | 1701 | 1445 |
| `0x115CA5D32` (u16) | APEX Av × 256 | 760 | 760 | 1280 |

The HUD now shows shutter, aperture and ISO. The shutter is trusted only when both copies agree and Tv matches them within 1/8 stop.

The tester reported three problems: ISO did not change, the dial changed shutter once and then stopped after a toggle, and there were drops and lagging false colour. The reports show the following:

- **RAW359 and 360** were 6K → 3K open gate at 9.2 and 9.6 fps. Encoding averaged 51 ms per frame against 41.7 ms. That matches RAW349, recorded before the scopes existed. The ready view now shows *OG: about 10 fps* for this combination.
- **RAW361 to 364** were 6K → 3K 2.39 with 1, 29, 8 and 0 drops. RAW362 had HUD redraws of up to 12.6 ms and 13 bank retries right after a redraw. With encodes near 35 ms, the full HUD ran only when forced every 2 s, which is why false colour lagged. RAW364 ran with 58 redraws of at most 4.6 ms and no drops.
- The log has no key events. None of the reports records an ISO other than 640.

The scopes now refresh in steps of their own: the waveform, or a third of the false colour. A step runs only in a frame's spare time and redraws only cells that changed. The full HUD no longer redraws the scopes. The extra 8 ms HUD budget for the scopes is gone. Sampling reads only the cache lines it needs and waits until the previous samples are on screen. The report adds `MONITORS`, `SCOPE_SAMPLES`, `SCOPE_STEPS` and `SCOPE_MAX_US`. The log records `RAW: scopes ...` on each toggle. It also writes an `EXPO:` line whenever passed ISO or dial presses or the camera's shutter, aperture or ISO change.

### December 17 · Second camera test

LBLOG0 and RAW365 to 366 show the following:

- **Dials before the first AF-ON round trip.** From 16 to 43 s every rear dial step changed the shutter (1/30 to 1/320) and every front step changed the aperture (f/2.8 to f/5.6).
- **Dials after the round trip (44 to 50 s).** Lightbulb still passed every step (front 16 → 27, rear 14 → 19), but shutter and aperture stayed at 1/50 f/2.8. That held after a relaunch of the module at 141 s. The camera receives the dial and ignores it.
  - Ruled out: a stuck AF-ON (AF-ON keeps one owner through its release, and the visibility switch does not reset that); the display-commit hook (three-argument calls, passed through unchanged while Lightbulb is visible); the final layer votes (slot 19 = 0xF4 both at boot and on return).
  - The camera's own UI changes exposure in passthrough. MEMSN05 to 07 were taken after round trips with the shutter changed there.
- **ISO.** `passed iso=0` throughout: the hook never saw bank 0 bit 23 pressed. The FW 3.7 table pairs KEY_ISO with 0x800000, but the S5 II's top ISO button may send another bit, such as an Fn key.
- **Scopes.** RAW365 (waveform) dropped 2 of 499 frames, with steps of up to 7.5 ms. RAW366 (false colour) dropped 15 of 424, with steps and HUD redraws of up to 13 ms and 16 late loops. Each of the three display-plane buffers catches up on every row a step dirtied, so a step's rows are scaled again during the next HUD redraws.

Changes in this build:

- False colour is drawn in six bands instead of three.
- A drawn zone stays until the sample is more than 2/16 stop outside it. Clipping still shows at once.
- The step cost estimate rises at once to the slowest step, and a step needs 3 ms to spare instead of 2.
- The log adds `keys0=` (every bank 0 key bit pressed while the RAW view is open) to each `EXPO:` line.
- After four dial steps without a change, the log adds `EXPO: camera ignored N dial steps`, followed by the LCD's layer votes and request masks.
- The same vote line is logged at every RAW start.

### December 18 · Third camera test

LBLOG1 and LBLOG2 show the following:

- **Key bits.** ISO is bank 0 bit 23 (0x800000), as the firmware table says. The control dial around the four-way pad is 0x4000000/0x8000000, and WB is 0x1000000. Lightbulb passed none of the control dial, so it did nothing.
- **Hidden ISO screen.** An ISO press opens the camera's ISO screen under Lightbulb. From then on every dial changes ISO (640 → 8000 → Auto → 320 in LBLOG1, 78 to 131 s), until a half-press closes the screen. Lightbulb passed half-press only within 5 s of the ISO press, so the screen stayed open for a minute.
- **Round trip.** After each AF-ON round trip the camera again ignored the dials (`camera ignored` at 166.7 and 174.9 s in LBLOG1, 81.8 s in LBLOG2). The LCD's vote slot 1 changed from 0xBD to 0xBC between the return (`RAW start` at 79.4 s, still 0xBD) and the first ignored dial (81.8 s). It stays 0xBC. All other slots and the request masks match the working state.
- **Snapshots.** Only MEMSN08 was written, before the round trip. A comparison with MEMSN05 to 07 (Dec 17, after round trips) mostly shows a different video mode (2880×1920 against 3840×2160), so snapshots from different sessions cannot isolate the state.

Changes in this build:

- In the ready view, half-press and the control dial reach the camera, like ISO. Full press never does. During a take none of the three passes.
- The yellow hint `ISO screen open: dials set ISO, half-press closes` shows after an ISO press, and again whenever the camera's ISO changes, until a half-press.
- The vote probe: the first instruction of the layer-vote function (0x11CE2F6C0) jumps through a 16-byte stub at 0x11CB2B200, at the end of the zero cave Movie Mirror also uses, to `lantern_vote_entry`. It logs `VOTE: dispD slot S 0xOLD -> 0xNEW by 0xCALLER` for each change made by camera code. The probe is installed at boot, logs at most 400 lines, and is removed at exit.
- The ignored-dial check counts only rear dial steps; the front dial can stop at the lens's widest aperture.

### December 18 · Fourth camera test

LBLOG3, LBLOG4 and RAW367 show the following:

- **ISO and dials.** ISO, half-press and the control dial work in the ready view.
- **Round trip.** The vote probe names the writer: camera code at 0x11EE5BDA0, in a loop that applies pending LCD votes, turns slot 1 from 0xBD to 0xBC (GR0 off) about 0.2–0.4 s after each return to Lightbulb. It never does so on the first launch. Slot 1 goes back to 0xBD within 70 ms of a half-press (218.7 s in LBLOG3, 42.3 s in LBLOG4). Whether the dials work again after that half-press has not been tested.
- **REC during the take.** RAW367 went to the SD card, which could not keep up: 34.3 MB/s against about 41.5 MB/s needed (1.73 MB per frame at 23.98 fps). The report shows 211 dropped frames, 120 late loops, loops of up to 191 ms and 5.1 s spent waiting for the card. The take checks the buttons once per loop and compared only the held state with the previous check, so a REC or LEFT/RIGHT tap shorter than the loop was lost. The take ended on a REC press (`STOP_REASON=0`) at 283 s and saved cleanly. LBLOG3 ends after the take's own log, and the camera was then switched off.
- **Restart.** LBLOG4 was a warm resume. The probe's jump in the layer-vote function was still in RAM, so the vote API and plane checks failed (`PLANE: firmware functions do not match FW 3.7`) and the display ran degraded.

Changes in this build:

- The input hook records every key that goes down. A key pressed and released between two checks still sends one press and one release, so REC, LEFT and RIGHT work in a slow take loop.
- The vote probe is removed. At boot, Lightbulb puts back the stock first instruction of the layer-vote function if a previous session left the jump, and logs `VOTE: removed a vote probe left by a session that did not exit`.
- While the camera votes GR0 off (slot 1 bit 0), the ready view shows the yellow hint `Camera dials asleep: half-press once to wake them`, and the log records `EXPO: camera dials asleep` and `awake`.

### December 18 · Fifth camera test

LBLOG5 and RAW368 show the following:

- **Half-press.** After the round trip the dials fell asleep (76.8 s). A half-press woke them (86.2 s), and shutter and aperture then followed the rear and front dials.
- **REC.** RAW368 went to the SD card and ran until the battery was pulled. It has no report, and the session log stops before the take. The clip holds 1559 frames over 69 s at a steady 22 fps, normal to the last frame, so the take loop kept running and checked the buttons every frame. REC presses therefore never reached Lightbulb as a press. With all three cores encoding, the camera's key task runs late, and a tap can arrive as one packet with both its press and its release bit. The hook read the held state as (held | press) & ~release, which drops exactly that packet. The dials kept working because they are read from the press bits.
- **Scopes.** During a take the scopes refresh only in a frame's spare time. A slow step (8 ms waveform in RAW367, 13 ms false colour in RAW366) raised the cost estimate, and only a step that ran could lower it again. On a busy take no step ran, and the scopes stayed on an old sample for seconds. Lost LEFT/RIGHT taps added to this.

Changes in this build:

- The hook also latches the press bits of each key packet, so a tap packed into one packet still sends one press and one release.
- The take report adds `STOP_KEY` (REC, SET, DISP, JOYSTICK, HOME, AFON_HOLD or NONE), `KEY_PACKETS`, `REC_PRESS_PACKETS` and `REC_TAPS_IN_ONE_PACKET`.
- A scope step runs at least every 200 ms during a take (`SCOPE_FORCED` counts them). A frame without a step lowers the cost estimate. A full false-colour pass takes about 1.4 s on a busy take; the waveform updates every 200 ms or sooner.

### December 18 · Sixth camera test

LBLOG6, RAW369 and RAW370 (both on the SD card) show the following:

- **REC.** Both takes ended on REC (`STOP_KEY=REC`), but only after several presses. The new counters show why: `KEY_PACKETS=1` in the 12.5 s of RAW369 and 6 in the 40 s of RAW370, against many per second in the ready view. During an SD take the camera hardly delivers key packets at all, so most presses never reach Lightbulb. No packet carried a press and its release together (`REC_TAPS_IN_ONE_PACKET=0`), so packed taps were not the cause. Every take with REC trouble (RAW367–370) went to the SD card. The camera's own file service carries those writes, so the task that delivers key packets is probably busy with or blocked by them.
- **Scopes.** RAW370 had 231 waveform samples and 462 steps in 40 s, 41 of them forced (`SCOPE_FORCED`).
- **Half-press.** The dials fell asleep after the round trip and woke with a half-press (LBLOG6, 112.9 and 116.8 s).
- **Battery and time left.** The battery level code (`bat_remain.c`) compares a value with per-battery tables to choose the camera's bars; no percentage was found. It reads its input from the same block of 16-bit values as the sensor and battery temperatures (0x10F818000 + 0x1222/0x1226/0x1228). The camera's file service has a likely free-space call (op 0x1F), but its arguments are unproven and it may allocate, so it is not used.

Changes in this build:

- REC from GPIO. In the ready view, each REC press the hook sees is compared with the GPIO data registers the camera's KEY task polls (0x0D151000, 26 words; 0x0DFFB000, 8 words). Bits that move with no key held are ignored. When one bit is left, the log says `INPUT: REC also read from GPIO …`. During a take, that bit counts as REC alongside the key packets. When the take ends, the REC state is taken over without an edge, so a late packet cannot start a new take.
- The take report adds `INPUT_MESSAGES` (all messages the input task handled), `REC_GPIO` (the learned bit, or `NONE` with the candidates left) and `REC_GPIO_PRESSES`.
- With an SSD, the ready view shows the time left at the estimated rate, and the REC HUD shows it at the rate measured in the take.
- `BATT: minute +0x1200: …` logs offsets 0x1200–0x127F of that value block once a minute while Lightbulb is visible.

### December 18 · Seventh camera test

LBLOG7 and RAW371–374 show the following:

- **REC from GPIO works.** The first ready-view press taught `0x0D151038 bit 0x20` (low while held). Both SD takes (RAW371, RAW372) received no REC packet (`KEY_PACKETS` 0 and 2, `REC_PRESS_PACKETS=0`) and stopped through GPIO (`REC_GPIO_PRESSES=1`). The input task handled 16 messages per second during SD takes and 93 per second during an SSD take (`INPUT_MESSAGES`). One stop still took two presses. The bit was read only once per take loop, so a quick tap fell between two reads.
- **Drops.** RAW374 (SSD, no scopes) dropped none. RAW373 (SSD, waveform and false colour) dropped 28 of 652. False colour took 19 samples in 27 s, so it lagged by seconds. The SD takes dropped 10 and 7 % because the card writes about 36 MB/s and this mode needs about 41.5.
- **ISO.** All four takes used the manual noise model ISO 640 (`ISO_SOURCE=MANUAL`), which matched the camera. S5R2_LL12 is lossless and does not use it.
- **Battery block.** Over 2 minutes, +0x1200 fell 846 → 815, +0x121A fell 480 → 436, +0x1218 held at about 660 and +0x1202 at about 2461. +0x1220/+0x1222 (305 K) and +0x1224/+0x1226 (297 K) are temperatures. A longer drain is needed.

Changes in this build:

- Every 1 ms sleep during a take, including the capture task's, samples the learned REC bit, so a tap between two loop reads still stops the take.
- False colour is held back during a take and returns afterwards. The waveform stays.
- With a lossy (noise-matched) codec and a manual ISO model, the ready view shows the model and the camera's ISO in yellow when they differ.

### December 18 · Eighth camera test

LBLOG8 and RAW375–377 (SD) show that the REC GPIO line was never learned in this session (`REC_GPIO=NONE (0 candidates after 0 presses)`). All three ready-view presses logged "REC press without a GPIO change". The learner sampled the GPIO every 20 ms whenever no key packet showed a key held. The REC packet arrives late, so a sample taken between the press and the packet saw the REC line move "with no key held" and marked it as noise for the rest of the session. In LBLOG7 the first press happened to beat that sample. Without the line, stops again depended on the rare key packets. RAW375 and RAW376 also dropped 26 % and 23 % (loops up to 188 ms) on the SD card.

Changes in this build:

- The REC line found on this camera (0x0D151038 bit 0x20, low while held) is used from boot. It stopped RAW371 and RAW372 with no REC packet at all. The report shows it as `REC_GPIO=0x0d151038:0x00000020:LOW:KNOWN`.
- Each ready-view REC press checks the line: it must be held, or have gone down within the last three seconds and after the previous press. The log says "REC press seen/NOT seen on the REC GPIO line", and the report adds `REC_GPIO_CHECKS=<seen> seen, <missed> missed`. Two misses in a row make Lightbulb forget the line and learn it again.
- Learning keeps changes in one-second buckets. A press looks back three seconds, and a bucket counts as noise only when no REC press came near it, so a late packet no longer hides the line.
- During a take the capture task (LBSRO, the highest priority) samples the line every millisecond while it waits for a frame, even when encoding falls behind.

### December 18 · Ninth camera test

LBLOG9 and RAW378–380 (SD): the known REC line was in use, and no take dropped a frame. RAW379 was stopped through the line at 33.031 s. The camera's REC packet for that same press arrived 110 ms later, after the take had ended, and started RAW380 (`REC press NOT seen on the REC GPIO line`). One tap became two.

Changes in this build:

- In the ready view, a REC packet from the camera's own REC button needs its own press on the REC line: the line must have gone down within the last three seconds and after the last press that was used. A press read from the line during a take counts as used, so its late packet is ignored ("REC packet without its own press on the line: ignored"). A REC learned on another key is not checked.
- If REC is still held when the ready view comes back after a take, that is not a new press.
- If the line misses two presses in a row, the second press goes through and the line is learned again, so a wrong line costs at most one press.

### Next test

1. Record several short takes and stop each with one quick tap on REC. Each tap should do one thing.
2. Bring back `LBLOG*.TXT` and the `RAW*.TXT` reports.

## First priority — repeated recording

### #13 · Internal SD freeze and patch persistence

Patch selection and the freeze have separate failure modes. Studio wrote version 9 while the OS gates stable display at 10 and warm start at 11. Legacy patch keys could also compete with explicit Stock choices. Both sides now use version 11 and prioritize explicit `patch.*` values. The reported log also shows a card without a `DATA` folder: every Lightbulb file went to the card root, while boot read settings only from `DATA`. The camera cannot create folders. It now saves and loads `\BULBCFG.TXT` in the root when `DATA` has no settings file, and a Studio install creates `DATA` and copies a root file into it. Check `DATA/BULBCFG.TXT` after saving one patch and again after restoring Stock. On a card without `DATA`, check the root file instead. The OS checks its own write by reading it back. Confirm the choice in Studio and again after a cold launch.

For a freeze with all patches stock, leave Direct Movie and Mirror disarmed. The hidden overlay updates the ready dot. The new build defers routine SD logging from the first detected stock REC or shutter press until the UI returns. A remote start can bypass those buttons. An active sensor trace defers routine logs throughout the hidden interval, so leave it off for the baseline freeze test. Either activity could overlap a stock recording transition. Neither has been established as the cause.

1. With the same settings, lens and SD card, try three short recordings on stock alone. Repeat with Lightbulb hidden using AF-ON and **Settings → Background Test → Normal**.
2. If only the second run fails, save **Both off**, restart the camera and launch again. This skips starting the dot and defers routine SD log flushes while hidden. AF-ON stays active. A lockup can lose buffered log messages.
3. If that helps, try **No dot** and **Defer SD log** separately from fresh starts. Reboot between trials so a display hook installed earlier cannot skew the result. Return to **Normal** afterward.
4. A dot-only failure points to the display callback during mode changes. A logging-only failure points to file access during stock recording. If both off still fails, compare cold and warm starts and trace the input callback next. Record the last successful take and whether live view, REC and AF-ON still respond.

Each LBLOG slot now contains a snapshot of the current boot's rolling RAM log. On long runs the oldest lines roll off. The old append path preserved as much as 64 KiB from earlier sessions even after a new boot wrote its header. A new boot blanks the unused tail of the old slot.

### #4 and #8 · Direct Movie and Mirror

The queue previously released its final slot before the disk write completed. A close or seek could overtake it. The writer now retains ownership through completion and reports drain failures. An offline test wraps a 9 MiB write across the buffer end, immediately closes and checks callback count, movie offsets and payload. This exercises the race window without proving the cause of the camera error.

Try consecutive stock 4K HEVC clips first. Check each file through its final frame and confirm AF-ON returns. Repeat separately with Direct Movie and Mirror. Only then change to 48p or All-I. Save the first failing write, byte count and close result in the log. A failure confined to one encoder calls for comparing buffer sizes and callback timing before changing storage timeouts.

### December 17 · Camera Patches and display

The camera kept 1,660 bytes after a 1,659-byte config write. Previous firmware returned -5 on readback. With the new build, change an option that shortens the file and press Q. Reopen Camera Patches after a warm restart. Confirm the change persists and the log says `CFG: save` with `rc=0`. The OS fills the previous tail with blank lines and still verifies the entire write.

PS529217 and PS529218 each decode at 2880×1920. They contain 690 frames at 59.94p and 1,056 frames at 48p respectively. The former came from the combined 50/60p option. No 50p clip or fault record establishes the cause of the reported shutdown. Avoid the combined patch for important takes. The SSD was mounted before the last patch changes in that session. For an isolated 48p check, leave USB disconnected and use only that patch on SD.

For standby, let the camera enter power save with Home visible. If both LCD video request bits clear for three seconds, the menu should hand control back to the camera. Wake the camera and hold AF-ON. Look for `DISP: LCD video off` in the log. This is a display-state heuristic and can miss sleep if the camera leaves the mask unchanged.

## SSD RAW and throughput

### December 17 · Baseline before parallel copying

Studio decoded all 2,552 frames of RAW337 through RAW349. Each clip had a footer and continuous audio chunk numbering. Missing video timestamps are real. Compare new takes against these results on the same detailed scene.

| Clip | Mode | Recorded fps | Missing frames |
| --- | --- | --- | --- |
| 337–342 | Oversampled scope, several codecs | 17.4–23.8 | 203 total |
| 343 | Binned open gate, lossless | 24.0 | 0 |
| 344 | Full 6K open gate, Log10 | 8.0 | 60 |
| 345–346 | Direct 12-bit open gate | 19.2–20.5 | 30 total |
| 347 | Direct 12-bit 16:9 | 22.5 | 7 |
| 348 | Direct 12-bit scope | 24.0 | 0 |
| 349 | Oversampled open gate, lossless | 11.8 | 74 |

For the six oversampled scope takes, all 203 retries had stale completion flags and none had overlap mismatches. The stream spent zero milliseconds waiting for storage. Open gate averaged 44.0 ms encoding and 5.0 ms copying before any HUD work. Check `PARALLEL_APPENDS`, `AVG_APPEND_US`, `AVG_ENCODE_US` and `SEN_STALE` after the change. The new path divides conversion into 16-row jobs and uses the same worker pool to copy completed slices before the recorder submits full slots. It keeps the original blocking copy when the queue lacks room.

For direct 12-bit, compare `PLANE_WRITE_AVG_US` and `PLANE_WRITE_MAX_US` against 41.7 ms. The two open-gate takes averaged 44.2 and 46.3 ms per write. The 16:9 take had one 265 ms write. Scope averaged 28.4 ms.


### #10 · Recovery

Sequential writes track complete frames only after the containing write succeeds. Contiguous files can publish a flushed prefix about every five seconds. Fragmented files wait for close to publish the complete chain. Close batches neighboring FAT entries and attempts to trim a failed recording to its last complete frame. A drive that stops accepting metadata writes can prevent recovery. A stopped worker cannot safely release a live DMA buffer merely because a timer expired.

The simulated error test checks the exact recovered size and checksum, plus the first failed command status. For a hardware check, use spare media and stop normally after at least two checkpoint intervals. Check the last frame and audio, then record another take. Compare frame gaps near five-second boundaries. For a natural failure keep the BIN, matching TXT and LBLOG. Look for `FIRST_ERROR`, `CSW` and `writer stalled`. Avoid unplugging a writing drive.

### #11 and #12 · Throughput and crop alignment

A noisy row could shift the detected edge to 3072 and send an odd byte offset through a slow copy loop. The detector now samples multiple rows and the AArch64 copy handles odd offsets without shifting the crop. Repeat 4K DCI 25p and full-width 2.39 at 23.98p on the same drive, scene and exposure. Compare `SEN_RIGHT_VALID`, encode time, storage waits, dropped frames and timestamp gaps. Inspect both edges and the center seam. The binary audit checks instructions, not on-camera speed. Short clean runs cannot establish sustained limits.

### Oversampled 2.39 at 23.98p

Check the sidecar's `SEN_CROP` as well as the codec. A six-pixel crop puts the two source spans at byte offsets 9 and 3. Advancing by six bytes per pair keeps both odd. The recorder now reconstructs groups of four Bayer pairs from aligned loads and keeps the original crop. Compare the same detailed scene for a minute each at fixed 12-bit lossless and 24p Auto. Compare `SEN_CONVERT_SUM_US_PER_FRAME` across crops 6 and 8. This counter sums CPU time across workers. Compare `AVG_ENCODE_US` and `LOOP_MAX_US` with the 41.7 ms frame period for elapsed time.

`SEN_STALE` counts banks already complete at first poll. `SEN_MISMATCH` counts banks rejected by the overlap check. `SEN_RETRY_AFTER_HUD` counts retries immediately after a HUD update and can overlap either category. A retry prevents a suspect bank from entering the clip. Verify the resulting frame timestamps even when the displayed fps rounds to 24.

## Studio checks

- **#9** Compare a minute of 23.98p with 24.00p and 25p. Check Auto export rate, final frame and end-of-take audio sync. The first streaming header is provisional. Final reports and later split headers can use the longer measurement. Studio rescans old clips without rewriting them.
- **#14 and #15** Export a tungsten and a daylight chart. Check both DNG illuminants and matrices. Compare dark motion and flat shadows at several crops for recurring blue stripes. In one saved 5952×2496 frame, mean blue on the affected rows fell from 49.89 to 41.58 in 12-bit codes, within the 41.57–41.60 range of the other phases. This single frame cannot establish temporal stability.
- **#16** Use a circle chart to check Studio's 1.6× preview. A native monitor option still needs a verified selector and checks of live view, playback and recorded geometry.
- **#6** Normal USB mode reports `04DA:2372`. Desktop Studio explains how to enter the expected mode and opens only `04DA:2370`. Verify the Windows driver against that ID.

## Changes requiring camera evidence

- **#3** The older 6K bitrate report and newer three-pipe setting differ. The latter reached about 200 Mbps at 23.98p. Compare actual stream bitrate, HEVC HRD and menu label on a matched stock and patched scene. If HRD stays fixed, trace the encoder's active rate-control block. FHD All-I 25/50p selects existing quality IDs 0xEE and 0x116. Compare the selected encoder and buffer layout with working 59.94p before changing those entries. Avoid 25/50p All-I meanwhile.
- **#5 and #7** Firmware strings identify phase detection and tracking tasks. They do not establish an accessible, signed focus error with a non-contact lens. Before implementing focus confirmation, sweep through a fixed target in both directions and check for a repeatable sign change, confidence and invalid readings. For AF tracking, compare focus acquisition and loss separately under low light and backlight with one lens. RAW row correction provides no focus-distance measurement.

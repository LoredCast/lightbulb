# S5 II Doom / Lumix Lantern Plan

**Target:** Panasonic Lumix DC-S5 II (`MC8223`), stock FW 3.7, service USB `04DA:2370`.
**Mode:** read-only until a controlled, cache-safe one-shot payload works. Volatile only, as of now.
**Separate from:** All-I/ProRes unlock research; Doom does not depend on it.

## Milestones and gates

| Gate | Goal | Pass condition |
|---|---|---|
| M4a | Cache-safe execution | **Complete** — cold-page payload with `ic iallu` |
| M4 | One-shot payload | **Complete** — marker `0xC0DE5A5A`, handler restored |
| M5 | Minimal runtime | In progress — call/memcpy/timer pass; input blocked (key-task context needed); SD/framebuffer/exit remain |
| M6 | Doom | Freedoom starts, draws, accepts input, exits cleanly |
| M8 | SD loader | Optional boot-time module load, hash-checked, no-SD stock boot |
| M9 | Advanced modules | Codec/bitrate tables, XPAN/high-fps, RAW, if still useful |

Do not skip M4a/M4. Doom without a verified execution and return path is not a test.

## Latest session status (2026-11-26, stopped)

**Camera note:** battery-pull required before normal use. The last test left the volatile DFS mode flag at `0x1_0FA4B26C = 1` (cached; the host restore did not take), and the cave may hold the persistent open/read/close payloads. A battery pull resets the flag, DRAM, and handler/cave (the handler was already `0xAA0003E4`).

**Passed:**
- M5 DFS write/read of `HELLO.TXT`; open/write/close and open/read/close all status `0`.
- M6a WAD access: `\FREEDOOM.WAD` header `IWAD`, 3163 lumps, directory `0x1B69B14`; PLAYPAL at `0xA11770` read 768 bytes, exact match.
- Port-2 display geometry: 1280×960 8bpp CLUT8, stride 1280, bottom-up; DISP base `0x1648_0000`, pipe 1 address `0x16486440`; plane table `0x1_17CE1D30`.
- Palette/LUT: `camera_palette.bin`, `playpal_to_lumix.bin`; Freedoom TITLEPIC preview recognizable.
- `TITLE.TXT` is visible via the `.TXT` extension (`.RAW`/`.BIN` are not); open + one 2 KB read were exact.

**Corrected diagnosis (2026-11-26):**
- The cave is only **720 B (`0x1_1FCF0000..0x1_1FCF02CF`)**. The TITLE/PLAYPAL read buffers at `0x1_1FCF0400+` overwrote **live service-handler code**, including the master USB dispatcher at `0x1FCF2230`; the USB drops were self-inflicted corruption, not a proxy read cap. The 768 B PLAYPAL read also corrupted `0x1FCF0400..0x1FCF06FF` and survived only because those handlers were not called.
- The proxy is **not** one-read; the persistent-handle and native conclusions are invalid. Native `0xA401` was because volume A is a proxy handle, not a native FAT handle.
- Secondary bugs: the persistent handle was stored via the cached alias but loaded via the uncached alias without `dc cvac`; rapid re-triggers overwrote the cave/handler without a guaranteed `ic iallu`.

**Next session:**
1. Battery-pull to restore the overwritten service code and clear the cached mode flag (`0x1_0FA4B26C` may be stuck at 1).
2. Read 64 KB TITLE.TXT with the DFS buffer in the **180 MiB shared video ring**: cached `0x1_C27E0000` / uncached `0x4_C27E0000`. Keep only payload/path/fh/status/sample+checksum in `0x1FCF0000..0x1FCF02CF`.
3. If the DFS VA translator rejects `0x1_C27E0000` (`0xA401`), fall back to `0x1_23F2E000` (slot after port-2 C, `0xFF`).
4. Then read `FREEDOOM.WAD` in 256 KiB/1 MiB chunks into the ring; catch host timeouts / `Device.reset()` as in the 6.8 s port-2 test, or use a dedicated task if needed.
5. The port-2 CLUT8 display/LUT is ready for a 320×200 2×/4× blitter once the data path works.

## 1. Baseline validation

```bash
lsusb -d 04da:2370
sudo python3 s5ii_usb_check.py --peek48 0x10f926000 64
```

Expected first bytes: `a0 00 38 d5 00 04 40 92 ...`.

If it fails: power off, pull battery ~5 s, boot holding **PLAYBACK + AF ON**, wait for service mode, set permissions on the current USB node.

Optional DTB sanity check:

```bash
sudo python3 s5ii_usb_check.py \
  --dump48 0x101290000 0x6714 /tmp/s5ii_dtb_check.bin \
  --timeout 80 --delay 0 --pace-every 64 --pace-ms 5 --retries 8
cmp /tmp/s5ii_dtb_check.bin s5ii_dtb.bin
```

## 2. M4a — Cache-safety audit (required)

**Decision recorded: cold-page self-flushing payload.**

Static evidence:

- `op 0x76` writes through the **uncached LPDDR4 alias** (`PA = 0x4_0000_0000 + 2 * index`).
- No `ic ivau` exists in any extracted binary.
- `ic iallu` exists only in boot code (`0x082000bc`, `0x0840cbf8`, `0x0840cca0`).
- `dc civac` / `dc ivac` exist only in the ICC/ICSM drivers, not on the service write path.

Consequences:

1. **No in-place code patch** until the instruction cache is invalidated.
2. **Execution path:** write a position-independent payload into a page never fetched, redirect a cold data pointer/branch to it, and have the payload execute `ic iallu` + `dsb`/`isb` before branching to the patched code.
3. **Data-pointer patches need a data-cache visibility test.** The first gated write must be a same-value/no-op cache probe on a scratch page (`s5ii_poke76.py --cache-probe-index`), not code execution.
4. No `op 0x76` write has been issued in this phase yet.

`op 0x76` scratch write/restoration is already proven (Step 16). This gate is about execution visibility, not the write primitive.

### M4 candidate map (read-only, not yet used)

- **Cold handler candidate:** opcode `0x66`/`0x68` → handler `0x11FCF02D0`, a status/EEPROM response handler. It is in the executable service-handler page and is not used by the read tooling. The handler page is cold unless that opcode is sent.
- **Cold payload page candidate:** `0x1_1464_0000` is `0xFF`-filled and covered by the executable `0x721` descriptor, but it is ~193 MB from the handler, beyond the AArch64 `b` ±128 MB range.
- **Branch range:** the executable app region (`0x1_1CA3_9000+`) is within ±128 MB of `0x11FCF02D0`. A cold app-region page or a veneer there is the next search target.
- **Status:** no `op 0x76` write has been issued.

### M4 one-shot candidate (ready, gated)

- **Payload page:** `0x1_1FCF0000`–`0x1_1FCF02CF` is 720 bytes of zeros in the executable handler page, immediately before the `op 0x66` handler.
- **Trigger handler:** `0x1_1FCF02D0` (`mov x4, x0`, original word `0xAA0003E4`).
- **Branch:** `0x17FFFF4C` at `0x1_1FCF02D0` → `0x1_1FCF0000` (direct `b`, −0x2D0).
- **Payload:** 88 bytes, assembled and verified:
  - restores the handler word through the writable uncached alias `0x4_1FCF02D0`,
  - executes `dsb sy; ic iallu; dsb sy; isb`,
  - writes marker `0xC0DE5A5A` to `0x4_1FCF02C0`,
  - executes `mov x4, x0`, then branches to `0x1_1FCF02D4`.
- **Host write:** 44 × 16-bit `op 0x76` writes for the payload, then 2 × 16-bit writes for the branch.
- **Trigger:** service opcode `0x66` with operand `0x01`.
- **Verify:** read `0x4_1FCF02C0` for the marker and `0x1_1FCF02D0` for the restored `0xAA0003E4`.
- **Recovery:** battery pull clears the volatile DRAM; no flash/EEPROM write.
- **First attempt result:** `op 0x76` wrote the payload into the RX code page, but the first write's ACK timed out. The script aborted and its restore zeroed only the first payload word. The branch at `0x1_1FCF02D0` was **not** written, so no code executed. The dispatcher is partially unresponsive and needs a battery pull.
- **Revised procedure:** treat `op 0x76` as fire-and-forget for code-page writes. Do not abort on a missing per-write ACK. After the block write, verify with an independent `op 0x48` read. Pace the writes and reset if the dispatcher stops answering.
- **Do not retry until the camera is reset and a single-word code-page write + `op 0x48` readback is verified.**

### M5 call-path and memcpy results (PASS)

The no-stack call-path test passed on the live camera:

- 192-byte payload at `0x1_1FCF0000`, branch `0x17FFFF4C` at `0x1_1FCF02D0`.
- Saved `x0`/`x30` in `0x1_1FCF0200`; called `ret` at `0x1_1FCF2354`.
- Stage markers read through the uncached alias:
  - `0x4_1FCF02C0 = 0x11111111` (payload entered)
  - `0x4_1FCF02C4 = 0x22222222` (call returned)
  - `0x4_1FCF02C8 = 0x33333333` (about to resume handler)
- Handler restored to `0xAA0003E4`; trigger returned the normal class `0x01` / op `0x05` response.
- Cave, scratch, and stage markers zeroed afterward.

The corrected `memcpy` ABI test then passed:

- 276-byte no-stack payload at `0x1_1FCF0000`; branch `0x17FFFF4C` at `0x1_1FCF02D0`.
- Saved handler `x0`/`x30` at `0x1_1FCF0210`; called the verified veneer `0x1_1CA37044` (`memcpy` at `0x1_0F98F780`) with `x0=0x4_1FCF0200`, `x1=0x12345678`, `x2=4`.
- Uncached markers:
  - `0x4_1FCF02C0 = 0x11111111` (payload entered)
  - `0x4_1FCF0200 = 0x12345678` (copy landed)
  - `0x4_1FCF02C4 = 0xC0DE5A5A` (success)
  - `0x4_1FCF02C8 = 0x33333333` (about to resume handler)
- Handler restored to `0xAA0003E4`; trigger returned class `0x01` / op `0x05`.
- Cave, scratch, and markers zeroed afterward.

**Return-path requirements:** restore `x4 = x0` before branching to handler `+4`; preserve `x30`; do not clobber `x19`–`x28`; use cave scratch or a minimal stack frame.

**Cache lesson:** immediate cached `op 0x48` reads of payload-written markers can see stale zeros, while the uncached alias `0x4_...` sees the real values. Use uncached aliases for all execution markers.

**Host USB autosuspend:** the vendor interface can be suspended (`power/control=auto`, 2 s delay), causing the first transfer to time out. A host-side `Device.reset()` recovered the dispatcher and re-enumerated without a battery pull; DRAM state survived. For long tests, set `power/control=on` or reset before the first transfer.

### M5 timer result (PASS)

The self-contained generic-timer test passed:

- 272-byte no-stack payload; 20,000,000-iteration busy loop.
- `CNTVCT_EL0` start `0x24FC47C44`, end `0x24FCFE6B0`, delta `748,140` ticks.
- `CNTFRQ_EL0` reads `0`; the DTB `genclk` is `27,000,000 Hz`, so the loop is ~27.71 ms nominal.
- Stage markers `0x11111111/0x22222222/0x33333333`, success `0xC0DE5A5A`.
- Handler restored to `0xAA0003E4`; trigger returned class `0x01` / op `0x05`.
- Cave, scratch, and markers zeroed afterward.

**Timing primitive:** use `CNTVCT_EL0` with the confirmed 24 MHz timebase (see the update below); `CNTFRQ_EL0` is not populated on this firmware.

> **Update (2026-11-27, CONFIRMED):** `CNTVCT_EL0` ticks at **24.0 MHz** (`uclk48xi_div2 = 48 MHz / 2`), not 27 MHz. A 60 s nominal BG run took **~67.5 s wall clock** on the old build; after updating `s5ii_runtime.h` to `24,000,000 Hz / 24,000 ticks/ms`, 5 s and 10 s runs measured 5,157 ms and 10,156 ms. Final build `367,072 B`, SHA `fdbea99d…5d04`. See [`S5II_TIMING_AND_PERF.md`](../docs/S5II_TIMING_AND_PERF.md).

### M5 framebuffer scan (IN PROGRESS — RECOVERY REQUIRED)

- Service mode still shows **live view / normal UI**, and the shared Linux media pools (`0x4_C0000000..0x4_C27E0000`, `buf`, `sync`, `audio`) read as `0xFF`; the Linux video path is inactive, so the LCD framebuffer is on the RTOS side.
- Built `s5ii_m5_fbscan_payload.bin` (372 B): parameterized cave-only scanner that hashes up to 48 blocks twice with a ~50 ms gap and reports a changed-block bitmap at `0x4_1FCF02C0`.
- **First run (16 MiB heap window at `0x4_17D34800`, 4 × 4 MiB blocks):** success marker `0xC0DE5A5A`, bitmap `0xF`, all 4 blocks changed. The scanner works, but this window is too broad to identify the framebuffer.
- **Bug:** the end-of-scan branch patch used `0x17FF7F4C` instead of `0x17FFFF4C`, so the handler was left pointing at `0x1FCD0000` (real handler code) rather than the cave. The handler word was restored to `0xAA0003E4` directly via `op 0x76`, and the uncached readback is correct.
- **Recovery:** the I-cache may still hold the wrong branch. Do **not** send `op 0x66` until a battery pull has cleared the I-cache and volatile DRAM. No flash/EEPROM/persistent write was made.
- **Fix:** `s5ii_m5_fbscan_payload.s` now writes `0x17FFFF4C`, and `s5ii_m5_fbscan.py` refuses any payload that lacks the verified `8c e9 9f 52 ec ff a2 72` branch-patch sequence.
- **Next after reboot:** verify handler/cave clean, install the fixed payload, validate on a static code range (expect 0 changed), then scan the heap/BSS in bounded windows.
- **Display-module xref hits (found):** refs to `dispcontrol.c` (`0x1_1E743BE8`) exist at `0x1_1CF3B028`, `0x1_1CF3DAD0`, and `0x1_1CF3E060`. The first is a literal pool followed by a function prologue; the latter two are pointer tables. Associated BSS pointers are `0x1_15D5A070`, `0x1_15D59FC8`, and `0x1_15D59FD0`. Next live step: short 64-byte peeks at those BSS addresses and page-local 128-byte code windows, **not** long contiguous dumps.
- **Read-burst limit:** a 16 KiB continuous `op 0x48` dump dropped the camera off USB; use ≤256-byte windows with pacing/retries and expect a battery pull after any service-dispatcher stall.
- **Framebuffer status (read-only findings):**
  - Shared Linux media pools and the 180 MiB video ring read as `0xFF`; the ring is unused in service mode.
  - The differential scanner was validated on the immutable Linux image/DTB/rootfs (0/4 blocks changed).
  - The 39 MiB “changed” run in RTOS BSS/heap resolves into mostly blank allocator regions: the ~2.25 MiB runs at `0x16C80000`, `0x182C0000`, and `0x18F40000` are `0x00`/`0xFF` with sparse metadata, not image data.
  - The media region at `0x4_20000000` changes only sparsely; `0x4_24000000` is a static `0xFA` fill. No live linear framebuffer was found.
  - `dispcontrol.c` xrefs are log stubs in a clock/mode setter at `0x1CF3DC00`; its state table is at `0x15D59FD0` and contains mode/clock fields, not a scanout pointer. No display-controller MMIO base was recovered from it.
  - **Working hypothesis:** the LCD path is an image-pipeline/OSD compositor (RSZ_OSD, SMU containers), not a simple linear framebuffer. The next productive path is the OSD/RSZ output container or the Linux `psm` overlay protocol, not more blind DRAM scans.
  - **Pipeline container table (read-only, found):** `0x1_1786FB38`, stride `0x2D0`. Live slots:
    - 0: `2008×1376`, data `0x1_17862EA8`, cb `0x1_1D78BD40`
    - 2: `1284×860`, data `0x1_17737A20`
    - 3: `2008×1344`, data `0x1_17869E28`, cb `0x1_1D78CE20`
    - 4: `2008×1344`, data `0x1_175E5878`, cb `0x1_1D795BD0`
    - 5: `2008×1344`, data `0x1_175E82B8`, cb `0x1_1D78DFA0`
    - 6: `1004×672`, data `0x1_1772DDA8`, cb `0x1_1D7908F0`
    - 7: `251×168`, data `0x1_1772DB28`, cb `0x1_1D791DE0`
    - 8: `1284×860`, data `0x1_1772D5A8`, cb `0x1_1D78F400`
    - 9: `1284×860`, data `0x1_1786EDE8`, cb `0x1_1D794550`
    - 10: `2008×1344`, data `0x1_17741498`
    - 11: `1284×860`, data `0x1_1774AF10`
  - All slots are 3:2 pipeline surfaces; no 960×640 or 1280×960 slot was found, so the display controller likely scales one of these. Next: read the correct container headers (`0x1_175E5878`, `0x1_1772D5A8`, `0x1_17869E28`) for `hw_addr`/frame-data fields.
  - **Address caution:** the container pointer is `0x1_175E5878`, not `0x1_1175E5878`. Reading the latter (outside mapped RTOS DRAM) dropped the camera and required a battery pull. Keep the digit count exact and read only addresses returned by a table or dump.
  - **Active display descriptor (slot 11, read-only, live):** `0x1_1774AF10`, `1284×860`, stride `0x0A00` (2560), with rotating `hw_addr` fields at `+0x08`, `+0x10`, `+0x90`, `+0x98`.
    - Observed values: `0x4_543D2000`, `0x4_555D2080`, `0x4_556DEC80`, `0x4_579D2180`, `0x4_58CDEE00`; `+0x08` rotates between frames.
    - This is the strongest LCD/OSD candidate (3:2, live rotation, explicit hardware addresses). **Do not dereference these `0x4_5...` hardware addresses until the addrconv CPU mapping is known**; they may not be directly CPU-readable.
    - Next: NEON to translate these `hw_addr` values to CPU VAs / identify Y vs UV plane and the active scanout buffer.
  - **Translation proven:** Slot 11 master field `0x09` selects handler `0x0F93D670` (identity/validity for `0x4_00000000..0x7FFFFFFF`); L2[10]/L2[34] map `0x1_40000000..0x1_5FFFFFFF` to `0x4_40000000..0x4_5FFFFFFF`. CPU VA = `hw_addr - 0x3_00000000`. The live frames are readable at `0x1_58BD2200`/`0x1_59EDEE80` (current) and `0x1_555D2080`/`0x1_556DEC80` (previous).
  - **Scanout data is compressed:** the frame bytes are high-entropy and `0x33`-heavy, consistent with the `YComp`/`YDecomp DISP` path. A direct linear blit is not viable.
  - **OSD/overlay status (negative so far):** `0x17370148` is an empty/inactive state table; Slot 11 `+0x100..+0x1FF` is zeros/small config; RSZBLE indexes a `0x2E0`-stride flag table at `0x172E01E0` (no `bimg[]` pointer); `IM_RSZ_Osd_Ctrl` (`0x1_1EB0ACF7`) has no xref in current dumps; `0x1D49CE00` is mid-function error logging, not the config entry. The OSD path is not yet resolvable from the current dumps and appears inactive in service mode.
  - **UI-plane hypothesis (next live test):** the visible HUD/menu is likely a separate DISP graphics plane, uncompressed and static. The 50 ms time-only diff missed it. Test: cap the lens (static live view), take a block-hash snapshot with the menu closed, press MENU/DISP, take a second snapshot, and diff the `0x2D0`/3 MiB block hashes. The changed contiguous blocks identify the UI framebuffer.
  - **UI diff result:** with the lens capped, MENU open vs closed changed two large heap runs: `0x4182C0000..0x418600000` (13 × 256 KiB) and `0x418E80000..0x419140000` (11 × 256 KiB). Samples are 253/256 bytes `0xFF`; the only other values are `0xBF`/`0xDF`/`0xF7` (single-bit/alpha-edge values). This is a **1-bit or 8-bit alpha/coverage OSD mask**, not linear ARGB/CLUT8 color. The visible UI is a mask overlay on the compressed YComp video, not a color framebuffer. Doom still needs a color surface: YComp encoding, HDMI, or a different graphics plane.
  - **Media-pool UI diff (negative):** two menu-open and two menu-closed snapshots over `0x150000000..0x15A000000` produced **0 stable-state UI candidates**; the range is dominated by video-pipeline churn. The color UI plane is not in this pool (or is animated/refreshed).
  - **Heap-tail UI diff (negative):** `0x1BC4E280..0x1BF8E280` is identical between MENU open and closed (0/13 blocks). The diff path has now exhausted the initial heap window, the heap tail, and the first 160 MiB of the media pool.
  - **Next display path:** locate the `DISP_CORE1`/`TIGA` MMIO base and read the active plane base/format registers directly (hardware truth). Further blind diffs are low-yield; the register path is the reliable next step.
  - **DISP/TIGA lookup (negative so far):**
    - L3 confirms `0x1680_0000..0x169F_FFFF`, `0x1700_0000..0x171F_FFFF`, and `0x1800_0000..0x181F_FFFF` are mapped Device-nGnRnE 64 KiB pages, but no exact DISP/TIGA base.
    - Addrconv master 64..92 handlers are in `0x0F93D670..0x0F93F5B0`; master 46 (`0x0F940A00`) is the compression-bypass/NoC path, not the DISP base.
    - `DISP_CORE1` (`0x1_1E743930`) and `TIGA` (`0x1_1E743970`) have **zero xrefs** in app text, kernel `0x0F930000..0x0F960000`, and main RTOS `0x0F960000..0x1464E280`.
    - The only `YDecomp DISP` hit (`0x1_1CF30280`) is a clock-name pointer table, not the MMIO driver.
    - The DISP/TIGA power/clock code is likely in the postboot overlay or another undumped module. Next offline: parse the PD name table around `0x1_1E7437C8..0x1_1E743A00` for register addresses/bits, and/or dump the postboot overlay range.
    - **Follow-up (negative):** `0x1CF30180`/`0x1CF30280` are clock-name pointer tables (`0x1E742AE8..0x1E742F20`), so the YDecomp hit is the clock monitor, not the DISP driver. The master[46] literal pool (`0x0F940EE0`) points to `0x0FAB21C0` and format strings at `0x0F9D37C8..0x0F9D39A0`. A 64-bit xref scan for PD0 (`0x1E7437C8`) and PD20 (`0x1E743930`) over `.rodata 0x1E700000..0x1E900000` and `.data 0x15C00000..0x17D00000` returned **0 hits**; the `pd_names[]` array may use 32-bit offsets or live in another range.
    - **PD name array found:** `0x1_1DB60E80` is the `pd_names[32]` array (PD0..PD31), directly containing `0x1E743930` (PD20 DISP_CORE1) and `0x1E743970` (PD24 TIGA). This is inside the previously skipped `0x1DB19000..0x1E700000` HAL band. Its only xref is the PD/clock status printer at `0x1CF302C0`; the surrounding data is LUT/asset material, not a register table.
    - **Master[46] body:** `0x0F940B00` uses globals at `0x0F947EE0/0x0F947EE8/0x0F947F30` and calls `0x0F94ED80`.
    - **`mov 0x2E` caller scan (negative):** 16 hits in the HAL band and 32 in app text. The HAL-band hits use `mov w1,#0x2E`; the callee `0x1DB58E00` is a byte-append/string routine, and the cluster E/F code is table/format handling. This is not the DISP addrconv caller; the `0x2E` was a character/format value, not the master_id.
    - **Conclusion:** the DISP/TIGA MMIO and the color UI plane remain unresolved after the heap, media-pool, page-table, string-xref, PD-table, and immediate scans. The practical Doom display paths now are the USB framebuffer mirror (best for M5/M6 bring-up) or the monochrome/alpha OSD mask; the LCD color-register path is high-cost and still unproven.
  - **Live addrconv post-hook trace (successful, then closed):** the dispatcher post-hook at `0x1_17D23500` was installed temporarily and captured live DISP conversions:
    - `master_id=0x2E`, `port=0x2`, `dir=0`, `flag=0`, `comp=NULL`.
    - `fw_addr`/`hw_addr` rotating among `0x4_23B9E000`, `0x4_23DFE000`, `0x4_23CCE000`.
    - Output pointer `0x1_18FB95A8`; `comp_mode` unreliable because `comp=NULL`.
    - The target buffers read as `0xFA`-filled command/queue memory, not pixels. The output slot is a generic list/tree context (`0x0F95C39C`), not a plane driver.
    - Hook removed, slot zeroed, cave cleared. **Conclusion:** the DISP master 46 path is a command/queue path, not the LCD pixel surface. Stop the DISP-register hunt.
    - **Triple-buffer midpoint check (negative):** `0x4_23B9E000`, `0x4_23CCE000`, `0x4_23DFE000` have stride `0x13_0000`, but the midpoints `0x4_23C30000`, `0x4_23D60000`, `0x4_23E90000` (and cached `0x1_23C30000`) are **256/256 bytes `0xFA`** with the colored MENU open. They are blank/disabled pool memory, not the UI color surface.
  - **Per-port DISP trace (partial, hook experiments stopped):** the single-slot hook only kept the last `master=0x2E` call (port 2). A 152-byte 8-slot hook records count/fw_addr/hw_addr/comp per `port & 7`. The atomic installer fixed the partial-pointer crash and ran successfully (marker `0xC0DE5A5A`, slot set). One 1.5 s sample with the MENU open captured:
    - **port 5**: 246 calls, `comp=0x1_18FB9228`, `fw=0x4_51CA3700`, `hw=0xDA3DF6E00`.
    - ports 0–4, 6–7: 0 calls.
    - The non-NULL comp pointer indicates a compressed/YDecomp layer, not a simple linear color plane.
    - The atomic remove path did not zero the slot, and the camera dropped during cave clear; the hook remains armed until a battery pull. Stop further hook experiments.
  - **Port-5 correction:** `0x1_18FB9228` is a live T-Kernel task stack; `+0xC = 0` is post-call stack reuse. The non-NULL `comp` plus `fw=0x4_51CA3700`/`hw=0xDA3DF6E00` proves port 5 traverses the `0x1664_0000` NoC YComp/YDecomp bridge. A static MENU plane is configured once and does not re-call addrconv every frame, so further addrconv hooking will not catch it. The 14 extra DISP calls (260−246) landed on ports ≥8 outside the 8-slot table.
  - **Port-2 live overlay (POSITIVE — 2026-11-26):**
    - A 16 KiB `0xF800` stripe at `+0x60000` in all three buffers (`0x4_23BFE000`, `0x4_23D2E000`, `0x4_23E5E000`) produced a **visible yellow flickering horizontal band about one-third up from the bottom**, which disappeared after the payload restored `0xFA`.
    - This proves port 2 is a live, writable, uncompressed LCD surface. It is not merely `0xFA` command/queue memory.
    - Yellow instead of red means the pixel format is **not plain little-endian RGB565**. The flicker is consistent with triple buffering or an active overlay rewrite.
    - All three buffers read back `0xFA` at `+0x0000`, `+0x2000`, and `+0x3FF0`; handler and cave are clean.
    - **Host lesson:** the `op 0x66` OUT transfer can time out while the handler is still running; the frame may still be delivered and the payload executed. Use a short OUT timeout, catch it, wait, then `Device.reset()` before reading markers. The vendor interface autosuspends after 2 s, so reset is the reliable recovery.
    - **Four-bar result (ambiguous):** painting 4 KiB each of `0xF800`, `0x07E0`, `0x001F`, `0xFFFF` produced a faint white / prominent green / grey-white flickering pattern, not a clean red-green-blue-white stack. The bars are only ~2 rows tall at this offset, so chroma subsampling, alpha blending, or a non-RGB565 format can wash them out. Payload markers advanced `0x11111111 → 0x22222222 → 0x33333333 → 0x44444444`; all buffers restored to `0xFA`; handler/cave clean.
    - **SMU64 xref (negative):** `0x1_1E743388` (`SMUC_Command_UsedListPrint`) has **0 hits** in app text `0x1CA39000..0x1DB19000`, overlay `0x1DB19000..0x1E700000`, rodata `0x1E700000..0x1E900000`, and data `0x15C00000..0x17D00000`. The table at `0x1CF30158` points to status strings `0x1E742A68..0x1E742CF8`, not the SMU command table. The SMU64 command code is likely in an undumped module or referenced by a 32-bit relative table.
    - **Addrconv BL scan (negative):** `0x1_0F954640` has **0 direct BL callers** in `0x1_0F930000..0x1_1464E280`. The dispatcher is reached indirectly (function-pointer table `0x1_0FABD4B0` or another module), so the direct caller/MMIO setup is not in this text.
    - **64 KiB white block (positive but flickering):** a 64 KiB `0xFFFF` block at `+0x60000` in all three buffers produced a visible **white band**, but it flickered. Payload markers advanced `0x11111111 → 0x22222222 → 0x33333333 → 0x44444444`; all three 64 KiB windows restored to `0xFA`; handler/cave clean. Total payload time was ~6.8 s including the 6 s hold, so the 16-bit fill is ~0.13 s per 64 KiB.
    - **Interpretation:** port 2 is definitely writable and visible over at least 64 KiB, but the flicker means the surface is cleared/cycled faster than the 500 ms refresh (per-frame 0xFA rewrite, triple-buffer cycling, or tearing). A persistent scanout buffer would not flicker when all three buffers hold the same pattern.
    - **8bpp indexed hypothesis (strong):** the wide-store white/green test showed grey / green / grey / green, with the green **interleaved with grey**. That is exactly what `0x07E0` looks like as two 8-bit pixels: bytes `E0 07` → palette index `0xE0` (green) + `0x07` (grey). Likewise `0xF800` = `00 F8` (black + yellow) and `0xFFFF` = white. The `0x13_0000` stride fits **1280×960×1 = 1,228,800 B + 16 KiB padding** exactly, not 960×640×2. `+0x60000` = row 307 of 960, matching the band about one-third up from the bottom (bottom-up scan). Port 2 is therefore most likely **1280×960, 8bpp indexed/luma**, not 16bpp RGB565.
    - **`stp` wide-store test dropped the camera:** the 64-bit `stp` fill produced the grey/green bars but left the camera off USB; `stp` to this Device-nGnRnE surface is unsafe. Revert to 32-bit `str` (or the proven 16-bit `strh`) fills. A battery pull is required to restore USB/DRAM.
    - **CLUT8 confirmed (solid-byte test):** uniform bytes `F8` = yellow, `E0` = black, `07` = green, `FB` = red, `FF` = grey/blue, with much less flicker using 32-bit `str` stores. `0x07E0` is exactly the interleaved `E0`/`07` pair. This is a **custom 8-bit palette**, not RGB565. The surface is 614,400 B (`0x96000`), consistent with 960×640×1; the `0x13_0000` slot is roughly two such surfaces plus 16 KiB.
    - **Persistence:** a 4-byte `0xFFFF` write at `+0x60000` survived 20 ms and 110 ms, but was back to `0xFA` by 510 ms. The RTOS clears/redraws the overlay at roughly **2 Hz**, not 60 Hz. `next` slot `0x4_23F2E000` reads `0xFF` at `+0x60000`; `prev` `0x4_23A6E000` holds pointer-like data, not a pixel buffer.
    - **Stride/geometry (inconclusive):** single-column passes at pitches 960/1024/1280 all appeared vertical/ghosted; the display held stale three-column frames, so the observed image is a composite of the three ring buffers, not a clean scanout. Stride and active-buffer policy remain unresolved.
    - **PARKED (2026-11-26):** port 2 is a confirmed 8bpp CLUT8 overlay with a 614,400-byte surface and a custom palette, writable with 32-bit `str`, transparent `0xFA`, redrawn ~2 Hz. Geometry, the active-buffer policy, and a fast blit path need an LCD photo/frame capture or CLUT-register analysis. No more port-2 writes for now.
    - **Open questions for NEON (offline, no device writes):**
      1. Find the port-2 plane config/stride: search for `0x96000`, `0x13_0000`, `0x3C0`/`0x400`/`0x500`, and the bases `0x4_23B9E000`/`0x4_23CCE000`/`0x4_23DFE000`.
      2. Find the `0xFA` clear/redraw task and the ~2 Hz swap logic; identify the active buffer.
      3. Find the 256-entry CLUT table matching `07` green, `E0` black, `F8` yellow, `FB` red, `FF` blue/grey.
      4. Find the buffer-swap writer (which register/pointer selects A/B/C, and whether a fourth buffer exists).
      Output candidate addresses and a read-only peek plan. Packaged in **`s5ii_port2_neon_task.md`** (strictly offline, no camera/USB).
    - **One-shot caller capture (PASS):** the self-disarming `0x1_17D23500` hook captured `caller_lr = 0x1_1DA36A4C`, `fw/hw = 0x4_23CCE000`, `outptr = 0x1_18FB95A8`, `master/port = 0x2E/2`; slot self-zeroed, handler/cave clean. `0x1_1DA369C0` is a generic wrapper that calls addrconv and writes `hw_addr` to `*out`; the DISP driver is its caller.
    - **BL-scan callers of `0x1_1DA369C0` (PASS):** two hits, `0x1_1DA3FAB4` (plane selector 4) and `0x1_1DA3FD8C` (variable). The wrapper maps selector 4 to addrconv port 2 via its plane table.
    - **DISP MMIO map (PASS):** base `0x1648_0000`, pipe stride `0x4000`. Pipe 1 is port 2:
      - plane address `0x16486440` = `0x4_23CCE000` (buffer B)
      - second plane `0x16487440` = `0x4_25D2E100`
      - final control `0x16485480`, 64-bit descriptor `0x16485550` (reads default `0x0000ffff0000ffff`)
      - The plane commit function is `0x1_1DA3F950`; the address setter `0x1_1DA7A780` writes `hw_addr` to `base + (pipe<<14) + 0x2440/0x3440`, and `0x1_1DA77470`/`0x1_1DA77580` write control/descriptor at `+0x1480/+0x1550`.
    - **Plane table / geometry (PASS):** global table `0x1_17CE1D30`, 0x28-byte entries:
      - Entry 1 (live buffer B `0x4_23CCE000`): stride/width `0x0500` = **1280**, height `0x03C0` = **960**, window `0x01E0_0500` = 1280×480.
      - Entry 0 (buffer C `0x4_23DFE000`): 720×480 with a 960×640 window (live-view plane).
      - Port 2 is therefore a **1280×960, 8bpp CLUT8 plane, stride 1280, bottom-up**; the `0x13_0000` ring slot is 1,228,800 B + 16 KiB. The green stride-1280 column result is confirmed.
    - **Pipe-1 MMIO:** base `0x1648_0000`; address `0x16486440 = 0x4_23CCE000` (B), second plane `0x16487440 = 0x4_25D2E100`; stride register `0x16486580 = 0x00000500`; second stride register `0x16487580 = 0x00001400`; control `0x16485480 = 0x00002310`; descriptor `0x16485550` reads default.
    - **Remaining display unknowns:** the 256-entry CLUT table/aperture and the ~2 Hz `0xFA` clear/swap. Geometry, stride, buffer, and MMIO base are solved.
    - **Next:** a 16×16 CLUT swatch grid (16×16-pixel cells) at `+0x60000` for a photo, and/or a 320×200 Doom test frame scaled 4× into the 1280×960 plane.
    - **CLUT/clear NEON addendum:** `s5ii_port2_clut_clear_neon_task.md` (strictly offline; anchored on the pipe-1 MMIO window, plane table `0x1_17CE1D30`, commit path `0x1_1DA3F950`/`0x1_1DA40A4C`, and the `0x1_1DA3C570` descriptor decoder).
    - **Offline follow-up (complete):** HAL strings `0x1EC662D8`/`0x1EC68650` are `IM_DISP_Set_Blend`/`Set_Limiter`; `+0x1480` (`0x2310`) is Z-order/blend, not CLUT8. `0x1DA3C570` computes 5-bit scaler ratios; shadow table `0x1_17CE1F30` holds 4 × 0x30 entries (A/B, stride 1280, 720×480/960×640). GR1 `0x4_25D2E100` reads zero. BL scan of `0x1DA40A70` hits `0x1DA3B7D0` (layer flags) and `0x1DA4E950` (command dispatcher); the 0xFA clearer is upstream and no 0xFA constant exists in the dumped handlers.
    - **Practical path:** cached alias `0x1_23CCE000` + `dc cvac` swatch grid (16×16 cells) for a photo, and a cached-alias 1280×800 blit speed test. A fast repaint should outrun the ~2 Hz clear.
    - **Cached alias + `dc cvac` (PASS — 2026-11-26):** wrote `0xDEADBEEFCAFEBABE` to `0x1_23D2E000` (= B + 0x60000), `dc cvac`, and the uncached `0x4_23D2E000` read back identical; cached read-back also identical; handler/cave clean; target restored to `0xFA`. The fast blit path is real.
    - **Next:** 16×16 CLUT swatch grid (16×16-pixel cells) via cached alias + `dc cvac`, with CNTVCT timing markers, for a photo; then a 320×200 Doom test frame scaled 4× into the 1280×960 plane.
    - **Palette LUT (offline, 2026-11-26):** extracted Freedoom `PLAYPAL` (10557296, 10752 B); sampled the 256-entry camera palette from `strip2.jpg`/`strip3.jpg`; saved `camera_palette.bin` and `playpal_to_lumix.bin`; previews `doom_palette_original.png` / `doom_palette_preview.png`. The mapped palette is recognizable but desaturated (pastel UI CLUT).
    - **Palette photo (`strip.jpg`, 2026-11-26):** the full-width band is visible, but the camera’s AF frame/UI text overlays it and the palette is pastel/alpha-blended. Sampled high indices `F0..FF` are light blue/yellow/grey; saturated green/red appear only in the low rows (`8C/8D/8F`). The exact 256-color map is unreliable from this photo; a clean UI/display photo or a limited high-contrast palette is needed.
    - **Clean palette photo (`strip2.jpg`, 2026-11-26):** UI hidden; the 16×8 band samples cleanly. High indices `F0..FF` are white / pale yellow / pale blue; low rows contain the saturated colors: `8D` and `9D` green, `9E` cyan, `8F` red. The palette is a **pastel UI palette** with clipping/alpha; an exact 256-entry map is not recoverable from the photo, but a limited Doom LUT is practical: black `00/E0`, white `FF`, yellow `F8`, red `8F`, green `8D/9D`, blue `F0`/pale.
    - **Parked alternatives:** L2[9] MENU diff (`0x1_20000000..0x1_3FFFFFFF`) or a 256 B peek of the lone app addrconv caller `0x1_1CE243C0` (peek already captured; it copies a parameter block and calls `0x1CA3690C`).
  - **Next milestone — M5 SD I/O + USB mirror:** write `HELLO.TXT` through the RTOS DFS path, then render Freedoom into a linear 320×200 RAM buffer and mirror frames over USB. This unblocks WAD load, timing, input, and clean exit without the native LCD plane.
    - **DFS API progress (complete):** `s5ii_dfs_opcode_table.md` now maps the exact wrappers and signatures:
      - `DFS_Open` `0x1_1CF325D0`, opcode `0x08`, `(vol_handle, &file_handle, path, access_mode, open_flags, opt_ext)`; stock create/write flags `w3=1, w4=3`.
      - `DFS_Close` `0x1_1CF32750`, opcode `0x09`, `(file_handle, opt_ext)`.
      - `DFS_Read` `0x1_1CF32880`, opcode `0x0A`, `(file_handle, buf, len, &bytes_read, flag, opt_mode)`; `x3` is a pointer, not an offset.
      - `DFS_Write` `0x1_1CF32A40`, opcode `0x0C`, same argument layout; stock service handlers call it directly.
      - `DFS_Seek` `0x1_1CF32C10`, opcode `0x0E`.
      - Volume table `0x1_15D48A38` (3 × `0x18`), mode flag `0x1_0FA4B26C`, stock path literal `0x1_1FD75F38`.
    - **Volume/path peeks (PASS):** volume table entry 0 `A=0x7fb36ddfc0`, `B=0x4_224fc3c0`, `dev=0`; mode flag `0x1_0FA4B26C = 0` (Linux `dfs` proxy); stock path literal `\USBTEST0.tmp`, so `\HELLO.TXT` is the correct syntax.
    - **M5 DFS write (PASS — 2026-11-26):** `s5ii_m5_dfs_hello_payload.bin` (388 B) opened `\HELLO.TXT` with status `0`, wrote 16 bytes of `HELLO FROM S5II\n` with status `0`, closed with status `0`; bytes-written marker `16`, done marker `0x44444444`; handler/cave clean.
    - **M5 DFS read-back (PASS — 2026-11-26):** `s5ii_m5_dfs_read_payload.bin` (360 B) opened `\HELLO.TXT` with status `0`, read 16 bytes with status `0`, closed with status `0`; the 64-byte buffer read back exactly `HELLO FROM S5II\n`; handler/cave clean. **M5 SD I/O is complete end-to-end.**
    - **M6a WAD access (PASS — 2026-11-26):** `\FREEDOOM.WAD` header read `IWAD`, 3163 lumps, directory `0x1B69B14`; `DFS_Seek(0xA11770)` + `DFS_Read(768)` returned the exact Freedoom PLAYPAL (open/seek/read/close status `0`, 768 bytes read); handler/cave clean. Large-offset/large-lump file I/O works.
    - **Freedoom TITLEPIC (offline):** decoded the 320×200 patch (`TITLEPIC`, 68,168 B) to 64,000 indices, mapped through `playpal_to_lumix.bin`; previews `title_preview_doom.png` / `title_preview_camera.png` are recognizable. `TITLE.RAW` (64,000 camera indices) is ready for the SD-card read/render test.
    - **TITLE.TXT visibility (PASS):** `\TITLE.RAW`/`\TITLE.BIN` return `0xA405`, but the same bytes as `\TITLE.TXT` open/read/close with status `0` and the first byte is `0x3B` (matches TITLE.RAW). The `.RAW`/`.BIN` extensions are not visible to the DFS view; `.TXT` is.
    - **Cave boundary / live-code overwrite (proven — critical):** the zero cave is only `0x1_1FCF0000..0x1_1FCF02CF` (720 B). `0x1_1FCF0400+` is **live service-handler code**: op 0x66 handler/literal pool at `0x2D0`, 22+ handlers at `0x3B0+`, and the master USB dispatcher at `0x1FCF2230`. The TITLE 64 KB/2 KB reads and the 768 B PLAYPAL read wrote their buffers there, corrupting the dispatcher/handlers; that caused the USB drops. The proxy is **not** capped at one read.
    - **Invalidated conclusions:** the persistent-handle and native-fallback negatives were caused by the code overwrite, not the DFS service. Native `0xA401` was because volume A is a Linux proxy handle, not a native RTOS FAT handle. Secondary bugs: the persistent handle was stored via the cached alias but loaded via the uncached alias without `dc cvac`; rapid re-triggers overwrote the cave/handler without a guaranteed `ic iallu`.
    - **Fix — free DRAM buffer:** point `DFS_Read` at the 180 MiB shared video ring: cached `0x1_C27E0000` / uncached `0x4_C27E0000` (mapped L2[14], proven `0xFF`/unused in service mode). Keep only payload/path/fh/status/sample+checksum in the 720 B cave. If the DFS VA translator rejects the ring (`0xA401`), fall back to `0x1_23F2E000` (slot after port-2 C). Then scale to 256 KiB/1 MiB WAD chunks.
    - **Ring read (PASS — 2026-11-26):** the corrected single 64 KB `DFS_Read` into `0x1_C27E0000` returned open/read/close `0`, 64,000 bytes, and the 16-byte sample + 32-bit checksum exactly matched `TITLE.RAW`. The proxy was never capped; the earlier drops were the live-code overwrite.
    - **TITLE.RAW render (partial):** no-flip 2× shows the top-left horn correctly oriented, but in a smaller bottom-right rectangle, and reds appear green. The ring/data path is correct; the remaining display issues are the port-2 scaler/window mapping (1280×480 dst, 1:2 V) and the CLUT color map. Flipped and 1× variants were less visible. Next: calibrate the visible window/scaler and the CLUT before relying on the native LCD for Doom.
    - **Visible window (PASS — 2026-11-26):** the LCD shows a **720×480 window at surface (0,0)**, scaled 1.333× to the 960×640 panel (3:2). Corner markers at (0,0), (608,0), (0,448), (608,448) all appear, left ones at the LCD edge, right ones inset by ~11% — consistent with 720 wide, not 640. The 640×400 title at (40,40) fills it. Plane rows increase downward; **no vertical flip** is correct.
    - **Fast cached blit (PASS — 2026-11-26):** cached A/B/C bases `0x1_23B9E000/0x1_23CCE000/0x1_23DFE000` + `dc cvac` over the drawn region. The 640×400 title is now **stable** (no heavy flicker) for the 4 s hold; the ~2 Hz `0xFA` clear is outrun. `s5ii_m5_port2_title_fast_payload.bin` (376 B).
    - **Color anchor (PASS):** title background index `0x3B` → `0xFB` gives a **stable red background**. `0xFB` red is confirmed by the earlier solid-fill test.
    - **`camera_palette.bin` is INVALID (critical):** it reports `0x07=(24,24,25)` and `0xE0=(254,255,255)`, but the direct solid-fill test proved `0x07` green and `0xE0` black (also `0xF8` yellow, `0xFB` red, `0xFF` white/grey). The photo sampling was misaligned (the old grid cells were only 16×16 px in a 256×256 band). Discard `camera_palette.bin`, `playpal_to_lumix.bin`, and all LUTs derived from them (`rg_swap_table.bin`, `rg_swap_bg_table.bin`). The reliable anchors are the solid-fill entries only.
    - **Swatch calibration (fixed, pending rerun):** `s5ii_m5_port2_swatch256_payload.s/.bin` (412 B) fills the full 720×480 window with a 16×16 grid of 45×30 cells, cell i = byte i, cached + `dc cvac`, stable 4 s. Intended as one straight-on photo of the LCD for a true 256-entry map.
    - **Swatch crash (2026-11-26):** the first swatch build crashed the camera (USB dropped, no re-enumeration) because (1) `draw_grid` used `w9` as the cell counter, zeroing the cave base pointer `x9`, and (2) nested `fill_cell` clobbered `draw_grid`'s `x14` return-address save, so `draw_grid` returned into its own body. Fixed: counter in `w15`, index passed via `w9`, `fill_cell` saves `x30` in `x11`, and `x9` is reloaded from `0x4_1FCF0000` before the marker. **Battery pull required after the crash.**
    - **Rule reinforced:** any payload that uses `w9` as a general register destroys the cave pointer; use `w15` or reload `x9` before the epilogue. Never reuse `x14` across a nested call.
    - **CRITICAL — never USB-read the video ring (`0x4_C27E0000+`):** `fb.read_block`/`read32` on a ring address crashes the camera (USB drops with no reply). This was the real cause of both apparent "68 KB DFS read" failures: the DFS read itself returned open/seek/read/close `0` and the full byte count (62,700 / 68,168), but the host's follow-up ring read killed the device. Verify ring data only through a payload that writes a sample/checksum into the cave, or just render it. The cave (`0x4_1FCF0000+`) is safe to read.
    - **USB write addressing:** `write_block` derives a 32-bit debug index from `(va - 0x1_00000000)/2`, so it only accepts the **cached** alias (`0x1_...`). A `0x4_...` VA overflows. Writes through the `0x1_` alias still land in the same physical DRAM that the payload reads via `0x4_`.
    - **Cache coherence for ring buffers:** a DFS DMA write bypasses the CPU cache. Before decoding a chunk that reuses a ring page, `dc ivac` the source page (1024 lines). Host-written params/LUTs must be read via the uncached alias or invalidated first. `dc cvac` the destination after drawing.
    - **TITLEPIC decode (proven offline):** each column is **209 bytes = 2-byte header + 200 pixels**; `TITLEPIC` is at `0xD38058`, size `0x10A48`. The new photo-derived LUT (`playpal_to_lumix2.bin`) maps the title to a correct red-background/green-armor image (`TITLE2.TXT`, 64,000 B, `title2_preview.png`).
    - **LIVE NEW-LUT TITLE (PASS — 2026-11-26):** the full chain ran on the camera: DFS read of the 68,168-byte TITLEPIC lump into `0x1_C27E0000` (open/seek/read/close `0`, bytes 68,168), 320-column decode through `playpal_to_lumix2.bin` into `0x1_C2900000`, and the cached 2× render. User report: **"mostly right, small rough edges, not fullscreen"** — red background, green armor, correct overall look. M6 display path is functionally proven.
    - **M6 geometry for Doom:** 320×200 → 2× = 640×400 at surface (40,40) inside the 720×480 window; the DISP scaler maps the window 1.333× to the 960×640 panel, so the image is ~853×533 with black margins. A 2.25× blitter (720×450) would fill the window width; 2× is the fast choice for the first engine bring-up.
    - **WAD load plan:** `\FREEDOOM.WAD` is 28,795,076 B (`0x1B75F04`); at ring base `0x1_C27E0000` it ends at `0x1_C4355F04`, inside the 180 MiB ring. Read it in bounded chunks (256 KiB/1 MiB), one payload trigger per chunk with a cave progress marker, never USB-reading the ring. Then verify the IWAD header and PLAYPAL via cave checksums.
    - **FULL WAD LOAD (PASS — 2026-11-26):** 28 × 1 MiB chunks (last 483,524 B) read into `0x1_C27E0000 + offset` with open/seek/read/close `0` and exact byte counts. Cave-only verify: header `0x44415749` (`IWAD`), numlumps `3163`, 768-byte PLAYPAL sum `0x14700` — all PASS. The ring now holds the complete IWAD contiguously.
    - **USB endpoint wedge recovery (PASS):** after ~9 MiB the debug control endpoint stopped replying although the device stayed enumerated. `usb.core.find(...).reset()` + 4 s re-enumeration recovered it **without a reboot**; handler, cave payload and the first 9 MiB of DRAM survived, so the load resumed at chunk 9. Use `dev.reset()` + reopen on USB timeouts before resorting to a battery pull.
    - **Next (M6b):** the ring-resident IWAD is the engine's data source. Next is a Doom loader/engine: parse the WAD directory from `0x1_C27E0000`, map `PLAYPAL` through `playpal_to_lumix2.bin`, render a 320×200 frame (2× cached blit), then tackle input (still parked) and the engine proper.
    - **DISPLAY POLISH (PASS — 2026-11-26):** full-window 2.25× H / 2.4× V blitter renders 320×200 → 720×480 exactly. Decoded TITLEPIC checksum verified in-cave (`first4 0x85858585`, sum `0x3AFAA7`). User: **"screen worked"**; the Freedoom title fills the window. The camera's own OSD (status bar/icons) is composited on a higher plane and remains visible over the title; hiding it needs the DISP button or an OSD-plane change, not a blitter fix. With the UI hidden via DISP, user confirmed **"Clean and fullscreen"** — the native display path is finished.
    - **Ring state after the demo:** the 256-byte LUT sits at `0x1_C27E0000` (overwrote the IWAD header) and the decoded title at WAD+`0xE00000` (corrupted ~64 KB of later lumps). Reload the WAD before engine use, and keep future scratch outside the IWAD (use the low ring only after the WAD is moved/reloaded, or reserve a known free region).
    - **Scratch-map lesson:** the ring is only CPU/DMA-accessible up to ~28 MB; `0x1_C4400000` (+29.5 MB) and USB debug writes at `+14.7 MB` are unreliable. Keep the 256-byte LUT at the ring base `0x1_C27E0000` (overwrites the WAD header, reload afterwards) or in low ring; keep the decode scratch at WAD offset `0xE00000`, which is mapped and not touched by the DISP compositor. The `0x1_23F2E000` slot is recycled by the compositor and is not a stable scratch buffer.
    - **Address arithmetic (bug fixed):** `ring 0x1_C27E0000 + TITLEPIC 0xD38058 = 0x1_C3518058`; the column pixel base is `0x1_C3518560` (lump+1288+2). The earlier `0x1_C3508058` was 64 KiB low and decoded a different lump.
    - **Callee-saved registers (bug fixed):** handler payloads must save/restore every `x19..x28` they touch. The decoder was clobbering `x19/x20` and the checksum payload `x21`; that crashed the USB dispatcher after the response and caused several apparent "DFS/ring" failures. Payloads now preserve them at cave `0x290/0x298/0x260/0x268`.
    - **USB durability:** the camera's debug service periodically wedges (bulk timeout) while staying enumerated. `usb.core.find(...).reset()` + 4 s reopen recovers it without losing DRAM; use it as the standard retry wrapper around every multi-step run.
    - **M6 DRAM loader (PASS — 2026-11-26):** `s5ii_m6_doom_loader_payload.bin` (496 B) DFS-loaded `\DOOM.TXT` (980-byte `DOOMTEST`) into `0x1_C440_0000`, invalidated caches, switched to the 4 MiB stack at `0x1_C4BFFFF0`, ran the smoke test, and returned cleanly. Statuses: open/read/close `0`, bytes 980, `doom_ret` 361, marker `0x44444444`. Telemetry magic `0x50000002`, stage 5, 361 frames. C execution from DRAM, the stack, and the loader's callee-saved register restoration are all proven.
    - **Synchronous-run USB wedge:** the 2 s engine blocks the op-0x66/USB service, so the host trigger times out and the debug endpoint wedges. A `dev.reset()` + reopen recovers it **after** the engine returns; the loader statuses and telemetry survive. Use the background-task mode (param0 bit 18) for long runs so USB stays responsive.
    - **Telemetry/keyring slot warning:** `0x1_23F3F000`/`0x1_23F3F100` sit in the slot the display compositor recycles; the smoke-test telemetry tail was overwritten with palette bytes. Before input testing, move the keyring and telemetry to a non-compositor address (e.g., `0x1_C4C00000+`, above the Doom stack, or another high-ring page).
    - **Next live step:** copy `s5ii_doom/build/DOOM.TXT` (357,872 B) to the SD root as `\DOOM.TXT`, then run the loader with background-task mode. The engine auto-loads `\FREEDOOM.WAD` from SD (the ring copy's header is the LUT), so expect a ~70 s reload before the title/demo appears.
    - **LIVE FREEDOOM ON THE S5 II (PASS — 2026-11-27):** the full engine loaded from `\DOOM.TXT` into `0x1_C440_0000`, the preloaded 28.8 MB IWAD validated, the T-Kernel `"DOOM"` task was spawned (`tskid 0x10001FD`), and the **Freedoom title/melt/demo ran live on the LCD** (user: "the demo currently runs tho"). This is the first full Doom/Freedoom boot on the camera's native port-2 CLUT8 display. The BG task used the old 357,872-byte build but skipped DFS because the WAD was preloaded; the synchronous/auto-WAD path and the 358,000-byte DFS-context build are still pending a verified card copy.
    - **Root cause of the BG-task DFS hang (proven by Neon):** `DFS_Open` embeds the caller's **OSAL TID** in the IPC request (`osal_get_tid` at `0x1_1CF3_0F4C`), and a raw `tk_cre_tsk` task is not in the 308-entry OSAL table, so the reply never wakes it. Fix: do WAD validation/`DFS_Read` in `s5ii_main` (op-0x66 OSAL context) before spawning the task, then use raw `tk_slp_tsk` for yields. Rebuilt `DOOM.TXT` is **358,000 B**, SHA-256 `f583c64e0e3a8430e2a118b77ebc44cac970a48ae50f1c38ddeebf6378735c5b`.
    - **Card-copy caveat:** the loader read `0x575F0` = **357,872** bytes, i.e. the old build, so the 358,000-byte rebuild is **not yet on the SD card**. The loader also treats a short `DFS_Read` as EOF; it should keep reading until `got==0` for robustness.
    - **PLAYABLE FREEDOOM (PASS — 2026-11-27):** relaunched the 358,000-byte build with `param0=0x000500B4` (BG task + `-warp 1 1` + 180 s). E1M1 started (stage 5→6), and injected **W (forward)** + **four FIRE events** were consumed by `DG_GetKey` (head/tail advanced 0→6); user confirmed **"Yes — moved/fired"**. The clean-exit flag (`keyring flags=1`) stopped the previous attract run cleanly (`magic=0xD0000002`, exit 0, 9,970 frames). This is a fully interactive Freedoom build on the camera.
    - **USB input durability:** the debug service can wedge during heavy engine activity (op-0x76 write timeout) but `dev.reset()` + reopen recovers it **without disturbing the running engine** (frames kept climbing 2348→3272). Inject keys through `s5ii_doom/usb_kbd.py --execute` or direct op-0x76 writes to `0x1_23F3F100`; magic must be `0x4B455953`.
    - **Reproduce the live run:** preload `\FREEDOOM.WAD` with the 28-chunk payload (WAD resident at `0x1_C27E0000`, validated), then launch `s5ii_m6_doom_loader_payload.bin` with `param0=0x000400B4` (attract) or `0x000500B4` (warp E1M1), both BG + 180 s. The loader reads the 358,000-byte `DOOM.TXT`, `s5ii_main` validates the WAD and spawns `"DOOM"` (tskid ~0x10001FE), and the engine runs with USB responsive.
    - **NATIVE CAMERA CONTROLS (partial PASS — 2026-11-27):** the 359,776-byte native-control `DOOM.TXT` (SHA `e30701fd…48d7c`) launched E1M1 with the TSK1019 hook installed. **D-pad Up/Down/Left/Right walk/turn correctly** — Bank 0 bits `0x04/0x08/0x01/0x02` are proven. OPEN: the camera OSD overlay is still visible; the camera UI still reacts to buttons because the hook calls stock `0x1D0A_ACC0` (which performs the UI action) before returning 1, so the `0x1D0A_BA14` skip is too late; and the **analog joystick** still moves the AF point (it is not in the K19 banks; it is the TSK2265/TSK4283 `0xEE000` payload stream `0x103E`/`0x1001`). Report: `native_doom_test_report.txt`. Next: skip/relocate suppression before the stock UI action, map/suppress the analog joystick, optionally hide the OSD plane.
    - **SUPPRESSION-SKIP REGRESSION (2026-11-27):** the 360,288-byte build (SHA `8a626a0c…428a0`) skips stock `0x1D0A_ACC0` entirely for TSK1019. Result: **one D-pad Right press sticks, the hook then stops processing, no other button works, and the camera's own controls are consumed with no Doom response.** The **engine keeps running and rendering — this is an input-state failure, not an engine crash.** Root cause: stock `ACC0` is also what updates the K19 held bitmask; the hook reads the stale held word and never emits the release. Fix: drive from the **edge words `p+0x04` (pressed) / `p+0x0C` (released)** (and `p+0x14/0x1C`, `p+0x24/0x2C`), or keep stock for state and suppress the UI elsewhere. Report: `native_doom_test2_report.txt`.
    - **GR1/AF-BOX HIDE PASS (2026-11-27):** the 361,312-byte build (SHA `aaf38715…859f`) with `param0=0x0025012C` hides the center AF-focus overlay via the OSAL-safe `0x1_1DA3_ED30` mask path (`0x17→0x07`) from `s5ii_main`, keeps gameplay/native controls, and **DISP+Q restores the stock OSD** (`0x07→0x17`). T1 is complete; the native display is full-screen Doom with no camera overlay. Report: `native_doom_gr1hide_success.txt`.
    - **NATIVE EDGE-FIX PASS (2026-11-27):** the 360,064-byte build (SHA `877852b9…4ec0`, Z-order code removed) with `param0=0x0005012C` is **playable untethered**: E1M1 runs, camera UI is suppressed except the small **center AF-focus overlay**, and all buttons tried so far work (D-pad press/release, AF-ON/Shutter, MENU, Q, PLAY, DISP). The host USB debug device drops at launch but the game is unaffected. Report: `native_doom_edgefix_success.txt`.
    - **Remaining for full native control:** verify REC (weapon cycle) and DISP+Q clean exit; map the **analog joystick + Front/Rear/Control dials** via the TSK2265/TSK4283 `0xEE000` stream (EVTSCAN v3.1); hide the center AF-focus overlay (camera AF display setting or a safe plane path; the bit-21 Z-order swap is unsafe); optional SD boot autoload (no boot hook has been found yet; a service-mode SD script may be possible — the current launch is a volatile USB op-0x66 trigger, which is the safe maximum without flash/EEPROM writes).
    - **GAP ANALYSIS — what "comprehensive camera control" still lacks:**
      - **Doom-critical (small):** OSD/compositor ownership (center AF overlay + ~2 Hz `0xFA` clear/swap task); analog joystick/dials (`0xEE000` decode) and AF-focus suppression; REC/exit verification; sustained-load thermal/clock behavior; audio (optional).
      - **Boot/persistence (hard):** no code execution at stock boot; the service-mode op-0x66 handler is the only entry and is volatile. SD autoload needs either a service-mode SD load workflow (not found yet; review the service documentation) or a persistent flash/EEPROM modification (not tried so far). Running outside the service workflow would require a normal-mode entry point; none has been found yet.
      - **Display (partial):** GR0 CLUT8 geometry/palette/blit are controlled; GR1 ARGB OSD, alpha/blend, the DISP HAL latch context (the bit-21 crash), the OSD compositor, and the clear/swap owner are not. Full layer control is missing.
      - **Input (partial):** TSK1019 K19 key banks are mapped; the analog joystick/dials (`0xEE000`), sub-MCU `#0x3006/#0x3007` touch/event payloads, and the AF-focus path are not.
      - **Imaging/camera functions (not controlled):** AF, ISO, shutter, recording, menus, sensor/ISP pipeline, lens, metering. The service-mode runtime controls RTOS/DRAM/MMIO and the display plane, not the camera's imaging state machine.
      - **Scheduling/timing (partial):** CNTVCT/duration behavior, T-Kernel priorities, watchdogs, USB-service timeouts, and the exact ~2 Hz compositor cadence are not fully characterized.
      - **Memory (mostly known):** ring base/aliases, DC/IC maintenance, 28 MiB vs 180 MiB behavior, high-ring op-0x75 vs op-0x48 access, heap/stack layout; a complete L2/alias map is still partial.
      - **Cleanup/recovery (mostly done):** exit restores handler/hook/`0xFA` and deletes the task; the host USB debug drop at launch, service-mode reset, and a tidy repeatable boot-to-Doom flow remain.
    - **Z-ORDER SWAP CRASH (2026-11-27):** `param0=0x0025012C` (bit 21, `0x1648_5480 0x2310↔0x3210` with the `0x1_1DA7_6E90` latch) **hard-crashes the camera** after ~0.7 s; it drops off USB and does not re-enumerate. Do not use the bit-21 path as-is. The OSD overlay remains cosmetic; the input edge fix is the critical path. Report: `native_doom_zorder_report.txt`.
    - **Remaining for Doom:** (1) reload the ring WAD (the demo overwrote the header and ~64 KB at `+0xE00000`); (2) cross-compile a Doom engine (doomgeneric/Chocolate Doom) for AArch64 and load it into DRAM with a small cave stub; (3) HAL: 720×480 blit, WAD-in-ring lump access, CNTVCT timer; (4) input is still parked; (5) sound optional. The 720-byte cave cannot host the engine itself.

### M5 input probe (INCONCLUSIVE)

- Key task code window `0x11D529000..0x11D52CFFF` dumped to `s5ii_key_16k.bin`.
- The key path does **not** use an OSAL queue; it scans a hardware key controller.
- Scanner implementation: `0x11D3C75D0` (veneer `0x11D3C5860`).
- Raw key registers: `0x17172020`, `0x17172024`, `0x17172028`, `0x1717202C`, `0x17172030`, `0x17172034`.
- The scanner fills a 64-entry × 20-byte table (`0x500` bytes) from those registers and a mapping table at `0x1_172D5BA8`.
- **Raw-register probe (INCONCLUSIVE):** a no-stack payload polls `0x17172020`, requires low half `1..4` and a nonzero high half, and stores the first match.
  - AF ON held produced `0x02100004` (code `0x0210`), but a **no-key baseline also produced `0x02100004`**.
  - `0x00910000` also appears as a background value.
  - The raw register is a multiplexed scan/status word, not a stable key code. The earlier AF ON "PASS" was a false positive.
  - **Scanner-table diff (NEGATIVE):** calling `0x11D3C75D0` with a `0x500`-byte buffer produced a stable table (`SHA-256 c2d4950b...`) both at rest and with AF ON held. AF ON does not change this table.
  - **GPIO helper (UNSAFE):** calling `0x11D5DF200` for pins `0x7B`–`0x7E` from the `op 0x66` handler caused an immediate USB disconnect. The helper likely requires the key task's descriptor/lock/task context or a different ABI. Do not call it blindly.
  - **Callback table:** the `3 × 0x30`-byte table at `0x1_0FA70380` has null `+0x20` observer callbacks in service mode; entry 2 points to sequence handlers `0x1_1D529E40`/`F00`/`FD0` with delay/retry loops. This is an object/state-machine path, not a simple key map.
- **Input-path boundary audit (offline, NEON):** the T-Kernel `KEY` task at `0x1_1D529340` is only 268 B; it sleeps 100 ms and polls only bits 8/9 of `0x0DFFB000` (PMC pinctrl), toggling bit 13 of `0x0D151018` (misc_top). It has no OSAL DTQ/FLG sink and no button-state RAM buffer. The `0x17172000` scanner is a vision/detection DMA IP block, not a key scanner. The real button/dial tasks are in the 311-task OSAL layer; next read-only targets are `0x1_1D0AC100` (512 B, TSK4302 sender-task literal pointers) and `0x1_1CCD3600` (downstream event forwarder).
- **Conclusion:** input is parked. The safe next path is a key-task-context hook (with cache maintenance) or PTP vendor key events in stock/tether mode. Do not call the GPIO helper again from the service handler.
- **Artifacts:** `s5ii_m5_key.py`, `s5ii_m5_key_payload.bin`, `s5ii_m5_key_backup.json`, `s5ii_m5_keytable.py`, `s5ii_m5_keytable_payload.bin`, `s5ii_m5_keytable_backup.json`, `s5ii_m5_gpio.py`, `s5ii_m5_gpio_payload.bin`, `s5ii_m5_gpio_backup.json`, `s5ii_key_16k.bin`, `s5ii_key_prev_4k.bin`, `s5ii_key_helpers.*`, `s5ii_key_impl.*`, `s5ii_gpio_helpers.*`.

### M5 next (runtime)

M4, the call path, `memcpy`, and the timer are proven. M5 should add one capability at a time, each in the same one-shot pattern:

1. **ABI call test:** complete (`memcpy` and the generic timer). Next is the SD/file path.
2. **SD write:** payload writes `HELLO.TXT` through the DFS proxy (`0x12000`) or a known native file call. Verify the file on the card. The rootfs1 `dfs` binary is located offline (`0x2663A6`, four LZO blocks, 292,550 bytes), but the live table dump runs at only ~45 B/s with the 2 ms delay; the full extraction is deferred.
3. **Timing:** complete. `CNTVCT_EL0` is readable; `CNTFRQ_EL0` is zero, so use the confirmed **24 MHz** timebase (T8 live, 2026-11-27).
4. **Framebuffer:** payload fills a known region with a test pattern; identify the active LCD/HDMI buffer first.
5. **Input:** blocked. Raw register poll false-positive, scanner table static, GPIO helper crashes from the service handler. Needs a key-task event-path hook or PTP vendor events.
6. **Exit/relaunch:** payload returns to stock, then repeats the trigger without a reboot.

Do not combine these into one payload. Each step keeps the same restore/verify discipline and a battery-pull fallback.

### Linux pivot audit (offline, in progress)

- **Goal:** native code execution on Linux Core 3, then use Linux file I/O, processes, and the camera’s `psm`/`lvdp`/`frameio` IPC for Doom.
- **`usbd`:** imports `system`/`strcpy`/`sprintf`, but the reviewed `system` calls are fixed USB-gadget control commands; the one `strcpy` copies fixed `UA_MEDIA_SD`/`UA_MEDIA_XQD` strings. Not the best target.
- **USB serial getty (NEGATIVE):** `/etc/inittab` only starts `finit`; the init scripts start `usbd` and `ua`/`g_pvc_mass_storage`, not a getty. `/dev/ttyGS` is the USB gadget tty used by `usbd`, not a login shell.
- **`ua` SCSI (NEGATIVE):** `Read`/`Write` validate sector counts and card capacity; `Inquiry` VPD fills are fixed/small; the VPD 0x80 serial-number path has only a theoretical >40-byte serial-number underflow, not host-controlled. No confirmed host-controlled overflow in the main handlers.
- **`picm` (strong candidate):** non-PIE, no stack canary, no RELRO. The command dispatcher at `0x402080` handles IDs `0xc000..0xc014`. Handlers `0x4066f0` and `0x406890` copy message strings with unbounded `strcpy`:
  - `0x406848`: `strcpy(x29+0x70, x19+0x14)`
  - `0x406a5c`: `strcpy(x29+0x390, x19+0x20)`
  - `0x406a68`: `strcpy(x29+0x3a9, x19+0x3c)`
  - `0x4066f0` sets a worker pointer at `x29+0xed8` (`0x4046f0`); `0x406890` sets `x29+0xf08` (`0x404f28`). A long string can overwrite the worker pointer and/or saved `x30`.
  - The strings are upload/album metadata (`PicmCmd_Upload`, `AccessNumber`, `PassWord`, `AttachmentNumber`), likely app/cloud-controlled.
- **`cam.fcgi` (downgraded):** extracted from rootfs1 fragment 9. No canary, non-PIE. The unbounded `sprintf` at `0x401150` is **unreferenced/dead code**; the reachable referer checks `0x402504`/`0x4025d0` enforce `strlen(SERVER_NAME) <= 0xf` and `strlen(referer) <= 0x121`. The real reachable bug is smaller: `FUN_00402504` allows `QUERY_STRING` up to `0x121` and URL-decodes it into `buf+0xE8`, where only `0x118` bytes remain — a **9-byte overrun** past the 512-byte request buffer. Likely corrupts adjacent locals, not saved `x30`; not enough for direct RCE.
- **`psm` CGI:** the 512-byte request path (`0x457DF0`) and the `mode=setsetting` builder (`0x428954`) use a **table-mapped value** (`0x427D28`), so arbitrary long CGI values are rejected rather than copied. The `psm` `strcpy`/`sprintf` sinks need a field that is not table-mapped.
- **`picm` transport trace (inconclusive):** `psm`’s `0xc00f`/`0xc010` sites are command-name table entries, not the `picm` sender, and `psm` does not contain the `picm` socket path. `link`/`nwa` data blocks are missing from the sparse rootfs2 image, so offline extraction is empty. The client remains unidentified.
- **`picm` RAM scan (PASS):** three hits for `/tmp/unix_socket_picm_client_sockt`:
  - `0x1_08D16A38` — `picm`’s `.rodata`, followed by `Connect New Socket[%d]`; confirms **`picm` is the client**.
  - `0x1_091F8DFA` — a buffer with the path and kernel-style `0xFFFFFF80...` pointers.
  - `0x1_09AF458E` — a structured buffer with the path and an ELF header at `+0x34`.
  The server-side process that owns the socket is still unidentified. The `picm` `strcpy` path is only reachable from a malicious/compromised server or cloud/app path, not a direct host request.
- **`ptpip`/`cam.fcgi`:** need extraction from live rootfs1/rootfs2; `cam.fcgi` is HTTP-facing and `ptpip` is PTP/IP-facing.
- **Next:** the offline transport trace is inconclusive; the next step is a read-only RTOS RAM scan for `/tmp/unix_socket_picm_client_sockt`, or dump `link`/`nwa` from the live rootfs2. No camera writes have been made in this audit.

## 3. M4 — One-shot payload

1. Pick an unused scratch page and a **restorable** hook in an idle/logging path, not the quality handler.
2. Write a tiny AArch64 stub that writes a marker to a known free location or an SD file and returns.
3. Save the original hook bytes.
4. Patch the branch to the stub.
5. Trigger it once.
6. Verify the marker.
7. Restore the hook and confirm stock behavior.
8. Repeat until the write/trigger/restore cycle is reliable.

If the marker never appears, stop. Do not build a runtime on an unproven hook.

## 4. M5 — Minimal runtime

Build only what Doom needs:

- **Timing:** RTOS task delay/yield (`tk_dly_tsk` or equivalent).
- **SD I/O:** RTOS `dfs` proxy (`0x12000`) or native file calls; start with `HELLO.TXT` written to SD.
- **Display:** fill a framebuffer region with a test pattern; identify the active LCD/HDMI buffer from the existing dumps.
- **Input:** key events from `s5ii_key_16k.bin` and the mapped OSAL DTQ/MPF/FLG paths.
- **Exit:** restore hook, return to stock UI, and allow relaunch without reboot.

Runtime validation order: `HELLO.TXT` → timing loop → framebuffer pattern → simple menu → clean exit/relaunch.

## 5. M6 — Doom

Port a doomgeneric-style core to bare-metal AArch64:

- Internal resolution: 320×200 or 640×400, scaled to the active framebuffer.
- WAD: Freedoom (`freedoom1.wad` / `freedoom2.wad`) on SD.
- Audio: last, after video/input/exit work.
- Clean exit to stock UI.

Do not auto-load Doom at boot until it starts and exits reliably.

## 6. M8 — SD loader (after Doom works)

- Optional boot-time module load from `DOOM.BIN`.
- Firmware integrity check before loading.
- No-SD stock boot path.
- Battery-pull recovery to stock.

## 7. M9 — Advanced modules (only if useful)

- Codec/bitrate table patches.
- XPAN/high-frame-rate sensor modes using the mapped SEN/SRO/IPU register model.
- Internal RAW, with reduced modes or SSD output as the design constraint (~1.1 GB/s full-sensor 12-bit/30p).

## Notes

- All changes so far are volatile: pulling the battery clears them.
- `op 0x76` only with saved original bytes, exact anchors, readback, and restore.
- No auto-start before M6 and a rescue path are proven.
- Battery pull is the recovery path; verify stock behavior after every experiment.
- Keep the All-I/ProRes work separate; it can resume later without changing this plan.

## Immediate next step

The M4a cache audit, M4 one-shot, M5 call-path, M5 `memcpy`, and M5 timer tests are complete. Input is blocked: the raw register poll false-positived, the scanner table is static, and the GPIO helper crashes when called from the service handler. Do not call `0x11D5DF200` again from that context.

The next safe runtime capability is framebuffer, or a dedicated input trace that hooks the key task's event callback/queue in its own context. PTP vendor key events are another read-only option.

Framebuffer path:

1. Identify the active LCD/HDMI framebuffer and its format/stride from the existing display/OSAL dumps and the 180 MiB shared video region.
2. Fill a small, restorable region with a test pattern and verify it visually.
3. Restore the original pixels and confirm stock behavior.

Do not combine this with SD I/O or input. Read all execution markers through the uncached alias `0x4_...`; cached `0x1_...` reads can be stale. If the first transfer after idle times out, the host USB interface was autosuspended; reset the USB device or set `power/control=on` before retrying.

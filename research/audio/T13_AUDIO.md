# T13 — Doom audio handoff (AUD_OUT / CE_Audio_Output)

Status: **DONE (live, 2026-11-27). Clean Doom SFX and clean `DISP+Q` exit with the 2ch 48k/24b build `367,088 B` (SHA `661d8cd6…b46c`). The final path is plain 2ch stereo on AUIF unit 0 (`mode=0`, 8,192 B blocks); the 4ch dual-unit path ticked despite a clean PCM ring. The final combined 24 MHz build `367,072 B` (SHA `fdbea99d…5d04`) re-verified the same audio path with a smooth 10 s 667 Hz sine. See Batch 33 below and `s5ii_aud_final_2ch_log.txt`.**
Analysis is Class O/R; the live audio test is Class V (volatile).

## What is already built

- `s5ii_doom/s5ii_sound.c/.h` — lock-free, wait-free SMP-safe 16-voice pure-integer DMX 8-bit mixer with
  16.16 fixed-point resampling + stereo panning into interleaved 16-bit PCM
  (`s5ii_sound_mix_s16_stereo()`); replaces upstream SDL `i_sound.c` in the
  Makefile.
- `s5ii_doom/doomgeneric_s5ii.c` + `s5ii_doom/s5ii_runtime.h` — wired OSAL-safe
  Panasonic Audio Output Manager (`0x1_1DA5_5CF0` start / `0x1_1DA5_63A0` stop)
  behind opt-in `param0` bit 22 (`S5II_PARAM_AUDIO = 0x00400000`), using a
  32 KiB 64-byte-aligned ring (`8 × 1024` frames @ 48 kHz 16-bit stereo,
  satisfying `frames_per_block % 256 == 0` proven in `0x1_1DA5_3D20`).
- `host_test` against `freedoom1.wad` (360 ticks):
  `starts=52 active=6 mixed_frames=493920 peak_abs=25590` — PASS.
- `DOOM.TXT` **363,152 B**, SHA-256 `e5a4c870e8c64557443621a8cb358d0b12e59dbfb287d44244027d91ebc2cc06`
  (manager-wrapper callback fix; 0 undefs, 0 FP/NEON, 0 LSE). Previous builds:
  363,024 B (`57fa8510`, direct-info callback, silent) and 362,928 B
  (`6c7021bb`, silent).
- The mixer callback runs in `AUD_OUT` OSAL context (Core 2, prio 28) and only writes PCM + `dc cvac`; **zero OSAL calls from the raw `"DOOM"` task**.

## Proven AUD_OUT / CE_Audio_Output API

| VA | Function | Behavior |
|---|---|---|
| `0x1_1D3D7E80` | `AUD_OUT` task loop | OSAL event flag `0x1_178A_B248`; dispatches 20 `(mask, fn)` handlers at `0x1_1EAE6898` (stride 0x10) under lock `0x1_1D3D64D0`/`0x1_1D3D6560`. |
| `0x1_1D3D81A0` | `AUD_OUT_Open(ch)` | Sets `state[ch].open`; wakes the task via `0x1_1D3D7FF0`. |
| `0x1_1D3D8260` | `AUD_OUT_Close(ch)` | Clears `state[ch].open`. |
| `0x1_1D3D82A0` | `AUD_OUT_SetConfig(ch, cfg)` | Ring + format; validates via `0x1_1D3D65F0(ch)`. |
| `0x1_1D3D8510` | `AUD_OUT_Start(ch)` | Sets start flag `0x1_1EAE6838[ch]`; task runs `0x1_1D3D89C0(ch)` in its OSAL context to program up to 64 × 16 B DMA descriptors. |
| `0x1_1D3D8680` | `AUD_OUT_Stop(ch)` | Sets stop flag `0x1_1EAE6858[ch]`. |
| `0x1_1D3D8790` | `AUD_OUT_GetStatus(ch,out24)` | Copies the 24-byte channel record at `0x1_0FA6F808 + ch*24`. |

### `aud_out_cfg_t` (40 bytes, proven)
- `+0x00` u8 `mode`: `0,1,2,3,6` (single unit) or `0x10,0x11,0x12,0x21` (multi).
- `+0x01` u8 `bits`: `0x18` = 24-bit (4 B/sample), else 16-bit (2 B/sample).
- `+0x02` u8 `stereo`: 0 = mono, nonzero = stereo.
- `+0x08` ptr `pcm_ring_buf` (default `0x1_172D87A0[ch]`).
- `+0x10` u32 `total_buf_bytes` (`0x1_172D8818[ch]`).
- `+0x14` u32 `frames_per_block` (`0x1_172D87D8[ch]`).
- `+0x18` u32 `num_blocks` (`0x1_172D87F8[ch]`, 2..64).
- `+0x20` fn `block_completion_cb` (`state[ch]+0x10`).

`AUD_OUT_Init` (`0x1_1D3D87E0`) defaults ch `0,1,2,3,6` to `mode=ch`, `bits=16`,
`stereo=1`.

## The 3 unresolved details

1. **Speaker channel:** which `(ch, mode)` among `{0,1,2,3,6}` routes to the
   **built-in body speaker** vs headphone/HDMI.
2. **Amp/DAC + sample rate:** `ce_audio_output.c` drives AUIF + audio DMA; the
   codec/amp unmute and sample-rate setup live in an adjacent audio module.
3. **Ring refill protocol / callback signature:** `0x1_1D3D6B60` (DMA
   completion) was cut at `0x1_1D3D6BFC`; `0x1_1D3DA920` (ch0 start handler from
   `0x1_1EAE6898[5]`) was not fully dumped.

## Dumps available (Class R, no writes)

| File | VA | Size |
|---|---|---|
| s5ii_aud_out_4k.bin | 0x1_1D3D7E00 | 4096 |
| s5ii_aud_helpers_2k.bin | 0x1_1D3D6400 | 2048 |
| s5ii_aud_cb_512.bin | 0x1_1D3D6C00 | 512 |
| s5ii_aud_start_1k.bin | 0x1_1D3DA880 | 1024 |
| s5ii_aud_strings_2k6.bin | 0x1_1EAE5F80 | 2688 |
| s5ii_aud_str_pre_8k.bin | 0x1_1EAE4000 | 820 (partial) |
| s5ii_aud_str_pre_tail_1k.bin | 0x1_1EAE4300 | 1024 |
| s5ii_aud_str_post_256.bin | 0x1_1EAE6A00 | 256 |
| s5ii_aud_state_peek.txt | 0x1_0FA6F800 peek 192 B | text |

The 8 KiB string windows wedge partway (USB service, not a fault); aligned
<=1 KiB chunks with a reset work. If needed, read 0x1EAE4700..0x1EAE5FFF and
0x1EAE6B00..0x1EAE89FF in 1 KiB chunks.

## Next steps

1. **Offline (Neon):** finish decoding the callback/start handlers and the
   string/amp module; identify the speaker channel + amp/sample-rate call.
2. **Class V test:** call `AUD_OUT_Open/SetConfig/Start` from
   `s5ii_main` (op-0x66 OSAL) with a 16-bit stereo DRAM ring (4..8 blocks);
   feed it from the Doom mixer; `AUD_OUT_Stop/Close` on exit; verify sound and
   that the stock camera audio path is untouched (volatile only).
3. **Fallback:** if the speaker routing/amp is not resolvable without persistent
   changes, keep audio optional and document it; Doom is complete without it.

## Notes

- All changes so far are volatile: pulling the battery clears them.
- No raw audio/DAC MMIO from the raw Doom task; all `AUD_OUT` calls from the
  OSAL context (`s5ii_main`) as above.
- The live audio test is Class V, volatile,
  battery-pull recovery.

## Live speaker peek (2026-11-27, Class R)

While Panasonic's own playback was audible through the built-in speaker, the
AUD_OUT state table showed **channel 0 active** (idle was all zeros).

`0x1_0FA6F808` (ch0, 24 B):
`02 01 00 10 18 01 03 04 00 00 00 00 d0 00 00 00 20 44 a5 1d 01 00 00 00`

Notable fields to decode against `ce_audio_output.c`:
- first byte `0x02`, then `0x01 0x00 0x10 0x18 0x01 0x03 0x04`
- `0x000000d0` (208) at +0x0C
- `0x1da54420` at +0x10
- `0x00000001` at +0x14

The `0x1_172D8780` ring-config peek timed out while the audio DMA was active;
a USB reset then dropped the camera (it needs a battery pull). Retry that peek
next session **without resetting during playback**. The live ch0 result already
identifies the speaker channel; the ring size/frames/blocks can be taken from
the code defaults or a later quiet peek.

File: `s5ii_aud_state_speaking.txt`.

## Decoded live ch0 configuration (2026-11-27)

- ch = 0, status = 0x02 RUNNING, open = 0x01, blocks_completed = 0xD0 (208)
- mode = 0x10 (dual AUIF units 0 + 1; DMA routes 0x03, 0x04)
- bits = 0x18 (24-bit, 4 B/sample), stereo = 0x01 (2 ch)
- block_completion_cb = 0x1_1DA54420 (Panasonic's speaker playback module)
- Ring base/size/frames clear on stop (idle 0x1_172D8780 all zeros); use the
  manager code/defaults or a live peek during playback.

The speaker manager code `0x1_1DA54000..0x4B9F` and `0x1_1DA55400..0x63FF` + `0x1_1DA53D00` + `0x1_1DA55280` are captured in batches 6–7; the
callback struct is `{u32 unit; u32 pad; void *buf; u32 bytes; u32 block_idx}`
at `sp+0x48`, and `block_completion_cb == NULL` is safe (the worker checks).

## Batch 6–7 Manager Decode & Live Test Result (2026-11-27 — PARKED)

- **Proven Audio Output Manager API:**
  - `0x1_1DA5_5CF0(const s5ii_aud_play_cfg_t *cfg, void (*cb)(void *buf))` — configures `AUD_OUT` ch 0 (`0x1_1DA5_3D20` requires `frames_per_block % 256 == 0`), unmutes AUIF via `0x1_1DA5_52A0`, and starts DMA playback.
  - `0x1_1DA5_63A0(uint8_t out_id)` — stops DMA playback and mutes AUIF cleanly.
  - Note from live peek (`0x1_0FAB_CF00` / `0x1_17D0_2E00`): idle AUIF sample rate is already `0xBB80` (`48,000 Hz`), `out0/out1` mute registers = `0xFF`, and manager state flags at `0x1_17D0_2E00` are initialized.
- **Live Class V test (`param0 = 0x0065012C`, `DOOM.TXT` `362,928 B`):**
  - **Result:** Doom launched cleanly with AF HUD hidden (`T1`), zero crashes, zero freezes — **built-in speaker remained silent**.
  - **Likely cause:** External speaker amplifier / audio codec power-on & volume routing (GPIO/I2C/DAC mux) is managed by an upper-level UI/playback task outside `0x1_1DA5_5CF0` (AUIF mute `0x1_1DA5_52A0` only controls the internal SoC AUIF digital mute).
  - **Status at that time:** PARKED; superseded by Batch 33 — T13 is now DONE (2ch clean SFX, 24 MHz build). Audio remains cleanly opt-in behind `param0` bit 22 (`--audio` in `launch_doom.py`, OFF by default).
## Callback convention + silent-run fix (2026-11-27)

**Proven by disassembly of 0x1_1D3D_B130 (block-done worker):**

```c
/* 1d3db320: ldr x1,[state+0x10]; add x0,sp,#0x48; blr x1 */
typedef struct {
    uint32_t unit;       /* +0x00 */
    uint32_t _pad;       /* +0x04 */
    void    *buf;        /* +0x08: completed PCM block */
    uint32_t bytes;      /* +0x10 */
    uint32_t block_idx;  /* +0x14 */
} ce_aud_cb_info_t;
void cb(ce_aud_cb_info_t *info);   /* NOT cb(void *pcm) */
```

The first live audio run was silent because the callback treated `x0` as the
PCM pointer, failed its ring range check on the stack address, and returned
before mixing (`cb_hits=0` while the start wrapper returned 0 and the stop path
saw `started=1`).

Fixed in `doomgeneric_s5ii.c`: read `info->buf` / `info->bytes` / `info->block_idx`,
validate 4..4096 bytes + 4-byte alignment, mix `bytes/4` frames, `dc cvac`.
New build: **363,024 B**, SHA-256
`57fa8510ae83e96a57bc0dc663f5dadffb89d07a7981da725036cf27068720a7`.
New counters for read-only telemetry: `cb_entered`, `cb_hits`, `cb_bad`,
`last_buf`, `last_bytes`, `last_idx`, `audio_rc`.

Report: `native_doom_audio_cb_fix.txt`.

## Batch 8 audio additions (2026-11-27)

The previously missing AUIF format/rate functions are now dumped:

- `s5ii_aud_mgr_4b80.bin` (`0x1_1DA54B80`, 1 KiB): `0x1DA54E50` (format) and
  `0x1DA54F10` (rate) called by the start wrapper.
- `s5ii_aud_mgr_4f80.bin` (`0x1_1DA54F80`, 1 KiB): continues to `0x1DA5537F`.
- `s5ii_aud_mgr_5500.bin` (`0x1_1DA55000`, 1 KiB): `0x1DA551A0` (volume/rate
  setter) and `0x1DA552A0` (mute).
- `s5ii_aud_aif_180.bin` (`0x1_1D3CA180`, 128 B): `0x1D3CA1C0/1D0` AUIF
  enable/disable helpers.
- `s5ii_aud_clk_2a.bin` (`0x1_1CA37800`, 64 B): `0x1CA3781C(0x2a)` clock/power
  helper.
- `s5ii_aud_dma_open_140.bin` (`0x1_1D3CE100`, 256 B): `0x1D3CE140` DMA open
  helper called by the start wrapper.
- `s5ii_aud_dma_start_180.bin` (`0x1_1D3CD100`, 256 B): `0x1D3CD180` DMA start
  helper called by the start wrapper.

The audio manager is continuous `0x1DA54000..0x1DA5537F` and
`0x1DA55400..0x1DA563FF` (128 B hole at `0x55380..0x553FF`). The previous run's
counters were lost to a power cycle (`0xFF`), so a fresh `param0=0x0065012C`
run is needed before reading `0x1C44594A8`.

## Batch 8 Complete Audio Manager Decode (2026-11-27 — Proven)

Full disassembly of `0x1_1DA5_4420..0x1_1DA5_63FF`, `0x1_1D3C_A180..A1FF`, `0x1_1CA3_781C`, `0x1_1D3C_E140`, and `0x1_1D3C_D180` resolves all 4 questions from `NEON_DUMPS_NOTES.md` §8.5:

1. **Exact callback ABI chain (and why build `57fa8510` regressed):**
   - `0x1_1DA5_5CF0` does **NOT** register our callback directly with `AUD_OUT`. At `0x1_1DA5_5F64..5F7C`, it registers Panasonic's wrapper **`0x1_1DA5_4420`** (`[0x1_1DA5_6378]`) with `0x1_1D3C_E140` (DMA open) and stores **our** callback at `0x1_17D0_2E28[out_id]`.
   - `AUD_OUT` (`0x1_1D3D_B130`) calls `0x1_1DA5_4420(&info)`. `0x1_1DA5_4420` saves `info->buf` to `0x1_17D0_2E58`, accumulates `info->bytes` in `0x1_17D0_2E60`, and once `>= block_bytes` (`0x1_17D0_2E20[out_id]`), calls our callback at `0x1_1DA5_453C..4544` with **`x0 = info->buf` (`void *pcm_buf`)** — NOT `&info`!
   - **Fixed in new build `DOOM.TXT` `363,152 B` (SHA-256 `e5a4c870e8c64557443621a8cb358d0b12e59dbfb287d44244027d91ebc2cc06`):** `s5ii_doom_audio_cb` now accepts direct `void *pcm_buf` (both cached `0x1_` and uncached `0x4_` ring aliases) AND falls back to `ce_aud_cb_info_t *info` if ever called directly from `AUD_OUT`. Audio counters live at **`0x1_C445_94A8` (`44 B`, use `--peek75 0x1c44594a8 44`)**.

2. **Exact roles of `0x1_1DA5_4E50`, `0x1_1DA5_4F10`, `0x1_1DA5_51A0`, `0x1_1DA5_52A0`, and `0x1_1CA3_781C(0x2a)`:**
   - **`0x1_1DA5_4E50(unit, bits_enum)` (AUIF format):** Reads current unit word-format `w0 = [sp+0x2c]` via `0x1_1D3C_EE70`. If `w0 == 0` or `1`, accepts `bits_enum ∈ {1 (16b), 2 (24b)}`. If **`w0 == 2` (24-bit I2S bus)**, passing `bits_enum = 1` returns **error `rc = 3`** (`0x1_1DA5_4F00`) and aborts `0x1_1DA5_5CF0` before DMA starts. (In build 1, `g_audio_stopped == 1` proved `0x1_1DA5_5CF0` returned `0`, so unit 0 was `w0 != 2`.)
   - **`0x1_1DA5_4F10(mode)` (AUIF-to-DMA route, NOT sample rate):** Maps `mode` (`0` → unit `0`; `0x10` → units `0+1`; `0x11` → units `0+1+2`; `0x12` → units `3..6`; `0x21` → units `3+6`) to `0x1_1D3C_CEA0` DMA channel assignments.
   - **`0x1_1DA5_51A0(unit, out_id, mute_flag)` + `0x1_1DA5_52A0(out_id, mask)` (AUIF digital fade/mute):** Reads rate index from `0x1_17D0_2E38[out_id]` (`0` = 48 kHz, `1` = 96 kHz, `2` = 192 kHz; idle peek = `0` = 48 kHz). For `out_id = 0`, `0x1_1DA5_52A0` loops units `0, 1, 2` passing `mute_flag = mask & (3 << (2*unit))`. In `0x1_1DA5_51A0`, `mute_flag != 0` zeroes the gain halfword `[sp+0x28]` (mute), while `mute_flag == 0` keeps the gain from `[0x1_1EC6_17F8]` (unmute), applies it via `0x1_1D50_F8D0`, and waits up to 100 ms on OSAL flag `"AIFPFDC"` (`0x1_17D0_2E1C = 0x01000141`).
   - **`0x1_1CA3_781C(0x2a)`:** Veneer to `0x1_0F94_3420` (**`osal_dly_tsk(42 ms)`** hardware settle delay, not a clock setter). `0x1_1D3C_A1C0` → `0x1_1D3D_1770` (AUIF output start/enable); `0x1_1D3C_A1D0` → `0x1_1D3D_18C0` (AUIF output stop/disable).

3. **Why Service-Mode `0x1_1DA5_5CF0` Alone Was Silent (2 hardware reasons proven):**
   - **Reason A — `0x1_1DA5_5830` (Audio Routing / Crossbar / Port Init) has NOT been run in idle Service Mode:**
     - Live peek `0x1_0FAB_CF68` (`+0x24 = 0x1_0FAB_CF8C = 0x00`, `+0x50 = 0x1_0FAB_CFB8 = 0x00`) proves neither `out0` nor `out1` route is initialized in Service Mode.
     - `0x1_1DA5_5CF0` never calls `0x1_1DA5_46D0` (AUIF I2S pin/clock config `0x1_1D3C_C150`), never calls `0x1_1DA5_4910` (hardware audio crossbar matrix `0x1_1D50_EC40(6, ...)` routing DMA channels to DAC/speaker), and never powers on any external speaker amplifier GPIO/I2C. All of that lives in **`0x1_1DA5_5830`** (and its upper caller).
   - **Reason B — `0x1_1DA5_5CF0` stops `mode` (`A1D0(0)`) when `0x1_17D0_2E40 == 0` AND `mode = 0` only drives AUIF unit 0:**
     - With idle `0x1_0FAB_CF8C == 0` and `0x1_17D0_2E40 == 0`, `0x1_1DA5_5CF0` calls `A1C0(0x11)`, then `A1D0(mode=0)` (stopping unit 0!), starts DMA (`0x1_1D3C_D180`), and unmutes (`0x1_1DA5_52A0`), without re-running `0x1_1DA5_5470` (`A1D0(0x11) → A1C0(0x11) → dly(42)`) or setting up `mode = 0x10` (units 0 + 1, `ch_count = 4`, 24-bit) as seen in Panasonic's live speaker playback (`s5ii_aud_state_speaking.txt`).
     - If AUIF unit 0 is stopped or the built-in speaker DAC sits on unit 1 / requires `0x1_1DA5_5830` crossbar routing + external speaker-amp power-on, DMA either stalls (`cb_hits = 0`) or feeds an unrouted/unpowered speaker path.

4. **Next optional Class R check (if audio is ever un-parked):**
   - Peek `0x1_0FAB_CF68` (96 B) and `0x1_17D0_2E00` (128 B) **during** stock speaker playback (or right after stopping) to capture the exact 92-byte `0x1_0FAB_CF68` routing struct Panasonic writes via `0x1_1DA5_5830`, plus dump `0x1_1DA5_6600` (512 B) / `0x1_1DA5_8900` (512 B) (`0x1_1DA5_8950` called right after configuring units 0..2).

## Batch 10 — Corrected-callback live run + stock routing (2026-11-27)

**Build:** `DOOM.TXT` `363,152 B`, SHA `e5a4c870…cc06`, `param0=0x0065012C`.
**Result:** silent. Counters at `0x1_C445_94A8`:

```
started=1  running=1  stopped=0
cb_entered=0  cb_hits=0  cb_bad=0  audio_rc=0
```

`0x1_1DA5_5CF0` returned success, but the manager wrapper `0x1_1DA5_4420`
never called our callback — no DMA block completions. The callback ABI is now
correct; the remaining blocker is the **routing/port setup** and the 16-bit
unit-0 vs. 24-bit dual-unit mismatch.

**Live stock playback capture (Class R, no reset):**
- `0x1_0FAB_CF68` (96 B): `+04=2`, `+0C=2`, `+30=2`, `+38=2` — 24-bit /
  dual-unit routing markers; `+59=01`.
- `0x1_17D0_2E00` (128 B): `+20=0x4000`, `+28=0x1F8204A0` (stock playback
  state/callback), `+1C=0x01000141` (`AIFPFDC`), `+68..6F=01×7,00`.
- Files: `s5ii_aud_routing_live.txt`, `s5ii_aud_manager_live.txt`.

**New dumps:** `s5ii_aud_mgr_6600.bin` (`0x1DA56600`, 512 B) and
`s5ii_aud_mgr_8900.bin` (`0x1DA58900`, 512 B). `0x1DA5_5830` is already in
`s5ii_aud_mgr_5800.bin`/`5980.bin`.

**Next:** Neon to decode `0x1DA5_5830` + these helpers and specify the minimal
OSAL-safe sequence to initialize the routing/crossbar/port (and/or switch to
`mode=0x10`, `ch_count=4`, 24-bit dual-unit) before `0x1DA5_5CF0`.

## Batch 10 Decode & Live-Routing Implementation (2026-11-27 — Ready for Class V Test)

### 1. Exact Decoded Sequence (`0x1_1DA5_5830` + `0x1_1DA5_6600` + `0x1_1DA5_8900`)
- **`0x1_1DA5_5830(const uint8_t route[0x5C])`** (OSAL-safe, called while `user_cb[0..1] == 0`):
  1. Enters clean init path (`0x1_1DA5_5AFC..5B58`), stores `route[+0x00]`/`route[+0x2C]` rates, mutes out0/out1, clears `[0x1_17D0_2E40] = 0`, stops `0x12`/`0x11`.
  2. Because **`route[+0x59] == 1`** (`reconfigure_clocks`), verifies unit 0 & unit 3 rate/stereo via **`0x1_1DA5_6620`** / **`0x1_1DA5_6680`** and reprograms PLL/clocks via **`0x1_1DA5_66B0`** + **`0x1_1DA5_8950`** (`A1B0(0x11) → A1A0(0x11) → osal_dly_tsk(42) → 0x1_1DA5_8370(0)`) if needed.
  3. Configures all 7 AUIF units (`0..6`) via **`0x1_1DA5_46D0`** (sets 24-bit word/slot width = `2`, I2S master mode = `0`, calls `0x1_1D3C_C150` + `0x1_1D50_E0E0`).
  4. Programs the 6+4 channel SoC audio crossbar via **`0x1_1DA5_4910`** (`0x1_1D50_EC40(6, ...)`).
  5. Copies the 92-byte struct into `0x1_0FAB_CF68` and finalizes via `0x1_1DA5_5770(1)`.
- **Exact 92-byte `route` matching `s5ii_aud_routing_live.txt` (`0x1_0FAB_CF68`):**
  - `u32 @ +0x04 = 2`, `u32 @ +0x0C = 2`, `u32 @ +0x30 = 2`, `u32 @ +0x38 = 2`, `u8 @ +0x59 = 1`; all other bytes `0`.
- **Exact `0x1_1DA5_5CF0` config matching `s5ii_aud_state_speaking.txt` + `s5ii_aud_manager_live.txt`:**
  - `bits_enum = 2` (24-bit in 32-bit slots, `4 B/sample`; required by `0x1_1DA5_4E50` when AUIF width = `2`)
  - `ch_count = 4` → **`mode = 0x10`** (dual AUIF units 0 + 1; `0x1_1DA5_4F10(0x10)` configures both units 0 and 1 via `0x1_1D3C_CEA0`)
  - `block_bytes = 0x4000` (`16,384 B` = `1024 frames × 4 ch × 4 B`, exact match to live `0x1_17D0_2E20 = 0x00004000`)
  - `total_buf_bytes = 0x10000` (`65,536 B` = 4 blocks × `21.33 ms` = `85.3 ms` ring at `g_audio_ring`, 64-byte aligned in `.bss`)
  - `out_route = 0`, `unmute_out0 = 1`, `unmute_out1 = 0`.
- **Clean volatile restore on exit (`s5ii_audio_osal_stop`, OSAL-only):**
  - Snapshots the original 92 B at `0x1_0FAB_CF68` before `0x1_1DA5_5830`; on teardown calls `0x1_1DA5_63A0(0)` and then restores the saved stock routing via `0x1_1DA5_5830(g_audio_saved_route)`.

### 2. Built & Audited Artifact (`DOOM.TXT` `364,144 B`)
- **Size:** **`364,144 B`**
- **SHA-256:** **`efc72c92988ff79857c340bd9f37a074a8b42f008c127743740e05d0e34df40d`**
- **Audit:** `0` undefined symbols, `0` FP/NEON instructions, `0` LSE atomics; `host_test` PASS (`starts=52 active=6 mixed_frames=493920 peak_abs=25590`).
- **Diagnostic test tone (`param0` bit 23 = `S5II_PARAM_AUDIO_TONE`, `--audio-tone` in `launch_doom.py`):**
  - Pre-fills all 4 ring blocks and feeds `s5ii_doom_audio_cb` with an alternating 0.5 s square wave across all 4 channels:
    - Even ~512 ms: **444 Hz** at `±0x00400000` (`<< 8`, signed 24-bit in `[23:0]`)
    - Odd  ~512 ms: **667 Hz** at `±0x40000000` (`<< 16`, signed 24-bit in `[31:8]`)
  - One live test simultaneously proves DMA block completion (`cb_entered > 0`), speaker audibility, and exact 24-bit `[23:0]` vs `[31:8]` alignment (444 Hz loud = `<< 8`; 667 Hz loud = `<< 16`).
- **Contiguous 48-byte telemetry struct `g_audio_diag` @ `0x1_C445_9868`:**
  - Read via `--peek75 0x1c4459868 48` (12 × `u32`):
    `[0]=started, [1]=running, [2]=stop_req, [3]=stopped, [4]=cb_entered, [5]=cb_hits, [6]=cb_bad, [7]=route_rc, [8]=play_rc, [9]=cb_last_buf, [10]=cb_last_bytes, [11]=cb_last_idx`.

### 3. Suggested Class V Verification (After Copying New `DOOM.TXT` to `\DOOM.TXT` on SD)
1. **Tone + DMA test (15 s BG, `param0 = 0x00E5000F`):**
   ```bash
   sudo python3 s5ii_doom/launch_doom.py --execute --audio-tone --duration 15
   ```
   (or Doom SFX mode with `param0 = 0x0065012C`: `--audio --duration 300`).
2. **Read-only audio diagnostics (Class R, if USB stays up or after DISP+Q):**
   ```bash
   sudo python3 s5ii_usb_check.py --peek75 0x1c4459868 48
   sudo python3 s5ii_doom/launch_doom.py --status --log-tail 512 --execute
   ```

## Batch 11 Live Run & DMA Open/Start Decode (2026-11-27)

- **Live run (`DOOM.TXT` `364,144 B`, `param0=0x00E5000F`):** silent, clean exit.
  - `g_audio_diag`: `started=1, running=0, stop_req=1, stopped=0, cb_entered=0, cb_hits=0, cb_bad=0, route_rc=0, play_rc=0`.
  - Live `AUD_OUT` state proved **`0x1_1DA5_5830`, `0x1_1DA5_5CF0`, `0x1_1D3C_E140`, `0x1_1D3C_D180`, and `AUD_OUT_Start(0)` (`0x1_1D3D_89C0`) ALL succeeded**:
    - `0x1_0FA6_F808` = `02 01 00 10 18 01 03 04 ...` (`RUNNING`, `open=1`, `mode=0x10`, 24-bit, stereo, DMA routes `03/04`, `blocks_completed=0`).
    - `0x1_172D_6BA0` = all 4 descriptors programmed (`{0x1C4459900, 0x2000}`, ...).
    - `0x1_172D_8838` = `02 00 04` (`submit_idx=2` blocks primed into HDMAC double-buffer, `done_idx=0`, `num_blocks=4`).
- **Decoded `s5ii_aud_dma_open_200.bin` (`0x1_1D3C_E200`) & `s5ii_aud_dma_start_200.bin` (`0x1_1D3C_D200`):**
  - `0x1_1D3C_E2B4` (`mode=0x10` open): stores `0x1_1DA5_4420` into `[0x1_1D3C_E350]` and returns `0`.
  - `0x1_1D3C_D294` (`mode=0x10` start): sets `w3 = 0x10 & ~0x10 = 0`, `w20 = 0` (`ch=0`), branches via `cbz w3` at `0x1_1D3C_D2E4` to `0x1_1D3C_D8D4`, which succeeded (`0x1_0FA6_F808` RUNNING + descriptors programmed + 2 blocks primed).
- **Answer on `w23` (`0x1_17D0_2E40`):** **Do NOT force `0x1_17D0_2E40 = 1`.** `s5ii_aud_manager_live.txt` proves `0x1_17D0_2E40 == 0` during audible stock speaker playback.
- **Why 0 DMA blocks completed (3 narrow causes to bisect):**
  1. **AUIF clock / PLL / external codec power-on in cold Service Mode:** Because `0x1_1DA5_6620(0) == 0` and `0x1_1DA5_6680(0) == 1` in RAM, `0x1_1DA5_5830` skipped `0x1_1DA5_66B0` + `0x1_1DA5_8950`! And if the external audio codec/DAC is powered off in Service Mode (or is I2S BCLK/LRCK master), AUIF TX FIFOs never clock out a word so HDMAC never finishes block 0.
  2. **Role of `0x1_1D3C_A1C0` (`0x1_1D3D_1770`) vs `A1D0` (`0x1_1D3D_18C0`):** `5CF0` calls `A1C0(0x11)`, `A1C0(0x12)`, then `A1D0(0x10)` before `D180`. Dump `0x1_1D3D_1540` (`1,280 B`) to see whether `A1D0(0x10)` stops a dummy zero stream or stops the AUIF clock.
  3. **HDMAC buffer address (`0x1_C445_9900` vs lower DRAM):** Dump `0x1_1D3D_8E00` (`1,024 B`, tail of `AUD_OUT_Start` worker) to verify HDMAC VA→PA translation has no 32-bit/bit-31 restriction.
- **Fastest bisect:**
  - Class R dumps: `--dump48 0x11d3d1540 1280 s5ii_aud_a1_1540.bin`, `--dump48 0x11d3d8e00 1024 s5ii_aud_out_8e00.bin`, `--dump48 0x11d3cc150 512 s5ii_aud_i2s_c150.bin`.
  - Optional 1-shot Class V bisect: play a stock camera sound first (waking codec/PLL/amp) and immediately run `--audio-tone --duration 15` **without** power-cycling. If `cb_entered > 0`, the DMA path works and only cold Service Mode codec/amp power-on is missing.

## Batch 11 — Route+tone diagnostic (2026-11-27)

Build `364,144 B` (`efc72c92…f40d`), `param0=0x00E5000F`: silent; game exited
normally. `g_audio_diag`: `route_rc=0`, `play_rc=0`, `started=1`, but
`cb_entered=0` / `cb_hits=0`. ch0 state is RUNNING/open/mode 0x10/bits 0x18;
callback slot `0x1_17D0_2E28 = 0x1C4403B70` (ours); descriptors programmed
(4 × 0x2000); `w23` at `+0x40 = 0`. The start wrapper’s `w23==0` path calls
`A1D0(mode)` (AUIF stop) at `0x1DA5_6054`; `0x1DA5_5470` can’t restart it once
`0x1_17D0_2E28[0]` is non-NULL. New dumps:
`s5ii_aud_dma_open_200.bin` (`0x1D3CE200`) and
`s5ii_aud_dma_start_200.bin` (`0x1D3CD200`). Next: Neon to trace the DMA-start
status branch and identify the missing AUIF start step.

## Batch 13 — Warm-codec tone test: camera reset (2026-11-27, STOP)

Sequence: played a stock camera sound (codec/PLL awake), then immediately ran
the 15 s tone build **without power-cycling**.

Result:
- `g_audio_diag` at `0x1_C445_9868`: `route_rc=0`, **`play_rc=2`**, all other
  fields zero (`started=0`, no callbacks). The start wrapper rejected the
  playback after the route call.
- The camera **reset** (cave status `marker=0`, telemetry magic overwritten,
  `tskid=0`). It recovered to Service Mode with stock handler
  `0xAA0003E4`, mode 0.
- No tone was heard.

This is a live-run failure and a safety stop. **Do not run further audio
route/start experiments** until Neon explains why `play_rc=2` occurs with a
warm codec and whether the route call can fault in that state. Audio remains
opt-in and must stay off for normal Doom use.

The three Batch 12 dumps (`A1C0/A1D0`, AUD_OUT start tail, AUIF I2S config)
are the inputs for that analysis.

**Reset classification:** the camera did not auto-reboot; the user had to
power-cycle it after the `play_rc=2` tone launch. Treat this as a **hang** in
the route/start path, not a clean error return. No audio run should be attempted
until the Batch 12 dumps are analyzed and the sequence is corrected.

## Batch 14 — Route-after-start test: Doom crash (2026-11-27, STOP)

Build `DOOM.TXT` `364,528 B` (SHA `6e539262…57be`), new `param0` bit 24
(`S5II_PARAM_AUDIO_ROUTE_AFTER`): start `0x1DA5_5CF0` first, then apply
`0x1DA5_5830` while the ring is primed. Cold Service Mode, no stock sound.

`param0=0x01E5000F`, 15 s tone. Result:
- `route_rc=0`, `play_rc=0`, `started=1`, but `cb_entered=0` / `cb_hits=0` —
  still no DMA drain, no tone.
- Doom **exited to the camera OSD** early (game-level crash/exit). The camera
  stayed alive in Service Mode with stock handler; no reset.

Conclusion: route-after-start is also non-functional and makes Doom fail.
**Audio is fully on hold** until Neon analyzes Batch 12 + this failure. Do not
run further audio route/start experiments.

## Batch 12 / 13 / 14 Offline Root-Cause Decode (2026-11-27 — Proven)

Full disassembly of Batch 12 (`s5ii_aud_a1_1540.bin`, `s5ii_aud_out_8e00.bin`, `s5ii_aud_i2s_c150.bin`) explains **all three** observations cleanly:

1. **Exact Milbeaut `DD_AUDIO` mapping from Batch 12 (`proven`):**
   - `0x1_1D3C_A1A0` (`0x1_1D3D_1540` → `0x1_1D50_7C80`) / `A1B0` (`0x1_1D3D_1640` → `0x1_1D50_7EB0`): **`Dd_Audio_Start_Input` / `Dd_Audio_Stop_Input`** (valid modes `{0, 1, 2, 0x10, 0x11}`).
   - `0x1_1D3C_A1C0` (`0x1_1D3D_1770` → `0x1_1D50_93F0`) / `A1D0` (`0x1_1D3D_18C0` → `0x1_1D50_9760`): **`Dd_Audio_Start_Output` / `Dd_Audio_Stop_Output`** (valid modes `{0, 1, 2, 3, 6, 0x10, 0x11, 0x12, 0x13, 0x21}`).
   - `0x1_1D3C_E950` (`0x1_1D50_37D0(unit, 0)`) / `E9E0` (`0x1_1D50_3980(unit)`): **`Dd_Audio_Open_Output` / `Dd_Audio_Close_Output`**.
   - `0x1_1D3D_8E00..91FF` (`AUD_OUT_Start` worker tail): after opening units `0` & `1` (`E950`) and setting output DMA request size (`0x1_1D3D_0300(unit, 3, 1024)`), it calls `0x1_1D3D_25C0(dma_ch)` for `dma_ch = 0x03` and `0x04` (starting HDMAC channels 3 & 4), then primes 2 blocks (`0x1_172D_8838 = 02 00 04`).
   - `0x1_1D3C_C150..C34F`: parameter validator for AUIF I2S config (`unit<=6`, `[+4]<=1`, `[+8]<=1`, `[+C]<=2`, `[+10]<=2`, `[+14]<=3`); actual register write begins at `0x1_1D3C_C350+`.

2. **Why Batch 13 (warm-codec test) returned `play_rc = 2` and hung (`proven`):**
   - Stock playback keeps `AUD_OUT` ch0 **permanently open & running** with Panasonic's audio-server callback at `0x1_17D0_2E28` (`user_cb[0] = 0x1_1F82_04A0`, seen in `s5ii_aud_manager_live.txt`).
   - When we called `0x1_1DA5_5830(route)` with `user_cb[0] != NULL`, `5830` skipped stopping `0x11`, skipped `46D0`, rewrote only the crossbar/struct, and returned `route_rc = 0` — leaving stock `AUD_OUT` ch0 `RUNNING`.
   - `0x1_1DA5_5CF0` → `0x1_1D3C_D180` then rejected the double-start on already-running ch0 (`play_rc = 2`), AND `5CF0`'s error path (`0x1_1DA5_5E9C..5EB8`) **zeroed `user_cb[0] = NULL` and `block_bytes[0] = 0` without stopping DMA**.
   - Our `rc != 0` cleanup then called `0x1_1DA5_5830(g_audio_saved_route)`. Because `user_cb[0]` was now `NULL`, `5830` ran its full stop/mute/reconfig sequence (`52A0(0, 0xFF)` + `A1D0(0x11)` + `46D0(0..6)`) **while stock HDMAC was still actively running on ch0**, hanging the audio subsystem.
   - **Safety invariant for any future audio code:** `s5ii_audio_osal_start()` must **refuse to run** if `*(uint64_t*)0x1_17D0_2E28 != 0` or `*(uint8_t*)0x1_0FA6_F808 != 0`, and must never call `5830` on error while ch0 is still running.

3. **Why Batch 14 (`route-after-start`, bit 24) failed (`proven`):**
   - Calling `0x1_1DA5_5830(route)` **after** `0x1_1DA5_5CF0` sees `user_cb[0] != NULL` (`s5ii_doom_audio_cb`), so `5830` takes `0x1_1DA5_5860..58E4`: it **skips clock init (`5A90`) and skips all 7 AUIF I2S configs (`46D0`)**, and only modifies the crossbar mid-DMA. That can never start AUIF clocks.

4. **What is still missing in cold Service Mode (and the exact Class R target if T13 is revisited):**
   - Neither `5830` nor `5CF0` powers on the external audio codec/DAC/speaker amp or forces the AUIF PLL/MCLK/BCLK clock when RAM state `0x1_1DA5_6620(0)==0` & `6680(0)==1` already match.
   - The stock audio server that **does** perform that exact wake-up sequence is already located by `s5ii_aud_manager_live.txt`: **`0x1_1F82_04A0`**!
   - **If T13 is ever resumed (Class R read-only first, zero live runs until decoded):**
     - Dump around Panasonic's stock playback owner `0x1_1F82_0000..0x1_1F82_0FFF` (in 1 KiB chunks) to read the exact stock calls made before `0x1_1DA5_5830` + `0x1_1DA5_5CF0`.
     - Dump `0x1_1D3D_9200` (512 B) (`AUD_OUT_Start` post-`25C0` tail) and `0x1_1D3C_C350` (512 B) (`C150` I2S master/slave register write).

## Batch 15 Decode — Found Panasonic's Playback Server Wrapper (`0x1_1CE1_83E0`..`88C0`, 2026-11-27)

- **`s5ii_aud_out_9200_512.bin` (`0x1_1D3D_9200..93FF`):** Confirms `AUD_OUT_Start` (`0x1_1D3D_89C0`) finishes opening DMA ch `0x04` (`0x1_1D3D_25C0`), registers DMA callbacks (`0x1_1D3D_2730`/`28E0`) for both `0x03` and `0x04`, fetches the AUIF FIFO dst via `0x1_1D3D_6B20`, submits block 0 (full 64-bit `x0 = desc[0].buf` at `sp+0x78`) via `0x1_1D3D_2D50` (and `0x1_1D3D_A250` for unit 1), increments `0x1_172D_8838[0]` (`0→1`), and primes block 1 (`1→2`, explaining `02 00 04`).
- **`s5ii_aud_i2s_c350_512.bin` (`0x1_1D3C_C350..C54F`):** Continues parameter validation of the I2S struct (`[+0x14]..[+0x2C]`); register writes lie past `0x1_1D3C_C550`.
- **`s5ii_aud_owner_1f820000_4k.bin` (`0x1_1F82_0000..0FFF`) — DIRECT HIT:**
  - `0x1_1F82_04A0` is the block-done callback (posts OSAL event `src=0x2004, evt=0x2000004E` to the playback task via `0x1_1F84_CF30`).
  - Directly above it, **`0x1_1F82_0280`** is Panasonic's own playback start/feed/stop controller (literal `0x1_1F82_0478 = 0x1_1F82_04A0`), calling five compact wrappers in `0x1_1CE1_83E0..88C0`:
    - **Start (`0x1_1F82_0370..03FC`):**
      1. `0x1_1CE1_83E0(w0, w1, w2, w3)` — upper-level audio route/codec/PLL/amp setup!
      2. `0x1_1CE1_8530(ring_buf, total_bytes, block_bytes, 0x1_1F82_04A0, 0)` — playback start wrapper!
    - **Stop (`0x1_1F82_0324..036C`):**
      1. `0x1_1CE1_8600(0)` — playback stop wrapper!
      2. `0x1_1CE1_85C0()` — route/codec/amp stop wrapper!
      3. `0x1_1CE1_88C0()` — final audio teardown!
- **Next (and likely final) Class R dump — 1.5 KiB read-only, NO live audio runs:**
  ```bash
  python3 s5ii_usb_check.py --dump48 0x11ce183c0 1024 s5ii_aud_srv_83c0.bin
  python3 s5ii_usb_check.py --dump48 0x11ce187c0 512  s5ii_aud_srv_87c0.bin
  ```
  (Split into 1 KiB + 512 B for Class R reliability.) This exposes Panasonic's exact codec/PLL/amp wake-up and start/stop sequence.

## Batch 16 Decode — Complete Panasonic `AVIO_AUDIO_Play_*` & External Codec/Amp Path (`proven`, 2026-11-27)

Decoded `s5ii_aud_srv_8b40.bin`, `s5ii_aud_srv_bd80.bin`, and `s5ii_aud_srv_str_3480.bin`. We now have **Panasonic's exact official playback API names and complete call graph**:

| VA | Official Panasonic Name | Calls / Behavior |
|---|---|---|
| `0x1_1CE1_8890` | `AUD_avchd_acquire()` | Calls `0x1_1CE1_BE50(2)` (transitions audio server state `0x1_15CE_948C` → `2` = playback via table `0x1_1E6B_6B98`, then calls `0x1_1CE0_1470()`). |
| `0x1_1CE1_83E0` | `AVIO_AUDIO_Play_Init(SampleFreq, BitDepth, ch_num, downconvert_hdmi)` | Reads vol (`8980`→`D170`), jack detect (`D440`), speaker flags (`0AA0`/`0A80`), packs 44 B cfg (`0x1_15CB_8590`), calls `0x1_1CE1_8B70`: **1) `0x1_1CE0_F7C0(vol)` (codec gain), 2) `0x1_1CE0_F700(fs, bits)` (external codec rate/bits!), 3) `0x1_1CE1_89B0` + `0x1_1CDF_FFB0` (`0x1_1DA5_5830(route)`), 4) `0x1_1CDF_D4B0(fs)`**. |
| `0x1_1CE1_8530` | `AVIO_AUDIO_Play_Start(base_adr, buf_size, page_size, cb)` | Calls `0x1_1CE1_8D70`: verifies **64 MiB boundary** (`(base >> 26) == ((base + size) >> 26)`), maps enums via `0x1_1CDF_D4F0`/`D540`, calls **`0x1_1CE0_0730` (`0x1_1DA5_5CF0`)**, then calls **`0x1_1CE0_F4B0(spk_en, hp_en)` (external speaker/HP amp power-on & unmute!)**. |
| `0x1_1CE1_8600` | `AUD_AvuPlayMute(mute)` | Calls `0x1_1CE1_8140(0, mute)` (`0` = unmute, `1` = mute). |
| `0x1_1CE1_85C0` | `AVIO_AUDIO_Play_Stop()` | If mode `0x1_15CE_948C == 2`, calls `0x1_1CE1_8EC0`: **`0x1_1CE0_F4B0(0, 0)` (speaker/HP amp mute & off!)** then **`0x1_1CE0_0A00` (`0x1_1DA5_63A0(0)`)**. |
| `0x1_1CE1_88C0` | `AUD_avchd_release()` | If mode `0x1_15CE_948C == 2`, calls `0x1_1CE1_BE50(0)` (leaves playback mode). |

**Why our previous runs never drained DMA / stayed silent (`proven`):**
- We called `0x1_1DA5_5830` + `0x1_1DA5_5CF0` directly, **completely bypassing**:
  1. `AUD_avchd_acquire()` (`0x1_1CE1_BE50(2)` → transition callback + `0x1_1CE0_1470()`),
  2. External codec config `0x1_1CE0_F7C0(gain)` + `0x1_1CE0_F700(SampleFreq, BitDepth)` (before `5830`!), and
  3. External speaker/HP amplifier power-on & unmute `0x1_1CE0_F4B0(spk_en, hp_en)` (after `5CF0`!).

**Final Class R verification before un-holding T13 (read-only, 1.5 KiB + 2 tiny peeks, NO live runs yet):**
```bash
python3 s5ii_usb_check.py --dump48 0x11ce0f480 1024 s5ii_aud_codec_f480.bin
python3 s5ii_usb_check.py --dump48 0x11cdfd4c0 256  s5ii_aud_enum_d4c0.bin
python3 s5ii_usb_check.py --dump48 0x11e6b6b98 288  s5ii_aud_fsm_6b98.bin
python3 s5ii_usb_check.py --peek48 0x115ce9480 32
python3 s5ii_usb_check.py --peek48 0x115cb8590 64
```

## Batch 17 Decode & `AVIO_AUDIO_Play_*` Implementation (2026-11-27)

- **Decoded `s5ii_aud_enum_d4c0.bin` (`0x1_1CDF_D4F0`/`D540`):**
  - `SampleFreq`: `2` → `0` (**48 kHz**), `3` → `1` (96 kHz).
  - `BitDepth`: `0` → `1` (16-bit), `1` → `2` (**24-bit**).
  - Therefore `AVIO_AUDIO_Play_Init(2, 1, 4, 0)` = **48 kHz, 24-bit, 4-ch (`mode=0x10`), no HDMI downconvert**.
- **Decoded `s5ii_aud_codec_f480.bin` (`0x1_1CE0_F4B0`, `F700`, `F7C0`):**
  - All three are **non-blocking OSAL mailbox posters** (`0x1_1CE3_8C40`) to Panasonic's dedicated external codec / speaker-amp task (zero blocking I2C in `op 0x66` or `TSK4302`!):
    - `F4B0(hp_en, spk_en)` posts msg type `1` (amp power-on / unmute or `(0,0)` off).
    - `F700(fs, bits)` posts msg type `3` (external codec sample rate & bit depth).
    - `F7C0(gain16)` posts msg type `6` (external codec playback volume).
- **Decoded `s5ii_aud_fsm_6b98.bin` + live peeks (`0x1_15CE_9480`, `0x1_15CB_8590`):**
  - Cold Service Mode has `0x1_15CE_948C == 0` (`IDLE`), `0x1_15CE_9494 == 0` (`not busy`), `0x1_15CB_8590..85BB` all zeros.
  - FSM `0 → 2` (`AUD_avchd_acquire()`): `allow=1`, `cb=0x1_1CE1_BC50` + `0x1_1CE0_1470`.
  - FSM `2 → 0` (`AUD_avchd_release()`): `allow=1`, `cb=0x1_1CE1_BD90` + `0x1_1CE0_1470`.
- **Built & Audited Artifact (`DOOM.TXT` `364,944 B`):**
  - **SHA-256:** `8182df37fd1d532941a5f6395728c762e0b4fe9bba1b40c1c61a4aa5d512d152`
  - **Audit:** `0` undefs, `0` FP/NEON, `0` LSE; `host_test` PASS (`starts=52 active=6 mixed_frames=493920 peak_abs=25590`).
  - **Hard safety guards in `s5ii_audio_osal_start()`:** refuses cleanly (`route_rc = 0xE1..0xE5`) if `user_cb[0] != 0`, `ch0_state != 0`, `fsm_mode != 0`, `fsm_busy != 0`, or 64 MiB boundary crossed; removed failed bit-24 route-after path; never calls `5830` on error.
  - **`g_audio_diag` (48 B):** `0x1_C445_9BA8` (`--peek75 0x1c4459ba8 48`).
- **Recommended Class V Verification (after copying new `DOOM.TXT` to `\DOOM.TXT` on SD, cold Service Mode):**
  ```bash
  # Sync 10 s tone test (param0=0x00E1000A) — guarantees Play_Stop + avchd_release run in op 0x66 on exit!
  sudo python3 s5ii_doom/launch_doom.py --execute --sync --audio-tone --duration 10

  # Readback after 10 s exit (Class R):
  sudo python3 s5ii_usb_check.py --peek75 0x1c4459ba8 48
  sudo python3 s5ii_doom/launch_doom.py --status --log-tail 512 --execute
  ```

## Batch 18 Live Run (`AVIO_AUDIO_Play_*` Sync 10 s — Safe, Clean Exit, Still Silent, 2026-11-27)

- **Build:** `DOOM.TXT` `364,944 B` (`8182df37…d152`), `param0 = 0x00E1000A` (10 s **SYNC**, tone).
- **Result:** Ran 10.156 s, clean exit (`exit_code = 0`), **zero hang/crash/reset**; `AVIO_AUDIO_Play_Stop` + `AUD_avchd_release` ran cleanly (`stopped = 1`).
- **Log & Diag:**
  - `AVIO_AUDIO_Play start 48k/24b/4ch tone=1 vol=0 ch0=2 rc=0x0`
  - `route_rc=0, play_rc=0, stopped=1, cb_entered=0, cb_hits=0`.
- **Three immediate root-cause leads:**
  1. **`--sync` mode starved Core 0 codec mailbox task:** `0x1_1CE0_F7C0` / `F700` / `F4B0` are asynchronous OSAL mailbox posters (`0x1_1CE3_8C40`), and `--sync` mode busy-looped inside `op 0x66` without yielding for 10 s — starving any Core 0 codec task from processing `F700`/`F4B0` until after `Play_Stop` had already run!
  2. **`vol = 0` (`0x1_15CB_858D == 0`):** Even once DMA drains, speaker volume defaults to `0` in cold Service Mode (must be non-zero, e.g., via camera menu or `0x1_1CE1_8930(vol)` with save/restore).
  3. **HDMAC address translation (`0x1_1D3D_2D50`):** Still unverified whether HDMAC accepts `0x1_C445_9C00` (`PA 0x4_C445_9C00`, bit 31 set) or expects a lower/different VA/PA window (like stock `0x1_ACF0_8000` / RTOS heap).
- **Next Class R dumps (2 KiB total, read-only):**
  ```bash
  python3 s5ii_usb_check.py --dump48 0x11d3d2d40 768  s5ii_aud_hdmac_2d40.bin
  python3 s5ii_usb_check.py --dump48 0x11ce00700 768  s5ii_aud_play_0700.bin
  python3 s5ii_usb_check.py --dump48 0x11ce1bc40 320  s5ii_aud_fsm_bc40.bin
  ```

## Batch 19 Decode & Codec-Yield + Volume Fix (`DOOM.TXT` `364,864 B`, 2026-11-27)

- **Decoded Batch 18 dumps:**
  - `s5ii_aud_hdmac_2d40.bin` (`0x1_1D3D_2D50`): passes full 64-bit `src_addr` (`desc[i].buf`) and `dst_addr` (AUIF TX FIFO) to `0x1_1D51_81D0` (`Dd_Hdmac_Ctrl_Common`) + `0x1_1D51_8780` (`Dd_Hdmac_Start_Async`).
  - `s5ii_aud_play_0700.bin` (`0x1_1CE0_0730`): thin wrapper calling `0x1_1D5D_8FE0` (`0x1_1DA5_5CF0`) and returning `0` immediately on success.
  - `s5ii_aud_fsm_bc40.bin` (`0x1_1CE1_BC50`): returns immediately when `0x1_15CE_9490 == 0` (idle Service Mode), letting `BE50(2)` run `0x1_1CE0_1470()`.
- **Two concrete fixes implemented in `s5ii_doom/doomgeneric_s5ii.c`:**
  1. **Un-starve the Core 0 codec/amp OSAL task:** call `osal_dly_tsk` (`0x1_1CA3_781C`, used by `0x1_1DA5_5CF0` itself) for `100 ms` after `AVIO_AUDIO_Play_Init` (so `F7C0`/`F700` I2C completes before DMA starts), `50 ms` after `AVIO_AUDIO_Play_Start` (so `F4B0` powers on the speaker amp), and `5 ms` per tick in sync mode when audio is active.
  2. **Temporary volatile speaker volume when `vol == 0`:** if `*(u8*)0x1_15CB_858D == 0`, call `0x1_1CE1_8930(10)` before `AVIO_AUDIO_Play_Init` and restore `0x1_1CE1_8930(0)` on `s5ii_audio_osal_stop()`.
- **Built & Audited Artifact (`DOOM.TXT` `364,864 B`):**
  - **SHA-256:** `b62af2097f381ac5882ab9152ed09e8baac498fed78a3c06a7edb9b1e1b2c287`
  - **Audit:** `0` undefs, `0` FP/NEON, `0` LSE; `host_test` PASS.
  - **`g_audio_diag` (48 B):** `0x1_C445_9B28` (`--peek75 0x1c4459b28 48`).

## Batch 15 — Owner/HDMAC/AUIF register dumps (Class R, T13 on hold)

Captured the three safe read-only windows:

- `s5ii_aud_owner_1f820000_4k.bin` (`0x1_1F820000`, 4 KiB, SHA `1b243a3a…`):
  stock playback owner; callback `0x1_1F82_04A0` is the upper-level
  codec/PLL/amp wake-up path.
- `s5ii_aud_out_9200_512.bin` (`0x1_1D3D9200`, 512 B, SHA `72c30d17…`):
  AUD_OUT_Start tail / HDMAC address handling.
- `s5ii_aud_i2s_c350_512.bin` (`0x1_1D3CC350`, 512 B, SHA `e60a5b6c…`):
  AUIF register writes after the I2S validator.

**Hard rules:** refuse audio if `0x1_17D0_2E28 != 0` or
`0x1_0FA6F808 != 0`; never call `5830` on an error path while ch0 is RUNNING;
never call `5830` after start (it skips clock/AUIF init). T13 stays ON HOLD
until Neon decodes these windows.

## Batch 16 — Panasonic audio-server wrapper dumps

- `s5ii_aud_srv_83c0.bin` (`0x1_1CE183C0`, 1 KiB): start wrapper `0x1CE183E0`
  (route/codec/PLL/amp), `0x1CE18530` (start), stop/teardown wrappers.
- `s5ii_aud_srv_87c0.bin` (`0x1_1CE187C0`, 512 B): continuation.
- The start wrapper calls `0x1CE18140`, `0x1CE18980`, `0x1CE1A3B0`,
  `0x1CE18B70`, `0x1CE18D70`, `0x1CE1BDF0`; the wake-up sequence is nested.

## Batch 17 — Official AVIO_AUDIO_Play test: safe but still no DMA drain (2026-11-27)

Build: `DOOM.TXT` `364,944 B`, SHA-256
`8182df37fd1d532941a5f6395728c762e0b4fe9bba1b40c1c61a4aa5d512d152`.
`param0=0x00E1000A` (`--sync --audio-tone --duration 10`), cold Service Mode.

Result:
- Game ran **10.156 s**, exit code 0; **no hang, no crash**. Doom returned to OSD
  at the timer (the button press coincided with the 10 s end).
- `g_audio_diag` at `0x1_C445_9BA8`: `stopped=1`, `route_rc=0`, `play_rc=0`,
  `cb_entered=0`, `cb_hits=0`, `cb_bad=0`.
- Log line: `S5II DOOM: AVIO_AUDIO_Play start 48k/24b/4ch tone=1 vol=0 ch0=2 rc=0x0`.
- No tone.

The official `AUD_avchd_acquire → AVIO_AUDIO_Play_Init → Play_Start` sequence
is **safe and accepted** (`ch0=2`), but the DMA block-completion callback still
never fires. The remaining question is why the HDMAC/AUIF path does not drain
despite `ch0=2` and `rc=0`: ring/DMA address, codec/amp task handshake, or
sync-mode scheduling.

## Batch 20 — Codec-yield result + HDMAC/uncached-ring variant

- Codec-yield build `364,864 B` (SHA `b62af209…c287`), `param0=0x00E1000A`
  sync 10 s: game 10.155 s, exit 0, no hang; `stopped=1`, `cb_entered=0`,
  `cb_hits=0`, no tone. The codec task yield/volume did not drain HDMAC.
- New Class R dumps: `s5ii_aud_hdmac_81d0.bin` (`0x1D5181D0`),
  `s5ii_aud_hdmac_8780.bin` (`0x1D518780`).
- New variant `364,880 B` (SHA `4577ad69…f8ed`), bit 24 `--audio-uncached`:
  passes the uncached `0x4_C4459BC0` ring alias to `AVIO_AUDIO_Play_Start`
  (`param0=0x01E1000A`). Pending live test; no live run yet.

## Batch 21 — Uncached 0x4_ ring variant: play_rc=0xE7 (2026-11-27)

Build `364,880 B`, SHA `4577ad69…f8ed`, `param0=0x01E1000A`
(`--sync --audio-tone --audio-uncached`, bit 24). Cold Service Mode.

Result:
- `play_rc=0xE7` — the post-start check failed (`cb0 != our callback` or
  `ch0 != 2`); `cb_entered=0`, `cb_hits=0`, no tone.
- Game ran 10.157 s, exit 0, no hang/crash.
- Passing the uncached `0x4_C4459BC0` alias is **not** accepted by the official
  wrapper. The cached `0x1_` ring is the correct pointer for the wrapper; the
  HDMAC drain problem is elsewhere.

Audio remains **ON HOLD** (no live audio runs).

## Batch 22 Offline Decode — `0x1_1D51_81D0`/`8780` + Official Start Post-Check (`play_rc=0xE7`) (2026-11-27)

### 1. Decode of `s5ii_aud_hdmac_81d0.bin` & `s5ii_aud_hdmac_8780.bin`
- **`0x1_1D51_81D0..83CF` (`Dd_Hdmac_Ctrl_Common(hdmac_id, ch, ctrl)`):**
  - Validates `hdmac_id <= 4`, `ch <= 7`, `ctrl != NULL`, and `ctrl->size % (1 << ctrl->trns_width) == 0` (returns `0x0030_0001` on error).
  - Selects burst count `w25` (`4`/`8`/`16`) from `ctrl->req_mode` (`[ctrl+4]`), computes block/remainder counts, and writes remainder to `*(u16**)[0x1_1D51_8758][hdmac_id*8 + ch]`.
  - **Window ended right before MMIO writes:** actual `DMASA` (`src_addr`), `DMADA` (`dst_addr`), `DMACA`/`DMACB` programming (and any VA→PA conversion or 32/40-bit truncation) starts immediately past this dump at **`0x1_1D51_83D0..877F`**.
- **`0x1_1D51_8780..897F` (`Dd_Hdmac_Start_Async` + `Dd_Hdmac_Stop`):**
  - `0x1_1D51_8780` (`Dd_Hdmac_Start_Async`) validates `hdmac_id <= 4`, `ch <= 7` and delegates to **`0x1_1D51_7950(hdmac_id, ch, &status, 1, 1)`** (actual hardware enable/start trigger).
  - `0x1_1D51_8870` (`Dd_Hdmac_Stop`) reveals the **HDMAC MMIO base-pointer table** in its literal pool: **`*(u64*)0x1_1D51_8960 == 0x1_1EB8_FA68`** (`uint64_t hdmac_mmio_base[5]`), channel stride `0x20`, `DMACA` at `[mmio + 0x100 + ch*0x20]` (bit 31 = `EB`).

### 2. Why `--audio-uncached` (`0x4_C445_9BC0`) Triggered `play_rc = 0xE7`
- `AVIO_AUDIO_Play_Start` (`0x1_1CE1_8530`) returns `void` and discards the return code of `0x1_1CE0_0730` → **`0x1_1D5D_8FE0`** → `0x1_1DA5_5CF0` → **`0x1_1DA5_3D20`** → `0x1_1D3C_D180`.
- Our post-check in `s5ii_audio_osal_start()` checks `cb0_after == s5ii_doom_audio_cb && ch0_after == 2` and sets `play_rc = 0xE7` if either fails.
- Both `0x1_C445_9BC0` and `0x4_C445_9BC0` pass the 64 MiB boundary check in `0x1_1CE1_8D70`. The rejection of `0x4_` therefore occurs inside **`0x1_1D5D_8FE0`** or **`0x1_1DA5_3D20`** (called by `5CF0` at `0x1_1DA5_6004` with `ring_va` at `[sp+0xa8]` — note also that on a `3D20` failure at `0x1_1DA5_600C`, `5CF0` returns early without calling `0x1_1D3C_D180` so `ch0_after` stays `0`).
- This confirms Panasonic's wrapper expects a cached **`0x1_` VA** and performs its own address check/translation before HDMAC.

### 3. Why HDMAC Still Never Drains With Cached `0x1_` Ring (`ch0=2, rc=0`) — Next Class R Dumps Only
Also decoded `s5ii_aud_helpers_2k.bin` (`0x1_1D3D_6400..6BFF`): `65F0`/`66A0`/`6730`/`67C0` are OSAL event-flag helpers for the audio driver task, `6B20` selects AUIF FIFO `dst_addr` (`0x1_1D3D_0470` / `0490`), and `6B60` is the HDMAC completion refill path.

Three exact unseen code blocks remain to prove why 0 DMA blocks drain (and whether `AUD_OUT_Start` starts AUIF TX + what physical address lands in `DMASA`):
```bash
# All strictly Class R (read-only, ~2.75 KiB total, NO live audio run):
python3 s5ii_usb_check.py --dump48 0x11d5183c0 1024 s5ii_aud_hdmac_83c0.bin
python3 s5ii_usb_check.py --dump48 0x11d517940 512  s5ii_aud_hdmac_7940.bin
python3 s5ii_usb_check.py --dump48 0x11d3d9400 512  s5ii_aud_out_9400.bin
python3 s5ii_usb_check.py --dump48 0x11da53d00 512  s5ii_aud_mgr_3d00.bin
python3 s5ii_usb_check.py --dump48 0x11d5d8fd0 256  s5ii_aud_play_8fd0.bin
```
- `s5ii_aud_hdmac_83c0.bin` (`0x1_1D51_83C0`, 1 KiB): tail of `Dd_Hdmac_Ctrl_Common` — exact `DMASA`/`DMADA` writes & VA→PA / bit-width handling.
- `s5ii_aud_hdmac_7940.bin` (`0x1_1D51_7940`, 512 B): `0x1_1D51_7950` — actual HDMAC channel start/enable register sequence.
- `s5ii_aud_out_9400.bin` (`0x1_1D3D_9400`, 512 B): tail of `AUD_OUT_Start` right after priming block 1 — proves whether/how AUIF TX (`Dd_Audio_Start_Output`) is enabled.
- `s5ii_aud_mgr_3d00.bin` (`0x1_1DA5_3D00`, 512 B): `0x1_1DA5_3D20` — ring descriptor builder / VA validator (`0x1_` vs `0x4_` handling).
- `s5ii_aud_play_8fd0.bin` (`0x1_1D5D_8FD0`, 256 B): `0x1_1D5D_8FE0` — wrapper between `0x1_1CE0_0730` and `0x1_1DA5_5CF0`.

## Batch 23 Breakthrough Decode — **BOTH** Root Causes Found (`proven`, 2026-11-27)

Decoded all five Batch 22 dumps (`s5ii_aud_hdmac_83c0.bin`, `s5ii_aud_hdmac_7940.bin`, `s5ii_aud_out_9400.bin`, `s5ii_aud_mgr_3d00.bin`, `s5ii_aud_play_8fd0.bin`):

### 1. Exact Cause of `play_rc = 0xE7` on `--audio-uncached` (`364,880 B`)
- **`0x1_1D5D_908C..90A0`** (`s5ii_aud_play_8fd0.bin`) enforces **128-byte alignment** on `base_adr`:
  `tst x0, #0x7f` → returns `rc = 3` (`INVALID ARG`) if `(ring_va & 0x7F) != 0`.
- `g_audio_ring` in `s5ii_doom/doomgeneric_s5ii.c:97` was declared `__attribute__((aligned(64)))`. Earlier builds (`364,944 B` / `364,864 B`) landed at `0x...9B80` by luck, whereas the `364,880 B` build shifted it to `0x...9BC0` (`0xC0 & 0x7F == 0x40`), causing `0x1_1D5D_8FE0` to reject it before `5CF0` even ran.
- `0x1_1DA5_3D20` (`s5ii_aud_mgr_3d00.bin`) is pure block/frame math (requires `2 <= num_blocks <= 64` and `frames_per_block % 256 == 0`; our `4` blocks × `1024` frames passes).

### 2. Why HDMAC Never Drains Even With `ch0 = 2, rc = 0` (**Silent HDMAC Start Failure!**)
1. **`Dd_Hdmac_Start` (`0x1_1D51_7A1C..7A28`) writes 32-bit hardware registers:**
   `str w2, [x0, #0x110]` (`DMASA`, **32-bit**!) and `str w1, [x0, #0x118]` (`DMADA`, **32-bit**!).
2. **`Dd_Hdmac_Ctrl_Common` (`0x1_1D51_8550..8578`) translates `src_addr` via OSAL `0x1_1CA3_690C`:**
   ```
   rc = 0x1_1CA3_690C(dev_id=0x44, flag=0, va=ctrl->src_addr, &out_dmasa, dir=0, ch_idx, 0)
   if (rc != 0) return 0x0030_0001; // error string @ 0x1_1EB8_F0F8
   ```
   (and a second call with `dir=1` for `dst_addr`). Only if both succeed does it populate `shadow_ctrl[hdmac][ch]` at **`0x1_178A_CAE8`** and return `0`.
3. **`0x1_1D3D_2D50` / `0x1_1D3D_2EF0` abort on error:**
   At `0x1_1D3D_2E08` (`cbnz w0, ret`), if `Dd_Hdmac_Ctrl_Common` returns `0x0030_0001`, **`Dd_Hdmac_Start_Async` (`0x1_1D51_8780`) is NEVER CALLED!**
4. **`AUD_OUT_Start` (`0x1_1D3D_938C` & `0x1_1D3D_9454`) SILENTLY IGNORES `w0`!**
   `s5ii_aud_out_9400.bin` proves `AUD_OUT_Start` never checks the return value of `0x1_1D3D_2D50` or `0x1_1D3D_2EF0`: it unconditionally advances the ring index (`0 → 2`, explaining `0x1_172D_8838 = 02 00 04`), writes `ch0_state = 2` (`RUNNING`) at `0x1_1D3D_94C4`, calls `0x1_1D3D_0AB0(0x10)` (AUIF TX start), sets event flag `0x01000000`, and returns `0`!

**Implication:** Our Doom ring at `0x1_C445_9B80` (`PA 0x4_C445_9B80`, above 4 GiB!) is almost certainly rejected by `0x1_1CA3_690C(0x44, ...)` (the HDMAC 32-bit DMA/IOMMU translator), silently preventing HDMAC from ever starting while `AUD_OUT_Start` reports `ch0 = 2, rc = 0`!

### 3. Next Class R Verification (Read-Only, ~500 B total, NO Live Audio Run)
```bash
# 1) Veneer target of 0x1_1CA3_690C (OSAL VA->32-bit HDMAC bus address translator)
python3 s5ii_usb_check.py --peek48 0x11ca36900 32
# 2) Exact error string printed when 0x1_1CA3_690C fails in Dd_Hdmac_Ctrl_Common
python3 s5ii_usb_check.py --peek48 0x11eb8f0f0 96
# 3) Live HDMAC shadow_ctrl table (0x1_178A_CAE8) to see what DMASA/DMADA were last accepted
python3 s5ii_usb_check.py --peek48 0x1178acae8 256
# 4) AUIF TX start helper called at 0x1_1D3D_94CC
python3 s5ii_usb_check.py --dump48 0x11d3d0aa0 256 s5ii_aud_txstart_0aa0.bin
```

## Batch 24 Complete Proof (`0x1_0F93_F110`) & Fixed Build (`DOOM.TXT` `364,912 B`, 2026-11-27)

Decoded `s5ii_osal_dma_4640.bin` (`0x1_0F95_4640` → table `0x1_0FAB_D4B0[0x44] == 0x1_0F93_F110`) and **`s5ii_osal_hdmac_f100.bin`** (`0x1_0F93_F110`, SHA-256 `a5cc982d…fd16`). **100% mathematical proof of both failures:**

1. **HDMAC requires `0x4_0000_0000 <= src_addr <= 0x7_FFFF_FFFF` (`0x1_0F93_F110..F1A8`):**
   - If `addr <= 0x3FFF_FFFF` (MMIO peripheral, e.g. AUIF FIFO): pass-through (`*out = addr; return 0`).
   - Otherwise: computes `x1 = addr - 0x4_0000_0000` and requires `x1 <= 0x3_FFFF_FFFF` (`0x4_0000_0000..0x7_FFFF_FFFF`) and `dir != 2` and `ch_idx <= 31`.
   - Programs the channel's 64 MiB hardware window via `0x1_0F93_D760(dev, x1 & ~0x03FF_FFFF, dir, ch_idx)` and outputs 32-bit `DMASA = ((ch_idx + 16) << 26) | (addr & 0x03FF_FFFF)`.
   - **Why cached `0x1_C445_9B80` NEVER drained:** `0x1_C445_9B80 - 0x4_0000_0000` underflows → `0x1_0F93_F110` returns `1` → `Dd_Hdmac_Ctrl_Common` returns `0x0030_0001` (`"sdk:DD_HDMAC_Ctrl_Trns input param error"`) → `0x1_1D3D_2D50` skips `Dd_Hdmac_Start_Async` → `AUD_OUT_Start` silently ignores `w0`, advances ring index to `2`, sets `ch0 = 2`, and returns `0`!
2. **Why Batch 21 `--audio-uncached` (`0x4_C445_9BC0`) failed with `play_rc = 0xE7`:**
   - Not because of `0x4_`! `0x1_1D5D_9094` enforces **`(addr & 0x7F) == 0` (128-byte alignment)**; `g_audio_ring` was `aligned(64)` and happened to shift to `0x...9BC0` in the `364,880 B` build (`rc = 3` before `5CF0`).
3. **Cache flush bug also fixed:**
   - Pre-fill wrote to cached `g_audio_ring` (`0x1_`) then flushed `ring_va` (`0x4_`). Fixed to flush `(uintptr_t)g_audio_ring` (`0x1_`) to PoC before passing `ring_dma` (`0x4_`) to `AVIO_AUDIO_Play_Start`.

### Built & Audited Artifact (`s5ii_doom/build/DOOM.TXT` `364,912 B`)
- **SHA-256:** `b8fa3ed8467f156ad6bef0490cd21190b0ddbed64f6ac1e681368759e061214b`
- **Audit:** `0` undefs, `0` FP/NEON, `0` LSE; `host_test` PASS (`starts=52 active=6 mixed_frames=493920 peak_abs=25590`).
- **Key addresses:**
  - `g_audio_ring` (`0x1_C445_9C00`) → `ring_dma = 0x4_C445_9C00` (128 B aligned, single 64 MiB window `0x131`, passes `0x1_1CE1_8E0C`, `0x1_1D5D_9094`, and `0x1_0F93_F110`!)
  - `g_audio_diag` (48 B): **`0x1_C445_9B68`** (`--peek75 0x1c4459b68 48`)
  - `s5ii_doom_audio_cb`: `0x1_C440_3DE0`
- **Ready for 1-shot Class V test (when user takes T13 off hold, after copying `s5ii_doom/build/DOOM.TXT` → `\DOOM.TXT` on SD, cold Service Mode):**
  ```bash
  sudo python3 s5ii_doom/launch_doom.py --execute --sync --audio-tone --duration 10
  sudo python3 s5ii_usb_check.py --peek75 0x1c4459b68 48
  sudo python3 s5ii_doom/launch_doom.py --status --log-tail 512 --execute
  ```

## Batch 22 — HDMAC fix confirmed: DMA drains, callback fires (2026-11-27)

Build `364,912 B`, SHA `b8fa3ed8467f156ad6bef0490cd21190b0ddbed64f6ac1e681368759e061214b`
(`g_audio_ring` 128-byte aligned at `0x1_C4459C00`, `ring_dma=0x4_C4459C00`).
`param0=0x00E1001E` (30 s sync tone).

`g_audio_diag` at `0x1_C4459B68`:

```
started=0  running=0  stop_req=0  stopped=1
cb_entered=1647  cb_hits=1647  cb_bad=0
route_rc=0  play_rc=0
cb_last_buf=0x1_C4461C00  cb_last_bytes=0x4000  cb_last_idx=2
```

The HDMAC now drains: 1,647 callback entries/hits over 30 s (~55 Hz), no
rejected args. Telemetry: exit 0, 30.153 s, stage 7. **The DMA/mixer/route path
is proven working.**

The speaker is still quiet, so the remaining work is **output only**:
speaker amp enable/gain, codec volume scale, or speaker-vs-headphone routing.
T13 is no longer blocked on DMA.

## Batch 22b — Headphone test: DMA works, output stage still silent

With the HDMAC-fixed build `364,912 B` (`b8fa3ed8…214b`), 10 s sync tone
(no code change): headphones also silent, only the camera's mic passthrough is
audible. The diag already proved `cb_entered=1647`/`cb_hits=1647` over 30 s, so
the PCM/DMA/mixer path is working; the remaining blocker is the **external
codec/DAC/amp output stage** (mute, gain, or route), not DMA.

**Next cheap test:** run the same tone in **background mode** (not `--sync`) so
the Core 0 codec/amp OSAL task gets CPU time. If it plays, the sync-mode
scheduling starved the codec task; if still silent, Neon must decode
`0x1CE18D70` (start message), `0x1CE0F4B0` (hp/spk enable), and
`0x1CE0F700`/`F7C0` (rate/gain) to find the missing amp/route call.

## Batch 22c — Background-mode tone: Doom runs, still silent

Direct BG trigger `param0=0x00E5001E` (30 s, audio tone, no sync): trigger
returned, Doom ran, but the speaker and headphones were both silent. Combined
with Batch 22b, this rules out sync-mode codec starvation. DMA/callback is
proven (`cb_entered=1647`/`cb_hits=1647` in the 30 s sync run); the sole
remaining blocker is the external codec/DAC/amp output (mute/gain/route).
Report: `native_doom_audio_dma_success.txt`.

## Batch 25 Output-Stage Decode — `vol=10` Out-of-Range DAC Mute Fixed (`DOOM.TXT` `364,928 B`, 2026-11-27)

Decoded `s5ii_aud_mute_8140.bin`, `s5ii_aud_xbar_89b0.bin`, `s5ii_aud_flags_0a80.bin`, `s5ii_aud_gain_d160.bin`, `s5ii_aud_gain_d260.bin`, `s5ii_aud_fsm_1470.bin`, plus live peeks of `0x1_0F88_ACA0` (gain table), `0x1_0FA4_8988` (`0x1_1CE3_DFD0`), `0x1_15CB_8678` (`0x1_1CE1_A3B0`), `0x1_15CB_7EB0`, and `0x1_15CB_8580`:

- **Crossbar (`0x1_1CE1_89B0`):** byte-for-byte identical to live stock `s5ii_aud_routing_live.txt`.
- **Speaker gate (`0x1_1CE0_0A80` / `0x1_1CE3_DFD0`):** `*(u32*)(0x1_0FA4_8988 + 0x0C) == 0 != 3` → `spk_en = 1` when headphones are unplugged.
- **Mute flags (`0x1_1CE1_8140`):** all zeros (`0x1_15CB_8580..858C`), `0 = unmuted`.
- **Root cause of silent DAC (`0x1_1CDF_D170` + `0x1_0F88_ACA0`):**
  - Valid speaker/DAC volume enum is **`1..6`** (`6 = 0x0273` MAX, `5 = 0x026D`, `4 = 0x0267`, `3 = 0x0261`, `2 = 0x025B`, `1 = 0x0255`, `0 = 0x0300` MUTE).
  - Our `0x1_1CE1_8930(10)` call passed **`vol = 10 > 6`**, hitting the out-of-range fallback `0x1_1CDF_D29C` → **`0x0200`** (DAC gain byte `0x00` = muted!) sent to `0x1_1CE0_F7C0`.
- **Fix applied in `s5ii_doom/doomgeneric_s5ii.c`:** changed `vol_fn(10U)` → **`vol_fn(6U)`** (when `orig_vol == 0 || orig_vol > 6`, restored on stop).
- **Built & Audited Artifact (`s5ii_doom/build/DOOM.TXT` `364,928 B`):**
  - **SHA-256:** `2cbc724e07e35ea6e45b827030df8ca77faf384cfc581753b5a44416889630b6`
  - **Audit:** `0` undefs, `0` FP/NEON, `0` LSE; `host_test` PASS (`starts=52 active=6 mixed_frames=493920 peak_abs=25590`).
  - `g_audio_ring = 0x1_C445_9C00` (`ring_dma = 0x4_C445_9C00`), `g_audio_diag = 0x1_C445_9B68`, `s5ii_doom_audio_cb = 0x1_C440_3DF4`.

## Batch 23 — vol=6 (max gain) test: still silent (2026-11-27)

Build `364,928 B`, SHA `2cbc724e07e35ea6e45b827030df8ca77faf384cfc581753b5a44416889630b6`
(`vol_fn(6U)` when `orig_vol == 0 || > 6`). `param0=0x00E1000A`, 10 s sync
tone, speaker with headphones unplugged.

Result: **no audio on the speaker** (and previously none on headphones).
The gain-table fix is correct (`6` -> `0x0273` max gain; `10` -> `0x0200` mute),
but the DAC/amp still does not output. Combined with Batch 22c (BG mode also
silent), the remaining blocker is the **external codec/DAC/amp enable or route**
(`0x1CE18D70` start message, `F4B0` hp/spk enable, `F700` rate/bits, `F7C0`
gain), not the DMA, volume range, or sync scheduling.

Historical status at that point: parked. This is superseded by Batch 33 —
T13 is now complete (2ch clean SFX, 24 MHz build).

## Batch 24 — Codec/crossbar/mute/route dumps (Class R)

Captured `s5ii_aud_codec_de10.bin` (`0x1CE0DE10`), `s5ii_aud_codec_f960.bin`
(`0x1CE0F960`), `s5ii_aud_mute_91f0.bin` (`0x1D5D91F0`), plus live peeks of the
crossbar (`0x1DB62470`), cold mute mask (`0x1EC61790`), route struct
(`0x0FABCF68`), HP address (`0x1CE00F80`), and FSM state (`0x15CE9488`).

Key preliminary: the live route struct now reads `+04=1, +30=1` (not the
stock-playback `2/2`), so the post-run AUIF word-width may be 16-bit and the
DAC may be silent for that reason. The cold mute mask is not zero. The
`0x1CE00F80` peek is code, not HP status. Neon to decode.

**Caveat:** the Batch 24 route peek is post-stop/idle, so `+04=1/+30=1` is
likely the restored saved route, not the active playback route; don't treat it
as proof of a 16-bit playback format. The stock `2/2` capture was taken during
playback.

## Batch 25 — Output-stage gates captured

- Mute gate `0x0FAA_BDD0 = 0x0D0D0521` (bit 0 set) → digital mute 6440 path active.
- HP-detect byte `0x15CA_C63D = 0` (headphones unplugged).
- Codec-active `0x15CB_8180 +4 = 7`; saved play cfg `0x15CB_8590` all zero.
- Captured `s5ii_aud_mute_6440.bin`, `s5ii_aud_codec_str_0720.bin`,
  `s5ii_aud_codec_17c0.bin`.
Neon to decode the mute-target and codec string/GPIO area for the missing
`0x1CE1_0B80()` AIF1RX→OUT1L/R route.

## Batch 26 — CRUS wrapper/route and task-ID dumps

- `s5ii_aud_wrap_ce00.bin` (`0x1CDFCE00`, 864 B): wrapper table around the
  `CRUS_SetRoute` entry.
- `s5ii_aud_out_0d20.bin` (`0x1CE00D20`, 512 B): output/route updater.
- `s5ii_aud_codec_19c0.bin` (`0x1CE119C0`, 512 B): CRUS driver tail.
- Live task IDs `0x1E7D1670`: `{0x98, 0x0B, 0x0B, 0x11}`.
Neon to decode whether `CRUS_SetRoute` runs at boot and who posts codec msg 7
(GPIO 0x5000).

## Batch 27 — SoC AUIF output writers

Captured `s5ii_aud_auif_fcf0.bin` (`0x1D50FCF0`), `s5ii_aud_auif_bf20.bin`
(`0x1D3CBF20`), `s5ii_aud_auif_ec40.bin` (`0x1D50EC40`), and
`s5ii_aud_auif_f8d0.bin` (`0x1D50F8D0`). Neon to confirm whether the SoC AUIF
output stage is gated/unrouted and extract the MMIO registers.

## Batch 28 — Read-Only Cirrus CS47Lxx + GPIO PDR Probe (`--codec-probe`)

- Offline decode of Batches 24–27 confirmed the SoC AUIF path (crossbar, digital unmute `6440`, `DD_Audio` writers `FCF0`/`BF20`/`EC40`/`F8D0`, HP detect `0x15CAC63D=0`) is clean; the remaining suspect is the live Cirrus CS47Lxx mixer/route/clock/output register state (`CRUS_SetRoute` `0x1CE10B80` is never called by `CRUS_Initialize`, `DE10`, `F700`, or `F4B0`).
- Added strictly read-only `S5II_PARAM_CODEC_PROBE` (`param0` bit 25 = `0x02000000`, `launch_doom.py --codec-probe`) using the proven stock Cirrus CLI read API (`0x11D16A3B0` lock / `0x11D16A600` read / `0x11D16A420` unlock) + live audio/codec RAM + proven read-only Milbeaut GPIO PDR MMIO (`0x0D151000`, `0x0DFFB000`). Zero codec/GPIO writes, zero audio start, skips WAD/GR1/Doom, returns `0` immediately from `op 0x66`.
- Built & audited `s5ii_doom/build/DOOM.TXT`: `366,160 B`, SHA-256 `4d6bd4e4d1d735ee1e6556abe07a250aae6462342b805b456225aca672b29c40` (`0` undefs, `0` FP/NEON, `0` LSE, `host_test` PASS).
- **Live Probe Result (s5ii_aud_codec_probe_log.txt, `ok=39 err=0`, <50 ms):**
  - Identified codec as **Cirrus CS47L35** (`0x0000=0x6360`, rev `0x0001`).
  - Proved clocks/FLL1 (`0100..0171`), AIF1 (`0500..051A`, 48 kHz 24-bit/32-slot I2S), and **all** `CRUS_SetRoute` digital mixers (`AIF1RX1/2 → EQ1/2 → OUT1L/R` and `EQ1+EQ2 → EQ3 → DRC1L → OUT4L`) are **already configured and active at boot**.
  - Only cold output enables/volumes are off (`0400=0000`, `0411/0415/0429=0180`).
  - Next Class R dumps: `0x1_1D21_2BD0` (256 B, GPIO `0x5000`/`0x5015` mapping vs captured `GPIO_M/P`) and `0x1_1CE5_C500` (128 B, check whether `0x1_1CE0_0AA0(1)` gates `sp_en=0` in Service Mode).

## Batch 28 — Read-only codec probe result

Build `366,160 B` (SHA `4d6bd4e4…29c40`), `param0=0x02000000`, zero writes and
no audio start. Probe log `s5ii_aud_codec_probe_log.txt` (918 B).

Snapshot: `init=2`, `vol=0`, `hp=0`, `hvol=0x0180`; CRUS route registers
`0680=8050 0688=8051 06b0=8058 0890=8050 08c0=8052 0e01=71f2` are programmed;
clocks/AIF1 `0507/0508=1820`, `0519/051a=0003`; **`0400=0000`**, `0409=0022`,
`0429=0180`. Neon to decode `0x0400` as the output enable and the GPIO PDR
mapping for `0x5000`.

## Batch 29 — Expanded probe: GPIO 0x5000/amp is OFF cold

Build `366,592 B` (SHA `e1c18dd0…7535`), read-only probe: `0x1700=0x0001`
(bit 15 low) → GPIO `0x5000` amp enable is **off**; `0x0400=0x0000`,
`0x0409=0x0022`, `0x0429=0x0180`; route/mixers programmed. Next: 3 s live
diagnostic to see whether `AVIO_AUDIO_Play_Start` sets `0x0400`, `0x0429`, and
`0x1700` while streaming.

## Batch 30 — Live post-start: requested sp=1, hardware still off

3 s sync tone (`param0=0x00E10003`, build `366,592 B`): `ch0=2`, `vol=6`,
`gain=0x0273`, `sp=1`, but live CRUS reads `0400=0000`, `0409=0022`,
`0411=0180`, `0415=0180`, `0429=0073`, `1700=0001`; `cur_sp=0`, `cur_hp=0`,
`ctx_g=0273`, mute slots 0. So the codec driver requested speaker on but the
hardware output enable (`0400`) and amp GPIO (`1700` bit 15) never flipped.
Log: `s5ii_aud_diag3_log.txt`.

## Batch 31 — F4B0 message stuck pending; codec task never dequeues

3 s sync diag (`366,864 B`, `param0=0x00E10003`): `F4B0_MBOX sp=1 pend=1` at
both START (50 ms) and PRE_STOP (3 s); `fs_pend=0`; `cur=0/0`; CRUS
`0400=0000 0429=0073 1700=0001`. The codec task is not consuming the F4B0
message, so the output/amp never enables. DMA remains proven (223 callbacks in
the 3 s run). Log: `s5ii_aud_mbox_log.txt`.

### Batch 31 Root Cause & Fix (2026-11-27 — Proven)

- **Why `F4B0_MBOX pend=1` stayed stuck for 3 full seconds:**
  1. `S5II_AUD_OSAL_DLY_VA` was pointed at **`0x1_1CA3_781C` (`0x1_0F94_3420`)**, which is **NOT** a yielding millisecond `osal_dly_tsk(ms)` (in `s5ii_aud_mbox_log.txt`, calling it 206 times with `5` still ran **248 frames in 3,159 ms = 78.5 FPS**, adding ~0 ms instead of 1,030 ms!).
  2. During `AVIO_AUDIO_Play_Init`, `0x1_1DA5_5830` blocked on `AUD_OUT`'s OSAL semaphore → yielded Core 0 → codec task `TSK 0x98` ran `F7C0` (`0429=0073`) and `F700` (`fs_pend=0`).
  3. During `AVIO_AUDIO_Play_Start`, `F4B0(0, 1)` (`msg=1`) is posted **after** `5CF0` returns. Because `0x1_1CA3_781C` never yielded, high-priority `op 0x66` starved `TSK 0x98` on Core 0 for all 3,159 ms! On stop, `Play_Stop` overwrote `sp=0` while `pend=1`, then `63A0(0)` yielded on `AUD_OUT` and `TSK 0x98` finally woke up to see `sp=0`.
  4. Earlier BG-mode run (Batch 22c) was on build `b8fa3ed8` **before** the `vol=6` fix (`vol=10` → `0x0200` muted); `vol=6` was never run with a real yielding sleep or in BG mode.
- **Fix:** Switched `S5II_AUD_OSAL_DLY_VA` in `s5ii_runtime.h` to proven yielding **`S5II_OSAL_DLY_TSK_VA` (`0x1_1CA3_7064` → `0x1_0F93_CE10`, used by `KEY` task and `AUD_OUT` `0x1_1D3D_6824`)** and bumped post-start sleep to `100 ms`.
- **Fixed & audited build (`s5ii_doom/build/DOOM.TXT`):** `366,864 B`, SHA-256 `9ef8fd7e57c6f7db40bdd6b5ab5a1b2f8d2e76b7eeb4695c97b94da5df5f62d7` (`0` undefs, `0` FP/NEON, `0` LSE, `host_test` PASS). Ready for 1-shot 3 s `--audio-tone --sync --duration 3` verification (or BG mode `--audio-tone --duration 10`).

## Batch 32 — T13 AUDIO SUCCESS (2026-11-27)

Build `366,864 B`, SHA `9ef8fd7e…62d7`, 3 s sync tone:
**tone audible from the camera.** Live START:

```
F4B0_MBOX sp=1 pend=0 fs_pend=0
CFG sp=1 gain=0x0273 cur=1/0 act=1/0 ctx_g=0273
CRUS 0400=0080 0409=0022 0411=0100 0415=0100 0429=0073 1700=0001
```

Root causes fixed: HDMAC physical `0x4_` + 128-byte alignment; vol=6 max gain;
real yielding `osal_dly_tsk` `0x1CA37064` (not `0x1CA3781C`) with 100 ms after
start, so the codec task dequeues `F4B0` (`pend=0`). `0x1700=1` does not block
the audible path. Report: `native_doom_audio_success.txt`.

## Batch 33 — FINAL: 2ch path gives clean SFX; T13 closed (2026-11-27)

Build `367,088 B`, SHA `661d8cd6…b46c`, `param0=0x0061003C` (60 s sync,
audio, no tone). **Clean Doom SFX, clean DISP+Q exit.**

```
AVIO_AUDIO_Play start 48k/24b/2ch tone=0 vol=6(was 0) ch0=2 rc=0x0
LIVE(START) CRUS 0400=0080 0409=0022 0411=0100 0415=0100 0429=0073 1700=0001
LIVE(START) CFG fsm=2 hdmi=0 hp=0 sp=1 gain=0x0273 cur=1/0 act=1/0
LIVE(START) F4B0_MBOX hp=0 sp=1 pend=0 fs_pend=0
audio exit stop=1 cb=1341 entered=1341 bad=0 route_rc=0 play_rc=0 last=0xc445a480/8192 idx=0
exit frames=1639 tics=1597 ms=24293 code=0
```

Final fixes on top of Batch 32:
- SFX packing moved from `<<8` ([23:0], ~48 dB down) to `<<16` ([31:8]);
  the 667 Hz lane-test half confirmed the audible lane.
- 4ch dual-unit (`mode=0x10`, 16,384 B blocks) gave a clean PCM ring but a
  periodic tick/grain, even on a 667 Hz sine. Plain 2ch stereo on AUIF unit 0
  (`mode=0`, 8,192 B blocks, 32 KiB ring) is smooth and clean. The codec
  speaker mixers use AIF1RX1/2, so 4ch is not required.
- Volatile; audio stays opt-in.

Log: `s5ii_aud_final_2ch_log.txt` (2,884 B, SHA `b7d5d4a2…0792`).
T13 closed; only T2 dials, T3 REC, and optional T8 timing remain.

# 3K CinemaScope 100/120p: smearing on fast motion

Status 2026-12-20: `3k_scope_hfr_3p` updated to apply the full stock 3-pipe GOP-48 Gaia RC profile (`0x11DCE59D4`), including newly found `+0x660` and `+0x708`. Pending camera verification. Both the earlier `3k_scope_hfr` (2 encoder pipes) and partial `3k_scope_hfr_3p` (3 pipes, relaxed ceilings/clamps only) smeared on quick pans.

## What the smear looks like

Frames extracted from smeared takes show:

- a dark ghost of a moving object left at its old position on a flat wall;
- flat areas made of blocks copied from earlier frames;
- fine detail (text on a screen) turned into coarse blocks with no residual.

The picture recovers at the next keyframe. Slow scenes look clean. A player that can't decode 3K 120p in real time smears too, so check clips with hardware decoding first.

This is what an HEVC encoder produces when it chooses skip or copy blocks with almost no correction for moving content. That happens when no good motion vector is found and the frame has too few bits for intra blocks. Both conditions can apply here.

## Rate-control tables in FW 3.7

The Gaia HEVC rate-control tables are 0xE98 bytes apart. A scan of the RAM dump for tables with a plausible pipe count at +0x728, pipe size at +0x72C/+0x730 and bit ceilings at +0x4CC/+0x4D0 finds 309 of them. They fall into two families.

| Field | 1080p and HFR family (incl. FHD 100/119.88/120p) | 4K family (every 3-pipe table, e.g. 4K 59.94p at 0x11DCD3D40) | `3k_scope_hfr_3p` today |
|---|---|---|---|
| +0x028, +0x02C, +0x030, +0x034 | 20, 20, 30, 30 | 40, 40, 60, 60 | 20, 20, 30, 30 |
| +0x084, +0x08C | -6, 16 | -15, 20 | -6, 16 |
| +0x0F4, +0x0F8, +0x100, +0x104, +0x108, +0x110 | 105, 81, 144, 73, 53, 80 | 121, 73, 80, 89, 45, 48 | 1080p values |
| +0x208 | 14 | 6 | 14 |
| +0x27C | 0x00020004 | 0x00010004 | 0x00020004 |
| +0x378..+0x39C (HFR scene clamp) | on (1, 15, 75, 60, ...) | off | off |
| +0x4CC / +0x4D0 | 5M / 12M at 119.88p | 18M–23M / 24M–50M | 50M / 70M |
| +0x574..+0x590 | 2 ×4, -1 ×4 | 6 ×4, -3 ×4 | 4K values |
| +0x5B4..+0x5C0 | -8, -12, -4, -4 | -9, -9, -9, -9 | 1080p values |
| +0x5C4..+0x5D0 | 14 ×4 | 23 ×4 | 4K values |
| +0x660 | `0x00990067` (min floor `0x67` = 40.2% per slice) | `0x00670000` (min 0%, max 40.2%) | 3-pipe GOP-48 value |
| +0x708 | `0x00050000` | `0x00050001` | 3-pipe value |

In `0x11f4dcbd8..0x11f4dcc7c`, the low `u16` of `+0x660` sets a per-slice minimum complexity floor (`(sum * floor) >> 8`). Leaving `0x67` (40.2%) across 3 slices forced a 120.6% floor instead of 0% used by stock 3-pipe GOP-48 (`0x11DCE59D4`). `3k_scope_hfr_3p` now applies the full `0x11DCE59D4` profile (`+0x028..+0x034`, `+0x084/+0x08C`, `+0x0F4..+0x110`, `+0x208`, `+0x27C`, `+0x5B4..+0x5C0`, `+0x660`, `+0x708`) in addition to the relaxed ceilings, disabled scene-clamp, and QP recovery steps.

### +0x470 is the keyframe interval

+0x470 holds a 16.16 fixed-point value. Every All-Intra table has 1.0. LongGOP tables have 12, 15, 24, 30, 48 or 60. A stock 6K Open Gate 23.98p clip (PS529175) has a keyframe every 12 frames, and the 6K tables hold 12.0. The 119.88p table holds 48.0 (0.4 s), and the 100p and 120.00p tables hold 60.0. A smear therefore lasts up to 0.4 s at 119.88p.

## Likely causes, most likely first

1. **Motion search range sized for 1080p.** +0x028..+0x034 are 20/20/30/30 in every 1080p table and exactly twice that in every 4K table. That pattern fits a search window. A pan that crosses the frame in one second moves 16 px per frame at 1920 wide and 120p, but 24 px per frame at 2880 wide. If the window is about ±20 px, the 1080p mode stays inside it and 3K doesn't. Then fast motion finds no vector and falls back to skip. This explains "fast motion smears, slow scenes are clean" better than the bitrate does: raising the ceilings and the bitrate didn't fix it.
2. **Bits per frame on motion.** At about 150 Mbps the 3K mode has roughly 0.38 bits per pixel per frame. That is about the same as stock 6K 23.98p, but without a usable vector even intra blocks need more than that. The 1080p bit-allocation weights (+0x0F4..+0x110) and QP offsets (+0x5B4..+0x5C0, +0x084) still apply.
3. **Reference structure.** +0x27C is 0x20004 in the 1080p family and 0x10004 in the 4K family. If the high half is the number of reference frames, 3K 120p searches 2 references at 80% of the 4K 59.94p pixel rate. That is about 1.6 times the reference reads of the stock 3-pipe mode, enough to run out of time per frame.
4. **Time per frame on 2 pipes.** The original 2-pipe mode gives each pipe 199 Mpx/s, against 125 for stock FHD 120p and 166 for 4K 59.94p. The 3-pipe mode brings this down to 133 Mpx/s, but it still smears. So this alone isn't the cause.

The meanings of +0x028, +0x0F4, +0x208 and +0x27C are inferred from how they change across tables. The code that reads them hasn't been found yet. The debug printers found so far that read +0x4CC/+0x4D0 belong to other structures (audio, image stabiliser).

## Next tests

Each group is an on/off patch under Experimental in Camera Patches and in Studio. They can be combined, and they work together with either 3K CinemaScope mode:

| Patch | What it writes in the four FHD 100/120p tables |
|---|---|
| `rec_hfr_search`, *3K 120p Test: Search* | +0x028..+0x034 = 40/40/60/60 |
| `rec_hfr_refs`, *3K 120p Test: Refs* | +0x208 = 6, +0x27C = 0x00010004 |
| `rec_hfr_weights`, *3K 120p Test: Bits* | +0x084 = -15, +0x08C = 20, +0x0F4..+0x110 = 121/73/80/89/45/48, +0x5B4..+0x5C0 = -9 |
| `rec_hfr_gop`, *3K 120p Test: GOP* | +0x470 = 0x00180000: keyframe every 24 frames (0.2 s) |

Stock Full HD 100/120p uses the same tables, so it changes too while a test is on.

Use the same scene and the same quick pan for every take, at 119.88p, and keep the files.

1. Control: stock FHD 120p with every test off. If it smears too, the 1080p HFR profile itself is the limit.
2. `3k_scope_hfr_3p` plus *Search*.
3. Test 2 plus *Refs*.
4. Test 3 plus *Bits*.
5. Any of the above plus *GOP*. This doesn't remove the smear, but it shortens it. It costs bits.

Switch tests from a clean start, because the encoder layout is only read when the mode is set up. For each take, record the frame sizes and types:

```bash
ffprobe -v error -select_streams v:0 -show_entries frame=key_frame,pict_type,pkt_size -of csv=p=0 TAKE.MOV > TAKE_frames.csv
```

If P-frame sizes drop during the pan, the encoder is starved for bits (causes 2 and 3). If they stay normal while the picture smears, the motion search is failing (cause 1).

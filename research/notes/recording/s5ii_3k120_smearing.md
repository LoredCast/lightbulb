# 3K 100/120p smearing: the motion search window sits 32 lines too low

Status 2026-12-21: fixed and confirmed on the camera. Five clips at 119.88p (PS529415, 416, 419, 420, 421: 2880x1056,
2880x1920 and 2880x1152) search -25.8 to 24.8 lines around zero, and the checked frames have no ghosts.

## What the clips show

Moving and still areas leave ghosts that stay until the next keyframe (up to 0.5 s). It happens in every wide
95.90-120p mode, on 2 or 3 encoder pipes, in every part of the picture.

It isn't a lack of bits: the blocks use QP 13 to 20. Decoding the motion vectors shows the range the encoder may search:

| Clip | Horizontal, px | Vertical, px | Result |
|---|---|---|---|
| Stock Full HD 119.88p | -41.8 to 41.8 | -29.8 to 28.8 | clean |
| 2K Open Gate 1920x1280 119.88p | -41.8 to 41.8 | -29.8 to 28.8 | clean |
| 3K modes on 2 pipes, 2400x1600 and 2880x1152 | -41.8 to 40.8 | **2.2 to 60.8** | smears |
| 3K modes on 3 pipes (PS529399 to PS529409) | -49.8 to 49.8 | **6.25 to 56.75** | smears |
| 2880x1152 through the unused 4K 120p quality (PS528961) | -49.8 to 48.8 | -25.8 to 24.8 | no shift |

In the bad clips the window is the right size but 32 lines too low. A vector of zero, or any upward one, can't be used.
The vectors pile up at the edge nearest zero, 16 to 87% of the picture is coded without motion vectors, and flat areas get
copies from the wrong place.

## Cause

Two parts of the encoder setup have to match, and they are chosen in different ways:

1. **By encoder profile:** `0x11CB76220` copies a 252-byte block. The byte table at `0x11DB80280` (index: profile - 0x1001)
   picks it. The three words at +0xD0 are the search mode: 5/6/6 or 7/8/8. In all 479 stock profiles, pictures up to
   2048 wide use 5/6/6 and wider ones 7/8/8, without exception.
2. **By picture width:** the driver (`0x11F4D71A8`, `0x11F4DEE18`) writes line offsets 125/77 up to 2048 wide and 77/45
   above. 77 - 45 = 32 lines.

The 3K modes use the Full HD 95.90-120p profiles with a 2880 wide picture, so they got search mode 5/6/6 with the offsets
of 7/8/8. The 1920 wide modes stay on one side, and the 48p/60p modes use 4K profiles, so neither smears.

What the two register fields mean in the encoder hardware is inferred from this match, not documented.

The window size comes from the rate-control table: (+0x0F8 - 25) / 2 lines, which is 28 for the Full HD value (81) and 24
for the wide one (73). That is why the 3-pipe modes had a smaller window but the same shift.

## Fix

For pictures wider than 2048, the modes now

- point the seven Full HD 95.90-120p profiles (`0x105A`, `0x105B`, `0x10C3`, `0x10C4`, `0x10FE`, `0x10FF`, `0x1100`) at the
  search block of 4K 100/120p (table value `0x23` -> `0x14`);
- use the window sizes that go with it (+0x0F4..+0x110 = 121/73/80/89/45/48), now on 2 pipes too.

Running the firmware's own lookup code on the patched tables returns the 4K block for all wide modes, and the Full HD
block for 1920 wide modes and neighbouring profiles. `test_wide_hfr_motion_search_and_buffers` keeps it that way.

## Encoder buffers

An encoder setup is three pointers: {buffers, header, descriptor}. The 3-pipe modes tried to use the bigger buffers of 4K
59.94p, but wrote the pointer to header + 16, which is the buffer pointer of the *next* setup. The buffers of 95.90p and
100p grew to 111 MB while the memory layout of their profile (`0x11CB7DA70`) stayed at 57 MB. The modes now leave the
buffers stock at every rate. This was a real mistake, but not the cause of the 95.90p shutoffs: they still happen
([details](s5ii_fhd_96p_sensor_timing.md#open-the-camera-shuts-off-at-9590p)).

## Earlier ideas that were wrong

- **Bit ceilings and rate control.** The low ceilings (5M/12M, 5M/10M) belong to the 95.90p and 120.00p tables, not to
  119.88p. Raising them changed nothing about the smear.
- **Search range fields +0x028..+0x034.** Setting them to the 4K values didn't move the window.
- **Time per frame on 2 pipes.** The shift is the same on 3 pipes.

The *3K 120p Test* patches (`rec_hfr_search`, `_refs`, `_weights`, `_gop`) come from those ideas and aren't needed any more.

## Reference: rate-control tables

| Table | Rate | Keyframe interval (+0x470, 16.16) |
|---|---|---|
| `0x11DCA6ADC` | 95.90 / 96p | 48 |
| `0x11DCA8F58` | 120.00p | 60 |
| `0x11DCA9DF0` | 119.88p | 60 |
| `0x11DCA7974` | 100p | 48 |

`+0x660` holds a minimum share of bits per slice in its low half (`0x11F4DCBD8`): `0x67` (40%) on the 2-pipe tables, 0 on the
3-pipe ones. With 3 slices, 40% each would add up to 120%, so the 3-pipe modes use 0.

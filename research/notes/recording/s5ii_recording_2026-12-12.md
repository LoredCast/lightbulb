# S5 II recording tests and firmware evidence

MC8223 FW 3.7. The evidence below separates camera files from host tests.
The latest build includes experimental RTOS SSD writes and a session LUT.

## What reached the Bayer recorder

The card's RAWPROBE.TXT points to sensor descriptor 0x11EAD9570. This is row 1
at 0x11EAD94B0 with stride 0xC0. Offsets +0x24 and +0x26 say 1×1 and
+0x3E and +0x40 say 6064×4040. The active B2B0 pair had two 2984×996
windows. RAWTEST.TXT records the parallel SRO0 capture at 2984×1992 with
6656 bytes per row. The sensor descriptor alone cannot distinguish scaling,
skipping or combining samples in the pipeline. That probe and the later clips
were recorded at different times. Each new clip report pairs the descriptor
with ISP_CROP, B2B_WINDOW and the final GEOM.

The full tap file matches its CRC32 of BBAA4657. Excluding row padding,
5,944,128 samples range from 191 to 55,739. All 16 low nibbles occur.
On the host, S5R2_LL12 compressed this sample into 1,986,704 bytes and every
decoded sample matched the original masked with 0xFFF0. That is 47.68 MB/s
at 24 fps before overhead if each frame compresses like this one. The card's
SDBENCH.TXT reports 33.4 MB/s sustained for 64 MiB with a 137 ms maximum
chunk time.

| Clip | Frame size | LL12 | HQ | Dropped | Average encode | Max append |
|---|---|---:|---:|---:|---:|---:|
| RAW142 | 2984×1992 | 20 | 138 | 49 | 32.74 ms | 196.31 ms |
| RAW143 | 2984×1248 | 47 | 188 | 2 | 21.43 ms | 51.55 ms |

The codec counts are from CRC-checked S5FR headers. Bits 8–11 give the
codec plus one, with zero inheriting the file codec. RAW143 has 82 and
84 ms gaps before frames 81 and 116. Studio now shows the LL12 count for
AUTO clips. Use fixed 12-bit lossless for comparisons and check DROPPED.

## 6K and 4K

The codec now accepts up to 6144 pixels per row. Studio's test encodes
and decodes a synthetic 5952×3968 Bayer frame exactly at 12 bits. This
tests the bitstream, with no camera performance implication.

A 5952×3968 frame at 24 fps needs 850.23 MB/s packed at 12 bits before
compression. The current 71 MiB pool cannot hold two 16-bit frames
(90.09 MiB). Two packed frames use 67.57 MiB before scratch and staging.
The codec alone reserves up to 40,633,624 bytes for that raster. The
3K capture timings also leave little room for four times the pixels.

The returned `RAW1X1.BIN` matches CRC32 ED9D72DA and the expected 35,553,280
bytes at stride 8960. Unpacking the pixels reveals 1208 entirely zero rows
at zero-based rows 2032–3239. A repeated value extends from about column
3100 to 5052 in the first part of the frame. The pattern is consistent
with reading past the active window. The 4.73 MB compressed size includes
that blanking and cannot predict SSD bandwidth for a full image.

**SEN PAIRS** produced valid sequential 2976×1984 HW12P images on SEN
0/1 and 2/3 (CRC32 499876C5 and C5B1534B). Both had zero blank rows.
The two images show different scene regions consistent with left and
right views. Pairs 4/5 and 6/7 timed out without data. The camera reported
sensor mode 1, 6064×4040, 1×1, ISP 5952×3968, B2B 2984×1992.

**SEN DUAL 6K** arms the four responsive channels together. It tests a
3072-pixel window per side at horizontal start 56 and vertical pair start
26. The returned sample below confirms the overlap for this mode.
For recording, exact 12-bit overlap across every row is required. CPU
assembly preserves even Bayer phase. The DMA pair buffers and CPU output
occupy 36,569,088 and 35,553,280 bytes within the 71 MiB frame pool.
The encoder and SSD writer run after restoring the four channels.
The virtual GPT/USB 2 test reconstructs a synthetic 96-column overlap
and decodes both LL12 frames pixel for pixel. The [camera test](../../../s5ii_os/docs/raw/USB_SSD_RAW_PIPE.md#camera-test)
checks storage independently of capture.

The returned SENDUAL.BIN (CRC32 234B47DA) contains two 3072×3968
HW12P regions. Both completed in the same polling interval. The last
84 columns of 0/1 match the first 84 of 2/3 exactly across every row.
The offset is 2988 pixels. Removing 54 samples from each outer edge
preserves Bayer parity and gives 5952×3968. This single exposure does
not measure sustained capture rate or establish the color calibration.

With the LEFT predictor the frame compressed to 10,139,644 payload bytes.
At 24 fps a sequence of similar frames would require about 243 MB/s.
Studio decoded all 23,617,536 samples exactly. The standalone host export
uses the recorder's RGGB and black-level defaults and 24000/1001 timing
for a single frame. The camera recorded the source on SD.

After locating a full-width point before the observed reduction, check
one frame for row spacing, Bayer phase, clipping, and repeated or skipped
lines with a resolution chart. Continuous capture needs strip or tile
buffering and measured encoder throughput. For 4K delivery, demosaic the
full raster and low-pass before resizing. A 5952×3348 center crop gives
16:9. Preserve the 3:2 area for open gate. Upscaling today's 2984-wide tap
cannot recover discarded detail.

## Menu evidence

- The stock MOV lists at 0x10FA00338, 0x10FA00808 and 0x10FA000C8 contain
  16-byte rows keyed by quality ID. The working table at 0x10F9FF098
  contains both plain IDs and IDs with bit 15 set.
- The loop at 0x11CB4A264 constructs that bit from the camera state.
  0x11CB4A2BC selects the masked or original key. The subsequent two calls
  to 0x11D030450 return zero in this build. 0x11D001B20 tests eligibility.
  0x11CCD0540 finds the matching row and changes byte +2 to 2 or 4.
  This site controls row state. The existing FULL patch is global and
  supplies no per-mode resolution artwork.
- 0x11D061880 masks the key and walks the 40-byte quality records at
  0x10FA4ECE0. Raster, rate, codec and bitrate also affect recording.
  Changing a raster enum to alter an icon can change recording.
- Several entries share UTF-16 descriptions, including codec twins. The
  generator checks output size, aspect and fractional fps against the
  actual entry. Lightbulb's Patches menu draws its own raster badge and
  rate. For groups, a slash separates widths and a range summarizes rates.
  Native bitmap IDs remain unresolved. To isolate them, compare stock
  entries differing only in raster, then only in codec, at the display
  resource lookup downstream of row selection.

## LogC3

`PS529187.MOV` carries the ARRI LogC3 label. The corresponding session
reported zero ISP injections. The tag alone cannot verify a conversion.
Retain the original file and check it against V-Log before grading.

The experimental session patch uses **Sample LUT3** (ID 4) and checks
the stock UI row, selector mapping, and two built-in LUT references.
The HUD badge requires the layer cache at 0x116E35A70 to contain the
session cube pointer, the expected source and slot, a processed output,
and full strength on a single enabled layer. The movie metadata follows
the stock path. Cache state still needs comparison to the recorded image.

The next run logged two cache matches with one clear in between.
`PS529188.MOV` is a 5952×3968, 5.005-second HEVC clip. It retains
V-Log capture gamma and contains the Sample LUT3 name. This is consistent
with the selected slot. Neither the file tags nor a cache match quantify
the recorded tone curve. Use a matched-exposure gray and color chart
comparison against plain V-Log.

### Firmware checks on 2026-12-13

The movie writer has an ARRI label. The camera capture path inspected here
has no case that selects it. These are separate numbering systems.

| Stage | Flat | V-Log | ARRI LogC3 |
|---|---:|---:|---:|
| Capture selector at +0x1C | 16 | 17 | No case found |
| STC gamma | 23 | 24 | 32 |
| MP4 gamma | 24 | 25 | 32 |
| Movie string formatter | 0x11F780E1C | 0x11F780E04 | 0x11F780FFC |

- 0x11F8B5C70 dispatches values 0–21 using the signed byte table at
  0x11F9F5504. Larger values take the default path to gamma 2. The function
  stores gamma at +4 in one of two 64-byte records at 0x1221A2C58.
  0x11F8B51B0 copies that record for the encoder.
- 0x11F63F54C through 0x11F63F55C feed the switch at 0x11F63F834.
  It writes STC gamma at +0x12C. The table at 0x11F974F20 names these
  values. 0x11F636D58 calls `StcMp4Lib::convGammaMode` at 0x11F6366C0
  and stores the result at +0x1A4. 0x11F780664 dispatches the MP4 value.
  The ARRI case copies the name from 0x11F9EF3E8. Changing this metadata
  would leave the recorded tone curve and gamut unchanged.
- The LUT importer has its own list of 30 base tags at 0x11D227138 through
  0x11D227220. The last comparison at 0x11D22710C selects 10 for VLOG
  and 46 on mismatch. The list includes no LogC3 base. The ARRI 709 strings
  elsewhere do not establish an ISP transform. The S5 II is absent from
  [Panasonic's activation list](https://shop.panasonic.com/products/lumix-upgrade-software-key-dmw-sfu3a).

Reproduce the table from the Lightbulb directory with
`python3 s5ii_os/tools/verify_recording_paths.py ../dumps/disasm_full_2026-12-06/rtdump.elf`.
Pass `--image /path/to/Image` for the separate USB trace checks.

### What the native Photo Style menu can select

The MC8223 menu contains `vlog`, `rt_lut` and ten `custom1` through
`custom10` commands. Each custom command has both a normal icon and a LUT
icon. The RTOS table at 0x11E749B18 maps 10 to VLOG. It ends at 46 and
has no entry for 47. At 0x11CFA13BC the adjustment writer accepts style
IDs through 45. A new menu label would still need a working ISP path.

The library starts at UI +0x114BC, where UI is 0x11608CBE0. The dump
contains 41 records with stride 0x308. Row 0 has Vlog_709 with base 10.
Row 1 has ARRI 709 with base 47. This is a display LUT. At 0x11CFA4834
base 47 branches to 0x11CFA4850 and returns 46, the unspecified base.
The resolver at 0x11CFA470C instead takes the current base via 0x11CFA1E80.
Neither routine selects an ARRI recording curve from that library entry.

**My Photo Style** uses IDs 0x24–0x2D. The reader at 0x11D05A800
takes the current ID from UI +0xE0C, calls 0x11CFA1940 to get the slot
and reads a 46-byte name at UI +0x51D0 + 46 × slot. The name writer at
0x11CFA2760 also updates the settings shadow. Lightbulb leaves registration,
renaming and saving to the camera. The check in Settings uses the following
offsets relative to the 0x10F810000 shadow.

| Saved field | Primary | Alternate | Reader |
|---|---|---|---|
| Base Photo Style | 0xF610 | 0xF9EF | 0x11CFA1E80 |
| LUT enabled | 0x1011D | 0x10175 | 0x11CFA2D70 |
| LUT index | 0x10133 | 0x1018B | 0x11CFA3330 |

The alternate bank is used when bit zero at 0x115D9B156 is set and UI
+0x5D11 equals 1. Add the zero-based slot number to the offset. Layer two
adds another 11 to the enable and index offsets. The checker requires
exactly one enabled layer, base 10 and a LUT named VLOGC3 or VLOGC3.cube.
A full match requires 100% strength and the VLOG base tag. The checker
cannot authenticate the imported cube contents. Recheck with the current bank after changing camera modes.

Use `--settings /path/to/LBSETT.BIN` with the verifier to list saved V-Log
slots that use LUTs. The December 3 snapshot has slots 4, 9 and 10 in the
primary bank. Treat it as historical. Library indices and user settings
can change independently between captures.

### Using the conversion

See [My Photo Style setup](../../../studio/README.md#v-log-to-logc3).
In Studio choose **SD card → Save LUT to card**. The resulting file matches
the standalone generator byte for byte. The RAW player's **LogC3** view
is a separate preview using the camera matrix, AWG3 and the same curve.
It does not change CinemaDNG exports.

To generate it outside Studio, run `make -C s5ii_os logc3-lut`. Import
`build/VLOGC3.cube` through LUT Library, select Real Time LUT and use the
V-Log base at full strength. Test with a gray card and color chart.
The 33³ table applies inverse V-Log, V-Gamut to XYZ, XYZ to AWG3, then the
LogC3 exposure curve at EI 800. Encoded values outside 0–1 are clipped,
and interpolation can affect saturated colors. Black maps to 0.09281
and 18% gray to about 0.39101. A baked recording needs its input assigned
manually in post. Keep the original V-Log if a reversible workflow matters.
Simulated trilinear interpolation on the saved cube over neutral 10-bit
inputs 128–949 differs from the direct formula by at most 0.251 code
values per channel. This excludes camera quantization and range conversion.
The LUT is untested on the camera. It has no effect on a direct Bayer file.

The [camera manual](https://eww.pavc.panasonic.co.jp/dscoi/DC-S5M2/pdf/DC-S5M2_DVQP2839_full_eng.pdf)
documents the VLOG base tag. The [Panasonic reference](https://pro-av.panasonic.net/en/products/cinema_cameras/previous_models/pdf/VARICAM_V-Log_V-Gamut.pdf)
and [ARRI reference](https://www.arri.com/resource/blob/31918/66f56e6abb6e5b6553929edf9aa7483e/2017-03-alexa-logc-curve-in-vfx-data.pdf)
give the transfer functions and matrices.

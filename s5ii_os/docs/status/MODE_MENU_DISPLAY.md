# How patched modes look in the camera's Rec Quality menu

December 18. FW 3.7 RAM and GUI dumps, disassembly and camera tests. The original shared badge test changed unrelated rows. The new selector still needs hardware verification.

## What a mode changes and what it keeps

A mode borrows a stock quality entry (its donor QID) and changes what that entry records. The menu row still comes almost entirely from the donor's record in the master quality table (`0x1_0FA4_ECE0`, 40 bytes per QID):

- raster (`+0x08`), which picks the size icon (4K, C4K, FHD …);
- frame rate (`+0x0C`), bitrate (`+0x14`), codec, chroma and bit depth;
- whether the entry has an APS-C variant (see below).

Each mode rewrites only the 24-character detail line (for example `3840x2160(16:9),48.00p` becomes `2880x1920(3:2),48.00p`). 3K Open Gate 48p borrows `0x00B8` (stock 4K 3840x2160, 48p, 200 Mbps, 10-bit 4:2:0 HEVC), so its row keeps the 4K icon and the donor's crop marking.

## The APS-C variant bit

Bit 15 of a menu QID selects its APS-C (image area) variant. `0x1_1CFE_E790(qid)` answers whether a QID has one. Six places ask it:

| Site | What it builds | Patched by the modes |
| :--- | :--- | :--- |
| `0x1_1CB4_A2BC` (`MenuDispSet.c`) | the Rec Quality list | some older modes clear bit 15 globally. 3K Open Gate 48p now leaves it alone |
| `0x1_1D02_F36C` | the current quality QID; sets bit 15 when the image-area setting (`+0x58FA`) is 1 | no |
| `0x1_1D27_EEBC` | a second quality list (another menu page) | no |
| `0x1_1D03_0408` | a check on the current QID | no |
| `0x1_1CFE_E9B4`, `0x1_1CFE_EAD4` | checks against the setting at `+0x5A0A` | no |

So the list row can lose the APS-C marking while the current-quality getter still adds bit 15. Places that show the current quality (live view, the quality detail and the second list) can then still say APS-C. The earlier list patch cleared bit 15 for every stock entry and did not correct the APS-C caption. The 3K 48p patch no longer requests it.

## What the camera shows (photos, December 18)

With 3K Open Gate 48p on:

- Rec Quality list row: the donor's icon, `4K 48p 420/10-L`.
- Rec Quality detail: `MOV, APS-C` / `2880x1920(3:2),48.00p` / `420/10bit/LongGOP,LPCM` / `200Mbps`. Only the second line comes from the mode.
- Live view, top line: `MOV 4K 420/10-L 48.00p APS-C`.

The stock 4K 48p donor is an APS-C mode. The menu tag test below identified the shared `APS-C` string. The choice of area label still needs tracing. Changing the compact icon leaves the raster and area logic alone.

## Where the text lives

All Rec Quality and live-view label text that is not translated is plain UTF-16LE in RAM, NUL-terminated, on a few pages at the end of the app image (`0x1_1F1E_C000`–`0x1_1F2C_0000`):

| Page | Holds |
| :--- | :--- |
| `0x1_1F1F_C000` | frame-rate notes (`48/23.98p 4K`) and the only `APS-C` (`0x1_1F1F_CB40`) |
| `0x1_1F20_0000` | size, codec and audio labels (`420/10-L` at `0x1_1F20_01D0`, `48p`), and the detail lines, 24 UTF-16 units each (`3840x2160(16:9),48.00p` …) |
| `0x1_1F20_8000`, `0x1_1F25_8000`, `0x1_1F26_0000` | detail lines and bitrates for sizes the S5 II never offers (8K, 7.7K, 5.8K, 5.7K, ProRes bitrates) |
| `0x1_1F2B_4000`–`0x1_1F2C_0000` | an alphabetical bank: `420/10bit/LongGOP`, `MOV`, `LPCM`, `200Mbps`, `48.00p` … |

The live view line `MOV 4K 420/10-L 48.00p APS-C` matches single strings for `MOV`, `420/10-L`, `48.00p` and `APS-C`. There is no `4K` string: the size badge is probably a bitmap. Translated words (`Rec Quality`, `add to list`, `HLG available`) are not in RAM at all.

The dump contains no direct pointers to these strings. The GUI finds them through resource IDs: tables of `{u32 id, u32 type, handler}` at about `0x1_1F17_3680`. Use the tags below to check which screen elements consume those IDs.

## What can be customized

- **Changing a string in place** works (the detail line proves it), but a shared string such as `APS-C`, `MOV`, `420/10-L` or `48.00p` changes on every mode that uses it.
- **Per-mode text** needs the quality ID → string mapping. Spare slots exist: the 8K/5.8K/5.7K lines and bitrates are never shown on the S5 II, so they could hold a mode's own text once an entry can be pointed at one.
- **`APS-C` and the size badge** are not fields of the quality record: full-width 4K 30p and APS-C 4K 48p differ only in their frame-rate code. Something decides the crop from size and frame rate, and that same decision may set the sensor area. It has not been found yet.

## Menu Text Map (test)

Camera Patches → Rec Modes (or All) → **Menu Text Map (test)** replaces each of 1216 label strings with a tag of the same length or shorter: `#xx`, or `@x` for two-character strings, followed by the start of the stock text when there is room. A string is tagged only while it holds its exact stock text, and given back only while it holds exactly its tag, so text a recording mode changed is left alone. Restore All Stock and every boot give the tags back. Look tags up in `TEXTMAP_FW37.tsv` (made by `s5ii_os/tools/gen_textmap.py`).

1. Turn on 3K Open Gate 48p, then Menu Text Map.
2. Switch to the camera view (AF-ON hold). Do not record or use Wi-Fi while tags are shown.
3. Photograph: live view with the info display, the Rec Quality list with a patched row and a stock row highlighted, the quick menu, and the recording info screen (DISP).
4. Back in Lightbulb, turn Menu Text Map off.

Text that shows a tag can be rewritten. Text that does not comes from a bitmap, the translated resources or code, and needs another approach.

## Text map results (December 18, 3K Open Gate 48p on)

| Screen element | Shown with tags | Source | Can it be changed per mode? |
| :--- | :--- | :--- | :--- |
| Rec Quality detail, line 1 | `#M8, #31 A` | `MOV` (`0x1_1F2B_9F48`) + `APS-C` (`0x1_1F1F_CB40`); a stock 6K row shows `#M8, Full-frame` | No: both shared. `Full-frame` is translated and not in RAM; the area word is chosen by code |
| Line 2 | `2880x1920(3:2),48.00p` | the mode's own text (slot 24 of the 24-unit array) | Shared by B8, BF, C3 and CD. Check their text independently |
| Line 3 | `#I2 420/10bit/Lon,#M4` | `420/10bit/LongGOP` (copy 2, `0x1_1F2B_8A80`) + `LPCM`; stock 6K uses copy 1 (`#I1`) | Shared by every entry that uses copy 2 |
| Line 4 | `#NF 200` | `200Mbps` (`0x1_1F2B_A620`) | Shared by every 200 Mbps entry |
| Quick menu caption | `#3A 3840x,#OW 48,#3H 420/10` | raster name `3840x2160` from the 7-entry size table (`0x1_1F20_00A0`, 0x20 each), `48.00p`, `420/10-L` | Shared by every UHD / 48.00p / 4:2:0 10-bit entry |
| Size/fps icon boxes (list, quick menu tile and strip) | no tags | images | See below |
| Live view top line, DISP screen | no tags | images or a separate glyph font | See below |

### What the GUI dump established on December 18

The camera saved 18,022,400 bytes from `0x11FCD0000` up to `0x120E00000` exclusive in one run. All five FNV checks passed with zero holes. SHA-256 of the assembled file is `42708f8c987ebbbba8ed59828d2f590a0931c584d6d54b5ad32add50016e9b39`. See [capture and verification](../boot/S5II_RTOS_DUMP.md#gui-resources-on-the-camera).

The pointer pairs start at `0x11F2BDAF0`, before the old estimate at the next page boundary. For the compact badge the first pointer at `base + 16 * id` selects a type 11 vector resource. Its header contains width, height, layer count and a layer table. The first layer points to a descriptor with the command count, one-byte command stream and single-precision coordinates. Resource `0x1AD0` has 238 commands. The host renderer reconstructed its frame, lettering and digits.

| Resource | Rendered content | Dimensions |
| --- | --- | --- |
| `0x1AD0` at `0x120C32998` | 4K, 48p, 420/10-L | 42 × 24 |
| `0x1AFB` | 4K-A, 48p, 420/10-L | 42 × 24 |
| `0x1AC7` | C4K, 48p, 420/10-L | 42 × 24 |
| `0x2550` | 4K-A in one quadrant | 120 × 46 |
| `0x2551` | 48.00p in one quadrant | 120 × 46 |

The previous theory that every QID table contains string IDs was too broad. QID `0xB8` carries `0x2551` in the tables at `0x11F169C70` and `0x11F30397C`. That ID renders a frame rate in the icon table. The entry at `0x11F1684E8` uses 7092, which correlates with the detail line at slot 24 in the string array. The same number as an icon ID yields a PIXEL/PIXEL graphic. The lookup context matters. The general string directory, the other detail lines and the actual consumer of each graphic remain unconfirmed.

### Compact 48p badge regression

The first on-camera test changed the digit inside resource `0x1AD0`. It also changed stock 4K APS-C badges. QIDs `0xB7` and `0xB8` share icon selector `0x3C42`. The two FW 3.7 selector tables put the B8 rows at `0x11F169140` and `0x11F16A7D0`. The B7 rows are eight bytes earlier.

The GUI routine at `0x11EFC0FA0` combines the icon and text tables into six-byte records at `0x1211FB660`. B8 is index 103. Its cached icon and detail ID form the aligned word at `0x1211FB8CC`. The test checks the preceding B7 detail and B8 QID, the cached word and both source rows before enabling. Another table or language variant can cause a clean refusal.

In this compact group the selector numbers appear to equal resource indices plus `0x2172`. For example, 3C40, 3C42 and 3C5D match the rendered 60p, 48p and 50p resources. The test tries selector `0x3C76`, absent from the scanned quality tables, for a copy in `0x1B04`. This mapping is a hypothesis until tested on the camera. The two graphics retain all original pointers. The copy uses the spare's own command and coordinate buffers. The tool checks both complete resources and renders the copy against the intended 3K path.

Disabling restores the B8 rows and the in-session backup. After an interrupted session, startup restores recognized selectors and removes the old shared test if both contours match. An unreferenced copy can survive until cold boot if the in-memory backup was lost. This test never changes the shared APS-C string, area icon, sensor mode or encoder.

### Check the replacement on the camera

1. Enable only **Camera Patches → Rec Modes → 3K Open Gate, 48p**. Leave Menu Text Map off. Open Rec Quality once.
2. Select **3K 48p Row Badge (test)** and press SET. A mismatch means the test declined to change the rows.
3. Hold AF-ON and reopen Rec Quality. Look for **3K | 48p** over **420/10-L** on the 2880×1920 row. Compare a stock 4K APS-C row and the quick menu. Check whether 4K-A rows retain their icons.
4. Disable the test and reopen Rec Quality. Verify both rows again. Report the exact screen if a cached badge persists.

Regenerate the comparison and coordinate table from the project root using the verified GUI image.

```bash
python3 s5ii_os/tools/gui_badge.py /tmp/gui.bin --preview /tmp/badge.svg --header /tmp/kern_badge_data.h
cmp /tmp/kern_badge_data.h s5ii_os/kernel/kern_badge_data.h
```

## APS-C remains in the description and live view

The camera test confirmed that these two labels survive both the compact icon edit and the old list override. The current-quality getter also feeds non-display code. Changing it globally could change other modes. Identify the two display consumers and test them against B8 and stock APS-C separately before changing either one. The menu detail text ID `0x1BB4` also occurs on BF, C3 and CD. A full-frame label written there would mislabel other rows.

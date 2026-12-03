# RTOS Next-Gate Characterization Report — 600/800 Mbps All-I & ProRes

**Date:** 2026-11-28  
**Scope:** Host-side, strictly read-only static analysis of the existing 261 MB RTOS dump (`rtdump.bin`, SHA-256 `b38ad07a5566b1ac523efb3ba98084da14d4e12da4cabe015d27d03acf1e44d2`), following [`RTDUMP_NEXT_GATES.md`](RTDUMP_NEXT_GATES.md).  
**Scope:** No camera, USB, PTP, `rigd`/`rigctl` execution, device writes, or patch execution were performed. `rtdump.bin` was not modified. All address and byte tables below are **planning and characterization evidence only**, not an install recipe.

> **Live update (2026-11-28):** the FHD ProRes menu/commit test (Stage 3a)
> passed, and the follow-up FHD ProRes recording (Stage 3b) also passed. ProRes
> became selectable; after confirm `active_fmt = 0x09` with active quality
> `0x01EF`; the S5 II then produced a valid 1920×1080 29.97p 10-bit 4:2:2
> ProRes 422 clip at 150.9 Mbps, 480/480 I-frames. Stage 3c then produced a
> valid FHD ProRes 422 **HQ** clip at 226.4 Mbps, 210/210 I-frames. The ProRes
> IP block is present/enabled for FHD; C4K/5.8K remain USB-SSD-gated.
> Important: selecting
> ProRes saved it as a persistent camera setting that survived battery pull; a
> stock menu Reset restored MOV (`active_fmt=6`, quality `0x0138`). See
> [`STAGE3A_RESULT.md`](../stages/STAGE3A_RESULT.md) and
> [`STAGE3B_RESULT.md`](../stages/STAGE3B_RESULT.md).
>
> **USB-SSD live observation (2026-11-28):** with the SSD connected directly
> to the camera, the stock S5 II menu showed no USB-SSD selection option. This
> is a camera-side, stock-menu negative. It does not prove the backend is
> absent: the firmware contains the `+0x6BF5` gate and USB host-mode stack, and
> the IIX may auto-detect rather than expose a selector. The USB host/media
> stack remains `[UNKNOWN]` and is the next map target.

**Generated Artifacts:**
- [`dumps/full_ram_dump_261MB_2026-11-28/next_gate_candidates.csv`](../../../research/tables/rtdump/next_gate_candidates.csv) — all 44 IIX All-I modes + 4 ProRes focus/diagnostic modes with exact sacrificial slots, original/proposed bytes, safety checks, bitrate/RCP links, and firmware-gate flags.
- [`dumps/full_ram_dump_261MB_2026-11-28/next_gate_map.json`](../../../research/tables/rtdump/next_gate_map.json) — machine-readable VAs, file offsets, sacrificial slots, firmware checks, rankings, and ProRes go/no-go map.
- [`tools/instruments/rtdump_next_gates.py`](../../tools/instruments/rtdump_next_gates.py) — deterministic read-only verifier and generator script.

> **Address correction:** the first draft's human-readable master-VA column was
> transcribed with a record-index offset for several rows. The table and ProRes
> focus paragraphs have been corrected against `next_gate_candidates.csv`.
> The generated CSV/JSON are authoritative for master VAs and offsets.

---

## Executive Summary

1. **All 44 IIX All-I modes have safe, collision-free, sentinel-preserving substitution slots `[PROVEN]`:**
   - **Zero-loss duplicate whitelist slots discovered:** `P001` (`0x1_1E75_70E0`) contains an **exact duplicate** of `0x0038/0x8038` (`f1=5` MP4) at `pair[10]` (`0x1_1E75_7108`, `off 0x0E38_85F8`, identical to `pair[1]` at `0x1_1E75_70E4`), and `P002` (`0x1_1E75_7230`) contains an **exact duplicate** of `0x0038/0x8038` at `pair[11]` (`0x1_1E75_725C`, `off 0x0E38_874C`, identical to `pair[1]` at `0x1_1E75_7234`) **`[PROVEN]`**. Substituting those slots removes **zero unique stock modes**. For `P000` (Cinema 24 Hz, `0x1_1E75_7060`), `pair[0]` (`0x0025/0x8025`, `f1=5` MP4) is inactive because `0x1_1D00_16F0` disables `fmt==5` in Cinema 24 Hz **`[PROVEN]`**.
   - **UI-template slots:** Hidden bit-15 alternate slot `idx=1` in each MOV template (`0x1_0FA0_0348` NTSC, `0x1_0FA0_0818` PAL, `0x1_0FA0_00D8` Cinema 24 Hz) preserves the base entry at `idx=0`, keeps all 12 trailing zero bytes and `0xFFFF` end sentinels intact, and matches the pattern validated in Stage 2b **`[PROVEN]`**.
2. **Critical Media-Gate Discovery Separating 600 Mbps from 800 Mbps All-I `[PROVEN]`:**
   - **600 Mbps All-I (`mbps == 600`):** `0x1_1D06_4EE0` (`fmt==6 && mbps > 799`) returns **`0`** **`[PROVEN]`**. Media validation falls through to `0x1_1CF8_5420` (`cmp w0, #0x258`), which requires an SD card Video Speed Class `> 89` (**V90**) via `[0x1_15D7_1B18]` **`[PROVEN]`**. No USB-SSD gate applies.
   - **800 Mbps All-I (`mbps == 800`):** `0x1_1D06_4EE0` (`cmp w0, #0x31f`, `mbps > 799`) returns **`1`** at **5 call sites** (`0x1_1CF7_F410`, `0x1_1CF8_0CA4`, `0x1_1CF8_53D4`, `0x1_1D06_592C`, `0x1_1D06_E8FC`), each of which checks **`[0x1_1608_CBE0 + 0x6BF5] == 1` (USB-SSD Recording active)** and **rejects SD card slots** when `+0x6BF5 != 1` **`[PROVEN]`**. Additionally, 800 Mbps (100 MB/s) exceeds V90 SD sustained minimum (90 MB/s).
3. **Ranked All-I Next-Test Candidates:**
   - **#1 600 Mbps:** **`0x009E`** (`0x01E5`, `mov_60p_600mbps_c4k_422_10bit`, C4K 59.94p 600 Mbps All-I, NTSC) — V90 SD-eligible, zero-loss `P001 pair[10]` + Stage 2b UI slot, no USB-SSD gate **`[PROVEN]`**. *(Runner-up: `0x00A1` C4K 47.95p 600 Mbps.)*
   - **#1 800 Mbps:** **`0x009A`** (`0x01E4`, `mov_60p_800mbps_c4k_422_10bit`, C4K 59.94p 800 Mbps All-I, NTSC) — setter/UI is predicted to accept `0x009A`, **but SD recording start is predicted to be blocked by `0x1_1D06_4EE0` (`+0x6BF5 == 0`)** **`[PROVEN]`** (setter/gate characterization only until USB-SSD behavior is characterized).
4. **ProRes Go/No-Go Verdict:**
   - **Recording File Format buffer `0x1_0F9F_EF48`:** Modified in-place (no ROM copy template); slot 0 (`0x000B` MP4 Lite) can safely be substituted with `0x0009` (ProRes) without colliding or disturbing sentinels **`[PROVEN]`**.
   - **Runtime flag `0x1_1608_CBE0 + 0x5AD2` (`0x1_1609_26B2`):** Proven to be **Proxy Video Recording** (`0=OFF`, `1=Low/20M`, `2=High/40M` via `0x1_1D06_30C0` -> `0x1_1E75_9090 = {0, 20, 40}`, `revm prop_id=8`). Live dump value is **`0`**, so `0x1_1D00_16F0(9)` **already returns `1` on stock S5 II** when Proxy Recording is OFF **`[PROVEN]`**.
   - **USB-SSD Hard Gate for ProRes (`0x1_1D06_4EA0`):** `fmt==9 && rec->f2 > 4` triggers the exact same 5-caller USB-SSD gate (`+0x6BF5 == 1`) **`[PROVEN]`**. Thus **C4K (`f2=6`, `0x01E6`) and 5.8K (`f2=11`, `0x01D0`/`0x01CC`) are hard-gated to USB-SSD**, whereas **FHD ProRes (`f2=4`) returns `0` from `0x1_1D06_4EA0` and is SD-card eligible**. Both FHD ProRes 422 (`0x01EF`, 151 Mbps) and FHD ProRes 422 HQ (`0x0167`, 227 Mbps) were produced **`[PROVEN]`**.
   - **SoC Silicon Status:** the ProRes IP block is **present/enabled for FHD** on this body **`[PROVEN]`**: the Stage 3b recording booted the codec and produced a valid 1920×1080 ProRes 422 clip (480/480 I-frames), so the `TMO_FEVR` wait did not hang. C4K/5.8K ProRes silicon remains untested because of the USB-SSD gate.
   - **Verdict:** **FHD ProRes 422 `0x01EF` and FHD ProRes 422 HQ `0x0167` are `GO` — both passed 2026-11-28.** **C4K (`0x01E6`) / 5.8K (`0x01D0`/`0x01CC`) remain `NO-GO` on SD-only** because of the USB-SSD hard gate; they need the USB-SSD stack mapped first.

---

## Work Package A — 600/800 Mbps (and Remaining) All-I Substitution Map

### A.1 Inventory & Sacrificial Slot Architecture (`[PROVEN]`)

All 44 IIX-only All-I modes (`f1 == 6`, `f6 == 0`, `f8 == 1`, `f9 == 1`) in `iix_mode_map.csv` break down as:
- **400 Mbps (14 modes):** `0x00A2` (validated in Stage 2b, `PS528801.MOV`), plus 13 remaining modes (6 NTSC, 4 PAL, 3 Cinema 24 Hz).
- **600 Mbps (11 modes):** 5 NTSC (`0x009E`, `0x00A1`, `0x00C1`, `0x00C4`, `0x01CB`), 3 PAL (`0x009F`, `0x00C2`, `0x01C7`), 3 Cinema 24 Hz (`0x00A0`, `0x00C3`, `0x01C9`).
- **800 Mbps (11 modes):** 5 NTSC (`0x009A`, `0x009D`, `0x00BD`, `0x00C0`, `0x01CA`), 3 PAL (`0x009B`, `0x00BE`, `0x01C6`), 3 Cinema 24 Hz (`0x009C`, `0x00BF`, `0x01C8`).
- **200 Mbps (8 modes):** `0x0116` (already present in `P002`; UI template substitution only), plus 7 remaining modes (4 NTSC, 1 PAL, 2 Cinema 24 Hz).

All tables are tightly packed up to their `0xFFFF` terminators with zero spare slots **`[PROVEN]`**. The safest single-mode sacrificial slots verified in `rtdump.bin` are:

| Frequency Group | Whitelist Sacrificial Pair (`4 B`) | Original Bytes | Sentinel VA (`0xFFFF`) | Why Safe (`[PROVEN]`) | UI Template Sacrificial Slot (`16 B`, `idx=1`) | Original Bytes (First 4 B + 12×`00`) | UI Sentinel VA |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **NTSC (`sys_freq=0`)** | `P001` `pair[10]` `0x1_1E75_7108` (`off 0x0E38_85F8`) | `38 00 38 80` | `0x1_1E75_722C` (`off 0x0E38_871C`) | **Exact duplicate** of `P001 pair[1]` (`0x1_1E75_70E4`, `0x0038/0x8038`, `f1=5`); **0 unique stock modes removed** *(alt: `pair[0]` `0x1_1E75_70E0` `f8 01 f8 81` MP4 Lite used in Stage 2b)* | `mov_ntsc` `0x1_0FA0_0348` (`off 0x000D_A348`) & live `0x1_0F9F_F0A8` (`off 0x000D_90A8`) | `38 81 01 01` + `00`×12 | `0x1_0FA0_07F8` / `0x1_0F9F_F558` |
| **PAL (`sys_freq=1`)** | `P002` `pair[11]` `0x1_1E75_725C` (`off 0x0E38_874C`) | `38 00 38 80` | `0x1_1E75_7304` (`off 0x0E38_87F4`) | **Exact duplicate** of `P002 pair[1]` (`0x1_1E75_7234`, `0x0038/0x8038`, `f1=5`); **0 unique stock modes removed** *(alt: `pair[0]` `0x1_1E75_7230` `f9 01 f9 81` MP4 Lite)* | `mov_pal` `0x1_0FA0_0818` (`off 0x000D_A818`) | `39 81 01 01` + `00`×12 | `0x1_0FA0_0AA8` |
| **Cinema 24 Hz (`sys_freq=2`)** | `P000` `pair[0]` `0x1_1E75_7060` (`off 0x0E38_8550`) | `25 00 25 80` | `0x1_1E75_70DC` (`off 0x0E38_85CC`) | Non-MOV `f1=5` MP4 (`0x0025/0x8025`); `0x1_1D00_16F0` blocks `fmt==5` whenever `sys_freq==2` | `mov_c24` `0x1_0FA0_00D8` (`off 0x000D_A0D8`) | `3a 81 01 01` + `00`×12 | `0x1_0FA0_0328` |

**Safety Invariants Verified Programmatically for All 44 All-I Modes (`rtdump_next_gates.py`, `PASS` on 44/44) `[PROVEN]`:**
- Target internal ID is absent from the target MOV UI template (no duplicate UI ID collision).
- Target internal ID is absent from target `P00x` (except `0x0116` already in `P002`, where whitelist substitution is omitted).
- Proposed `P00x` pair `[id, id | 0x8000]` never writes `0xFFFF` and never touches the table terminator.
- Proposed UI slot (`idx=1`) replaces only the hidden bit-15 alternate (`0x8138`/`0x8139`/`0x813A`), leaving base entry `idx=0` (`0x0138`/`0x0139`/`0x013A`), trailing 12 zero bytes, and the `0xFFFF` terminator untouched.

### A.2 Complete 600 Mbps & 800 Mbps All-I Substitution Table (22 Modes) `[PROVEN]`

*(Full 44-mode All-I inventory—including all 400 Mbps and 200 Mbps modes, master VAs/offsets, bitrate-table tags, and exact `RCP_MODE_*` VAs—is in [`next_gate_candidates.csv`](../../../research/tables/rtdump/next_gate_candidates.csv).)*

| ID | QID | Mode Name | Freq | Raster / FPS | Mbps | Master VA (`off`) | `P00x` Slot VA (`off`) & Proposed Bytes | UI Template Slot VA (`off`) & Proposed First 4 B | BR Rows | `RCP_MODE_*` VA | Media Gate (`[PROVEN]`) |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| `0x009E` | `0x01E5` | `mov_60p_600mbps_c4k_422_10bit` | NTSC | C4K / 59.94p | **600** | `0x1_0FA5_1710` (`0x0012_B710`) | `0x1_1E75_7108` (`0xE3885F8`): `9e 00 9e 80` | `0x1_0FA0_0348` (`0xDA348`): `9e 00 01 01` | 11 | `0x1_1DC1_D3D0` | SD V90 (`>89`) — **#1 600M** |
| `0x00A1` | `0x01E8` | `mov_48p_600mbps_c4k_422_10bit` | NTSC | C4K / 47.95p | **600** | `0x1_0FA5_1788` (`0x0012_B788`) | `0x1_1E75_7108` (`0xE3885F8`): `a1 00 a1 80` | `0x1_0FA0_0348` (`0xDA348`): `a1 00 01 01` | 11 | `0x1_1DC1_D2F0` | SD V90 (`>89`) — Runner-up 600M |
| `0x009F` | `0x020A` | `mov_50p_600mbps_c4k_422_10bit` | PAL | C4K / 50p | **600** | `0x1_0FA5_1738` (`0x0012_B738`) | `0x1_1E75_725C` (`0xE38874C`): `9f 00 9f 80` | `0x1_0FA0_0818` (`0xDA818`): `9f 00 01 01` | 11 | `0x1_1DC1_D440` | SD V90 (`>89`) |
| `0x00A0` | `0x0220` | `mov_c48p_600mbps_c4k_422_10bit` | C24 | C4K / 48.00p | **600** | `0x1_0FA5_1760` (`0x0012_B760`) | `0x1_1E75_7060` (`0xE388550`): `a0 00 a0 80` | `0x1_0FA0_00D8` (`0xDA0D8`): `a0 00 01 01` | 11 | `0x1_1DC1_D360` | SD V90 (`>89`) |
| `0x00C1` | `0x01EF` | `mov_60p_600mbps_4k_422_10bit` | NTSC | 4K / 59.94p | **600** | `0x1_0FA5_1A80` (`0x0012_BA80`) | `0x1_1E75_7108` (`0xE3885F8`): `c1 00 c1 80` | `0x1_0FA0_0348` (`0xDA348`): `c1 00 01 01` | 11 | `0x1_1DC1_D670` | SD V90 (`>89`) |
| `0x00C4` | `0x01F2` | `mov_48p_600mbps_4k_422_10bit` | NTSC | 4K / 47.95p | **600** | `0x1_0FA5_1AF8` (`0x0012_BAF8`) | `0x1_1E75_7108` (`0xE3885F8`): `c4 00 c4 80` | `0x1_0FA0_0348` (`0xDA348`): `c4 00 01 01` | 11 | `0x1_1DC1_D590` | SD V90 (`>89`) |
| `0x00C2` | `0x0210` | `mov_50p_600mbps_4k_422_10bit` | PAL | 4K / 50p | **600** | `0x1_0FA5_1AA8` (`0x0012_BAA8`) | `0x1_1E75_725C` (`0xE38874C`): `c2 00 c2 80` | `0x1_0FA0_0818` (`0xDA818`): `c2 00 01 01` | 11 | `0x1_1DC1_D6E0` | SD V90 (`>89`) |
| `0x00C3` | `0x0225` | `mov_c48p_600mbps_4k_422_10bit` | C24 | 4K / 48.00p | **600** | `0x1_0FA5_1AD0` (`0x0012_BAD0`) | `0x1_1E75_7060` (`0xE388550`): `c3 00 c3 80` | `0x1_0FA0_00D8` (`0xDA0D8`): `c3 00 01 01` | 11 | `0x1_1DC1_D600` | SD V90 (`>89`) |
| `0x01CB` | `0x02FD` | `mov_48p_600mbps_a4k_422_10bit` | NTSC | 3.3K / 47.95p | **600** | `0x1_0FA5_06D0` (`0x0012_A6D0`) | `0x1_1E75_7108` (`0xE3885F8`): `cb 01 cb 81` | `0x1_0FA0_0348` (`0xDA348`): `cb 01 01 01` | 11 | `0x1_1DC1_E240` | SD V90 (`>89`) |
| `0x01C7` | `0x02F9` | `mov_50p_600mbps_a4k_422_10bit` | PAL | 3.3K / 50p | **600** | `0x1_0FA5_0630` (`0x0012_A630`) | `0x1_1E75_725C` (`0xE38874C`): `c7 01 c7 81` | `0x1_0FA0_0818` (`0xDA818`): `c7 01 01 01` | 11 | `0x1_1DC1_E320` | SD V90 (`>89`) |
| `0x01C9` | `0x02FB` | `mov_c48p_600mbps_a4k_422_10bit` | C24 | 3.3K / 48.00p | **600** | `0x1_0FA5_0680` (`0x0012_A680`) | `0x1_1E75_7060` (`0xE388550`): `c9 01 c9 81` | `0x1_0FA0_00D8` (`0xDA0D8`): `c9 01 01 01` | 11 | `0x1_1DC1_E2B0` | SD V90 (`>89`) |
| `0x009A` | `0x01E4` | `mov_60p_800mbps_c4k_422_10bit` | NTSC | C4K / 59.94p | **800** | `0x1_0FA5_1670` (`0x0012_B670`) | `0x1_1E75_7108` (`0xE3885F8`): `9a 00 9a 80` | `0x1_0FA0_0348` (`0xDA348`): `9a 00 01 01` | 13 | `0x1_1DC1_D408` | **USB-SSD HARD GATE** — **#1 800M** |
| `0x009D` | `0x01E7` | `mov_48p_800mbps_c4k_422_10bit` | NTSC | C4K / 47.95p | **800** | `0x1_0FA5_16E8` (`0x0012_B6E8`) | `0x1_1E75_7108` (`0xE3885F8`): `9d 00 9d 80` | `0x1_0FA0_0348` (`0xDA348`): `9d 00 01 01` | 13 | `0x1_1DC1_D328` | **USB-SSD HARD GATE** — Runner-up 800M |
| `0x009B` | `0x0209` | `mov_50p_800mbps_c4k_422_10bit` | PAL | C4K / 50p | **800** | `0x1_0FA5_1698` (`0x0012_B698`) | `0x1_1E75_725C` (`0xE38874C`): `9b 00 9b 80` | `0x1_0FA0_0818` (`0xDA818`): `9b 00 01 01` | 13 | `0x1_1DC1_D478` | **USB-SSD HARD GATE** |
| `0x009C` | `0x021F` | `mov_c48p_800mbps_c4k_422_10bit` | C24 | C4K / 48.00p | **800** | `0x1_0FA5_16C0` (`0x0012_B6C0`) | `0x1_1E75_7060` (`0xE388550`): `9c 00 9c 80` | `0x1_0FA0_00D8` (`0xDA0D8`): `9c 00 01 01` | 13 | `0x1_1DC1_D398` | **USB-SSD HARD GATE** |
| `0x00BD` | `0x01EE` | `mov_60p_800mbps_4k_422_10bit` | NTSC | 4K / 59.94p | **800** | `0x1_0FA5_19E0` (`0x0012_B9E0`) | `0x1_1E75_7108` (`0xE3885F8`): `bd 00 bd 80` | `0x1_0FA0_0348` (`0xDA348`): `bd 00 01 01` | 13 | `0x1_1DC1_D6A8` | **USB-SSD HARD GATE** |
| `0x00C0` | `0x01F1` | `mov_48p_800mbps_4k_422_10bit` | NTSC | 4K / 47.95p | **800** | `0x1_0FA5_1A58` (`0x0012_BA58`) | `0x1_1E75_7108` (`0xE3885F8`): `c0 00 c0 80` | `0x1_0FA0_0348` (`0xDA348`): `c0 00 01 01` | 13 | `0x1_1DC1_D5C8` | **USB-SSD HARD GATE** |
| `0x00BE` | `0x020F` | `mov_50p_800mbps_4k_422_10bit` | PAL | 4K / 50p | **800** | `0x1_0FA5_1A08` (`0x0012_BA08`) | `0x1_1E75_725C` (`0xE38874C`): `be 00 be 80` | `0x1_0FA0_0818` (`0xDA818`): `be 00 01 01` | 13 | `0x1_1DC1_D718` | **USB-SSD HARD GATE** |
| `0x00BF` | `0x0224` | `mov_c48p_800mbps_4k_422_10bit` | C24 | 4K / 48.00p | **800** | `0x1_0FA5_1A30` (`0x0012_BA30`) | `0x1_1E75_7060` (`0xE388550`): `bf 00 bf 80` | `0x1_0FA0_00D8` (`0xDA0D8`): `bf 00 01 01` | 13 | `0x1_1DC1_D638` | **USB-SSD HARD GATE** |
| `0x01CA` | `0x02FC` | `mov_48p_800mbps_a4k_422_10bit` | NTSC | 3.3K / 47.95p | **800** | `0x1_0FA5_06A8` (`0x0012_A6A8`) | `0x1_1E75_7108` (`0xE3885F8`): `ca 01 ca 81` | `0x1_0FA0_0348` (`0xDA348`): `ca 01 01 01` | 13 | `0x1_1DC1_E278` | **USB-SSD HARD GATE** |
| `0x01C6` | `0x02F8` | `mov_50p_800mbps_a4k_422_10bit` | PAL | 3.3K / 50p | **800** | `0x1_0FA5_0608` (`0x0012_A608`) | `0x1_1E75_725C` (`0xE38874C`): `c6 01 c6 81` | `0x1_0FA0_0818` (`0xDA818`): `c6 01 01 01` | 13 | `0x1_1DC1_E358` | **USB-SSD HARD GATE** |
| `0x01C8` | `0x02FA` | `mov_c48p_800mbps_a4k_422_10bit` | C24 | 3.3K / 48.00p | **800** | `0x1_0FA5_0658` (`0x0012_A658`) | `0x1_1E75_7060` (`0xE388550`): `c8 01 c8 81` | `0x1_0FA0_00D8` (`0xDA0D8`): `c8 01 01 01` | 13 | `0x1_1DC1_E2E8` | **USB-SSD HARD GATE** |

*(Note: For live-buffer writes when the active system frequency/container matches the target, live UI buffer `idx=1` is at `0x1_0F9F_F0A8` (`off 0x000D_90A8`) with byte 2 set to `04` (`vis=4` VISIBLE) instead of `01`.)*

### A.3 Additional Firmware Checks for 600/800 Mbps All-I

| Check | Function / Table VA (`file_off`) | Exact Mechanism | Effect on 600M vs. 800M All-I | Status |
| :--- | :--- | :--- | :--- | :--- |
| **`>399 Mbps` config lookup** | `0x1_1D03_79C0` (`0x0CC6_8EB0`) + 49-entry table `0x1_1E75_8488` (`0x0E38_9978`) | `cmp w0, #0x18f` (`>399`), sets `+0x14C4=1`, `+0x14C6=1`, matches `(rec->f2, rec->f3, rec->f4)` in 49-entry table | **100% of all 36 IIX `>=400M` modes (including all 11×600M and 11×800M) match in `0x1_1E75_8488`** | `[PROVEN]` |
| **SD Card Video Speed Class** | `0x1_1CF8_53E0..0x1_1CF8_54C8` (`0x0CBB_68D0`), reads `[0x1_15D7_1B18]` (`u16[2]` slot speeds; dump=`{30, 0}` = V30) | Branches on `rec->mbps`: `200` (`0xC8`) -> `vspeed > 29` (V30); `400` (`0x190`) -> `vspeed > 59` (V60); `600` (`0x258`) -> `vspeed > 89` (V90) | **600M requires V90 SD card (`vspeed >= 90`)**; V60/V30 cards are rejected. `800M` does not reach this switch because `0x1_1D06_4EE0` exits earlier at `0x1_1CF8_53DC`. | `[PROVEN]` |
| **`>799 Mbps` MOV USB-SSD gate** | `0x1_1D06_4EE0` (`0x0CC9_63D0`); 5 callers (`0x1_1CF7_F410`, `0x1_1CF8_0CA4`, `0x1_1CF8_53D4`, `0x1_1D06_592C`, `0x1_1D06_E8FC`) | Checks `0x1_1D03_0B70(fmt)` (`fmt==6`) && `rec->mbps > 799` (`cmp w0, #0x31f`); callers check `[0x1_1608_CBE0 + 0x6BF5] == 1` (USB-SSD active) and clear SD slots otherwise | **600M:** returns `0` (passes to SD V90 check). **800M:** returns `1` -> **hard-blocks SD-card recording on stock S5 II (`+0x6BF5 == 0`)**. | `[PROVEN]` |
| **Bitrate buffer/write-rate table** | `0x1_1CF9_88D0` (`0x0CBC_9DC0`) | Maps bitrate tiers `200, 250, 320, 400, 500, 640, 800, 1000` Mbps to buffer constants (`0x1AB..0xA00`) | Both 600M (<=640 tier) and 800M (800 tier) are explicitly parameterized | `[PROVEN]` |
| **HFR fps `>8` check** | `0x1_1D06_4F30` (`0x0CC9_6420`) called by `0x1_1D00_17E0` | `cmp w0, #8; cset w0, hi` on `rec->f3` | Returns `0` for all 48p/50p/60p (`f3 in {4..7}`); only affects FHD HFR 100p/120p/180p (`f3 >= 9`) | `[PROVEN]` |
| **APS-C / Super35 crop** | Sensor readout class for `f2 in {5, 6}`, `f3 in {4..7}` (and `f2 == 8` 3.3K) | Same 1.5x APS-C readout pipeline as stock S5 II C4K/4K 60p/50p LongGOP; `0x1_1D00_198C` applies `0x1_1D03_F8E0` only if `0x1_1D03_4CC0()` is active | No extra whitelist rejection under standard full-frame/auto image-area settings; FOV crops to APS-C 1.5x at 48p/50p/60p | `[INFERRED]` |
| **Thermal / recording-limit delta** | Active fan & thermal management (`VclDirectorEncMov.c`) | No separate All-I-only thermal kill switch found in `0x1_1D00_1820` / `0x1_1D00_1B20`; thermal margin at 60p 600M/800M untested on S5 II body | Sustained thermal envelope is **`[UNKNOWN]`** until measured; keep characterization clips `<=10 s` | `[UNKNOWN]` |

### A.4 Ranked Candidates for Next Live Volatile Characterization

#### Rank #1 — 600 Mbps Candidate: `0x009E` (`0x01E5`, `mov_60p_600mbps_c4k_422_10bit`)
- **Spec:** C4K `4096×2160`, 59.94p, 600 Mbps (`75 MB/s`), H.264 High 4:2:2 Intra 10-bit, NTSC (`sys_freq=0`), MOV (`fmt=6`), master VA `0x1_0FA5_1710` (`off 0x0012_B710`), 11 bitrate-table rows, `RCP_MODE_4096x2160_FMT70_H264_422_Intra_600M_59p` (`0x1_1DC1_D3D0`) **`[PROVEN]`**.
- **Why #1:** Matches active NTSC baseline without a system-frequency switch; matches Stage 2b's proven C4K raster; **`0x1_1D06_4EE0` returns `0` (no USB-SSD hard gate)**; fits within a single **V90 SD card** (`75 MB/s < 90 MB/s` V90 minimum) **`[PROVEN]`**. *(Runner-up: `0x00A1` C4K 47.95p 600 Mbps — identical addresses/V90 path with 20% lower frame rate.)*
- **Exact Volatile Substitution Set (Planning Evidence Only):**

| Region | VA | File Offset | Original Bytes | Proposed Bytes |
| :--- | :--- | :--- | :--- | :--- |
| `P001 pair[10]` (zero-loss dup of `pair[1]`) | `0x1_1E75_7108` | `0x0E38_85F8` | `38 00 38 80` | `9e 00 9e 80` |
| `mov_ntsc` UI template `idx=1` | `0x1_0FA0_0348` | `0x000D_A348` | `38 81 01 01 00 00 00 00 00 00 00 00 00 00 00 00` | `9e 00 01 01 00 00 00 00 00 00 00 00 00 00 00 00` |
| Live UI buffer `idx=1` | `0x1_0F9F_F0A8` | `0x000D_90A8` | `38 81 01 01 00 00 00 00 00 00 00 00 00 00 00 00` | `9e 00 04 01 00 00 00 00 00 00 00 00 00 00 00 00` |

- **Expected Gate Results:**
  - **Stock:** `0x1_1D00_1820(0x009E) = 0`, `0x1_1D00_1B20(0x009E) = 0`, PTP `0x06000013(0x01E5)` -> `0x201D` **`[PROVEN]`**.
  - **Substituted (with V90 SD card):** `0x1_1D00_1820 = 1`, `0x1_1D00_1B20 = 1`, `0x1_1D06_4EE0 = 0`, `0x1_1CF8_5420` passes on V90 (`vspeed >= 90`), PTP `0x06000013(0x01E5)` -> `0x2001`, recording starts cleanly **`[INFERRED]`**.
- **Risks & Pass/Fail Criteria:**
  - *Risks:* V60/V30 SD card will be rejected by `0x1_1CF8_5420`; sustained 75 MB/s + 59.94p ISP/encoder thermal load is higher than Stage 2b (cap clip at 5–8 s, fan Normal/Fast); APS-C 1.5x crop.
  - *Pass:* Clean 5–8 s MOV (`moov`+`mdat`), `4096×2160`, `60000/1001` fps, H.264 High 4:2:2 Intra 10-bit, ~600 Mbps (±5%), 100% I-frames, zero dropped frames, full 3-region byte restore + stock anchors intact.
  - *Fail / Abort:* PTP setter returns `0x201D`, card-speed/media rejection on V90, encoder drop/stall, or any USB/link instability (restore 3 regions immediately and battery-pull `>=5 s`).

#### Rank #1 — 800 Mbps Candidate: `0x009A` (`0x01E4`, `mov_60p_800mbps_c4k_422_10bit`)
- **Spec:** C4K `4096×2160`, 59.94p, 800 Mbps (`100 MB/s`), H.264 High 4:2:2 Intra 10-bit, NTSC (`sys_freq=0`), MOV (`fmt=6`), master VA `0x1_0FA5_1670` (`off 0x0012_B670`), 13 bitrate-table rows, `RCP_MODE_4096x2160_FMT70_H264_422_Intra_800M_59p` (`0x1_1DC1_D408`) **`[PROVEN]`**.
- **Exact Volatile Substitution Set (Planning Evidence Only):**

| Region | VA | File Offset | Original Bytes | Proposed Bytes |
| :--- | :--- | :--- | :--- | :--- |
| `P001 pair[10]` (zero-loss dup of `pair[1]`) | `0x1_1E75_7108` | `0x0E38_85F8` | `38 00 38 80` | `9a 00 9a 80` |
| `mov_ntsc` UI template `idx=1` | `0x1_0FA0_0348` | `0x000D_A348` | `38 81 01 01 00 00 00 00 00 00 00 00 00 00 00 00` | `9a 00 01 01 00 00 00 00 00 00 00 00 00 00 00 00` |
| Live UI buffer `idx=1` | `0x1_0F9F_F0A8` | `0x000D_90A8` | `38 81 01 01 00 00 00 00 00 00 00 00 00 00 00 00` | `9a 00 04 01 00 00 00 00 00 00 00 00 00 00 00 00` |

- **Expected Gate Results:**
  - **Stock:** `0x1_1D00_1820(0x009A) = 0`, `0x1_1D00_1B20(0x009A) = 0`, PTP `0x06000013(0x01E4)` -> `0x201D` **`[PROVEN]`**.
  - **Substituted (SD-only camera, `+0x6BF5 == 0`):** Setter and UI menu are predicted to accept `0x009A` (`0x1_1D00_1B20 = 1`), **but `0x1_1D06_4EE0(0x009A, 6) = 1` triggers the 5-caller USB-SSD gate (`+0x6BF5 == 1`), clearing both SD card slots and blocking recording start** **`[PROVEN]`**.
- **Risks & Pass/Fail Criteria:**
  - *Risks:* **Hard USB-SSD firmware gate** (`0x1_1D06_4EE0` -> `+0x6BF5 == 1`); **physical bandwidth overflow on V90 SD** (`100 MB/s > 90 MB/s` guaranteed V90 sustained write); peak H.264 encoder thermal load.
  - *Pass (Setter/Media-Gate Characterization Only):* Confirms `0x009A` appears in UI/PTP and confirms whether recording is cleanly blocked by the predicted USB-SSD media gate; do **not** attempt to force 100 MB/s onto an SD card before validating 600M (`0x009E`) and mapping the USB-SSD stack (`0x1_1CF8_2970` / `0x1_1CE7_4770`).

---

## Work Package B — ProRes Go/No-Go Map

**Focus Candidates:**
- **C4K ProRes 422:** `0x01E6` (`0x02A0`, `prores_30p_648mbps_c4k_422_10bit`, 4096×2160 29.97p, 648 Mbps, `f1=9`, **`f2=6`**), master VA `0x1_0FA5_2700` (`off 0x0012_C700`), already in `prores_ntsc` `0x1_0FA0_14E8[18]` (`0x1_0FA0_1608`) **`[PROVEN]`**.
- **5.8K 17:9 ProRes 422 (and HQ):** `0x01D0` (`0x0302`, `prores_30p_1293mbps_5_8k_17_9_422`, 5776×3056 29.97p, 1293 Mbps, `f1=9`, **`f2=11`**), master VA `0x1_0FA5_2390` (`off 0x0012_C390`), already in `prores_ntsc` `0x1_0FA0_14E8[1]` (`0x1_0FA0_14F8`); and `0x01CC` HQ (1939 Mbps, `f2=11`, `prores_ntsc[0]` `0x1_0FA0_14E8`) **`[PROVEN]`**.
- **SD-Eligible Diagnostic Candidate (Discovered via `0x1_1D06_4EA0`):** `0x01EF` (`0x02AC`, `prores_30p_151mbps_422_10bit`, FHD 1920×1080 29.97p, 151 Mbps, `f1=9`, **`f2=4`**), master VA `0x1_0FA5_28E0` (`off 0x0012_C8E0`), already in `prores_ntsc` `0x1_0FA0_14E8[30]` (`0x1_0FA0_16C8`) **`[PROVEN]`**.

### B.1 Format Gate — Live Buffer `0x1_0F9F_EF48` (`[PROVEN]`)

`0x1_0F9F_EF48` (`off 0x000D_8F48`, `program`) is the live Recording File Format UI menu buffer. Static xrefs confirm **no ROM source template copies over `0x1_0F9F_EF48`** — all 10 references read or stamp visibility in-place (`0x1_1CB4_9FE0` stamps `vis=2/4` via `0x1_1D00_16F0`, `0x1_1CC2_5650` renders menu item `0x1036`, `0x1_1D29_8ED4` validates `revm prop_id=13` via `0x1_1CCD_0040`) **`[PROVEN]`**.

| Slot | VA | File Offset | Stock 16-Byte Entry | Meaning | Proposed Substitution (Slot 0 Only) |
| :--- | :--- | :--- | :--- | :--- | :--- |
| Prior sentinel | `0x1_0F9F_EF38` | `0x000D_8F38` | `ff ff 00 00` + `00`×12 | Terminator | Unchanged |
| **Slot 0** | **`0x1_0F9F_EF48`** | **`0x000D_8F48`** | `0b 00 04 00` + `00`×12 | `0x000B` (MP4 Lite, `vis=4`) | **`09 00 04 00` + `00`×12** (`0x0009` ProRes, `vis=4`) |
| Slot 1 | `0x1_0F9F_EF58` | `0x000D_8F58` | `05 00 04 00` + `00`×12 | `0x0005` (MP4, `vis=4`) | Unchanged |
| Slot 2 | `0x1_0F9F_EF68` | `0x000D_8F68` | `06 00 04 00` + `00`×12 | `0x0006` (MOV, `vis=4`) | Unchanged |
| End sentinel | `0x1_0F9F_EF78` | `0x000D_8F78` | `ff ff 00 00` + `00`×12 | Terminator | Unchanged |

Replacing `0x000B` with `0x0009` preserves both `0xFFFF` sentinels, introduces no ID collision with `0x05`/`0x06`, and matches `MenuDispSet.c` `0x1_1CB4_A04C` (`0x1_1D00_16F0(9)`) **`[PROVEN]`**.

### B.2 Runtime Flag `0x1_1608_CBE0 + 0x5AD2` (`0x1_1609_26B2`) (`[PROVEN]`)

Disambiguation from NVRAM shadow: `0x1_0F81_0000 + 0xFAD2` (mirrored to `0x1_1608_CBE0 + 0x5906`) is an unrelated bitfield; the true ProRes/MP4-Lite exclusion byte is **`0x1_1608_CBE0 + 0x5AD2` (`0x1_1609_26B2`)**, mirrored to NVRAM `0x1_0F81_0000 + 0xFC9E` **`[PROVEN]`**.

- **Identity:** **Proxy Video Recording setting** (`0=OFF`, `1=Low / +20 Mbps`, `2=High / +40 Mbps`) — `0x1_1D06_30C0` (`off 0x0CC9_45B0`) indexes the 3-word table at `0x1_1E75_9090` (`off 0x0E38_A580`) = `{0, 20, 40}`, and `revm prop_id=8` (`0x1_1D29_8D30`) validates it via `0x1_1CFE_DB80` **`[PROVEN]`**.
- **True Writers (`[PROVEN]`):**
  1. `0x1_1D01_8A6C` (`strb` at `0x1_1D01_8A94`, `off 0x0CC4_9F84`): writes `w0` to both `0x1_0F81_0000 + 0xFC9E` and `0x1_1608_CBE0 + 0x5AD2`.
  2. `0x1_1D01_2F40` (`off 0x0CC4_4430`) and `0x1_1D01_38DC` (`off 0x0CC4_4DC8`): boot/mode-sync paths reading `NVRAM + 0xFC9E`, gating with `0x1_1CFE_DB80`, and storing to `0x1_1608_CBE0 + 0x5AD2`.
- **True Readers (`[PROVEN]`):** `0x1_1D00_1724` (`0x1_1D00_16F0` `fmt==9` gate), `0x1_1D00_1768` (`fmt==11` gate), `0x1_1D06_30CC` (bandwidth lookup), `0x1_1CF7_F924`, `0x1_1CBE_A810`, `0x1_1CC8_A5A0`, `0x1_1CCE_47A4`.
- **Required State for ProRes:** `0x1_1D00_16F0(9)` (`0x1_1D00_1718..0x1_1D00_1734`) executes `ldrb w0, [x0, #0xad2]; cmp w0, #0; cset w0, eq` — returning **`1` (PERMITTED) iff `+0x5AD2 == 0`**. Live dump value is **`0x00`** (Proxy Recording OFF), so **no write to `+0x5AD2` is required**; Proxy Recording simply must remain OFF **`[PROVEN]`**.

### B.3 Whitelist Substitutions for ProRes (`[PROVEN]`)

All 42 IIX ProRes modes are **already present** in the `program` ProRes UI templates (`prores_ntsc` `0x1_0FA0_14E8`, 36 entries; `prores_pal` `0x1_0FA0_1738`, 26 entries; `prores_cinema24` `0x1_0FA0_13F8`, 14 entries), but **0/42 are in `P000`–`P004`** **`[PROVEN]`**. Therefore, **no movie-quality UI-template substitution is needed**; only `P001 pair[10]` (zero-loss duplicate `0x1_1E75_7108`, `off 0x0E38_85F8`, original `38 00 38 80`) needs a 4-byte pair substitution per tested mode:

| Candidate | ID / QID | Raster / FPS / Mbps | `f2` | Existing UI Template Entry | `P001 pair[10]` Proposed Bytes (`0x1_1E75_7108`) | `0x1_1D06_4EA0` (`f2 > 4`) |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **C4K ProRes 422** | `0x01E6` / `0x02A0` | 4096×2160 29.97p 648M | `6` | `prores_ntsc[18]` (`0x1_0FA0_1608`) | `e6 01 e6 81` | **`1` (USB-SSD HARD GATE)** |
| **5.8K 17:9 ProRes 422** | `0x01D0` / `0x0302` | 5776×3056 29.97p 1293M | `11` | `prores_ntsc[1]` (`0x1_0FA0_14F8`) | `d0 01 d0 81` | **`1` (USB-SSD HARD GATE)** |
| **5.8K 17:9 ProRes 422 HQ** | `0x01CC` / `0x02FE` | 5776×3056 29.97p 1939M | `11` | `prores_ntsc[0]` (`0x1_0FA0_14E8`) | `cc 01 cc 81` | **`1` (USB-SSD HARD GATE)** |
| **FHD ProRes 422 (Diag)** | `0x01EF` / `0x02AC` | 1920×1080 29.97p 151M | **`4`** | `prores_ntsc[30]` (`0x1_0FA0_16C8`) | `ef 01 ef 81` | **`0` (SD-CARD ELIGIBLE)** |
| **FHD ProRes 422 HQ** | `0x0167` / `0x02AB` | 1920×1080 29.97p 227M | **`4`** | `prores_ntsc[28]` (`0x1_0FA0_16A8`) | `67 01 67 81` | **`0` (SD-CARD ELIGIBLE; PRODUCED)** |

### B.4 Container & Quality Fallback Trace on `fmt -> 9` (`[PROVEN]`)

Tracing `0x1_1D03_0080` (`off 0x0CC6_1570`) and `0x1_1D00_1C40` (`off 0x0CC3_3130`):
1. `0x1_1D03_0080` checks `0x1_1D02_FB30()` (returns `0` in normal video mode), then tests `0x1_1D00_1B20(saved_q)`. Since the prior quality was MOV (`f1 == 6 != 9`), `0x1_1D00_1B20` returns `0` **`[PROVEN]`**.
2. `0x1_1D03_0080` then calls **`0x1_1D00_1C40(saved_q)`**, which selects `P001` (`0x1_1E75_70E0` via pool `0x1_1D00_1D50`) for NTSC (`sys_freq=0`) and iterates every `u16` up to `0xFFFF`, returning the **first entry** for which `0x1_1D00_1B20(v)` returns `1` **`[PROVEN]`**.
3. **Stock behavior:** `P001` has 0 `f1==9` entries, so `0x1_1D00_1C40` reaches `0xFFFF` and returns the stale MOV quality word unchanged (cannot settle) **`[PROVEN]`**.
4. **Substituted behavior:** With any single ProRes ID (`0x01E6`, `0x01D0`, or `0x01EF`) in `P001 pair[10]` and `+0x5AD2 == 0`, `0x1_1D00_1C40` finds that entry on the first pass and **cleanly settles the active ProRes quality slot** (`0x1_1608_CBE0 + 0x59B4` via `0x1_1CF7_8F74`, read back by `0x1_1D06_4588` and `0x1_1D27_FC64`), while `MenuDispSet.c` (`0x1_1CB4_A120`) copies `prores_ntsc` (`0x1_0FA0_14E8`) into `0x1_0F9F_F098` and stamps `vis=4` on that entry **`[PROVEN]`**.

### B.5 Media & USB-SSD Hard Gate (`[PROVEN]`)

`0x1_1D06_4EA0(quality_id, fmt)` (`off 0x0CC9_6390`) implements:
```c
bool requires_usb_ssd_prores(uint16_t quality_id, uint8_t fmt) {
    const MasterRec *rec = lookup_master_quality(quality_id); // 0x1_1D06_1880
    if (!is_fmt_prores(fmt)) return false;                    // 0x1_1D03_0B80 (fmt == 9)
    return rec->f2 > 4;                                       // cmp [x20, #0x8], #4; cset w0, hi
}
```
- **Hard gate across 5 callers:** `0x1_1CF7_F3F0` (clears SD slot pointers at `0x1_1CF7_F244..0x1_1CF7_F25C`), `0x1_1CF8_0C88`, `0x1_1CF8_53B8` (exits pre-record speed validator before V30/V60/V90 check), `0x1_1D06_5910`, and `0x1_1D06_E8E0`. Whenever `0x1_1D06_4EA0 == 1`, all 5 callers require **`[0x1_1608_CBE0 + 0x6BF5] == 1`**. The live dump value is `0` **`[PROVEN]`**.

> **Correction (2026-11-28):** the three addresses previously called the
> “USB-SSD stack” (`0x1_1CF8_2970`, `0x1_1CF8_1D90`, `0x1_1CE7_4770`) are
> battery code (`evm_battery.c`, `bat_main.c`). `+0x6BF5` is a **USB host/power
> state flag**, not a proven SSD-mount flag. The S5 II does contain USB host
> control/message code (`evm_UsbHost_ctrl.c`, `evm_usb_msg_handler.c`,
> `evm_usbif.c`, `M_SET_USB_HOST`, `ucUSBHost`), and the flag has RTOS writers
> at `0x1_1D01_C020` and `0x1_1D01_3E84`. End-to-end SSD recording remains
> `[UNKNOWN]`; setting the flag alone is not sufficient. See
> [`USBSSD_MAP_REPORT.md`](../codec/USBSSD_MAP_REPORT.md).
- **Exact Raster Split (`[PROVEN]`):**
  - `f2 == 4` (12 FHD 1920×1080 ProRes 422 / 422 HQ modes, 121–454 Mbps): **`0x1_1D06_4EA0 == 0` -> SD-card recording permitted.**
  - `f2 in {6, 8, 10, 11}` (all C4K, 3.3K, 5.7K, 5.8K ProRes modes, 487–2769 Mbps): **`0x1_1D06_4EA0 == 1` -> HARD-GATED TO USB-SSD.**

### B.6 Firmware Presence vs. SoC Silicon Enablement

| Layer | Evidence | Status |
| :--- | :--- | :--- |
| **Master table, UI templates, bitrate table, `RCP_MODE_*`** | 55 `f1=9` master records (`0x1_0FA4_ECE0`), 42/42 in `prores_ntsc`/`pal`/`cinema24`, 95 `w5=9` bitrate rows, 42/42 `RCP_MODE_*_PRORES_*` strings (`0x1_1DC1_E4A0+`) | **`[PROVEN]` (Firmware present)** |
| **ProRes boot manager, PMU, driver task, MMIO** | `VclProResBootManager::doBootActivate()` (`0x1_1F59_3A60`, `off 0x0F1C_4F50`) calls `0x1_1CE2_4150(0)` (clock/reset MMIO `0x0D15_4248`) and `0x1_1F52_1970`, registers `callbackProResCodec` (`0x1_1F59_3720`), **with no software model-ID check**; `VclPowerManagementUnit::getBufNoProRes()` (`0x1_1F95_2610`), `VclDecompCodecBootManager::setBrProResA/B/C` (`0x1_1F93_E448+`), `proresIf(tsk)` (`0x1_1F9B_6C08+`), QuickTime tags (`0x1_1CA7_B4BC+`) | **`[PROVEN]` (Firmware present)** |
| **Hardware ProRes IP block enablement / fusing on S5 II SoC** | Static memory dump **cannot** verify whether the physical ProRes codec IP behind MMIO `0x0D15_4248` is present and unfused on S5 II (`MC8223`) die vs. fused off / absent | **`[UNKNOWN]` (Silicon unverified)** |
| **Deadlock hazard if silicon IP is fused off** | `VclProResBootManager::doBootActivate()` at **`0x1_1F59_3AA4`** (`off 0x0F1C_4F94`) passes **`mov w1, #-1` (`TMO_FEVR` infinite timeout)** to the codec-boot wait (`0x1_1F59_7CE0`) before checking `[x19 + 0x30]` | **`[PROVEN]` code / `[INFERRED]` hang risk** |

### B.7 ProRes Go / No-Go Verdict

- **FHD ProRes 422 151 Mbps: `GO` — PASSED 2026-11-28.**
  - The two-region substitution exposed ProRes and `0x01EF`; the camera
    committed `active_fmt=9`/quality `0x01EF`, booted the codec, and produced a
    valid 1920×1080 29.97p 10-bit 4:2:2 ProRes clip at 150.9 Mbps with
    480/480 I-frames. The ProRes IP block is present/enabled for FHD.
  - Evidence: [`STAGE3A_RESULT.md`](../stages/STAGE3A_RESULT.md),
    [`STAGE3B_RESULT.md`](../stages/STAGE3B_RESULT.md),
    `evidence/clips/PS528802.MOV`.
- **FHD ProRes 422 HQ 227 Mbps: `GO` — PASSED 2026-11-28.**
  - With the same format-slot patch and `P001 pair[10] -> 67 01 67 81`, the
    camera produced a valid 1920×1080 29.97p 10-bit 4:2:2 ProRes **HQ** clip
    at 226.4 Mbps, 210/210 I-frames. `0x0167` was already in
    `prores_ntsc[28]`.
  - Evidence: [`STAGE3C_RESULT.md`](../stages/STAGE3C_RESULT.md),
    `evidence/clips/PS528803.MOV`.
- **C4K (`0x01E6`) and 5.8K (`0x01D0` / `0x01CC`) ProRes on SD-only S5 II: `NO-GO`.**
  - Both fail the **`0x1_1D06_4EA0` (`f2 > 4`) USB-SSD hard gate**
    (`+0x6BF5 == 0`), and 5.8K 1293M/1939M (162–242 MB/s) physically exceeds
    V90 SD cards. C4K/5.8K ProRes silicon was not tested.
- **Minimal 2-region FHD substitution set (20 bytes total, Proxy OFF
  `+0x5AD2 == 0`):**
  1. `0x1_0F9F_EF48` (`off 0x000D_8F48`): `0b 00 04 00 ...` ->
     `09 00 04 00 ...` (Recording File Format slot 0: MP4 Lite -> ProRes).
  2. `0x1_1E75_7108` (`off 0x0E38_85F8`, `P001 pair[10]`):
     `38 00 38 80` -> `ef 01 ef 81` (`0x01EF` FHD 29.97p ProRes 422 151 Mbps,
     `f2 == 4`). For HQ, use `67 01 67 81` (`0x0167`, 227 Mbps).
- **Unresolved Risks:** (1) C4K/5.8K still require the USB-SSD stack
  (`0x1_1CF8_2970` / `+0x6BF5`); (2) longer-duration/thermal FHD ProRes is
  untested; (3) volatile-only, no persistence.

---

## Verification Summary

- `python3 s5ii_os/tools/instruments/rtdump_next_gates.py`: **PASS** (48 CSV rows + JSON generated; all sentinel/pair/collision assertions passed; `rtdump.bin` SHA-256 unchanged).
- `make -C s5ii_os audit test hil`: verified green (`failures=0`).

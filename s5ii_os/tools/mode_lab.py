#!/usr/bin/env python3
"""
Lumix S5 II (MC8223 FW 3.7) — Full-Width / Full-Height Mode & ISP Processing Lab (v7)
(s5ii_os/tools/mode_lab.py)

Rapid Python testbench for volatile RAM recording modes & ISP processing bypasses.
Once a mode is verified clean on live camera hardware, run:
    python3 s5ii_os/tools/mode_lab.py export-cpp <mode_id> --out ...
to generate the exact JSON patch entry ready for lightbulb-studio-desktop/assets/catalog/patches.json!

LIVE-SILICON VERIFIED BREAKTHROUGHS (v6.1 -> v7):
  - PROVEN ZERO-ERROR ON SD CARD (ffprobe + full ffmpeg decode = 0 errs!):
      * 6K XPan 48p 4:2:0 HEVC:  3840x1600 (12:5 DAR), unstretched, razor-sharp, full sensor width!
      * 3K OG 48p   4:2:0 HEVC:  2880x1920 (3:2 DAR),  zero seams, full sensor width + height!
      * FF 12-Bit 48p (422+420): 3840x2160 (16:9 DAR), full width 12-bit 2x2 readout!
  - v7 SURGICAL FIXES FROM SD-CARD FRAME ANALYSIS:
      1. FIXES `full_height_48p` (2560x1920) center vertical seam at x=1280 by adding the missing
         3.3K ISP scaler (0x11D2ACA28=3328 -> 2560, 0x11D2ACA30=2496 -> 1920), plus adds 50.00p!
      2. FIXES `3k_scope_hfr` & `3k_og_hfr` green-garbage / 2s watchdog by moving ALL HFR modes
         off unwired wl=NONE 4K HFR QIDs (0x008E..90, 0x00B3..B4) onto STOCK-WIRED FHD HFR QIDs
         (0x016F 119.88p & 0x00FB 100.00p, wl=P001/P002) with full FHD scaler + 2-slice TILE scaling!
      3. FIXES `6k_xpan_48p` high-res (4096x1728) & `sensor_xpan_48p` crop by patching asp=0,2,4,5
         in BOTH grp=2 (0x11EABF050..78) AND grp=5 (0x11EABF0F8..120)!
      4. DEFAULTS custom-dimension modes to proven-clean 10-bit HEVC 4:2:0 (eliminates H.264 4:2:2
         stop-hang & 0-byte .mdt files; pass `--with-422` to include H.264 4:2:2 for testing!).
      5. ADDS ALL NEW FULL-WIDTH / FULL-HEIGHT 30p+ MODES:
         - `6k_xpan_60p`  (drv=0x0B -> 3840x1600 @ 59.94p & 50.00p!)
         - `3k_og_60p`    (drv=0x07 -> 2880x1920 @ 59.94p & 50.00p!)
         - `6k_pano_48p`  (drv=0x17 12-bit 1x3 6064x1342 -> 3840x864 4.44:1 @ 48p!)
         - `2k_og_60p`    (drv=0x04 12-bit 3x3 2020x1352 -> 1920x1280 3:2 @ 59.94p & 50.00p!)
         - `2k_og_120p`   (drv=0x05 11-bit 3x3 2020x1352 -> 1920x1280 3:2 @ 119.88p & 100.00p!)

STRICT GUARDRAILS:
  - Volatile RAM as of now (battery pull = 100% stock).
  - ZERO commercial S5IIX entitlement bypasses (no ProRes, no All-I, no HDMI RAW).
  - Dry-run by default (requires --execute to write to live camera).
"""

from __future__ import annotations

import argparse
import json
import struct
import sys
import time
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple

SCRIPT_DIR = Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parent.parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

BACKUP_PATH = SCRIPT_DIR / ".mode_lab_backup.json"
RTDUMP_DIR = REPO_ROOT / "dumps" / "full_ram_dump_261MB_2026-11-28"

# Proven MC8223 FW 3.7 identity & guard anchors (verified against rtdump.bin)
MODEL_VA = 0x10F93601C
FW_VA = 0x10F936008
TDNR_NR10_VA = 0x10F883EA6
MODEL_EXPECTED = 0x0157
FW_LOW16_EXPECTED = 0x0374
TDNR_NR10_STOCK = 0xA680
UNCACHED_DELTA = 0x300000000

# Live active IMX410 sensor mode pointer (.bss) & active Rec Quality QIDs (NVRAM + RAM shadow)
IMX410_ACTIVE_PTR_VA = 0x1172B1220
ACTIVE_QID_VA = 0x10F81FB78
ACTIVE_MOV_QID_A_VA = 0x10F81FB7A
ACTIVE_MOV_QID_B_VA = 0x10F81FB7C
ACTIVE_MOV_QID_RAM_VA = 0x11609258E
IMX410_PTR_TO_INFO: Dict[int, Tuple[int, str]] = {
    0x11EAD94B0: (0x00, "6064x4040 14b 1x1 (Still)"),
    0x11EAD9570: (0x01, "6064x4040 12b 1x1 (FF 6K 24/30p)"),
    0x11EAD9630: (0x02, "4160x2190 12b 1x1"),
    0x11EAD96F0: (0x03, "4160x2190 11b 1x1"),
    0x11EAD9870: (0x04, "2020x1352 12b 3x3 (FF 2K OG 60p)"),
    0x11EAD9B70: (0x05, "2020x1352 11b 3x3 (FF 2K OG 120p)"),
    0x11EAD9C30: (0x06, "2020x676  11b 3x6 (LV 240p)"),
    0x11EAD9DB0: (0x07, "3032x2012 12b 2x2 (3K OG 60p, Full W+H!)"),
    0x11EADA170: (0x08, "3032x2012 11b 2x2 (3K OG 100p, Full W+H!)"),
    0x11EADA230: (0x09, "2020x336  11b 3x12"),
    0x11EADA2F0: (0x0A, "6064x4040 11b 1x1 (SH30 Still-Burst — NOT movie!)"),
    0x11EADA3B0: (0x0B, "6064x2360 11b 1x1 (6K XPan 48/60p, Full Width!)"),
    0x11EADA470: (0x0C, "4160x2772 12b 1x1 (APS-C 3.3K 4:3)"),
    0x11EADA530: (0x0D, "4160x2320 12b 1x1 (APS-C 4K/C4K 60p)"),
    0x11EADA5F0: (0x0E, "4160x2772 11b 1x1 (APS-C 4:3 11b)"),
    0x11EAD9930: (0x0F, "2020x960  11b 3x3"),
    0x11EAD99F0: (0x10, "2020x1164 11b 3x3 (FHD 120p 3x3)"),
    0x11EAD9AB0: (0x11, "2020x1146 11b 3x3"),
    0x11EAD9CF0: (0x12, "3032x1718 12b 2x2 (FF 12-bit 16:9 ~82fps!)"),
    0x11EAD9E70: (0x13, "3032x962  11b 2x2 (FF UltraScope 3.15:1 ~212fps!)"),
    0x11EAD9F30: (0x14, "3032x1152 11b 2x2 (3K Scope 120p, Full Width!)"),
    0x11EAD9FF0: (0x15, "3032x1122 11b 2x2"),
    0x11EADA0B0: (0x16, "3032x1186 11b 2x2 (FHD 120p 2x2, Full Width!)"),
    0x11EAD97B0: (0x17, "6064x1342 12b 1x3 (FF 6K Pano 4.5:1 ~104fps!)"),
}

# Proven op 0x66 cave & 16 KiB single-shot staging buffer in unused idle ring
CAVE_VA = 0x11FCF0000
HANDLER_VA = 0x11FCF02D0
HANDLER_STOCK = 0xAA0003E4
HANDLER_BRANCH = 0x17FFFF4C  # b 0x1_1FCF_0000
STAGE_CACHED = 0x1C8C04000
STAGE_MAGIC = 0x50415436     # "PAT6"
STAGE_DONE_OK = 0x50414F36   # "PAO6"
STAGE_MAX_BATCH = 1800
COMMIT_STUB_MAGIC = 0xD28AC6F0  # movz x16, #0x5637 ("V7", reads uncached 0x4C8C04000!)

# Appended Rec Quality UI & Whitelist ring staging (inside idle ring, well below 0x1C8C0F000)
UI_MOV_NTSC_STOCK = 0x10FA00338
UI_MOV_NTSC_BYTES = 0x4C0
UI_MOV_NTSC_PTR_VA = 0x11CB4AA68
UI_MOV_PAL_STOCK = 0x10FA00808
UI_MOV_PAL_BYTES = 0x2A0
UI_MOV_PAL_PTR_VA = 0x11CB4AA30

WL_P001_NTSC_STOCK = 0x11E7570E0
WL_P001_NTSC_BYTES = 332
WL_P001_PTR_VAS = (0x11D001B00, 0x11D001D50)
WL_P002_PAL_STOCK = 0x11E757230
WL_P002_PAL_BYTES = 212
WL_P002_PTR_VAS = (0x11D001AF0, 0x11D001D40)

RING_UI_NTSC_VA = 0x1C8C0C000
RING_WL_NTSC_VA = 0x1C8C0CA00
RING_UI_PAL_VA = 0x1C8C0D000
RING_WL_PAL_VA = 0x1C8C0DA00

# MenuDispSet APS-C -> FULL badge site (0x11CB4A2BC: stock csel w19, w1, w19, eq -> mov w19, w1)
MENU_FULL_BADGE_VA = 0x11CB4A2BC
MENU_FULL_BADGE_STOCK = 0x1A930033
MENU_FULL_BADGE_PATCH = 0x2A0103F3

# Complete 0x50-byte HEVC TILE entry table (+0x00=cols, +0x08=rows, +0x40=rects, +0x48=wh)
TILE_4K_ENTRY = 0x11DD0C858
TILE_4K_RECTS = 0x11DD14AE0
TILE_4K_WH = 0x11DD17030

TILE_C4K_ENTRY = 0x11DD0CC18
TILE_C4K_RECTS = 0x11DD14EA0
TILE_C4K_WH = 0x11DD17130

TILE_59K_ENTRY = 0x11DD0CCB8
TILE_59K_RECTS = 0x11DD15BC0
TILE_59K_WH = 0x11DD17450

TILE_6KOG_ENTRY = 0x11DD0CD58
TILE_6KOG_RECTS = 0x11DD15F80
TILE_6KOG_WH = 0x11DD17510

TILE_33KB_ENTRY = 0x11DD0CE48
TILE_33KB_RECTS = 0x11DD14900
TILE_33KB_WH = 0x11DD16F70

TILE_33KA_ENTRY = 0x11DD0D988
TILE_33KA_RECTS = 0x11DD147C0
TILE_33KA_WH = 0x11DD16F30

# 1-col multi-slice HEVC TILE entries
TILE_4K_1T_4R_ENTRY = 0x11DD0C7B8
TILE_4K_1T_4R_RECTS = 0x11DD13D20
TILE_4K_1T_8R_ENTRY = 0x11DD0CE98
TILE_4K_1T_8R_RECTS = 0x11DD14220
TILE_4K_1T_6R_ENTRY = 0x11DD0D258
TILE_4K_1T_6R_RECTS = 0x11DD14360
TILE_4K_1T_WH = 0x11DD17610

TILE_C4K_1T_8RB_ENTRY = 0x11DD0D168
TILE_C4K_1T_8RB_RECTS = 0x11DD13E60
TILE_C4K_1T_8R_ENTRY = 0x11DD0D118
TILE_C4K_1T_8R_RECTS = 0x11DD14400
TILE_C4K_1T_6R_ENTRY = 0x11DD0D1B8
TILE_C4K_1T_6R_RECTS = 0x11DD14540
TILE_C4K_1T_WH = 0x11DD176B0

TILE_33K_1T_4R_ENTRY = 0x11DD0D438
TILE_33K_1T_4R_RECTS = 0x11DD13BE0
TILE_33K_1T_8R_ENTRY = 0x11DD0D8E8
TILE_33K_1T_8R_RECTS = 0x11DD140E0
TILE_33K_1T_WH = 0x11DD175B0

# Stock-wired FHD HEVC TILE entries (1-col 4-row 2-slice & 1-slice — used by 0x016F 120p, 0x00FB 100p, 0x00FD 60p!)
TILE_FHD_1T_4RA_ENTRY = 0x11DD0C628   # 1-slice
TILE_FHD_1T_4RC_ENTRY = 0x11DD0D348   # 1-slice
TILE_FHD_1T_1SL_RECTS = 0x11DD13640
TILE_FHD_1T_4RB_ENTRY = 0x11DD0CDF8   # 2-slice (FHD 100/120p!)
TILE_FHD_1T_4RD_ENTRY = 0x11DD0D618   # 2-slice (FHD 100/120p!)
TILE_FHD_1T_2SL_RECTS = 0x11DD13FA0
TILE_FHD_1T_WH = 0x11DD16FD0

# Verified static photo-burst-only 66-byte zero-padded .rodata ROM slots (ZERO ring RAM pointers!)
ROM_SLOT_4K_COLS = 0x11DD1255E
ROM_SLOT_4K_ROWS4 = 0x11DD12E22
ROM_SLOT_4K_ROWS8 = 0x11DD12E64
ROM_SLOT_4K_ROWS6 = 0x11DD12F2A

ROM_SLOT_C4K_COLS = 0x11DD125E2
ROM_SLOT_C4K_ROWS4 = 0x11DD12F6C
ROM_SLOT_C4K_ROWS8 = 0x11DD130B6
ROM_SLOT_C4K_ROWS6 = 0x11DD130F8

ROM_SLOT_33K_COLS = 0x11DD12666
ROM_SLOT_33K_ROWS4 = 0x11DD1313A
ROM_SLOT_33K_ROWS8 = 0x11DD131BE

ROM_SLOT_6K_COLS = 0x11DD123D2
ROM_SLOT_6K_ROWS4 = 0x11DD13200
ROM_SLOT_59K_COLS = 0x11DD12414
ROM_SLOT_FHD_ROWS4 = 0x11DD13284

STOCK_ROWS_2304_4R = 0x11DD12D1A

# Assembled & verified 264-byte ARM64 v6.1 compact commit stub (live-silicon proven!):
#   - Distinct first word 0xD28AC6F0 (movz x16, #0x5637 "V7")
#   - Reads staging buffer via UNCACHED alias x9 = 0x4C8C04000 (0xF2C00089)
#   - Uses ic ialluis (0xD508711F) across ALL ARM64 cores!
COMMIT_STUB = bytes.fromhex(
    "f0c68ad2090088d20918b9f28900c0f22c0140b9cd868a522d08aa729f010d6b"
    "a10600543f0100b92f4100912d0d40b9ed010034ea4540b8eb4540b8ec4540b8"
    "2a00c0f22b00c0f2ec000034684540b8480100b92a7a0bd54a1100918c110051"
    "faffff17ad050051f2ffff172d0540b90e008052df010d6ba2010054ea4540b8"
    "eb4540b82a00c0f28a0000374b0100b92a7a0bd5040000144af97f924b010079"
    "2a7a0bd5ce050011f3ffff172c0940b90c0100360a5a80d2eaf9a3f22a00c0f2"
    "8b7c80520b40b5724b0100b92a7e0bd59f3b03d51f7108d59f3b03d5df3f03d5"
    "2e0d00b9cce689522c08aa722c0900b99f3f03d5e40300aa8b5a80d2ebf9a3f2"
    "2b00c0f260011fd6"
)

# Master Movie Sensor-Mode LUT @ 0x11EAB4C30
LUT_DRV_BASE = 0x11EAB4C30
LUT_SLOTS_APSC_4K60 = [30, 31, 32, 33, 66, 67, 68, 69]          # stock drv=0x0d (4160x2320 12b)
LUT_SLOTS_FF_6K = [10, 11, 12, 13, 34, 35, 36, 37]              # stock drv=0x01 (6064x4040 12b)
LUT_SLOTS_APSC_33K = [38, 39, 40, 41, 70, 71, 72, 73]           # stock drv=0x0c (4160x2772 12b)
LUT_SLOTS_FF_FHD60 = [42, 43, 44, 45]                           # stock drv=0x12 (3032x1718 12b 2x2)
LUT_SLOTS_HFR_120 = [50, 51, 54, 55, 57, 78, 79, 80, 81]        # 96/100/120p HFR slots (stock 0x16/0x10/0x14)

# IMX410 Movie-Proven Sensor Driver IDs (verified in 0x11EAB4C30 & 0x11EADA6B0!)
DRV_6K_12B = 0x01        # 6064x4040 12-bit 1x1 (~28.5 ms, 35 fps max)
DRV_2K_OG_12B = 0x04     # 2020x1352 12-bit 3x3 (Full W+H 60p!)
DRV_2K_OG_11B = 0x05     # 2020x1352 11-bit 3x3 (Full W+H 120p!)
DRV_3K_OG_12B = 0x07     # 3032x2012 12-bit 2x2 (~14.3 ms, 69 fps max) — Full W+H!
DRV_3K_OG_11B = 0x08     # 3032x2012 11-bit 2x2 (~9.65 ms, 103 fps max) — Full W+H 100p!
DRV_6K_SCOPE_11B = 0x0B  # 6064x2360 11-bit 1x1 (~11.3 ms, 88 fps max) — Full Width 48/50/60p!
DRV_FF_12B_169 = 0x12    # 3032x1718 12-bit 2x2 (~12.2 ms, 82 fps max) — Full Width 12-bit 16:9!
DRV_3K_ULTRA_180 = 0x13  # 3032x962  11-bit 2x2 (~4.7  ms, 212 fps max) — Full Width 3.15:1!
DRV_3K_SCOPE_120 = 0x14  # 3032x1152 11-bit 2x2 (~5.57 ms, 179 fps max) — Full Width 100/120p!
DRV_6K_PANO_12B = 0x17   # 6064x1342 12-bit 1x3 (~9.6  ms, 104 fps max) — Full Width 4.5:1!

# Live-View Aspect Ratio tables & inline code literal pools (ALL verified in rtdump.bin!)
LV_ASPECT_16_9_VA = 0x11EAC99F0
LV_MATCH_16_9_VA = 0x11EABEF14
LV_MATCH_17_9_VA = 0x11EABEF20
LV_POOL_16_9_VAS = (
    0x11D14E320, 0x11D14F818, 0x11D158438, 0x11D15BC30, 0x11D253020, 0x11D2F5770,
)
LV_POOL_17_9_VAS = (0x11D2F5760, 0x11D328800)

# Venus VCL sizing switch (0x11F537130..0x11F5374C0)
VCL_2160_A_VA = 0x11F5372C4  # mov w5, #2160
VCL_3840_B_VA = 0x11F537400  # mov w6, #3840
VCL_2160_B_VA = 0x11F53740C  # mov w5, #2160
VCL_4096_B_VA = 0x11F53741C  # mov w6, #4096
VCL_3328_VA = 0x11F5374A8    # mov w6, #3328
VCL_2496_VA = 0x11F5374B4    # mov w5, #2496

# Surgical per-QID (desc_va, slices, hdr_slot_va, codec) sets — strictly LongGOP ONLY!
C4K_48P_DESCS = [
    (0x11DC3A4C8, 1, 0x11DD0B0D0, 2),  # QID 0x00A6: C4K 48.00p 4:2:2 H.264
    (0x11DC3A588, 2, 0x11DD088C8, 1),  # QID 0x0094: C4K 48.00p 4:2:0 HEVC 2-sl
    (0x11DC3A528, 1, 0x11DD08DD8, 1),  # QID 0x0094: C4K 48.00p 4:2:0 HEVC 1-sl
]
UHD4K_48P_DESCS = [
    (0x11DC35DE8, 1, 0x11DD0B1F0, 2),  # QID 0x00CD: 4K 48.00p 4:2:2 H.264
    (0x11DC35EA8, 2, 0x11DD088F8, 1),  # QID 0x00B8: 4K 48.00p 4:2:0 HEVC 2-sl
    (0x11DC35E48, 1, 0x11DD08E50, 1),  # QID 0x00B8: 4K 48.00p 4:2:0 HEVC 1-sl
]
UHD4K_50_60P_DESCS = [
    (0x11DC373A8, 2, 0x11DD08358, 1),  # QID 0x00B5: 4K 59.94p 4:2:0 HEVC 2-sl
    (0x11DC368C8, 2, 0x11DD08370, 1),  # QID 0x00B6: 4K 50.00p 4:2:0 HEVC 2-sl
    (0x11DC37408, 3, 0x11DD09300, 1),  # QID 0x00B5: 4K 59.94p 4:2:0 HEVC 3-sl
    (0x11DC36928, 3, 0x11DD09318, 1),  # QID 0x00B6: 4K 50.00p 4:2:0 HEVC 3-sl
]
ANAM33K_48_50P_DESCS = [
    (0x11DC316A8, 1, 0x11DD0B640, 2),  # QID 0x00E7: 3.3K 48.00p 4:2:2 H.264
    (0x11DC31708, 2, 0x11DD08958, 1),  # QID 0x00DB: 3.3K 48.00p 4:2:0 HEVC 2-sl
    (0x11DC319A8, 2, 0x11DD08940, 1),  # QID 0x00D9: 3.3K 50.00p 4:2:0 HEVC 2-sl
]
FHD_HFR_WIRED_DESCS = [
    (0x11DC2CEA8, 2, 0x11DD09528, 1),  # QID 0x016F: FHD 119.88p 4:2:0 10-bit HEVC (wl=P001!)
    (0x11DC262A8, 2, 0x11DD09510, 1),  # FHD 120.00p 4:2:0 HEVC
    (0x11DC260C8, 2, 0x11DD08868, 1),  # QID 0x00FB: FHD 100.00p 4:2:0 10-bit HEVC (wl=P002!)
    (0x11DC2CD88, 2, 0x11DD09540, 1),  # FHD 100p alt 4:2:0 HEVC
    (0x11DC25EE8, 2, 0x11DD08880, 1),  # FHD 95.90p 4:2:0 HEVC
]
FHD_50_60P_DESCS = [
    (0x11DC2C968, 1, 0x11DD09018, 1),  # QID 0x00FD: FHD 59.94p 4:2:0 10-bit HEVC (100M)
    (0x11DC2B3A8, 1, 0x11DD09030, 1),  # QID 0x00FE: FHD 50.00p 4:2:0 10-bit HEVC (100M)
]
OG6K_24P_DESCS = [
    (0x11DC3F868, 2, 0x11DD087A8, 1),  # QID 0x013B: 6K OG 24.00p 4:2:0 HEVC
    (0x11DC3F808, 2, 0x11DD087C0, 1),
]
WIDE59K_24P_DESCS = [
    (0x11DC3F208, 2, 0x11DD08850, 1),  # QID 0x013F: 5.9K 24.00p 4:2:0 HEVC
    (0x11DC3F2C8, 2, 0x11DD08838, 1),
]

# Stock LongGOP ROM HDR structs (ZERO All-I! Verified +0x04 == 3 LongGOP in rtdump.bin!)
HEVC_LONGGOP_HDR: Dict[int, int] = {
    72: 0x11DC22848, 100: 0x11DC226A8, 150: 0x11DC22718, 200: 0x11DC22768, 300: 0x11DC227C8,
}
H264_LONGGOP_HDR: Dict[int, int] = {
    100: 0x11DC22958, 150: 0x11DC229B8, 200: 0x11DC229C8,
}
BITRATE_PRESETS: Dict[str, Optional[int]] = {
    "low": 100, "med": 150, "stock": None, "high": 300,
}

ISP_CROP_GRP1_VAS = [0x11EABF018 + i * 8 for i in range(7)]
ISP_CROP_GRP2_XPAN_VAS = [0x11EABF050, 0x11EABF060, 0x11EABF070, 0x11EABF078]
ISP_CROP_GRP5_XPAN_VAS = [0x11EABF0F8, 0x11EABF108, 0x11EABF118, 0x11EABF120]


def _enc_movz(rd: int, imm16: int) -> int:
    return 0x52800000 | ((imm16 & 0xFFFF) << 5) | (rd & 31)


def _enc_movz_w0(imm16: int) -> int:
    return _enc_movz(0, imm16)


def _utf16_diff(va: int, stock_str: str, new_str: str) -> List[Dict[str, Any]]:
    if len(new_str) > len(stock_str):
        raise ValueError(f"Label too long: {new_str!r} ({len(new_str)}) > {stock_str!r} ({len(stock_str)})")
    out = []
    for i in range(len(new_str) + 1):
        sv = ord(stock_str[i]) if i < len(stock_str) else 0
        nv = ord(new_str[i]) if i < len(new_str) else 0
        if sv != nv:
            out.append({"kind": "dram16", "addr": va + i * 2, "stock": sv, "val": nv})
    return out


def _rom_u16_array_ops(slot_va: int, values: List[int]) -> List[Dict[str, Any]]:
    return [{"kind": "dram16", "addr": slot_va + i * 2, "val": v} for i, v in enumerate(values)]


def _ptr64_ops(entry_va: int, target_va: int) -> List[Dict[str, Any]]:
    return [
        {"kind": "dram32", "addr": entry_va, "val": target_va & 0xFFFFFFFF},
        {"kind": "dram32", "addr": entry_va + 4, "val": (target_va >> 32) & 0xFFFFFFFF},
    ]


def _balanced_ctu_rows(h: int, n_rows: int) -> List[int]:
    ctu_h = (h + 31) // 32
    q, rem = divmod(ctu_h, n_rows)
    return [n_rows] + [q + (1 if i < rem else 0) for i in range(n_rows - 1)]


def _tile2_ops(tile_va: int, w: int, h: int, w0: int, w1: int) -> List[Dict[str, Any]]:
    return [
        {"kind": "dram32", "addr": tile_va + 0x18, "val": w0},
        {"kind": "dram32", "addr": tile_va + 0x1C, "val": h},
        {"kind": "dram32", "addr": tile_va + 0x20, "val": w},
        {"kind": "dram32", "addr": tile_va + 0x24, "val": h},
        {"kind": "dram32", "addr": tile_va + 0x38, "val": w0},
        {"kind": "dram32", "addr": tile_va + 0x40, "val": w1},
        {"kind": "dram32", "addr": tile_va + 0x44, "val": h},
        {"kind": "dram32", "addr": tile_va + 0x48, "val": w},
        {"kind": "dram32", "addr": tile_va + 0x4C, "val": h},
    ]


def _tile2_full_ops(
    entry_va: int, rects_va: int, wh_va: int, w: int, h: int, w0: int, w1: int,
    rom_cols_va: Optional[int] = None, rom_rows4_va: Optional[int] = None, stock_rows4_va: Optional[int] = None,
) -> List[Dict[str, Any]]:
    ops = _tile2_ops(rects_va, w, h, w0, w1)
    ops.extend([
        {"kind": "dram32", "addr": wh_va + 0x00, "val": w0},
        {"kind": "dram32", "addr": wh_va + 0x04, "val": h},
        {"kind": "dram32", "addr": wh_va + 0x08, "val": w1},
        {"kind": "dram32", "addr": wh_va + 0x0C, "val": h},
    ])
    if rom_cols_va is not None:
        ops.extend(_rom_u16_array_ops(rom_cols_va, [2, w0 // 32]))
        ops.extend(_ptr64_ops(entry_va + 0x00, rom_cols_va))
    if stock_rows4_va is not None:
        ops.extend(_ptr64_ops(entry_va + 0x08, stock_rows4_va))
    elif rom_rows4_va is not None:
        ops.extend(_rom_u16_array_ops(rom_rows4_va, _balanced_ctu_rows(h, 4)))
        ops.extend(_ptr64_ops(entry_va + 0x08, rom_rows4_va))
    return ops


def _tile1_1sl_ops(
    entry_va: int, rects_va: int, wh_va: int, w: int, h: int, n_rows: int, rom_rows_va: int,
) -> List[Dict[str, Any]]:
    ops = [
        {"kind": "dram32", "addr": rects_va + 0x18, "val": w},
        {"kind": "dram32", "addr": rects_va + 0x1C, "val": h},
        {"kind": "dram32", "addr": rects_va + 0x20, "val": w},
        {"kind": "dram32", "addr": rects_va + 0x24, "val": h},
        {"kind": "dram32", "addr": wh_va + 0x00, "val": w},
        {"kind": "dram32", "addr": wh_va + 0x04, "val": h},
    ]
    ops.extend(_rom_u16_array_ops(rom_rows_va, _balanced_ctu_rows(h, n_rows)))
    ops.extend(_ptr64_ops(entry_va + 0x08, rom_rows_va))
    return ops


def _tile1_2sl_ops(
    entry_va: int, rects_va: int, wh_va: int, w: int, h: int, rom_rows_va: int, n_rows: int = 8,
) -> List[Dict[str, Any]]:
    """Sync 1-col 2-slice HEVC TILE entry (n_rows=8 for 4K/C4K/33K; n_rows=4 for FHD HFR!)."""
    rows = _balanced_ctu_rows(h, n_rows)
    half = n_rows // 2
    s0_h = sum(rows[1:1 + half]) * 32
    s1_h = h - s0_h
    ops = [
        {"kind": "dram32", "addr": rects_va + 0x18, "val": w},
        {"kind": "dram32", "addr": rects_va + 0x1C, "val": s0_h},
        {"kind": "dram32", "addr": rects_va + 0x20, "val": w},
        {"kind": "dram32", "addr": rects_va + 0x24, "val": h},
        {"kind": "dram32", "addr": rects_va + 0x3C, "val": s0_h},
        {"kind": "dram32", "addr": rects_va + 0x40, "val": w},
        {"kind": "dram32", "addr": rects_va + 0x44, "val": s1_h},
        {"kind": "dram32", "addr": rects_va + 0x48, "val": w},
        {"kind": "dram32", "addr": rects_va + 0x4C, "val": h},
        {"kind": "dram32", "addr": wh_va + 0x00, "val": w},
        {"kind": "dram32", "addr": wh_va + 0x04, "val": h},
    ]
    ops.extend(_rom_u16_array_ops(rom_rows_va, rows))
    ops.extend(_ptr64_ops(entry_va + 0x08, rom_rows_va))
    return ops


def _tile1_3sl_ops(
    entry_va: int, rects_va: int, wh_va: int, w: int, h: int, rom_rows6_va: int,
) -> List[Dict[str, Any]]:
    rows6 = _balanced_ctu_rows(h, 6)
    s0_h = sum(rows6[1:3]) * 32
    s1_h = sum(rows6[3:5]) * 32
    s2_y = s0_h + s1_h
    s2_h = h - s2_y
    ops = [
        {"kind": "dram32", "addr": rects_va + 0x18, "val": w},
        {"kind": "dram32", "addr": rects_va + 0x1C, "val": s0_h},
        {"kind": "dram32", "addr": rects_va + 0x20, "val": w},
        {"kind": "dram32", "addr": rects_va + 0x24, "val": h},
        {"kind": "dram32", "addr": rects_va + 0x3C, "val": s0_h},
        {"kind": "dram32", "addr": rects_va + 0x40, "val": w},
        {"kind": "dram32", "addr": rects_va + 0x44, "val": s1_h},
        {"kind": "dram32", "addr": rects_va + 0x48, "val": w},
        {"kind": "dram32", "addr": rects_va + 0x4C, "val": h},
        {"kind": "dram32", "addr": rects_va + 0x64, "val": s2_y},
        {"kind": "dram32", "addr": rects_va + 0x68, "val": w},
        {"kind": "dram32", "addr": rects_va + 0x6C, "val": s2_h},
        {"kind": "dram32", "addr": rects_va + 0x70, "val": w},
        {"kind": "dram32", "addr": rects_va + 0x74, "val": h},
        {"kind": "dram32", "addr": wh_va + 0x00, "val": w},
        {"kind": "dram32", "addr": wh_va + 0x04, "val": h},
    ]
    ops.extend(_rom_u16_array_ops(rom_rows6_va, rows6))
    ops.extend(_ptr64_ops(entry_va + 0x08, rom_rows6_va))
    return ops


def _desc_dim_ops(
    desc_va: int, w: int, h: int, slices: int = 2,
    hdr_slot_va: Optional[int] = None, codec: int = 1, bitrate_mbps: Optional[int] = None,
) -> List[Dict[str, Any]]:
    mb_w = w >> 4
    mb_h = (h + 15) >> 4
    if slices == 1:
        s0, s1, mbs = mb_h, 0, 0
    elif slices == 3:
        s0 = mb_h // 3
        s1 = s0
        mbs = mb_w * s0
    else:
        s0 = mb_h // 2
        s1 = mb_h - s0
        mbs = mb_w * s0
    ops: List[Dict[str, Any]] = [
        {"kind": "dram32", "addr": desc_va + 0x04, "val": w},
        {"kind": "dram32", "addr": desc_va + 0x08, "val": h},
        {"kind": "dram32", "addr": desc_va + 0x40, "val": s0},
        {"kind": "dram32", "addr": desc_va + 0x48, "val": s1},
        {"kind": "dram32", "addr": desc_va + 0x4C, "val": mbs},
    ]
    if bitrate_mbps is not None:
        bps = bitrate_mbps * 1_000_000
        kbps = bitrate_mbps * 1_000
        ops.append({"kind": "dram32", "addr": desc_va + 0x2C, "val": bps})
        ops.append({"kind": "dram32", "addr": desc_va + 0x30, "val": kbps})
        if hdr_slot_va is not None:
            hdr_va = (HEVC_LONGGOP_HDR if codec == 1 else H264_LONGGOP_HDR).get(bitrate_mbps)
            if hdr_va is not None:
                ops.extend(_ptr64_ops(hdr_slot_va, hdr_va))
    return ops


def _lut_ops(slots: List[int], new_drv: int) -> List[Dict[str, Any]]:
    return [{"kind": "dram32", "addr": LUT_DRV_BASE + s * 4, "val": new_drv} for s in slots]


def _crop_pair(va: int, w: int, h: int) -> List[Dict[str, Any]]:
    return [{"kind": "dram32", "addr": va, "val": w}, {"kind": "dram32", "addr": va + 4, "val": h}]


def _lv_aspect_ops(
    asp_w: int, asp_h: int, c4k_w: Optional[int] = None, c4k_h: Optional[int] = None,
    route_xpan: bool = False, route_3_2: bool = False,
) -> List[Dict[str, Any]]:
    cw = c4k_w if c4k_w is not None else asp_w
    ch = c4k_h if c4k_h is not None else asp_h
    ops: List[Dict[str, Any]] = [
        {"kind": "dram32", "addr": LV_ASPECT_16_9_VA, "val": asp_w},
        {"kind": "dram32", "addr": LV_ASPECT_16_9_VA + 4, "val": asp_h},
        {"kind": "dram16", "addr": LV_MATCH_16_9_VA, "val": asp_w},
        {"kind": "dram16", "addr": LV_MATCH_16_9_VA + 2, "val": asp_h},
        {"kind": "dram16", "addr": LV_MATCH_17_9_VA, "val": cw},
        {"kind": "dram16", "addr": LV_MATCH_17_9_VA + 2, "val": ch},
    ]
    for pva in LV_POOL_16_9_VAS:
        ops.append({"kind": "code32", "addr": pva, "stock": 16, "val": asp_w})
        ops.append({"kind": "code32", "addr": pva + 4, "stock": 9, "val": asp_h})
    for pva in LV_POOL_17_9_VAS:
        ops.append({"kind": "code32", "addr": pva, "stock": 256, "val": cw})
        ops.append({"kind": "code32", "addr": pva + 4, "stock": 135, "val": ch})
    if route_xpan:
        ops.append({"kind": "dram16", "addr": LV_MATCH_16_9_VA + 4, "val": 0x0900})
        ops.append({"kind": "dram16", "addr": LV_MATCH_17_9_VA + 4, "val": 0x0900})
    elif route_3_2:
        ops.append({"kind": "dram16", "addr": LV_MATCH_16_9_VA + 4, "val": 0x0200})
    return ops


def _fhd_scaler_and_tile_ops(w: int, h: int, lv_h: Optional[int] = None) -> List[Dict[str, Any]]:
    """Patch ALL FHD ISP scaler + 1-col 4-row 2-slice & 1-slice TILE entries in static .rodata!"""
    ops: List[Dict[str, Any]] = [
        {"kind": "code32", "addr": 0x11CE59E08, "stock": 0x5280F000, "val": _enc_movz_w0(w)},
        {"kind": "code32", "addr": 0x11CE59E10, "stock": 0x52808700, "val": _enc_movz_w0(h)},
        {"kind": "code32", "addr": 0x11D153B84, "stock": 0x5280F004, "val": _enc_movz(4, w)},
        {"kind": "code32", "addr": 0x11D153B88, "stock": 0x52808700, "val": _enc_movz_w0(h)},
        {"kind": "code32", "addr": 0x11D2ACDBC, "stock": 0x5280F013, "val": _enc_movz(19, w)},
        {"kind": "code32", "addr": 0x11D2ACDB8, "stock": 0x52808717, "val": _enc_movz(23, h)},
        *_tile1_2sl_ops(TILE_FHD_1T_4RB_ENTRY, TILE_FHD_1T_2SL_RECTS, TILE_FHD_1T_WH, w, h, ROM_SLOT_FHD_ROWS4, n_rows=4),
        *_tile1_2sl_ops(TILE_FHD_1T_4RD_ENTRY, TILE_FHD_1T_2SL_RECTS, TILE_FHD_1T_WH, w, h, ROM_SLOT_FHD_ROWS4, n_rows=4),
        *_tile1_1sl_ops(TILE_FHD_1T_4RA_ENTRY, TILE_FHD_1T_1SL_RECTS, TILE_FHD_1T_WH, w, h, 4, ROM_SLOT_FHD_ROWS4),
        *_tile1_1sl_ops(TILE_FHD_1T_4RC_ENTRY, TILE_FHD_1T_1SL_RECTS, TILE_FHD_1T_WH, w, h, 4, ROM_SLOT_FHD_ROWS4),
    ]
    if lv_h is not None:
        ops.append({"kind": "code32", "addr": 0x11D153DAC, "stock": 0x52808700, "val": _enc_movz_w0(lv_h)})
    return ops


def _full_badge_op() -> Dict[str, Any]:
    return {
        "kind": "code32", "addr": MENU_FULL_BADGE_VA,
        "stock": MENU_FULL_BADGE_STOCK, "val": MENU_FULL_BADGE_PATCH,
    }


def _dedup_ops(ops: List[Dict[str, Any]]) -> List[Dict[str, Any]]:
    seen: Dict[Tuple[str, int], Dict[str, Any]] = {}
    for op in ops:
        seen[(op["kind"], op["addr"])] = op
    return list(seen.values())


def build_modes(bitrate: str = "stock", with_422: bool = False) -> Dict[str, Dict[str, Any]]:
    """
    Full-Width / Full-Height S5 II experimental modes (zero crop modes!).
    Custom-dimension modes default to silicon-proven 10-bit HEVC 4:2:0 (zero .mdt hangs);
    pass with_422=True to also append experimental H.264 4:2:2 entries.
    """
    if bitrate not in BITRATE_PRESETS:
        raise ValueError(f"Invalid bitrate preset {bitrate!r}; choose from {list(BITRATE_PRESETS)}")
    br = BITRATE_PRESETS[bitrate]
    br_tag = f" [{br}M LongGOP]" if br else ""

    modes: Dict[str, Dict[str, Any]] = {
        "sensor_xpan_48p": {
            "id": "lab_sensor_xpan_48p",
            "name": f"BASELINE Sensor-Only Full-Width XPan 48p (4:2:0 + 4:2:2){br_tag}",
            "group": "REC MODES",
            "sensor": "drv=0x0B (6064x2360 11-bit 1x1, ~11.3ms — zero-crop baseline!)",
            "target_slot": "Appended: 'FF 6K-SW 4K XPAN 48.0p' (0x0094 4:2:0 + 0x00A6 4:2:2)",
            "desc": "FIXED crop (patches asp=0,2,4,5 in grp2+grp5) — full-width 6064x2360 baseline with ZERO encoder edits",
            "append_qids": [0x0094, 0x00A6],
            "probe": {"kind": "dram32", "addr": LUT_DRV_BASE + 30 * 4, "stock": 0x0D, "val": DRV_6K_SCOPE_11B},
            "ops": _dedup_ops([
                *_lut_ops(LUT_SLOTS_APSC_4K60, DRV_6K_SCOPE_11B),
                *[op for va in (ISP_CROP_GRP2_XPAN_VAS + ISP_CROP_GRP5_XPAN_VAS) for op in _crop_pair(va, 5952, 2208)],
                *_lv_aspect_ops(65, 24, route_xpan=True),
                {"kind": "code32", "addr": 0x11D153D54, "stock": 0x52807E80, "val": _enc_movz_w0(712)},
                {"kind": "code32", "addr": 0x11D153DAC, "stock": 0x52808700, "val": _enc_movz_w0(712)},
                _full_badge_op(),
                *_utf16_diff(0x11F2007A0, "4096x2160(17:9),48.00p", "FF 6K-SW 4K XPAN 48.0p"),
            ]),
        },
        "ff_12bit_48p": {
            "id": "lab_ff_12bit_48p",
            "name": f"PROVEN: FF 12-Bit 16:9 48p (Full-Width 2x2 -> 4K 4:2:0 + 4:2:2!){br_tag}",
            "group": "REC MODES",
            "sensor": "drv=0x12 (3032x1718 12-bit 2x2, ~12.2ms, 82fps max — SILICON-PROVEN BOTH 420 & 422!)",
            "target_slot": "Appended: 'FF12b 4K 16:9 48.00p' (0x00B8 4:2:0 + 0x00CD 4:2:2)",
            "desc": "SILICON-PROVEN clean 3840x2160 48p in BOTH 10-bit HEVC 4:2:0 and 10-bit H.264 4:2:2 (zero crop!)",
            "append_qids": [0x00B8, 0x00CD],
            "probe": {"kind": "dram32", "addr": LUT_DRV_BASE + 30 * 4, "stock": 0x0D, "val": DRV_FF_12B_169},
            "ops": _dedup_ops([
                *_lut_ops(LUT_SLOTS_APSC_4K60, DRV_FF_12B_169),
                *_crop_pair(0x11EABF060, 5952, 3348),
                *_crop_pair(0x11EABF108, 5952, 3348),
                *(
                    [op for d, sl, hs, co in UHD4K_48P_DESCS for op in _desc_dim_ops(d, 3840, 2160, sl, hs, co, br)]
                    if br is not None else []
                ),
                _full_badge_op(),
                *_utf16_diff(0x11F200830, "3840x2160(16:9),48.00p", "FF12b 4K 16:9 48.00p"),
            ]),
        },
        "6k_xpan_48p": {
            "id": "lab_6k_xpan_48p",
            "name": f"PROVEN: 6K XPan 48p (3840x1600 & 4096x1728 12:5/2.37:1 HEVC!){br_tag}",
            "group": "REC MODES",
            "sensor": "drv=0x0B (6064x2360 11-bit 1x1, ~11.3ms — 3840x1600 SILICON-PROVEN RAZOR SHARP!)",
            "target_slot": "Appended: 'FF 3840x1600 XPAN 48p' (0x00B8 420) & 'FF 4096x1728 XPAN 48p' (0x0094 420)",
            "desc": "3840x1600 4:2:0 PROVEN zero-error unstretched 12:5 on SD! v7 fixes 4096x1728 crop (asp=0,2,4,5 grp2+5)!",
            "append_qids": [0x00B8, 0x0094] + ([0x00CD, 0x00A6] if with_422 else []),
            "probe": {"kind": "dram32", "addr": LUT_DRV_BASE + 30 * 4, "stock": 0x0D, "val": DRV_6K_SCOPE_11B},
            "ops": _dedup_ops([
                *_lut_ops(LUT_SLOTS_APSC_4K60, DRV_6K_SCOPE_11B),
                *[op for va in (ISP_CROP_GRP2_XPAN_VAS + ISP_CROP_GRP5_XPAN_VAS) for op in _crop_pair(va, 5952, 2208)],
                *_lv_aspect_ops(12, 5, c4k_w=64, c4k_h=27, route_xpan=True),
                {"kind": "code32", "addr": 0x11CE59EC0, "stock": 0x52810E00, "val": _enc_movz_w0(1728)},
                {"kind": "code32", "addr": 0x11CE59E58, "stock": 0x52810E00, "val": _enc_movz_w0(1600)},
                {"kind": "code32", "addr": 0x11D153D44, "stock": 0x52810E00, "val": _enc_movz_w0(1728)},
                {"kind": "code32", "addr": 0x11D153D54, "stock": 0x52807E80, "val": _enc_movz_w0(800)},
                {"kind": "code32", "addr": 0x11D153D9C, "stock": 0x52810E00, "val": _enc_movz_w0(1600)},
                {"kind": "code32", "addr": 0x11D153DAC, "stock": 0x52808700, "val": _enc_movz_w0(800)},
                {"kind": "code32", "addr": 0x11D2ACAEC, "stock": 0x52810E17, "val": _enc_movz(23, 1728)},
                {"kind": "code32", "addr": 0x11D2ACC3C, "stock": 0x52810E00, "val": _enc_movz_w0(1600)},
                {"kind": "code32", "addr": 0x11D2AEA20, "stock": 0x52810E00, "val": _enc_movz_w0(1600)},
                {"kind": "code32", "addr": 0x11D157B34, "stock": 0x52810E00, "val": _enc_movz_w0(1600)},
                {"kind": "code32", "addr": 0x11D15AF50, "stock": 0x52810E00, "val": _enc_movz_w0(1600)},
                {"kind": "code32", "addr": VCL_2160_A_VA, "stock": 0x52810E05, "val": _enc_movz(5, 1600)},
                {"kind": "code32", "addr": VCL_2160_B_VA, "stock": 0x52810E05, "val": _enc_movz(5, 1600)},
                *[op for d, sl, hs, co in C4K_48P_DESCS for op in _desc_dim_ops(d, 4096, 1728, sl, hs, co, br)],
                *[op for d, sl, hs, co in UHD4K_48P_DESCS for op in _desc_dim_ops(d, 3840, 1600, sl, hs, co, br)],
                *_tile2_full_ops(TILE_C4K_ENTRY, TILE_C4K_RECTS, TILE_C4K_WH, 4096, 1728, 2048, 2048, rom_rows4_va=ROM_SLOT_C4K_ROWS4),
                *_tile1_2sl_ops(TILE_C4K_1T_8R_ENTRY, TILE_C4K_1T_8R_RECTS, TILE_C4K_1T_WH, 4096, 1728, ROM_SLOT_C4K_ROWS8),
                *_tile1_1sl_ops(TILE_C4K_1T_8RB_ENTRY, TILE_C4K_1T_8RB_RECTS, TILE_C4K_1T_WH, 4096, 1728, 8, ROM_SLOT_C4K_ROWS8),
                *_tile2_full_ops(TILE_4K_ENTRY, TILE_4K_RECTS, TILE_4K_WH, 3840, 1600, 1920, 1920, rom_rows4_va=ROM_SLOT_4K_ROWS4),
                *_tile1_2sl_ops(TILE_4K_1T_8R_ENTRY, TILE_4K_1T_8R_RECTS, TILE_4K_1T_WH, 3840, 1600, ROM_SLOT_4K_ROWS8),
                *_tile1_1sl_ops(TILE_4K_1T_4R_ENTRY, TILE_4K_1T_4R_RECTS, TILE_4K_1T_WH, 3840, 1600, 4, ROM_SLOT_4K_ROWS4),
                _full_badge_op(),
                *_utf16_diff(0x11F2007A0, "4096x2160(17:9),48.00p", "FF 4096x1728 XPAN 48p"),
                *_utf16_diff(0x11F200830, "3840x2160(16:9),48.00p", "FF 3840x1600 XPAN 48p"),
            ]),
        },
        "6k_xpan_60p": {
            "id": "lab_6k_xpan_60p",
            "name": f"NEW: 6K XPan 59.94p & 50p (3840x1600 Full-Width HEVC!){br_tag}",
            "group": "REC MODES",
            "sensor": "drv=0x0B (6064x2360 11-bit 1x1, ~11.3ms = 88fps max — plenty of headroom for 60p!)",
            "target_slot": "Appended bottom: 4K 59.94p (0x00B5) & 50.00p (0x00B6) 4:2:0 HEVC -> 3840x1600!",
            "desc": "Uses the exact silicon-proven 3840x1600 recipe pushed to 59.94p & 50.00p (0x00B5/0x00B6 4:2:0 HEVC)!",
            "append_qids": [0x00B5, 0x00B6],
            "probe": {"kind": "dram32", "addr": LUT_DRV_BASE + 30 * 4, "stock": 0x0D, "val": DRV_6K_SCOPE_11B},
            "ops": _dedup_ops([
                *_lut_ops(LUT_SLOTS_APSC_4K60, DRV_6K_SCOPE_11B),
                *[op for va in (ISP_CROP_GRP2_XPAN_VAS + ISP_CROP_GRP5_XPAN_VAS) for op in _crop_pair(va, 5952, 2208)],
                *_lv_aspect_ops(12, 5, route_xpan=True),
                {"kind": "code32", "addr": 0x11CE59E58, "stock": 0x52810E00, "val": _enc_movz_w0(1600)},
                {"kind": "code32", "addr": 0x11D153D9C, "stock": 0x52810E00, "val": _enc_movz_w0(1600)},
                {"kind": "code32", "addr": 0x11D153DAC, "stock": 0x52808700, "val": _enc_movz_w0(800)},
                {"kind": "code32", "addr": 0x11D2ACC3C, "stock": 0x52810E00, "val": _enc_movz_w0(1600)},
                {"kind": "code32", "addr": 0x11D2AEA20, "stock": 0x52810E00, "val": _enc_movz_w0(1600)},
                {"kind": "code32", "addr": 0x11D157B34, "stock": 0x52810E00, "val": _enc_movz_w0(1600)},
                {"kind": "code32", "addr": 0x11D15AF50, "stock": 0x52810E00, "val": _enc_movz_w0(1600)},
                {"kind": "code32", "addr": VCL_2160_A_VA, "stock": 0x52810E05, "val": _enc_movz(5, 1600)},
                {"kind": "code32", "addr": VCL_2160_B_VA, "stock": 0x52810E05, "val": _enc_movz(5, 1600)},
                *[op for d, sl, hs, co in UHD4K_50_60P_DESCS for op in _desc_dim_ops(d, 3840, 1600, sl, hs, co, br)],
                *_tile2_full_ops(TILE_4K_ENTRY, TILE_4K_RECTS, TILE_4K_WH, 3840, 1600, 1920, 1920, rom_rows4_va=ROM_SLOT_4K_ROWS4),
                *_tile1_2sl_ops(TILE_4K_1T_8R_ENTRY, TILE_4K_1T_8R_RECTS, TILE_4K_1T_WH, 3840, 1600, ROM_SLOT_4K_ROWS8),
                *_tile1_3sl_ops(TILE_4K_1T_6R_ENTRY, TILE_4K_1T_6R_RECTS, TILE_4K_1T_WH, 3840, 1600, ROM_SLOT_4K_ROWS6),
                *_tile1_1sl_ops(TILE_4K_1T_4R_ENTRY, TILE_4K_1T_4R_RECTS, TILE_4K_1T_WH, 3840, 1600, 4, ROM_SLOT_4K_ROWS4),
                _full_badge_op(),
            ]),
        },
        "6k_xpan_24p": {
            "id": "lab_6k_xpan_24p",
            "name": f"6K XPan 24p (5952x2304 Full Width 4:2:0){br_tag}",
            "group": "REC MODES",
            "sensor": "drv=0x0B (6064x2360 11-bit 1x1, ~11.3ms)",
            "target_slot": "Appended bottom: 'FF 5952x2304 XPAN 24p' (QID 0x013F)",
            "desc": "LUT-clean 6K XPan 5952x2304 (2.58:1) + static ROM TILE sync",
            "append_qids": [0x013F],
            "probe": {"kind": "dram32", "addr": LUT_DRV_BASE + 34 * 4, "stock": 0x01, "val": DRV_6K_SCOPE_11B},
            "ops": _dedup_ops([
                *_lut_ops(LUT_SLOTS_FF_6K, DRV_6K_SCOPE_11B),
                *_crop_pair(0x11EABF140, 5952, 2304),
                *_crop_pair(0x11EABF158, 5952, 2304),
                *_lv_aspect_ops(65, 24, route_xpan=True),
                {"kind": "dram32", "addr": 0x11DD08858, "val": 0x1DC3F208},
                {"kind": "dram32", "addr": 0x11DD08840, "val": 0x1DC3F2C8},
                *[op for d, sl, hs, co in WIDE59K_24P_DESCS for op in _desc_dim_ops(d, 5952, 2304, sl, hs, co, br)],
                *_tile2_full_ops(TILE_59K_ENTRY, TILE_59K_RECTS, TILE_59K_WH, 5952, 2304, 3072, 2880, rom_cols_va=ROM_SLOT_59K_COLS, stock_rows4_va=STOCK_ROWS_2304_4R),
                {"kind": "code32", "addr": 0x11CE5A05C, "stock": 0x5282E000, "val": _enc_movz_w0(5952)},
                {"kind": "code32", "addr": 0x11CE5A064, "stock": 0x52819E00, "val": _enc_movz_w0(2304)},
                {"kind": "code32", "addr": 0x11D153C98, "stock": 0x5282E000, "val": _enc_movz_w0(5952)},
                {"kind": "code32", "addr": 0x11D153CA0, "stock": 0x52819E00, "val": _enc_movz_w0(2304)},
                {"kind": "code32", "addr": 0x11D153CB0, "stock": 0x52808700, "val": _enc_movz_w0(744)},
                {"kind": "code32", "addr": 0x11D2AEA2C, "stock": 0x5282E000, "val": _enc_movz_w0(5952)},
                {"kind": "code32", "addr": 0x11D2AEA34, "stock": 0x52819E00, "val": _enc_movz_w0(2304)},
                *_utf16_diff(0x11F200A40, "5888x3312(16:9),24.00p", "FF 5952x2304 XPAN 24p"),
            ]),
        },
        "6k_pano_48p": {
            "id": "lab_6k_pano_48p",
            "name": f"NEW: 6K 12-Bit Pano 48p (3840x864 Full Width 1x3 4.44:1!){br_tag}",
            "group": "REC MODES",
            "sensor": "drv=0x17 (6064x1342 12-bit 1x3, ~9.6ms = 104fps max — Full Width 12-bit!)",
            "target_slot": "Appended: 'FF12b 3840x864 PANO48p' (0x00B8 4:2:0 HEVC)",
            "desc": "Untried 12-bit 1x3 full-width sensor readout -> 3840x864 ultra-pano 48p (4:2:0 HEVC)",
            "append_qids": [0x00B8],
            "probe": {"kind": "dram32", "addr": LUT_DRV_BASE + 30 * 4, "stock": 0x0D, "val": DRV_6K_PANO_12B},
            "ops": _dedup_ops([
                *_lut_ops(LUT_SLOTS_APSC_4K60, DRV_6K_PANO_12B),
                *[op for va in (ISP_CROP_GRP2_XPAN_VAS + ISP_CROP_GRP5_XPAN_VAS) for op in _crop_pair(va, 5952, 1344)],
                *_lv_aspect_ops(65, 24, route_xpan=True),
                {"kind": "code32", "addr": 0x11CE59E58, "stock": 0x52810E00, "val": _enc_movz_w0(864)},
                {"kind": "code32", "addr": 0x11D153D9C, "stock": 0x52810E00, "val": _enc_movz_w0(864)},
                {"kind": "code32", "addr": 0x11D153DAC, "stock": 0x52808700, "val": _enc_movz_w0(432)},
                {"kind": "code32", "addr": 0x11D2ACC3C, "stock": 0x52810E00, "val": _enc_movz_w0(864)},
                {"kind": "code32", "addr": 0x11D2AEA20, "stock": 0x52810E00, "val": _enc_movz_w0(864)},
                {"kind": "code32", "addr": 0x11D157B34, "stock": 0x52810E00, "val": _enc_movz_w0(864)},
                {"kind": "code32", "addr": 0x11D15AF50, "stock": 0x52810E00, "val": _enc_movz_w0(864)},
                {"kind": "code32", "addr": VCL_2160_A_VA, "stock": 0x52810E05, "val": _enc_movz(5, 864)},
                {"kind": "code32", "addr": VCL_2160_B_VA, "stock": 0x52810E05, "val": _enc_movz(5, 864)},
                *[op for d, sl, hs, co in UHD4K_48P_DESCS for op in _desc_dim_ops(d, 3840, 864, sl, hs, co, br)],
                *_tile2_full_ops(TILE_4K_ENTRY, TILE_4K_RECTS, TILE_4K_WH, 3840, 864, 1920, 1920, rom_rows4_va=ROM_SLOT_4K_ROWS4),
                *_tile1_2sl_ops(TILE_4K_1T_8R_ENTRY, TILE_4K_1T_8R_RECTS, TILE_4K_1T_WH, 3840, 864, ROM_SLOT_4K_ROWS8),
                *_tile1_1sl_ops(TILE_4K_1T_4R_ENTRY, TILE_4K_1T_4R_RECTS, TILE_4K_1T_WH, 3840, 864, 4, ROM_SLOT_4K_ROWS4),
                _full_badge_op(),
                *_utf16_diff(0x11F200830, "3840x2160(16:9),48.00p", "FF12b 3840x864 PANO48p"),
            ]),
        },
        "3k_og_48p": {
            "id": "lab_3k_og_48p",
            "name": f"PROVEN: 3K Open Gate 48p (2880x1920 FF 2x2 3:2 HEVC!){br_tag}",
            "group": "REC MODES",
            "sensor": "drv=0x07 (3032x2012 12-bit 2x2, ~14.3ms — SILICON-PROVEN RAZOR SHARP 3:2!)",
            "target_slot": "Appended: 'FF2x2 2880x1920 OG 48p' (0x00B8 4:2:0 HEVC, FULL badge!)",
            "desc": "SILICON-PROVEN zero-error 2880x1920 (3:2) 48p 10-bit HEVC! Full sensor W+H, zero seams!",
            "append_qids": [0x00B8] + ([0x00CD] if with_422 else []),
            "probe": {"kind": "dram32", "addr": LUT_DRV_BASE + 30 * 4, "stock": 0x0D, "val": DRV_3K_OG_12B},
            "ops": _dedup_ops([
                *_lut_ops(LUT_SLOTS_APSC_4K60, DRV_3K_OG_12B),
                *_crop_pair(0x11EABF058, 5952, 3968),
                *_crop_pair(0x11EABF060, 5952, 3968),
                *_crop_pair(0x11EABF100, 5952, 3968),
                *_crop_pair(0x11EABF108, 5952, 3968),
                *_lv_aspect_ops(3, 2, route_3_2=True),
                {"kind": "code32", "addr": 0x11CE59E50, "stock": 0x5281E000, "val": _enc_movz_w0(2880)},
                {"kind": "code32", "addr": 0x11CE59E58, "stock": 0x52810E00, "val": _enc_movz_w0(1920)},
                {"kind": "code32", "addr": 0x11D153D94, "stock": 0x5281E000, "val": _enc_movz_w0(2880)},
                {"kind": "code32", "addr": 0x11D153D9C, "stock": 0x52810E00, "val": _enc_movz_w0(1920)},
                {"kind": "code32", "addr": 0x11D153DA4, "stock": 0x5280F000, "val": _enc_movz_w0(1620)},
                {"kind": "code32", "addr": 0x11D2ACC34, "stock": 0x5281E000, "val": _enc_movz_w0(2880)},
                {"kind": "code32", "addr": 0x11D2ACC3C, "stock": 0x52810E00, "val": _enc_movz_w0(1920)},
                {"kind": "code32", "addr": 0x11D2AEA18, "stock": 0x5281E000, "val": _enc_movz_w0(2880)},
                {"kind": "code32", "addr": 0x11D2AEA20, "stock": 0x52810E00, "val": _enc_movz_w0(1920)},
                {"kind": "code32", "addr": 0x11D157B34, "stock": 0x52810E00, "val": _enc_movz_w0(1920)},
                {"kind": "code32", "addr": 0x11D157B38, "stock": 0x5281E001, "val": _enc_movz(1, 2880)},
                {"kind": "code32", "addr": 0x11D15AF50, "stock": 0x52810E00, "val": _enc_movz_w0(1920)},
                {"kind": "code32", "addr": 0x11D15AF54, "stock": 0x5281E001, "val": _enc_movz(1, 2880)},
                {"kind": "code32", "addr": VCL_2160_A_VA, "stock": 0x52810E05, "val": _enc_movz(5, 1920)},
                {"kind": "code32", "addr": VCL_3840_B_VA, "stock": 0x5281E006, "val": _enc_movz(6, 2880)},
                {"kind": "code32", "addr": VCL_2160_B_VA, "stock": 0x52810E05, "val": _enc_movz(5, 1920)},
                *[op for d, sl, hs, co in UHD4K_48P_DESCS for op in _desc_dim_ops(d, 2880, 1920, sl, hs, co, br)],
                *_tile2_full_ops(TILE_4K_ENTRY, TILE_4K_RECTS, TILE_4K_WH, 2880, 1920, 1440, 1440, rom_cols_va=ROM_SLOT_4K_COLS, rom_rows4_va=ROM_SLOT_4K_ROWS4),
                *_tile1_2sl_ops(TILE_4K_1T_8R_ENTRY, TILE_4K_1T_8R_RECTS, TILE_4K_1T_WH, 2880, 1920, ROM_SLOT_4K_ROWS8),
                *_tile1_1sl_ops(TILE_4K_1T_4R_ENTRY, TILE_4K_1T_4R_RECTS, TILE_4K_1T_WH, 2880, 1920, 4, ROM_SLOT_4K_ROWS4),
                _full_badge_op(),
                *_utf16_diff(0x11F200830, "3840x2160(16:9),48.00p", "FF2x2 2880x1920 OG 48p"),
            ]),
        },
        "3k_og_60p": {
            "id": "lab_3k_og_60p",
            "name": f"NEW: 3K Open Gate 59.94p & 50p (2880x1920 FF 2x2 12-bit!){br_tag}",
            "group": "REC MODES",
            "sensor": "drv=0x07 (3032x2012 12-bit 2x2, ~14.3ms = 69fps max — Full W+H @ 60p!)",
            "target_slot": "Appended bottom: 4K 59.94p (0x00B5) & 50.00p (0x00B6) 4:2:0 HEVC -> 2880x1920!",
            "desc": "Uses the exact silicon-proven 2880x1920 3K OG recipe pushed to 59.94p & 50.00p (12-bit 2x2)!",
            "append_qids": [0x00B5, 0x00B6],
            "probe": {"kind": "dram32", "addr": LUT_DRV_BASE + 30 * 4, "stock": 0x0D, "val": DRV_3K_OG_12B},
            "ops": _dedup_ops([
                *_lut_ops(LUT_SLOTS_APSC_4K60, DRV_3K_OG_12B),
                *_crop_pair(0x11EABF058, 5952, 3968),
                *_crop_pair(0x11EABF060, 5952, 3968),
                *_crop_pair(0x11EABF100, 5952, 3968),
                *_crop_pair(0x11EABF108, 5952, 3968),
                *_lv_aspect_ops(3, 2, route_3_2=True),
                {"kind": "code32", "addr": 0x11CE59E50, "stock": 0x5281E000, "val": _enc_movz_w0(2880)},
                {"kind": "code32", "addr": 0x11CE59E58, "stock": 0x52810E00, "val": _enc_movz_w0(1920)},
                {"kind": "code32", "addr": 0x11D153D94, "stock": 0x5281E000, "val": _enc_movz_w0(2880)},
                {"kind": "code32", "addr": 0x11D153D9C, "stock": 0x52810E00, "val": _enc_movz_w0(1920)},
                {"kind": "code32", "addr": 0x11D153DA4, "stock": 0x5280F000, "val": _enc_movz_w0(1620)},
                {"kind": "code32", "addr": 0x11D2ACC34, "stock": 0x5281E000, "val": _enc_movz_w0(2880)},
                {"kind": "code32", "addr": 0x11D2ACC3C, "stock": 0x52810E00, "val": _enc_movz_w0(1920)},
                {"kind": "code32", "addr": 0x11D2AEA18, "stock": 0x5281E000, "val": _enc_movz_w0(2880)},
                {"kind": "code32", "addr": 0x11D2AEA20, "stock": 0x52810E00, "val": _enc_movz_w0(1920)},
                {"kind": "code32", "addr": 0x11D157B34, "stock": 0x52810E00, "val": _enc_movz_w0(1920)},
                {"kind": "code32", "addr": 0x11D157B38, "stock": 0x5281E001, "val": _enc_movz(1, 2880)},
                {"kind": "code32", "addr": 0x11D15AF50, "stock": 0x52810E00, "val": _enc_movz_w0(1920)},
                {"kind": "code32", "addr": 0x11D15AF54, "stock": 0x5281E001, "val": _enc_movz(1, 2880)},
                {"kind": "code32", "addr": VCL_2160_A_VA, "stock": 0x52810E05, "val": _enc_movz(5, 1920)},
                {"kind": "code32", "addr": VCL_3840_B_VA, "stock": 0x5281E006, "val": _enc_movz(6, 2880)},
                {"kind": "code32", "addr": VCL_2160_B_VA, "stock": 0x52810E05, "val": _enc_movz(5, 1920)},
                *[op for d, sl, hs, co in UHD4K_50_60P_DESCS for op in _desc_dim_ops(d, 2880, 1920, sl, hs, co, br)],
                *_tile2_full_ops(TILE_4K_ENTRY, TILE_4K_RECTS, TILE_4K_WH, 2880, 1920, 1440, 1440, rom_cols_va=ROM_SLOT_4K_COLS, rom_rows4_va=ROM_SLOT_4K_ROWS4),
                *_tile1_2sl_ops(TILE_4K_1T_8R_ENTRY, TILE_4K_1T_8R_RECTS, TILE_4K_1T_WH, 2880, 1920, ROM_SLOT_4K_ROWS8),
                *_tile1_3sl_ops(TILE_4K_1T_6R_ENTRY, TILE_4K_1T_6R_RECTS, TILE_4K_1T_WH, 2880, 1920, ROM_SLOT_4K_ROWS6),
                *_tile1_1sl_ops(TILE_4K_1T_4R_ENTRY, TILE_4K_1T_4R_RECTS, TILE_4K_1T_WH, 2880, 1920, 4, ROM_SLOT_4K_ROWS4),
                _full_badge_op(),
            ]),
        },
        "3k_og_24p": {
            "id": "lab_3k_og_24p",
            "name": f"3K Open Gate 24p (2880x1920 FF 2x2 4:2:0){br_tag}",
            "group": "REC MODES",
            "sensor": "drv=0x07 (3032x2012 12-bit 2x2, ~14.3ms — 2x faster RS, 100% Full W+H!)",
            "target_slot": "Appended bottom: 'FF2x2 2880x1920 OG24p' (QID 0x013B)",
            "desc": "Static ROM TILE sync + zero crop 2880x1920 OG 24p",
            "append_qids": [0x013B],
            "probe": {"kind": "dram32", "addr": LUT_DRV_BASE + 34 * 4, "stock": 0x01, "val": DRV_3K_OG_12B},
            "ops": _dedup_ops([
                *_lut_ops(LUT_SLOTS_FF_6K, DRV_3K_OG_12B),
                *_crop_pair(0x11EABF138, 5952, 3968),
                *[op for d, sl, hs, co in OG6K_24P_DESCS for op in _desc_dim_ops(d, 2880, 1920, sl, hs, co, br)],
                *_tile2_full_ops(TILE_6KOG_ENTRY, TILE_6KOG_RECTS, TILE_6KOG_WH, 2880, 1920, 1440, 1440, rom_cols_va=ROM_SLOT_6K_COLS, rom_rows4_va=ROM_SLOT_6K_ROWS4),
                {"kind": "code32", "addr": 0x11CE5A084, "stock": 0x5282E800, "val": _enc_movz_w0(2880)},
                {"kind": "code32", "addr": 0x11CE5A08C, "stock": 0x5281F000, "val": _enc_movz_w0(1920)},
                {"kind": "code32", "addr": 0x11D153CD4, "stock": 0x5282E800, "val": _enc_movz_w0(2880)},
                {"kind": "code32", "addr": 0x11D153CDC, "stock": 0x5281F000, "val": _enc_movz_w0(1920)},
                *_utf16_diff(0x11F200A10, "5952x3968(3:2),24.00p", "FF2x2 2880x1920 OG24p"),
            ]),
        },
        "full_height_48p": {
            "id": "lab_full_height_48p",
            "name": f"FIXED: Full Vertical Height 4:3 48p & 50p (2560x1920, ZERO SEAM!){br_tag}",
            "group": "REC MODES",
            "sensor": "drv=0x07 (3032x2012 12-bit 2x2 — 100% FULL vertical sensor height!)",
            "target_slot": "Appended: 'FF-H 2560x1920 4:3 48' (0x00DB 48p) & 'FF-H 2560x1920 4:3 50' (0x00D9 50p)",
            "desc": "FIXED center seam at x=1280 by adding missing 3.3K ISP scaler (0x11D2ACA28/30)! Adds 50p too!",
            "append_qids": [0x00DB, 0x00D9] + ([0x00E7] if with_422 else []),
            "probe": {"kind": "dram32", "addr": LUT_DRV_BASE + 38 * 4, "stock": 0x0C, "val": DRV_3K_OG_12B},
            "ops": _dedup_ops([
                *_lut_ops(LUT_SLOTS_APSC_33K, DRV_3K_OG_12B),
                *_crop_pair(0x11EABF050, 5328, 4000),
                *_crop_pair(0x11EABF0F8, 5328, 4000),
                {"kind": "code32", "addr": 0x11CE59DDC, "stock": 0x5281A000, "val": _enc_movz_w0(2560)},
                {"kind": "code32", "addr": 0x11CE59DE4, "stock": 0x52813800, "val": _enc_movz_w0(1920)},
                {"kind": "code32", "addr": 0x11D153C34, "stock": 0x5281A000, "val": _enc_movz_w0(2560)},
                {"kind": "code32", "addr": 0x11D153C3C, "stock": 0x52813800, "val": _enc_movz_w0(1920)},
                {"kind": "code32", "addr": 0x11D153D64, "stock": 0x5281A000, "val": _enc_movz_w0(2560)},
                {"kind": "code32", "addr": 0x11D153D6C, "stock": 0x52813800, "val": _enc_movz_w0(1920)},
                {"kind": "code32", "addr": 0x11D2ACA28, "stock": 0x5281A000, "val": _enc_movz_w0(2560)},
                {"kind": "code32", "addr": 0x11D2ACA30, "stock": 0x52813800, "val": _enc_movz_w0(1920)},
                {"kind": "code32", "addr": VCL_3328_VA, "stock": 0x5281A006, "val": _enc_movz(6, 2560)},
                {"kind": "code32", "addr": VCL_2496_VA, "stock": 0x52813805, "val": _enc_movz(5, 1920)},
                *[op for d, sl, hs, co in ANAM33K_48_50P_DESCS for op in _desc_dim_ops(d, 2560, 1920, sl, hs, co, br)],
                *_tile2_full_ops(TILE_33KA_ENTRY, TILE_33KA_RECTS, TILE_33KA_WH, 2560, 1920, 1280, 1280, rom_cols_va=ROM_SLOT_33K_COLS, rom_rows4_va=ROM_SLOT_33K_ROWS4),
                *_tile2_full_ops(TILE_33KB_ENTRY, TILE_33KB_RECTS, TILE_33KB_WH, 2560, 1920, 1280, 1280, rom_cols_va=ROM_SLOT_33K_COLS, rom_rows4_va=ROM_SLOT_33K_ROWS4),
                *_tile1_2sl_ops(TILE_33K_1T_8R_ENTRY, TILE_33K_1T_8R_RECTS, TILE_33K_1T_WH, 2560, 1920, ROM_SLOT_33K_ROWS8),
                *_tile1_1sl_ops(TILE_33K_1T_4R_ENTRY, TILE_33K_1T_4R_RECTS, TILE_33K_1T_WH, 2560, 1920, 4, ROM_SLOT_33K_ROWS4),
                _full_badge_op(),
                *_utf16_diff(0x11F2006E0, "3328x2496(4:3),48.00p", "FF-H 2560x1920 4:3 48"),
                *_utf16_diff(0x11F200920, "3328x2496(4:3),50.00p", "FF-H 2560x1920 4:3 50"),
            ]),
        },
        "3k_scope_hfr": {
            "id": "lab_3k_scope_hfr",
            "name": f"FIXED: 3K CinemaScope 100/120p (2880x1152 on WIRED FHD HFR!){br_tag}",
            "group": "REC MODES",
            "sensor": "drv=0x14 (3032x1152 11-bit 2x2, ~5.6ms, 179fps max — Full Width!)",
            "target_slot": "Appended: 'FF2x2 2880x1152 SC120p' (0x016F) & 'FF2x2 2880x1152 SC100p' (0x00FB)",
            "desc": "MOVED to stock-wired wl=P001/P002 FHD HFR QIDs (0x016F/0x00FB) — eliminates green garbage & 2s watchdog!",
            "append_qids": [0x016F, 0x00FB],
            "probe": {"kind": "dram32", "addr": LUT_DRV_BASE + 50 * 4, "stock": 0x16, "val": DRV_3K_SCOPE_120},
            "ops": _dedup_ops([
                *_lut_ops(LUT_SLOTS_HFR_120, DRV_3K_SCOPE_120),
                *[op for va in ISP_CROP_GRP1_VAS for op in _crop_pair(va, 5952, 2208)],
                *[op for va in (ISP_CROP_GRP2_XPAN_VAS + ISP_CROP_GRP5_XPAN_VAS) for op in _crop_pair(va, 5952, 2208)],
                *_lv_aspect_ops(5, 2, c4k_w=5, c4k_h=2, route_xpan=True),
                *_fhd_scaler_and_tile_ops(2880, 1152, lv_h=768),
                *[op for d, sl, hs, co in FHD_HFR_WIRED_DESCS for op in _desc_dim_ops(d, 2880, 1152, sl, hs, co, br)],
                _full_badge_op(),
                *_utf16_diff(0x11F200860, "1920x1080(16:9),119.88p", "FF2x2 2880x1152 SC120p"),
                *_utf16_diff(0x11F2009E0, "1920x1080(16:9),100.00p", "FF2x2 2880x1152 SC100p"),
            ]),
        },
        "3k_ultra_hfr": {
            "id": "lab_3k_ultra_hfr",
            "name": f"FIXED: 3K UltraScope 3:1 100/120p (2880x960 on WIRED FHD HFR!){br_tag}",
            "group": "REC MODES",
            "sensor": "drv=0x13 (3032x962 11-bit 2x2, ~4.7ms, 212fps max — Full Width 3.15:1!)",
            "target_slot": "Appended: 'FF2x2 2880x960 US120p' (0x016F) & 'FF2x2 2880x960 US100p' (0x00FB)",
            "desc": "4.7ms ultra-low rolling-shutter full-width sensor on stock-wired 0x016F/0x00FB -> 2880x960 100/120p!",
            "append_qids": [0x016F, 0x00FB],
            "probe": {"kind": "dram32", "addr": LUT_DRV_BASE + 50 * 4, "stock": 0x16, "val": DRV_3K_ULTRA_180},
            "ops": _dedup_ops([
                *_lut_ops(LUT_SLOTS_HFR_120, DRV_3K_ULTRA_180),
                *[op for va in ISP_CROP_GRP1_VAS for op in _crop_pair(va, 5952, 1920)],
                *[op for va in (ISP_CROP_GRP2_XPAN_VAS + ISP_CROP_GRP5_XPAN_VAS) for op in _crop_pair(va, 5952, 1920)],
                *_lv_aspect_ops(3, 1, c4k_w=3, c4k_h=1, route_xpan=True),
                *_fhd_scaler_and_tile_ops(2880, 960, lv_h=640),
                *[op for d, sl, hs, co in FHD_HFR_WIRED_DESCS for op in _desc_dim_ops(d, 2880, 960, sl, hs, co, br)],
                _full_badge_op(),
                *_utf16_diff(0x11F200860, "1920x1080(16:9),119.88p", "FF2x2 2880x960 US120p"),
                *_utf16_diff(0x11F2009E0, "1920x1080(16:9),100.00p", "FF2x2 2880x960 US100p"),
            ]),
        },
        "3k_og_hfr": {
            "id": "lab_3k_og_hfr",
            "name": f"FIXED: 3K Open Gate 100p (2400x1600 3:2 on WIRED FHD HFR!){br_tag}",
            "group": "REC MODES",
            "sensor": "drv=0x08 (3032x2012 11-bit 2x2, ~9.65ms = 103fps max — Full W+H!)",
            "target_slot": "Appended: 'FF2x2 2400x1600 OG100p' (QID 0x00FB, 100.00p wired HEVC!)",
            "desc": "MOVED to stock-wired 100p QID 0x00FB + zero crop + 2400x1600 3:2 1-col HEVC (fits 100p DMA cleanly!)",
            "append_qids": [0x00FB],
            "probe": {"kind": "dram32", "addr": LUT_DRV_BASE + 50 * 4, "stock": 0x16, "val": DRV_3K_OG_11B},
            "ops": _dedup_ops([
                *_lut_ops(LUT_SLOTS_HFR_120, DRV_3K_OG_11B),
                *[op for va in ISP_CROP_GRP1_VAS for op in _crop_pair(va, 5952, 3968)],
                *_crop_pair(0x11EABF058, 5952, 3968),
                *_crop_pair(0x11EABF060, 5952, 3968),
                *_crop_pair(0x11EABF100, 5952, 3968),
                *_crop_pair(0x11EABF108, 5952, 3968),
                *_lv_aspect_ops(3, 2, route_3_2=True),
                *_fhd_scaler_and_tile_ops(2400, 1600),
                *[op for d, sl, hs, co in FHD_HFR_WIRED_DESCS for op in _desc_dim_ops(d, 2400, 1600, sl, hs, co, br)],
                _full_badge_op(),
                *_utf16_diff(0x11F2009E0, "1920x1080(16:9),100.00p", "FF2x2 2400x1600 OG100p"),
            ]),
        },
        "2k_og_60p": {
            "id": "lab_2k_og_60p",
            "name": f"NEW: 2K Open Gate 50/60p (1920x1280 FF 3x3 12-bit!){br_tag}",
            "group": "REC MODES",
            "sensor": "drv=0x04 (2020x1352 12-bit 3x3 — Full Sensor W+H 12-bit 60p!)",
            "target_slot": "Appended: 'FF3x3 1920x1280 OG 60p' (0x00FD) & 'FF3x3 1920x1280 OG 50p' (0x00FE)",
            "desc": "Untried 12-bit 3x3 full-sensor readout -> 1920x1280 3:2 Open Gate 59.94p & 50.00p HEVC!",
            "append_qids": [0x00FD, 0x00FE],
            "probe": {"kind": "dram32", "addr": LUT_DRV_BASE + 42 * 4, "stock": 0x12, "val": DRV_2K_OG_12B},
            "ops": _dedup_ops([
                *_lut_ops(LUT_SLOTS_FF_FHD60, DRV_2K_OG_12B),
                *_crop_pair(0x11EABF058, 5952, 3968),
                *_crop_pair(0x11EABF060, 5952, 3968),
                *_crop_pair(0x11EABF100, 5952, 3968),
                *_crop_pair(0x11EABF108, 5952, 3968),
                *_lv_aspect_ops(3, 2, route_3_2=True),
                *_fhd_scaler_and_tile_ops(1920, 1280),
                *[op for d, sl, hs, co in FHD_50_60P_DESCS for op in _desc_dim_ops(d, 1920, 1280, sl, hs, co, br)],
                _full_badge_op(),
                *_utf16_diff(0x11F2003B0, "1920x1080(16:9),59.94p", "FF3x3 1920x1280 OG 60p"),
                *_utf16_diff(0x11F200440, "1920x1080(16:9),50.00p", "FF3x3 1920x1280 OG 50p"),
            ]),
        },
        "2k_og_120p": {
            "id": "lab_2k_og_120p",
            "name": f"NEW: 2K Open Gate 100/120p (1920x1280 FF 3x3 11-bit!){br_tag}",
            "group": "REC MODES",
            "sensor": "drv=0x05 (2020x1352 11-bit 3x3 — Full Sensor W+H 120p!)",
            "target_slot": "Appended: 'FF3x3 1920x1280 OG120p' (0x016F) & 'FF3x3 1920x1280 OG100p' (0x00FB)",
            "desc": "Untried 11-bit 3x3 full-sensor readout on stock-wired 0x016F/0x00FB -> 1920x1280 3:2 Open Gate 100/120p!",
            "append_qids": [0x016F, 0x00FB],
            "probe": {"kind": "dram32", "addr": LUT_DRV_BASE + 50 * 4, "stock": 0x16, "val": DRV_2K_OG_11B},
            "ops": _dedup_ops([
                *_lut_ops(LUT_SLOTS_HFR_120, DRV_2K_OG_11B),
                *[op for va in ISP_CROP_GRP1_VAS for op in _crop_pair(va, 5952, 3968)],
                *_crop_pair(0x11EABF058, 5952, 3968),
                *_crop_pair(0x11EABF060, 5952, 3968),
                *_crop_pair(0x11EABF100, 5952, 3968),
                *_crop_pair(0x11EABF108, 5952, 3968),
                *_lv_aspect_ops(3, 2, route_3_2=True),
                *_fhd_scaler_and_tile_ops(1920, 1280),
                *[op for d, sl, hs, co in FHD_HFR_WIRED_DESCS for op in _desc_dim_ops(d, 1920, 1280, sl, hs, co, br)],
                _full_badge_op(),
                *_utf16_diff(0x11F200860, "1920x1080(16:9),119.88p", "FF3x3 1920x1280 OG120p"),
                *_utf16_diff(0x11F2009E0, "1920x1080(16:9),100.00p", "FF3x3 1920x1280 OG100p"),
            ]),
        },
    }

    # Unified `all` pack combining 4 COMPLETELY DISJOINT proven families (6 clean HEVC entries!):
    #   1. 0x00B8 (4K 48p -> 4K TILEs):       6K XPan 3840x1600 48p (PROVEN razor sharp!)
    #   2. 0x00DB/0x00D9 (3.3K -> 33K TILEs): Full-H 2560x1920 4:3 48p & 50p (seam FIXED!)
    #   3. 0x013B (6K OG 24p -> 6KOG TILE):   3K OG 2880x1920 24p
    #   4. 0x016F/0x00FB (wired FHD HFR!):    3K Scope 2880x1152 120p & 100p (wired pipeline!)
    all_ops_map: Dict[Tuple[str, int], Dict[str, Any]] = {}
    all_qids: List[int] = [0x00B8]
    for op in modes["6k_xpan_48p"]["ops"]:
        # Keep only the 4K (3840x1600) subset from 6k_xpan_48p to avoid C4K overlap
        if op["addr"] not in (0x11CE59EC0, 0x11D153D44, 0x11D153D54, 0x11D2ACAEC):
            all_ops_map[(op["kind"], op["addr"])] = op
    for k in ("full_height_48p", "3k_og_24p", "3k_scope_hfr"):
        for q in modes[k]["append_qids"]:
            if q not in all_qids:
                all_qids.append(q)
        for op in modes[k]["ops"]:
            key = (op["kind"], op["addr"])
            if key not in all_ops_map:
                all_ops_map[key] = op

    modes["all"] = {
        "id": "lab_all_pack",
        "name": f"ALL-IN-ONE Full-Sensor Pack (6 Disjoint Proven HEVC Entries!){br_tag}",
        "group": "REC MODES",
        "sensor": "Auto-switches: 0x0B (XPan 48p) + 0x07 (4:3 48/50p & 3K OG 24p) + 0x14 (3K Scope 100/120p)!",
        "target_slot": "Appends 6 clean 10-bit HEVC entries: XPan 48p, Full-H 4:3 48/50p, 3K OG 24p, 3K Scope 120/100p",
        "desc": "Installs all 4 disjoint sensor families in ONE fast v6.1 shot — 100% wired HEVC, zero conflicts!",
        "append_qids": all_qids,
        "probe": {"kind": "dram32", "addr": LUT_DRV_BASE + 30 * 4, "stock": 0x0D, "val": DRV_6K_SCOPE_11B},
        "ops": list(all_ops_map.values()),
    }
    return modes


def _addr_allowed(kind: str, addr: int) -> bool:
    if 0x11FCF0000 <= addr < 0x11FD00000 or 0x41FCF0000 <= addr < 0x41FD00000:
        return False
    if kind == "code32":
        if addr & 3:
            return False
        return any(lo <= addr < hi for lo, hi in (
            (0x11CB4A2A0, 0x11CB4A2E0),
            (0x11CE59DD0, 0x11CE5A0D0),
            (0x11D14E300, 0x11D14E340),
            (0x11D14F800, 0x11D14F840),
            (0x11D153B70, 0x11D153E00),
            (0x11D157B20, 0x11D157B50),
            (0x11D158420, 0x11D158450),
            (0x11D15AF40, 0x11D15AF60),
            (0x11D15BC20, 0x11D15BC50),
            (0x11D253010, 0x11D253050),
            (0x11D2ACA20, 0x11D2ACE00),
            (0x11D2AEA10, 0x11D2AEA50),
            (0x11D2F5750, 0x11D2F5780),
            (0x11D3287E0, 0x11D328820),
            (0x11DA61530, 0x11DA61590),
            (0x11DA698C0, 0x11DA69D00),
            (0x11DABEEB0, 0x11DAC0700),
            (0x11F5372A0, 0x11F5374D0),
        ))
    if kind in ("dram16", "dram32", "memcpy"):
        if addr & (1 if kind == "dram16" else 3):
            return False
        return any(lo <= addr < hi for lo, hi in (
            (0x10F870000, 0x10F8B0000),
            (0x10FA00300, 0x10FA00B00),
            (0x10FA4EC00, 0x10FA53600),
            (0x11CB4A9F0, 0x11CB4AA80),
            (0x11D001AE0, 0x11D001D60),
            (0x11DC22600, 0x11DC40800),
            (0x11DD08000, 0x11DD17800),
            (0x11E757000, 0x11E757400),
            (0x11EAB4C00, 0x11EAB4F00),
            (0x11EABEF00, 0x11EABF1B0),
            (0x11EAC99E0, 0x11EAC9A40),
            (0x11EADA6B0, 0x11EADA840),
            (0x11F200000, 0x11F2C0000),
            (0x1C8C0C000, 0x1C8C0EC00),
        ))
    return False


class _LocalRtdump:
    def __init__(self) -> None:
        self._fp = None
        self._ranges: List[Tuple[int, int, int]] = []
        bin_p = RTDUMP_DIR / "rtdump.bin"
        rng_p = RTDUMP_DIR / "s5ii_rtdump_full_ranges.json"
        if bin_p.is_file() and rng_p.is_file():
            self._ranges = [(r["start"], r["len"], r["offset"]) for r in json.loads(rng_p.read_text())["ranges"]]
            self._fp = bin_p.open("rb")

    def read(self, va: int, width: int) -> Optional[int]:
        if self._fp is None:
            return None
        for s, sz, fo in self._ranges:
            if s <= va and va + width <= s + sz:
                self._fp.seek(fo + va - s)
                return struct.unpack("<H" if width == 2 else "<I", self._fp.read(width))[0]
        return None

    def close(self) -> None:
        if self._fp is not None:
            self._fp.close()
            self._fp = None


class _MockBus:
    def __init__(self) -> None:
        self.mem: Dict[int, int] = {
            MODEL_VA: MODEL_EXPECTED,
            FW_VA: FW_LOW16_EXPECTED,
            TDNR_NR10_VA & ~3: (TDNR_NR10_STOCK << 16) | 0xA080,
            IMX410_ACTIVE_PTR_VA: 0x1EADA530,
            IMX410_ACTIVE_PTR_VA + 4: 1,
            ACTIVE_QID_VA: (0x00B8 << 16) | 0x0013,
            ACTIVE_MOV_QID_B_VA: 0x00B8,
            ACTIVE_MOV_QID_RAM_VA & ~3: (0x00B8 << 16) | 0x0013,
            HANDLER_VA: HANDLER_STOCK,
            MENU_FULL_BADGE_VA: MENU_FULL_BADGE_STOCK,
            UI_MOV_NTSC_PTR_VA: UI_MOV_NTSC_STOCK & 0xFFFFFFFF,
            UI_MOV_NTSC_PTR_VA + 4: 1,
            UI_MOV_PAL_PTR_VA: UI_MOV_PAL_STOCK & 0xFFFFFFFF,
            UI_MOV_PAL_PTR_VA + 4: 1,
            WL_P001_PTR_VAS[0]: WL_P001_NTSC_STOCK & 0xFFFFFFFF,
            WL_P001_PTR_VAS[0] + 4: 1,
            WL_P001_PTR_VAS[1]: WL_P001_NTSC_STOCK & 0xFFFFFFFF,
            WL_P001_PTR_VAS[1] + 4: 1,
            WL_P002_PTR_VAS[0]: WL_P002_PAL_STOCK & 0xFFFFFFFF,
            WL_P002_PTR_VAS[0] + 4: 1,
            WL_P002_PTR_VAS[1]: WL_P002_PAL_STOCK & 0xFFFFFFFF,
            WL_P002_PTR_VAS[1] + 4: 1,
            0x11CE59DDC: 0x5281A000, 0x11CE59DE4: 0x52813800,
            0x11CE59E08: 0x5280F000, 0x11CE59E10: 0x52808700,
            0x11CE59E50: 0x5281E000, 0x11CE59E58: 0x52810E00,
            0x11CE59EB8: 0x52820000, 0x11CE59EC0: 0x52810E00,
            0x11CE5A05C: 0x5282E000, 0x11CE5A064: 0x52819E00,
            0x11CE5A084: 0x5282E800, 0x11CE5A08C: 0x5281F000,
            0x11D153B84: 0x5280F004, 0x11D153B88: 0x52808700,
            0x11D153C34: 0x5281A000, 0x11D153C3C: 0x52813800,
            0x11D153C98: 0x5282E000, 0x11D153CA0: 0x52819E00, 0x11D153CB0: 0x52808700,
            0x11D153CD4: 0x5282E800, 0x11D153CDC: 0x5281F000,
            0x11D153D3C: 0x52820000, 0x11D153D44: 0x52810E00, 0x11D153D54: 0x52807E80,
            0x11D153D64: 0x5281A000, 0x11D153D6C: 0x52813800,
            0x11D153D94: 0x5281E000, 0x11D153D9C: 0x52810E00,
            0x11D153DA4: 0x5280F000, 0x11D153DAC: 0x52808700,
            0x11D157B34: 0x52810E00, 0x11D157B38: 0x5281E001,
            0x11D15AF50: 0x52810E00, 0x11D15AF54: 0x5281E001,
            0x11D2ACA28: 0x5281A000, 0x11D2ACA30: 0x52813800,
            0x11D2ACAEC: 0x52810E17, 0x11D2ACAF0: 0x52820013,
            0x11D2ACC34: 0x5281E000, 0x11D2ACC3C: 0x52810E00,
            0x11D2ACDB8: 0x52808717, 0x11D2ACDBC: 0x5280F013,
            0x11D2AEA18: 0x5281E000, 0x11D2AEA20: 0x52810E00,
            0x11D2AEA2C: 0x5282E000, 0x11D2AEA34: 0x52819E00,
            VCL_2160_A_VA: 0x52810E05, VCL_3840_B_VA: 0x5281E006,
            VCL_2160_B_VA: 0x52810E05, VCL_4096_B_VA: 0x52820006,
            VCL_3328_VA: 0x5281A006, VCL_2496_VA: 0x52813805,
            0x11DA61544: 0x52800023, 0x11DA61570: 0x529FFFE2, 0x11DA61574: 0x72A01FE2,
            0x11DABEEC8: 0xD503201F, 0x11DABF048: 0x121F7842,
            0x11DABF618: 0x121F7842, 0x11DABFE28: 0x121F7842, 0x11DAC0654: 0x121F7842,
            0x11DA69C78: 0xD503201F,
            0x10F883E7C: (0xFF10 << 16) | 0xFF10,
            0x10F881BD8: (0x00FF << 16) | 0x00FF,
            0x162C0780: 1, 0x162C0784: 0x00FFFFFF,
            0x16302F00: 0, 0x16302F40: 0, 0x16302F80: 0, 0x16303000: 0, 0x16303080: 0,
            0x16405000: 0,
        }
        for pva in LV_POOL_16_9_VAS:
            self.mem[pva] = 16
            self.mem[pva + 4] = 9
        for pva in LV_POOL_17_9_VAS:
            self.mem[pva] = 256
            self.mem[pva + 4] = 135
        for s in LUT_SLOTS_APSC_4K60:
            self.mem[LUT_DRV_BASE + s * 4] = 0x0D
        for s in LUT_SLOTS_FF_6K:
            self.mem[LUT_DRV_BASE + s * 4] = 0x01
        for s in LUT_SLOTS_APSC_33K:
            self.mem[LUT_DRV_BASE + s * 4] = 0x0C
        for s in LUT_SLOTS_FF_FHD60:
            self.mem[LUT_DRV_BASE + s * 4] = 0x12
        self.commits: List[Tuple[int, bool]] = []

    def read32(self, va: int) -> int:
        return self.mem.get(va, 0)

    def read16(self, va: int) -> int:
        w = self.read32(va & ~3)
        return (w >> (16 if (va & 2) else 0)) & 0xFFFF

    def read64(self, va: int) -> int:
        return self.read32(va) | (self.read32(va + 4) << 32)

    def write32(self, va: int, val: int) -> None:
        self.mem[va] = val & 0xFFFFFFFF

    def write16(self, va: int, val: int) -> None:
        a = va & ~3
        cur = self.read32(a)
        self.write32(a, (cur & 0x0000FFFF) | ((val & 0xFFFF) << 16) if (va & 2) else (cur & 0xFFFF0000) | (val & 0xFFFF))

    def commit_ops(self, writes: List[Tuple[int, int, int]], unarm_handler: bool = False) -> int:
        mc = [(a, v, w) for a, v, w in writes if w > 4]
        ops = [(a, v, w) for a, v, w in writes if w <= 4]
        for addr, src_lo, byte_len in mc:
            src = 0x100000000 | (src_lo & 0xFFFFFFFF)
            for off in range(0, byte_len, 4):
                self.write32(addr + off, self.read32(src + off))
        for addr, val, width in ops:
            if width == 2:
                self.write16(addr, val)
            else:
                self.write32(addr, val)
        self.commits.append((len(ops), unarm_handler))
        return len(ops)

    def close(self) -> None:
        pass


class _LiveBus:
    """Fast & resilient v6.1 USB Service Mode bus: uncached 0x4C8C04000 8-byte compact staging."""

    def __init__(self, timeout_ms: int = 8000, pace_ms: float = 0.5) -> None:
        from s5ii_usb_check import S5IIReadOnly, build_frame  # type: ignore
        import s5ii_m5_fbscan as fb  # type: ignore
        from s5ii_poke76 import index_from_va, write16  # type: ignore

        self._fb = fb
        self._build_frame = build_frame
        self._index_from_va = index_from_va
        self._write16_op = write16
        self._pace_s = max(0.0, pace_ms / 1000.0)
        self.cam = S5IIReadOnly(timeout=timeout_ms)

    def _cached(self, va: int) -> int:
        if 0x400000000 <= va < 0x500000000:
            return va - UNCACHED_DELTA
        return va

    def _retry(self, fn):
        last: Optional[Exception] = None
        for attempt in range(5):
            try:
                res = fn()
                if self._pace_s > 0:
                    time.sleep(self._pace_s)
                return res
            except Exception as exc:  # noqa: BLE001
                last = exc
                try:
                    self.cam.ep_in.read(self.cam.mps, timeout=20)
                except Exception:
                    pass
                time.sleep(0.025 * (attempt + 1))
        raise last  # type: ignore[misc]

    def read32(self, va: int) -> int:
        if 0x16000000 <= va < 0x17000000:
            return int(self._retry(lambda: self._fb.read32(self.cam, va)))
        return int(self._retry(lambda: self._fb.read32_75(self.cam, self._cached(va))))

    def read64(self, va: int) -> int:
        raw = self._retry(lambda: self._fb.read_bytes75(self.cam, self._cached(va), 8))
        return struct.unpack("<Q", raw)[0]

    def read16(self, va: int) -> int:
        data = self._retry(lambda: self._fb.read_bytes75(self.cam, self._cached(va), 2))
        return int.from_bytes(data, "little")

    def read_bytes(self, va: int, length: int) -> bytes:
        return self._retry(lambda: self._fb.read_bytes75(self.cam, self._cached(va), length))

    def write16(self, va: int, val: int) -> None:
        idx = self._index_from_va(self._cached(va))
        self._retry(lambda: self._write16_op(self.cam, idx, val & 0xFFFF))

    def write32(self, va: int, val: int) -> None:
        c = self._cached(va)
        self.write16(c, val & 0xFFFF)
        self.write16(c + 2, (val >> 16) & 0xFFFF)

    def write_bytes(self, va: int, data: bytes) -> None:
        if len(data) & 1:
            data = data + b"\x00"
        c = self._cached(va)
        for off in range(0, len(data), 2):
            self.write16(c + off, int.from_bytes(data[off:off + 2], "little"))

    def _ensure_commit_stub(self) -> None:
        cur_handler = self.read32(HANDLER_VA)
        w0 = self.read32(CAVE_VA)
        if w0 == COMMIT_STUB_MAGIC:
            if cur_handler not in (HANDLER_STOCK, HANDLER_BRANCH):
                raise RuntimeError(f"op 0x66 handler @0x{HANDLER_VA:09x} is 0x{cur_handler:08x}; power-cycle camera first.")
            if cur_handler == HANDLER_STOCK:
                self.write32(HANDLER_VA, HANDLER_BRANCH)
            return
        if w0 != 0:
            raise RuntimeError(
                f"Cave @0x{CAVE_VA:09x} is occupied (word0=0x{w0:08x}). Power-cycle camera once for the v6.1 stub!"
            )
        if cur_handler != HANDLER_STOCK:
            raise RuntimeError(f"op 0x66 handler @0x{HANDLER_VA:09x} is 0x{cur_handler:08x}, expected stock 0x{HANDLER_STOCK:08x}.")
        self.write_bytes(CAVE_VA, COMMIT_STUB)
        tail_exp = struct.unpack_from("<I", COMMIT_STUB, len(COMMIT_STUB) - 4)[0]
        if self.read32(CAVE_VA) != COMMIT_STUB_MAGIC or self.read32(CAVE_VA + len(COMMIT_STUB) - 4) != tail_exp:
            raise RuntimeError("Commit stub readback mismatch in cave!")
        self.write32(HANDLER_VA, HANDLER_BRANCH)

    def commit_ops(self, writes: List[Tuple[int, int, int]], unarm_handler: bool = False) -> int:
        if not writes:
            return 0
        memcpys = [(self._cached(a), v & 0xFFFFFFFF, w) for a, v, w in writes if w > 4]
        ops = [(self._cached(a), v & 0xFFFFFFFF, w) for a, v, w in writes if w <= 4]
        if len(ops) > STAGE_MAX_BATCH:
            raise RuntimeError(f"Too many ops ({len(ops)} > {STAGE_MAX_BATCH}) for single-shot commit!")
        for a, _, _ in memcpys + ops:
            if (a >> 32) != 1:
                raise RuntimeError(f"Address 0x{a:09x} outside 0x1_0000_0000..0x1_FFFF_FFFF!")
        self._ensure_commit_stub()
        flags = 1 if unarm_handler else 0
        buf = bytearray(struct.pack("<IIII", STAGE_MAGIC, len(ops), flags, len(memcpys)))
        for dst, src_lo, byte_len in memcpys:
            buf.extend(struct.pack("<III", dst & 0xFFFFFFFF, src_lo, byte_len))
        for addr, val, width in ops:
            addr_enc = (addr & 0xFFFFFFFF) | (1 if width == 2 else 0)
            buf.extend(struct.pack("<II", addr_enc, val))
        self.write_bytes(STAGE_CACHED, bytes(buf))
        frame = self._build_frame(0x08, 0x66, b"\x01")
        self.cam.setup(0)
        self.cam.ep_out.write(frame, timeout=self.cam.timeout)
        self._fb.read_one_frame(self.cam, self.cam.timeout)
        done = self.read32(STAGE_CACHED + 8)
        applied = self.read32(STAGE_CACHED + 12)
        if done != STAGE_DONE_OK or applied != len(ops):
            raise RuntimeError(
                f"CPU commit check failed: done=0x{done:08x} applied={applied}/{len(ops)} "
                f"(handler=0x{self.read32(HANDLER_VA):08x})"
            )
        return applied

    def close(self) -> None:
        try:
            self.cam.close()
        except Exception:
            pass


def _open_bus(mock: bool, pace_ms: float = 0.5):
    return _MockBus() if mock else _LiveBus(pace_ms=pace_ms)


def _build_menu_append_writes(
    bus: Any, qids: List[int], backup_cells: Dict[str, int], record_backup: bool
) -> List[Tuple[int, int, int]]:
    if not qids:
        return []
    writes: List[Tuple[int, int, int]] = []

    def _record_ptr64(pva: int, stock_target: int) -> None:
        if not record_backup:
            return
        k0, k1 = f"dram32:0x{pva:09x}", f"dram32:0x{pva + 4:09x}"
        if k0 not in backup_cells:
            backup_cells[k0] = stock_target & 0xFFFFFFFF
        if k1 not in backup_cells:
            backup_cells[k1] = (stock_target >> 32) & 0xFFFFFFFF

    def _append_ui(stock_va: int, stock_bytes: int, dst_va: int, ptr_va: int) -> None:
        writes.append((dst_va, stock_va & 0xFFFFFFFF, stock_bytes))
        off = stock_bytes
        for q in qids:
            writes.append((dst_va + off + 0, 0x01010000 | (q & 0x7FFF), 4))
            writes.append((dst_va + off + 4, 0, 4))
            writes.append((dst_va + off + 8, 0, 4))
            writes.append((dst_va + off + 12, 0, 4))
            off += 16
        writes.append((dst_va + off + 0, 0x0000FFFF, 4))
        writes.append((dst_va + off + 4, 0, 4))
        writes.append((dst_va + off + 8, 0, 4))
        writes.append((dst_va + off + 12, 0, 4))
        _record_ptr64(ptr_va, stock_va)
        writes.append((ptr_va, dst_va & 0xFFFFFFFF, 4))
        writes.append((ptr_va + 4, (dst_va >> 32) & 0xFFFFFFFF, 4))

    def _append_wl(stock_va: int, stock_bytes: int, dst_va: int, ptr_vas: Tuple[int, ...]) -> None:
        writes.append((dst_va, stock_va & 0xFFFFFFFF, stock_bytes))
        off = stock_bytes
        for q in qids:
            writes.append((dst_va + off, (q & 0x7FFF) | ((0x8000 | (q & 0x7FFF)) << 16), 4))
            off += 4
        writes.append((dst_va + off, 0xFFFFFFFF, 4))
        for pva in ptr_vas:
            _record_ptr64(pva, stock_va)
            writes.append((pva, dst_va & 0xFFFFFFFF, 4))
            writes.append((pva + 4, (dst_va >> 32) & 0xFFFFFFFF, 4))

    _append_ui(UI_MOV_NTSC_STOCK, UI_MOV_NTSC_BYTES, RING_UI_NTSC_VA, UI_MOV_NTSC_PTR_VA)
    _append_wl(WL_P001_NTSC_STOCK, WL_P001_NTSC_BYTES, RING_WL_NTSC_VA, WL_P001_PTR_VAS)
    _append_ui(UI_MOV_PAL_STOCK, UI_MOV_PAL_BYTES, RING_UI_PAL_VA, UI_MOV_PAL_PTR_VA)
    _append_wl(WL_P002_PAL_STOCK, WL_P002_PAL_BYTES, RING_WL_PAL_VA, WL_P002_PTR_VAS)
    return writes


def cmd_list(args: argparse.Namespace) -> int:
    modes = build_modes(bitrate=getattr(args, "bitrate", "stock"), with_422=getattr(args, "with_422", False))
    print(f"=== S5 II Full-Width / Full-Height Mode Lab v7 ({len(modes)} Modes incl. `all` pack) ===")
    for key, m in modes.items():
        qstr = ", ".join(f"0x{q:04x}" for q in m.get("append_qids", []))
        print(f"  {key:20s} | {m['name']}")
        print(f"    Sensor:   {m['sensor']}")
        print(f"    Appended: [{qstr}] -> {m['target_slot']}")
        print(f"    Ops:      {len(m['ops'])} volatile ops — {m['desc']}")
    return 0


def _print_sensor_state(bus: Any) -> None:
    ptr = bus.read64(IMX410_ACTIVE_PTR_VA)
    if ptr in IMX410_PTR_TO_INFO:
        drv, desc = IMX410_PTR_TO_INFO[ptr]
        print(f"  Active IMX410 Sensor: drv=0x{drv:02x} ({desc}) [ptr=0x{ptr:09x}]")
    else:
        print(f"  Active IMX410 Sensor: unknown ptr=0x{ptr:09x}")
    mp4_q = bus.read16(ACTIVE_QID_VA)
    mov_a = bus.read16(ACTIVE_MOV_QID_A_VA)
    mov_b = bus.read16(ACTIVE_MOV_QID_B_VA)
    ram_m = bus.read16(ACTIVE_MOV_QID_RAM_VA)
    print(
        f"  Active QIDs: MP4@0x10F81FB78=0x{mp4_q:04x}  "
        f"MOV_A@0x10F81FB7A=0x{mov_a:04x}  MOV_B@0x10F81FB7C=0x{mov_b:04x}  "
        f"RAM@0x11609258E=0x{ram_m:04x}"
    )
    sample_slots = [
        ("FF_6K[10]", 10), ("FF_6K[34]", 34),
        ("XPAN[18]", 18), ("3K_OG[22]", 22),
        ("4K60[30]", 30), ("4K60[66]", 66),
        ("3.3K[38]", 38), ("FHD60[42]", 42),
        ("120p[50]", 50), ("120p[81]", 81),
    ]
    parts = [f"{name}=0x{bus.read32(LUT_DRV_BASE + s * 4):02x}" for name, s in sample_slots]
    print("  LUT_DRV @0x11EAB4C30: " + "  ".join(parts[:5]))
    print("                        " + "  ".join(parts[5:]))


def cmd_sensor(args: argparse.Namespace) -> int:
    bus = _open_bus(args.mock, pace_ms=getattr(args, "pace", 0.5))
    try:
        print("=== S5 II Live IMX410 Sensor & LUT_DRV Status ===")
        _print_sensor_state(bus)
        return 0
    finally:
        bus.close()


def cmd_apply(args: argparse.Namespace) -> int:
    t0 = time.monotonic()
    modes = build_modes(bitrate=getattr(args, "bitrate", "stock"), with_422=getattr(args, "with_422", False))
    mode_key = "all" if getattr(args, "all", False) else args.mode
    if not mode_key or mode_key not in modes:
        print(f"ERROR: Unknown mode '{mode_key}'. Available: {', '.join(modes)}")
        return 2
    m = modes[mode_key]
    bus = _open_bus(args.mock, pace_ms=getattr(args, "pace", 0.5))
    rtdump = _LocalRtdump()
    try:
        model = bus.read16(MODEL_VA)
        fw16 = bus.read32(FW_VA) & 0xFFFF
        nr10 = bus.read16(TDNR_NR10_VA)
        if not (model == MODEL_EXPECTED and fw16 == FW_LOW16_EXPECTED and nr10 == TDNR_NR10_STOCK):
            print(f"ABORT: Preconditions failed (model=0x{model:04x}, fw16=0x{fw16:04x}, nr10=0x{nr10:04x})")
            return 1

        backup = json.loads(BACKUP_PATH.read_text()) if (BACKUP_PATH.is_file() and not args.mock) else {"cells": {}}
        cells = backup.setdefault("cells", {})
        strict_verify = bool(getattr(args, "strict_verify", False))
        pending_writes: List[Tuple[int, int, int]] = []
        skipped: List[str] = []
        for op in m["ops"]:
            kind, addr, val = op["kind"], op["addr"], op["val"]
            if not _addr_allowed(kind, addr):
                skipped.append(f"guardrail blocked {kind} @0x{addr:09x}")
                continue
            if kind == "memcpy":
                pending_writes.append((addr, val, int(op["width"])))
                continue
            w = 2 if kind == "dram16" else 4
            k = f"{kind}:0x{addr:09x}"
            if kind == "code32":
                if strict_verify or not args.execute:
                    cur = bus.read32(addr)
                    if "stock" in op and cur != op["stock"] and cur != val:
                        skipped.append(f"CODE32 mismatch @0x{addr:09x} cur=0x{cur:08x} exp=0x{op['stock']:08x}")
                        continue
                if args.execute and k not in cells:
                    cells[k] = int(op["stock"]) if "stock" in op else (rtdump.read(addr, 4) or bus.read32(addr))
            elif args.execute and k not in cells and not (0x1C8C0C000 <= addr < 0x1C8C0EC00):
                stk = op["stock"] if "stock" in op else rtdump.read(addr, w)
                if stk is None:
                    stk = bus.read16(addr) if w == 2 else bus.read32(addr)
                cells[k] = int(stk)
            pending_writes.append((addr, val, w))

        append_qids = m.get("append_qids", [])
        menu_writes: List[Tuple[int, int, int]] = []
        if append_qids and not getattr(args, "no_menu_append", False):
            menu_writes = _build_menu_append_writes(bus, append_qids, cells, record_backup=bool(args.execute))
            for a, _, w in menu_writes:
                if not _addr_allowed("dram16" if w == 2 else "dram32", a):
                    skipped.append(f"guardrail blocked menu_append @0x{a:09x}")

        all_writes = pending_writes + menu_writes
        if args.execute:
            if not args.mock:
                BACKUP_PATH.write_text(json.dumps(backup, indent=2))
            n_ok = bus.commit_ops(all_writes, unarm_handler=False)
            dt = time.monotonic() - t0
            commit_tag = f"CPU-1SHOT v7 ({n_ok} ops in {dt:.2f}s, DC CVAC + IC IALLUIS)"
        else:
            commit_tag = "DRY-RUN (0 writes)"

        print(
            f"[{commit_tag}] {mode_key} ({m['name']}): "
            f"{len(pending_writes)} mode ops + {len(menu_writes)} menu-append ops, skipped={len(skipped)}"
        )
        print(f"  Select in camera: {m['target_slot']}")
        if args.execute:
            if append_qids and not getattr(args, "no_menu_append", False):
                print("  Menu refresh: toggle Rec File Format (MOV <-> MP4) once so appended entries appear at bottom!")
            print("  Verify live sensor & QID: python3 s5ii_os/tools/mode_lab.py sensor")
        if skipped:
            print("  Skipped:", skipped)
        return 0 if not skipped else 1
    finally:
        rtdump.close()
        bus.close()


def cmd_restore(args: argparse.Namespace) -> int:
    if not BACKUP_PATH.is_file():
        print("No backup file found (.mode_lab_backup.json). Nothing to restore.")
        return 0
    backup = json.loads(BACKUP_PATH.read_text())
    bus = _open_bus(args.mock, pace_ms=getattr(args, "pace", 0.5))
    pending_writes: List[Tuple[int, int, int]] = []
    try:
        for k, orig in backup.get("cells", {}).items():
            kind, addr_s = k.split(":", 1)
            addr = int(addr_s, 16)
            if not _addr_allowed(kind, addr):
                continue
            pending_writes.append((addr, int(orig), 2 if kind == "dram16" else 4))
        if args.execute and pending_writes:
            bus.commit_ops(pending_writes, unarm_handler=bool(getattr(args, "unarm", False)))
            if not args.mock:
                BACKUP_PATH.write_text(json.dumps({"cells": {}}, indent=2))
        print(f"[{'RESTORED (CPU-1SHOT v7)' if args.execute else 'DRY-RUN'}] {len(pending_writes)} backed-up volatile cells -> stock.")
        return 0
    finally:
        bus.close()


def cmd_verify_nr(args: argparse.Namespace) -> int:
    bus = _open_bus(args.mock, pace_ms=getattr(args, "pace", 0.5))
    try:
        tdnr_w = bus.read16(0x10F883E7E)
        bldof0 = bus.read16(0x10F881BD8)
        a_sel_code = bus.read32(0x11DA61544)
        a_lo_code = bus.read32(0x11DA61570)
        a_hi_code = bus.read32(0x11DA61574)
        ynr_code = bus.read32(0x11DABEEC8)
        enr_code = bus.read32(0x11DABF048)
        hed_code = bus.read32(0x11DABF618)
        cnr_code = bus.read32(0x11DA69C78)

        mm_asel = bus.read32(0x162C0780)
        mm_aval = bus.read32(0x162C0784)
        mm_ynr = bus.read32(0x16302F00)
        mm_enr = bus.read32(0x16302F40)
        mm_hed = bus.read32(0x16302F80) & 7
        mm_med = bus.read32(0x16303000) & 7
        mm_led = bus.read32(0x16303080) & 7
        mm_cnr = bus.read32(0x16405000) & 1

        rows = [
            ("3DNR WGHT table", tdnr_w == 0xFF10, f"0x{tdnr_w:04x}"),
            ("3DNR BLDOF[0] floor", bldof0 == 0x00FF, f"0x{bldof0:04x}"),
            ("3DNR Alpha CODE32", (a_sel_code == 0x52800023 and a_lo_code == 0x529FFFE2 and a_hi_code == 0x72A01FE2),
             f"{a_sel_code:08x}/{a_lo_code:08x}/{a_hi_code:08x}"),
            ("3DNR Alpha HW MMIO", (mm_asel == 1 and (mm_aval & 0xFFFFFF) == 0xFFFFFF),
             f"ALPHASEL={mm_asel} VAL=0x{mm_aval:06x}"),
            ("R2Y YNR (SW / HW)", (ynr_code == 0xD503201F and (mm_ynr & 3) == 0), f"code=0x{ynr_code:08x} hw={mm_ynr & 3}"),
            ("R2Y EdgeNR (SW / HW)", (enr_code == 0x121F7842 and (mm_enr & 1) == 0), f"code=0x{enr_code:08x} hw={mm_enr & 1}"),
            ("R2Y Sharp H/M/L (SW/HW)", (hed_code == 0x121F7842 and (mm_hed | mm_med | mm_led) == 0),
             f"code=0x{hed_code:08x} hw={mm_hed}/{mm_med}/{mm_led}"),
            ("Post-R2Y CNR_C (SW/HW)", (cnr_code == 0xD503201F and mm_cnr == 0), f"code=0x{cnr_code:08x} hw={mm_cnr}"),
        ]
        print("=== S5 II Live Processing Bypass Verifier (SW Code + HW MMIO) ===")
        all_ok = True
        for label, ok, detail in rows:
            tag = "TRUE 0%" if ok else "STILL ACTIVE"
            all_ok = all_ok and ok
            print(f"  [{tag:12s}] {label:24s} | {detail}")
        if not all_ok:
            print("NOTE: If SW code is patched but HW MMIO is still active, toggle Photo Style once on camera (e.g. V-Log -> Std -> V-Log).")
        return 0 if all_ok else 1
    finally:
        bus.close()


def cmd_export_cpp(args: argparse.Namespace) -> int:
    modes = build_modes(bitrate=getattr(args, "bitrate", "stock"), with_422=getattr(args, "with_422", False))
    selected = args.modes if args.modes else [k for k in modes if k != "all"]
    entries = []
    for key in selected:
        if key not in modes:
            print(f"ERROR: Unknown mode '{key}'")
            return 2
        m = modes[key]
        exp_ops = []
        for op in m["ops"]:
            if op["kind"] == "memcpy":
                continue
            exp_ops.append({
                "kind": op["kind"],
                "addr": f"0x{op['addr']:09X}",
                "val": f"0x{op['val']:08X}",
                **({"stock": f"0x{op['stock']:08X}"} if "stock" in op else {}),
            })
        entries.append({
            "id": m["id"],
            "name": m["name"],
            "group": m["group"],
            "desc": m["desc"],
            "probe": {
                "kind": m["probe"]["kind"],
                "addr": f"0x{m['probe']['addr']:09X}",
                "stock": f"0x{m['probe']['stock']:08X}",
                "val": f"0x{m['probe']['val']:08X}",
            },
            "choices": [
                {"label": "STOCK", "ops": []},
                {"label": m["name"], "ops": exp_ops},
            ],
        })
    out_path = Path(args.out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps(entries, indent=2) + "\n")
    print(f"Exported {len(entries)} mode(s) to {out_path}")
    return 0


def main(argv: Optional[List[str]] = None) -> int:
    ap = argparse.ArgumentParser(description="S5 II Full-Width / Full-Height Mode & NR Testing Lab (v7)")
    ap.add_argument("--mock", action="store_true", help="Run against in-memory mock camera (no USB)")
    ap.add_argument("--pace", type=float, default=0.5, help="USB transfer pacing in ms (default: 0.5)")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_lst = sub.add_parser("list", help="List all full-width/full-height experimental modes")
    p_lst.add_argument("--bitrate", choices=list(BITRATE_PRESETS), default="stock")
    p_lst.add_argument("--with-422", action="store_true", help="Include experimental H.264 4:2:2 entries on resized modes")

    sub.add_parser("sensor", help="Read live active IMX410 sensor readout mode, active QIDs & LUT_DRV slots")

    p_app = sub.add_parser("apply", help="Apply a mode or --all pack (dry-run by default; fast v7 1-shot commit with --execute)")
    p_app.add_argument("mode", nargs="?", help="Mode key (see `list`, or `all`)")
    p_app.add_argument("--all", action="store_true", help="Append all 4 disjoint proven HEVC sensor families at once!")
    p_app.add_argument("--bitrate", choices=list(BITRATE_PRESETS), default="stock", help="LongGOP bitrate: low (100M), med (150M), stock, high (300M)")
    p_app.add_argument("--with-422", action="store_true", help="Also append experimental H.264 4:2:2 entries on resized modes")
    p_app.add_argument("--execute", action="store_true", help="Actually write to live camera DRAM via fast v7 CPU commit")
    p_app.add_argument("--no-menu-append", action="store_true", help="Skip appending dedicated menu entries")
    p_app.add_argument("--strict-verify", action="store_true", help="Also verify every CODE32 instruction over USB before commit")

    p_rst = sub.add_parser("restore", help="Restore all cells backed up by mode_lab back to stock")
    p_rst.add_argument("--execute", action="store_true", help="Actually write restored stock words to live camera")
    p_rst.add_argument("--unarm", action="store_true", help="Also restore op 0x66 handler 0x11FCF02D0 back to 0xAA0003E4")

    sub.add_parser("verify-nr", help="Verify TRUE 0%% NR & sharpening across both SW code and HW MMIO")

    p_exp = sub.add_parser("export-cpp", help="Export verified mode(s) to lightbulb-studio-desktop catalog JSON")
    p_exp.add_argument("modes", nargs="*", help="Mode keys to export (default: all individual modes)")
    p_exp.add_argument("--bitrate", choices=list(BITRATE_PRESETS), default="stock")
    p_exp.add_argument("--with-422", action="store_true")
    p_exp.add_argument("--out", required=True, help="Output JSON path")

    args = ap.parse_args(argv)
    return {
        "list": cmd_list,
        "sensor": cmd_sensor,
        "apply": cmd_apply,
        "restore": cmd_restore,
        "verify-nr": cmd_verify_nr,
        "export-cpp": cmd_export_cpp,
    }[args.cmd](args)


if __name__ == "__main__":
    raise SystemExit(main())

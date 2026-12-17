#!/usr/bin/env python3
"""
Generate the Live HUD anti-aliased bitmap fonts from Barlow Semi Condensed (SIL OFL 1.1).

The Lightbulb OS menu keeps its 1-bit Inter font (lantern_ui_font.h).  The Live HUD
shooting overlay uses a tighter, bolder display face with 2-bit coverage per pixel:

    big  = SemiBold 40 px   exposure values, mode letter, exposure page values
    mid  = SemiBold 28 px   page titles, tile values, EV readout
    sm   = Medium   20 px   labels, top strip, footers, status rows

Each glyph pixel stores a 2-bit coverage level (0, 1/3, 2/3, 1) in a uint64_t row;
kern_disp_hud_text() maps the levels to the palette entries in lantern_hud_aa.h, which
kern_disp_plane.c installs into its private CLUT copy so the display plane blends the
edges smoothly over the 50% scrim, 70% panel or flat tiles.

Outputs: s5ii_os/include/lantern_hud_font.h
"""
import os
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

REPO = Path(__file__).resolve().parents[2]
FONT_SB = REPO / "studio/assets/fonts/BarlowSemiCondensed-SemiBold.ttf"
FONT_MD = REPO / "studio/assets/fonts/BarlowSemiCondensed-Medium.ttf"
OUT_H   = REPO / "s5ii_os/include/lantern_hud_font.h"
OUT_ZH  = REPO / "s5ii_os/include/lantern_hud_zh_font.h"
HUD_C   = REPO / "s5ii_os/kernel/kern_live_hud.c"
# Noto Sans SC (SIL OFL 1.1) is only needed when regenerating the Chinese subset; the
# full OTF files are not stored in the repository (each is ~8 MB). Point these env vars
# at local copies of NotoSansSC-Medium.otf / NotoSansSC-Bold.otf from
# https://github.com/googlefonts/noto-cjk/tree/main/Sans/SubsetOTF/SC
ZH_SM_FONT  = Path(os.environ.get("LHUD_ZH_SM_FONT",
                 str(REPO / "studio/assets/fonts/NotoSansSC-Medium.otf")))
ZH_MID_FONT = Path(os.environ.get("LHUD_ZH_MID_FONT",
                 str(REPO / "studio/assets/fonts/NotoSansSC-Bold.otf")))
ZH_SPECS = [
    ("sm",  ZH_SM_FONT,  20, 24),
    ("mid", ZH_MID_FONT, 28, 32),
]

SPECS = [
    ("big", FONT_SB, 40, 44),
    ("mid", FONT_SB, 28, 32),
    ("sm",  FONT_MD, 20, 24),
]

# Grayscale coverage -> 2-bit level (0, 1/3, 2/3, 1), nearest boundaries.
LEVEL_CUTS = (43, 128, 213)


def coverage_level(a: int) -> int:
    if a < LEVEL_CUTS[0]:
        return 0
    if a < LEVEL_CUTS[1]:
        return 1
    if a < LEVEL_CUTS[2]:
        return 2
    return 3


def raster_font(font_path: Path, px: int, box_h: int):
    font = ImageFont.truetype(str(font_path), px)
    probe = Image.new("L", (64, 80), 0)
    ImageDraw.Draw(probe).text((8, 8), "H", font=font, fill=255)
    bb_h = probe.getbbox()
    probe = Image.new("L", (64, 80), 0)
    ImageDraw.Draw(probe).text((8, 8), "g", font=font, fill=255)
    bb_g = probe.getbbox()
    cap_top = bb_h[1] - 8
    desc_bot = bb_g[3] - 8
    span = desc_bot - cap_top
    top_pad = max(0, (box_h - span) // 2)
    y_off = top_pad - cap_top

    digit_adv = max(int(round(font.getlength(str(d)))) for d in range(10))

    glyphs = []
    for code in range(0x20, 0x7F):
        ch = chr(code)
        if ch == " ":
            adv = max(4, int(round(font.getlength(" "))) + 1)
            glyphs.append((0, 0, adv, [0] * box_h))
            continue
        im = Image.new("L", (64, 96), 0)
        ImageDraw.Draw(im).text((8, 8 + y_off), ch, font=font, fill=255)
        rows = []
        min_x, max_x = 64, -1
        for y in range(box_h):
            for x in range(64):
                if im.getpixel((x, 8 + y)) >= LEVEL_CUTS[0]:
                    if x < min_x: min_x = x
                    if x > max_x: max_x = x
        if max_x < min_x:
            adv = max(4, int(round(font.getlength(ch))))
            glyphs.append((0, 0, adv, [0] * box_h))
            continue
        gw = max_x - min_x + 1
        if gw > 32:
            gw = 32
        for y in range(box_h):
            bits = 0
            for dx in range(gw):
                lvl = coverage_level(im.getpixel((min_x + dx, 8 + y)))
                bits |= lvl << (62 - 2 * dx)
            rows.append(bits)
        raw_adv = int(round(font.getlength(ch)))
        if "0" <= ch <= "9":
            adv = max(digit_adv, gw + 1)
            xoff = max(0, (adv - gw) // 2)
        else:
            adv = max(raw_adv, gw + 1)
            if ch in "ilI1|!.,:;":
                adv = max(gw + 2, raw_adv)
            xoff = max(0, min(2, min_x - 8))
            if xoff + gw > adv:
                adv = xoff + gw + 1
        glyphs.append((xoff, gw, adv, rows))
    return box_h, glyphs


def raster_codepoints(font_path: Path, px: int, box_h: int, cps):
    """2-bit coverage glyphs for the given Unicode codepoints, sorted by codepoint."""
    font = ImageFont.truetype(str(font_path), px)
    probe = Image.new("L", (96, 96), 0)
    ImageDraw.Draw(probe).text((16, 16), "H", font=font, fill=255)
    bb_h = probe.getbbox()
    probe = Image.new("L", (96, 96), 0)
    ImageDraw.Draw(probe).text((16, 16), "g", font=font, fill=255)
    bb_g = probe.getbbox()
    cap_top = bb_h[1] - 16
    desc_bot = bb_g[3] - 16
    span = desc_bot - cap_top
    top_pad = max(0, (box_h - span) // 2)
    y_off = top_pad - cap_top

    glyphs = []
    for cp in cps:
        ch = chr(cp)
        im = Image.new("L", (96, 96), 0)
        ImageDraw.Draw(im).text((16, 16 + y_off), ch, font=font, fill=255)
        min_x, max_x = 96, -1
        for y in range(box_h):
            for x in range(96):
                if im.getpixel((x, 16 + y)) >= LEVEL_CUTS[0]:
                    if x < min_x: min_x = x
                    if x > max_x: max_x = x
        if max_x < min_x:
            glyphs.append((cp, 0, 0, px // 2, [0] * box_h))
            continue
        gw = max_x - min_x + 1
        if gw > 32:
            gw = 32
        rows = []
        for y in range(box_h):
            bits = 0
            for dx in range(gw):
                lvl = coverage_level(im.getpixel((min_x + dx, 16 + y)))
                bits |= lvl << (62 - 2 * dx)
            rows.append(bits)
        adv = max(px, gw + 1)
        xoff = max(0, (adv - gw) // 2)
        glyphs.append((cp, xoff, gw, adv, rows))
    return box_h, glyphs


def collect_zh_codepoints():
    cps = set()
    for ch in HUD_C.read_text(encoding="utf-8"):
        cp = ord(ch)
        if (0x2E80 <= cp <= 0x9FFF) or (0xF900 <= cp <= 0xFAFF) or (0xFF00 <= cp <= 0xFFEF):
            cps.add(cp)
    return sorted(cps)


def gen_zh():
    if not ZH_SM_FONT.exists() or not ZH_MID_FONT.exists():
        print(f"Chinese fonts not found; keeping existing {OUT_ZH.name}")
        return
    cps = collect_zh_codepoints()
    lines = [
        "#ifndef LANTERN_HUD_ZH_FONT_H",
        "#define LANTERN_HUD_ZH_FONT_H",
        "",
        "/* Auto-generated by tools/gen_hud_font.py from Noto Sans SC (SIL OFL 1.1).",
        " * Chinese subset used by the Live HUD strings in kernel/kern_live_hud.c;",
        " * 2-bit anti-alias coverage per pixel, same row format as lantern_hud_font.h. */",
        "#include <stdint.h>",
        "",
        "typedef struct {",
        "    uint16_t cp;",
        "    uint8_t  xoff, width, advance;",
        "} lhud_zh_meta_t;",
        "",
        f"#define LHUD_ZH_COUNT {len(cps)}U",
        "",
    ]
    for name, fpath, px, box_h in ZH_SPECS:
        h, glyphs = raster_codepoints(fpath, px, box_h, cps)
        lines.append(f"#define LHUD_ZH_{name.upper()}_H {h}U")
        lines.append(f"static const lhud_zh_meta_t g_lhud_zh_{name}_meta[LHUD_ZH_COUNT] = {{")
        for cp, xoff, gw, adv, _ in glyphs:
            lines.append(f"    {{ 0x{cp:04X}U, {xoff:2d}U, {gw:2d}U, {adv:2d}U }},")
        lines.append("};")
        lines.append(f"static const uint64_t g_lhud_zh_{name}_bits[LHUD_ZH_COUNT][{h}] = {{")
        for _, _, _, _, rows in glyphs:
            hex_rows = ",".join(f"0x{r:016x}ULL" for r in rows)
            lines.append(f"    {{ {hex_rows} }},")
        lines.append("};")
        lines.append("")
    lines.append("#endif /* LANTERN_HUD_ZH_FONT_H */")
    OUT_ZH.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"Wrote {OUT_ZH} ({len(cps)} CJK glyphs, {OUT_ZH.stat().st_size} bytes)")


def main():
    lines = [
        "#ifndef LANTERN_HUD_FONT_H",
        "#define LANTERN_HUD_FONT_H",
        "",
        "/* Auto-generated by tools/gen_hud_font.py from Barlow Semi Condensed (SIL OFL 1.1).",
        " * Each row holds up to 32 pixels of 2-bit anti-alias coverage (level 0..3), MSB first. */",
        "#include <stdint.h>",
        '#include "lantern_ui_font.h"',
        "",
    ]
    for name, fpath, px, box_h in SPECS:
        h, glyphs = raster_font(fpath, px, box_h)
        lines.append(f"#define LHUD_FONT_{name.upper()}_H {h}U")
        lines.append(f"static const lui_glyph_meta_t g_lhud_meta_{name}[95] = {{")
        for idx, (xoff, gw, adv, _) in enumerate(glyphs):
            ch = chr(0x20 + idx)
            safe = ch if ch not in ("\\", "'") else ("\\" + ch)
            lines.append(f"    {{ {xoff:2d}U, {gw:2d}U, {adv:2d}U, 0U }}, /* '{safe}' */")
        lines.append("};")
        lines.append(f"static const uint64_t g_lhud_bits_{name}[95][{h}] = {{")
        for idx, (_, _, _, rows) in enumerate(glyphs):
            hex_rows = ",".join(f"0x{r:016x}ULL" for r in rows)
            lines.append(f"    {{ {hex_rows} }},")
        lines.append("};")
        lines.append("")
    lines.append("#endif /* LANTERN_HUD_FONT_H */")
    OUT_H.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"Wrote {OUT_H} ({OUT_H.stat().st_size} bytes)")
    gen_zh()


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Turn 720x480 CLUT8 screen dumps from the host test into PNGs (1080x720), for the docs.

    LB_FB_DUMP_DIR=/some/dir ./build/lantern_host_test ../doom/freedoom1.wad
    python3 tools/fb2png.py include/s5ii_clut_opaque.h /some/dir/*.raw
    python3 tools/fb2png.py --bg frame.jpg include/s5ii_clut_opaque.h /some/dir/raw_live.raw
    python3 tools/fb2png.py --smooth --bg frame.jpg include/s5ii_clut_opaque.h /some/dir/live_hud.raw
The --smooth option composites at 720x480 first and then scales evenly to 1080x720, close to
the camera's 720x480 -> 960x640 plane 0x15 scaling (use it for Live HUD anti-aliased text).

The dumped screens use the default look (Monochrome theme). Transparent pixels show a checker
board where the live view would be, or the --bg picture (cropped to 3:2), as on the camera.
Needs Pillow.
"""
import re
import sys
from pathlib import Path

from PIL import Image


def main() -> int:
    args = sys.argv[1:]
    bg_path = None
    smooth = False
    if args and args[0] == "--smooth":
        smooth = True
        args = args[1:]
    if len(args) >= 2 and args[0] == "--bg":
        bg_path, args = args[1], args[2:]
    if len(args) < 2:
        print(__doc__)
        return 2
    clut = {}
    for m in re.finditer(r"\{ 0x([0-9A-F]{2})U,\s*(\d+)U,\s*(\d+)U,\s*(\d+)U \}", open(args[0]).read()):
        clut[int(m.group(1), 16)] = (int(m.group(2)), int(m.group(3)), int(m.group(4)), 255)
    clut[0xFA] = (0, 0, 0, 0)        # LCOL_TRANSP
    clut[0xFC] = (1, 1, 1, 0xB3)     # see-through black: 70%, 50%, 35%
    clut[0xE6] = (1, 1, 1, 0x80)
    clut[0x8F] = (1, 1, 1, 0x58)
    # Live HUD anti-alias palette installed by kern_disp_plane.c (lantern_hud_aa.h).
    aa_h = Path(args[0]).with_name("lantern_hud_aa.h")
    if aa_h.exists():
        for m in re.finditer(r"\{ 0x([0-9A-F]{2})U,\s*(\d+)U,\s*(\d+)U,\s*(\d+)U,\s*(\d+)U \}",
                             aa_h.read_text(encoding="utf-8")):
            clut[int(m.group(1), 16)] = (int(m.group(2)), int(m.group(3)),
                                         int(m.group(4)), int(m.group(5)))
    if bg_path:
        pic = Image.open(bg_path).convert("RGBA")
        w, h = pic.size
        cw, ch = (w, w * 2 // 3) if w * 2 <= h * 3 else (h * 3 // 2, h)
        pic = pic.crop(((w - cw) // 2, (h - ch) // 2, (w - cw) // 2 + cw, (h - ch) // 2 + ch))
        bg = pic.resize((720, 480) if smooth else (1080, 720), Image.LANCZOS)
    else:
        bg = Image.new("RGBA", (720, 480))
        bg.putdata([((90, 120, 150, 255) if (x // 40 + y // 40) % 2 else (120, 150, 90, 255))
                    for y in range(480) for x in range(720)])
        if not smooth:
            bg = bg.resize((1080, 720), Image.NEAREST)
    for raw in args[1:]:
        img = Image.new("RGBA", (720, 480))
        img.putdata([clut.get(b, (255, 0, 255, 255)) for b in open(raw, "rb").read()])
        out = raw[:-4] + ".png"
        if smooth:
            # Composite at logical size, then scale evenly (like the camera's plane 0x15 scaler).
            comp = Image.alpha_composite(bg, img).convert("RGB")
            comp.resize((1080, 720), Image.LANCZOS).save(out, optimize=True)
        else:
            # Menu pixels are scaled sharp, the picture behind them smooth
            Image.alpha_composite(bg, img.resize((1080, 720), Image.NEAREST)).convert("RGB").save(out, optimize=True)
        print(out)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

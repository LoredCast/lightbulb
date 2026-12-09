#!/usr/bin/env python3
"""Turn 720x480 CLUT8 screen dumps from the host test into PNGs (1080x720), for the docs.

    LB_FB_DUMP_DIR=/some/dir ./build/lantern_host_test ../doom/freedoom1.wad
    python3 tools/fb2png.py include/s5ii_clut_opaque.h /some/dir/*.raw

The dumped screens use the default look (Monochrome theme). Transparent pixels show a checker
board where the live view would be. Needs Pillow.
"""
import re
import sys

from PIL import Image


def main() -> int:
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    clut = {}
    for m in re.finditer(r"\{ 0x([0-9A-F]{2})U,\s*(\d+)U,\s*(\d+)U,\s*(\d+)U \}", open(sys.argv[1]).read()):
        clut[int(m.group(1), 16)] = (int(m.group(2)), int(m.group(3)), int(m.group(4)), 255)
    clut[0xFA] = (0, 0, 0, 0)        # LCOL_TRANSP
    clut[0xE6] = (1, 1, 1, 128)      # half see-through black
    bg = Image.new("RGBA", (720, 480))
    bg.putdata([((90, 120, 150, 255) if (x // 40 + y // 40) % 2 else (120, 150, 90, 255))
                for y in range(480) for x in range(720)])
    for raw in sys.argv[2:]:
        img = Image.new("RGBA", (720, 480))
        img.putdata([clut.get(b, (255, 0, 255, 255)) for b in open(raw, "rb").read()])
        out = raw[:-4] + ".png"
        Image.alpha_composite(bg, img).convert("RGB").resize((1080, 720), Image.NEAREST).save(out, optimize=True)
        print(out)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

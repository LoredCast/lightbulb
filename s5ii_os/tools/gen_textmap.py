#!/usr/bin/env python3
"""
Build the menu text map from the FW 3.7 RAM dump.

  python3 s5ii_os/tools/gen_textmap.py [path/to/rtdump.bin]

Writes s5ii_os/kernel/kern_textmap_data.h (what Lightbulb OS tags and restores) and
s5ii_os/docs/status/TEXTMAP_FW37.tsv (tag -> address -> stock text, to read the photos).

The camera's GUI label strings are UTF-16LE, NUL-terminated, on a few pages at the end
of the app image. No pointer or adrp in the dump reaches them, so which screen element
draws which string is found on the camera: Lightbulb replaces each string with a short
tag of the same length or shorter, and a photo of a camera screen shows the tags.
"""
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DUMP = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT.parent / "dumps/full_ram_dump_261MB_2026-11-28/rtdump.bin"
APP_FO, APP_VA = 0xC66A4F0, 0x11CA39000
PAGES = [(0x11F1EC000, 0x11F1F0000), (0x11F1FC000, 0x11F200000), (0x11F200000, 0x11F204000),
         (0x11F208000, 0x11F20C000), (0x11F258000, 0x11F25C000), (0x11F260000, 0x11F264000),
         (0x11F2B4000, 0x11F2C0000)]
# Never tagged: network and accessory identifiers, and anything that looks like a format or path.
SKIP_SUBSTR = ("IEEE", "WPA", "SSID", "DMW-", "LUMIX Sync", "Bash", "pairing", "%", "\\", "http")
EXTRA = set("‪‬±→，×")
B36 = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ"
B62 = B36 + "abcdefghijklmnopqrstuvwxyz"


def ok(s):
    return (len(s) >= 2 and all(0x20 <= ord(c) < 0x7F or c in EXTRA for c in s)
            and any(c.isalnum() for c in s) and not any(x in s for x in SKIP_SUBSTR))


def strings(d, a, b):
    i, end = a - APP_VA + APP_FO, b - APP_VA + APP_FO
    while i < end:
        j = i
        while j < end and d[j:j + 2] != b"\0\0":
            j += 2
        if j > i:
            yield i - APP_FO + APP_VA, d[i:j].decode("utf-16le", "replace")
        i = j + 2


def main():
    d = DUMP.read_bytes()
    entries, n3, n2 = [], 0, 0
    for a, b in PAGES:
        for va, s in strings(d, a, b):
            if not ok(s):
                continue
            if len(s) == 2:
                if n2 >= len(B62):
                    continue
                tag = "@" + B62[n2]
                n2 += 1
            else:
                if n3 >= 36 * 36:
                    continue
                tag = "#" + B36[n3 // 36] + B36[n3 % 36]
                n3 += 1
                if tag == "#S9":   # never used as a tag
                    tag = "#" + B36[n3 // 36] + B36[n3 % 36]
                    n3 += 1
                if len(s) > 4:   # keep the start of the stock text after the tag, same length
                    tag = (tag + " " + s.replace("‪", "").replace("‬", ""))[:len(s)]
            entries.append((va, s, tag))
    pool, out = [], []
    for va, s, tag in entries:
        out.append((va, len(s), len(pool), tag))
        pool += [ord(c) for c in s]
        pool += [ord(c) for c in tag.ljust(len(s), "\0")]
    hdr = ROOT / "s5ii_os/kernel/kern_textmap_data.h"
    L = ["/* Made by s5ii_os/tools/gen_textmap.py from the FW 3.7 RAM dump. Don't edit. */",
         "/* Each entry: address - 0x1_0000_0000, length in UTF-16 units, pool index of the stock",
         "   text; the tag follows the stock text in the pool, padded with NUL to the same length. */",
         f"#define KTEXTMAP_COUNT {len(out)}U",
         f"static const ktext_t k_text[{len(out)}] = {{"]
    for va, n, p, tag in out:
        L.append(f"    {{ 0x{va & 0xFFFFFFFF:08X}U, {n}U, {p}U }}, /* {tag.split(' ')[0]} */")
    L.append("};")
    L.append(f"static const uint16_t k_text_pool[{len(pool)}] = {{")
    for i in range(0, len(pool), 16):
        L.append("    " + " ".join(f"0x{c:04X}," for c in pool[i:i + 16]))
    L += ["};", ""]
    hdr.write_text("\n".join(L))
    tsv = ROOT / "s5ii_os/docs/status/TEXTMAP_FW37.tsv"
    # Omit padding in the human-readable lookup only. Keep the exact pool above.
    T = ["tag\taddress\tstock_text"]
    for va, s, tag in entries:
        T.append(f"{tag.split(' ')[0]}\t0x{va:09X}\t{s.replace(chr(0x202a), '').replace(chr(0x202c), '').rstrip(' ')}")
    tsv.write_text("\n".join(T) + "\n")
    print(f"{len(out)} strings ({n3} tagged #xx, {n2} tagged @x), pool {len(pool) * 2} bytes")


if __name__ == "__main__":
    main()

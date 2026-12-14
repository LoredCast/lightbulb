#!/usr/bin/env python3
"""Check FW 3.7 gamma routing and USB diagnostic offsets against local dumps.

Read-only. Pass rtdump.elf and optionally --image <unpacked Linux Image>.
No camera connection, disassembler or third-party packages required.
"""
import argparse
import mmap
from pathlib import Path
import struct


def check(ok, label):
    if not ok:
        raise ValueError(f"unrecognized FW 3.7 layout at {label}")


def gamma(elf, settings=None):
    check(elf[:6] == b"\x7fELF\x02\x01", "ELF header")
    phoff, = struct.unpack_from("<Q", elf, 32)
    stride, count = struct.unpack_from("<HH", elf, 54)
    segments = []
    for i in range(count):
        kind, _, pos, va, _, length = struct.unpack_from("<IIQQQQ", elf, phoff + i*stride)
        if kind == 1:
            segments.append((pos, va, length))

    def read(addr, n):
        for pos, va, length in segments:
            if va <= addr and addr+n <= va+length:
                start = pos + addr - va
                return elf[start:start+n]
        raise ValueError(f"missing address {addr:#x}")

    def number(addr, fmt="I"):
        return struct.unpack("<"+fmt, read(addr, struct.calcsize("<"+fmt)))[0]

    def name(addr):
        return read(number(addr, "Q"), 40).split(b"\0")[0].decode("ascii")

    def immediate(pc, reg):
        op = number(pc)
        check(op & 0xffe0001f == 0x52800000 | reg, f"MOVZ at {pc:#x}")
        return op >> 5 & 0xffff

    check(name(0x11d227128) == "#LUMIXPHOTOSTYLE", "base tag")
    tags = [name(a) for a in range(0x11d227138, 0x11d227228, 8)]
    check(tags[-1] == "VLOG" and number(0x11d227118) == 0x1a801021, "last comparison")
    print("LUT base tags", ", ".join(tags))
    print("VLOG", immediate(0x11d227114, 0), "unmatched", immediate(0x11d227110, 1))

    # evm_filmmode.c has its own style/tag table and two settings banks.
    check(number(0x11cfa8d28, "Q") == 0x11e749b18, "style tag table")
    styles = {number(a, "H"): name(a+8) for a in range(0x11e749b18, 0x11e749c58, 16)}
    check(styles[10] == "VLOG" and 47 not in styles and number(0x11e749c58, "H") == 46,
          "style tag terminator")
    check(number(0x11cfa13bc) == 0x7100b41f, "adjustment style limit")
    check(read(number(0x11cfa1970, "Q"), 10) == bytes(range(10)), "custom indices")
    check(read(0x11e749af8, 10) == bytes(range(36, 46)), "custom style IDs")
    ui = number(0x11cfa4778, "Q")
    check(ui == 0x11608cbe0 and number(0x11d05a870, "Q") == ui, "UI state")
    check(number(0x11d2245d8, "Q") == 0x116e35a70, "ISP cache")
    check(all(number(a, "Q") == 0x11ea7e0f0 for a in (0x11d227c28, 0x11d227e18)),
          "built-in sample LUT references")
    check(read(ui + 0x114bc + 4*0x308 + 8, 22) == "Sample LUT3".encode("utf-16le"),
          "sample LUT library row")
    check(read(0x11d222d64, 32) == struct.pack("<8I", 0x51000400, 0x39000020, 0xb900005f,
          0xd65f03c0, 0x39000020, 0x52800040, 0xb9000040, 0xd65f03c0), "LUT ID mapping")
    for pc in (0x11cfa1f98, 0x11cfa2e38, 0x11cfa33f8):
        check(number(pc, "Q") == 0x10f810000, "settings shadow")
    for pc, offset in ((0x11cfa1f58, 0x610), (0x11cfa1f6c, 0x9ef),
                       (0x11cfa2dec, 0x11d), (0x11cfa2e20, 0x175),
                       (0x11cfa33ac, 0x133), (0x11cfa33e0, 0x18b),
                       (0x11cfa1f4c, 0xd11), (0x11d008248, 6), (0x11d05a810, 0xe0c)):
        check(number(pc) >> 10 == (0x39400000 >> 10) + offset, f"LDRB at {pc:#x}")
    check(number(0x11d008258, "Q") + 6 == 0x115d9b156, "bank switch")
    for i in range(41):
        entry = ui + 0x114bc + 0x308*i
        check(number(entry) == i and number(entry+4, "H") in (i, 65535), f"library row {i}")
    for i, title, base in ((0, "Vlog_709", 10), (1, "ARRI 709", 47)):
        entry = ui + 0x114bc + 0x308*i
        check(read(entry+8, 2*len(title)).decode("utf-16le") == title and
              number(entry+6, "H") == base, title)
    check(number(0x11cfa4834) == 0x7100bc1f and number(0x11cfa4838) == 0x540000c0 and
          immediate(0x11cfa4850, 0) == 46, "ARRI 709 base fallback")
    print("My Photo Style 1..10 = IDs 36..45. ARRI 709 base 47 resolves to unspecified 46.")
    if settings:
        # This snapshot may predate the RTOS dump. Do not mix its LUT indices
        # with names from the other snapshot or print user-assigned names.
        shadow = settings.read_bytes()
        check(len(shadow) == 0x106400, "LBSETT.BIN length")
        for group, base, enable, index in (("primary", 0xf610, 0x1011d, 0x10133),
                                           ("alternate", 0xf9ef, 0x10175, 0x1018b)):
            slots = []
            for slot in range(10):
                selected = [shadow[index+k] for k in (slot, slot+11) if shadow[enable+k]]
                if shadow[base+slot] == 10 and selected:
                    slots.append((slot+1, selected))
            print(group, "saved V-Log slots with enabled LUT indices", slots)

    # Capture-side halfword at +0x1c -> each 64-byte video info record at +4.
    check(number(0x11f8b5c78) == 0x7100545f, "capture selector limit")
    table = number(0x11f8b5f00, "Q")
    outputs = []
    for i in range(22):
        pc = 0x11f8b5d18 + 4*number(table+i, "b")
        if pc == 0x11f8b5d28:  # packed gamma / gamut pair
            check(number(pc+16) == 0xfd478860, "pair load")
            value = number(0x11f8b5f10)
        elif number(pc+12) == 0xb900045f:  # str wzr, [x2,#4]
            value = 0
        else:
            check(number(pc+16) == 0xb9000443, f"gamma store {i}")
            value = immediate(pc+12, 3)
        outputs.append(value)
    fallback = immediate(0x11f8b5c8c, 3)
    print("Gamma outputs for selectors 0..21", outputs, "default", fallback)
    check(32 not in outputs and fallback != 32, "capture gamma set")

    # Follow the same value through STC, MP4 and the text formatter.
    for source in (23, 24, 32):
        stc = immediate(0x11f63f84c + 4*number(0x11f97c758+source*2, "h"), 0)
        mp4 = immediate(0x11f636710 + 4*number(0x11f979afc+stc, "b"), 0)
        dest = 0x11f78068c + 4*number(0x11f9a5f7c+(mp4-1)*2, "h")
        label = name(0x11f974f20 + stc*8)
        print(f"{label}  STC {stc}  MP4 {mp4}  formatter {dest:#x}")
        if source == 32:
            check((label, mp4, dest) == ("ARRI_LOGC3", 32, 0x11f780ffc), "ARRI label")
            check(read(0x11f9ef3e8, 11) == b"ARRI LogC3\0", "movie text")


def linux(img):
    expected = dict(linux_banner=0x6f00bc, log_buf=0xc6bc48, log_buf_len=0xc6bcac,
                    log_first_idx=0xd3ae08, log_first_seq=0xd3ae00,
                    log_next_seq=0xd3adf8, __log_buf=0xd3db80)
    check(img[56:60] == b"ARM\x64" and struct.unpack_from("<Q", img, 8)[0] == 0x80000,
          "arm64 Image")
    check(struct.unpack_from("<Q", img, 0x870e00)[0] == 72706, "kallsyms count")
    tokens = [img[0x947100+i:0x947500].split(b"\0", 1)[0]
              for i in struct.unpack_from("<256H", img, 0x947500)]
    pos = 0x870f00
    seen = {}
    for i in range(72706):
        size = img[pos]
        raw = b"".join(tokens[x] for x in img[pos+1:pos+1+size])
        pos += 1+size
        symbol = raw[1:].decode("ascii", "replace")
        if symbol in expected:
            seen[symbol], = struct.unpack_from("<I", img, 0x829c00+i*4)
    check(seen == expected, "printk symbol offsets")
    banner = seen["linux_banner"]
    check(img.startswith(b"Linux version 4.19.124 ", banner) and
          img.startswith(b"#1 SMP Thu Jan 22 11:25:10 JST 2026", banner+97), "build")
    check(struct.unpack_from("<I", img, seen["log_buf_len"])[0] == 131072, "ring bytes")
    base = 0xffffff8008080000
    check(struct.unpack_from("<3Q", img, 0xb65188) ==
          (base+seen["log_buf"], 1027, base+seen["__log_buf"]), "buffer relocation")
    for marker in (b"new USB bus registered", b"New USB device found",
                   b"USB Mass Storage device detected", b"Attached SCSI %sdisk",
                   b"device descriptor read", b"USB disconnect"):
        check(marker in img, marker.decode())
    print("Linux build, USB message formats and all seven printk offsets verified")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("elf", type=Path)
    parser.add_argument("--image", type=Path)
    parser.add_argument("--settings", type=Path, help="optional LBSETT.BIN settings snapshot")
    args = parser.parse_args()
    with args.elf.open("rb") as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as data:
        gamma(data, args.settings)
    if args.image:
        linux(args.image.read_bytes())

#!/usr/bin/env python3
"""B14 verifier: video NR/sharpness parameter layer."""
from __future__ import annotations
import json, struct, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
for cand in (ROOT.parent / "s5ii_os" / "tools" / "instruments",
             Path(__file__).resolve().parents[4].joinpath("s5ii_os/tools/instruments")):
    if cand.is_dir():
        sys.path.insert(0, str(cand))
        break
from rtdump_index import DEFAULT_IMAGE, DEFAULT_RANGES, RtdumpIndex  # noqa: E402
from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM  # noqa: E402

CHECKS: list[dict] = []


def check(name: str, ok: bool, detail: str = "") -> None:
    CHECKS.append({"name": name, "ok": bool(ok), "detail": detail})


def cstr(idx, va: int, n: int = 128) -> str:
    return idx.read_va(va, n).split(b"\x00")[0].decode("latin1", "replace")


def main() -> int:
    md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
    with RtdumpIndex(DEFAULT_IMAGE, DEFAULT_RANGES) as idx:
        check("color_noise_string",
              "M_FILMMODE_ADJ_COLOR_NOISE" in cstr(idx, 0x1_1F0E4038, 80),
              cstr(idx, 0x1_1F0E4038, 80))
        check("grain_string",
              "M_FILMMODE_ADJ_GRAIN_EFFECT" in cstr(idx, 0x1_1F0E3F98, 80),
              cstr(idx, 0x1_1F0E3F98, 80))
        check("raw_sharp_string",
              "M_RAW_DEVELOPMENT_EFFECT_SHARP" in cstr(idx, 0x1_1F0E4F78, 80),
              cstr(idx, 0x1_1F0E4F78, 80))
        check("raw_nr_string",
              "M_RAW_DEVELOPMENT_EFFECT_NR" in cstr(idx, 0x1_1F0E4EB8, 80),
              cstr(idx, 0x1_1F0E4EB8, 80))

        # The video enum has no sharpness entry; this is the documented gap.
        found_sharp = False
        for seg in idx.spans:
            if seg.name != "app":
                continue
            d = idx.read_off(seg.file_off, seg.length)
            if b"M_FILMMODE_ADJ_SHARP" in d:
                found_sharp = True
                break
        check("no_video_adj_sharp", not found_sharp,
              "M_FILMMODE_ADJ_SHARP present" if found_sharp else "absent")

        # Builder and debug/apply anchors.
        check("builder_prologue",
              struct.unpack("<I", idx.read_va(0x1_1EE8A350, 4))[0] == 0xA9B653F3,
              f"0x{struct.unpack('<I', idx.read_va(0x1_1EE8A350, 4))[0]:08x}")

        builder = list(md.disasm(idx.read_va(0x1_1EE8A350, 0x300), 0x1_1EE8A350))
        check("builder_sends_packet",
              any(i.mnemonic == "bl" and i.op_str == "#0x11ce525d0" for i in builder),
              "bl 0x1CE525D0")

        dbg = list(md.disasm(idx.read_va(0x1_1EE89720, 0x160), 0x1_1EE89720))
        check("debug_reads_color_noise",
              any(i.mnemonic == "ldrb" and "x20, #0x1a]" in i.op_str for i in dbg),
              "ldrb w1,[x20,#0x1a]")
        check("debug_reads_grain",
              any(i.mnemonic == "ldrb" and "x20, #0x48]" in i.op_str for i in dbg),
              "ldrb w1,[x20,#0x48]")

        # String table entry for color noise.
        ptr, pad = struct.unpack("<II", idx.read_va(0x1_1EE8A128, 8))
        check("makeyc_table_color_noise", ptr == 0x1_F0E4010 and pad == 1,
              f"ptr=0x{ptr:x} pad={pad}")

        # IPU edge strings and table entry.
        ipu = cstr(idx, 0x1_1EAC38C0, 80)
        check("ipu_edge_gain_string", "unEdgeNormalizedGain" in ipu,
              ipu)
        ipu_ptr, ipu_pad = struct.unpack("<II", idx.read_va(0x1_1D2E28B0, 8))
        check("ipu_table_edge_gain", ipu_ptr == 0x1_EAC38C0 and ipu_pad == 1,
              f"ptr=0x{ipu_ptr:x} pad={ipu_pad}")

        # SDK CNR / R2Y edge NR strings.
        cnr = cstr(idx, 0x1_1EAFB650, 120)
        check("sdk_cnr_skip_string", "D_CE_IMGPIPE_SKIPC_CNR_OFL_CTRL" in cnr, cnr)
        r2y = cstr(idx, 0x1_1EC75530, 120)
        check("sdk_r2y_edge_nr_string", "r2y_ctrl_edge_cmn" in r2y, r2y)

        # Evidence files are present.
        for name in ("makeyc_enum_names.txt", "makeyc_table.txt",
                     "makeyc_strings.txt", "makeyc_debug_apply.dis",
                     "makeyc_builder.dis", "ipu_strings.txt", "ipu_table.txt",
                     "sdk_cnr_dge_strings.txt"):
            check(f"evidence_{name}", (ROOT / "evidence" / name).exists(), name)

    ok = all(c["ok"] for c in CHECKS)
    print(json.dumps({"ok": ok, "checks": CHECKS}, indent=2))
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())

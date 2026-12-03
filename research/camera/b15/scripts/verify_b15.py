#!/usr/bin/env python3
"""B15 verifier: MakeYC stills correction and video R2Y edge-NR path."""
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


def cstr(idx, va: int, n: int = 160) -> str:
    return idx.read_va(va, n).split(b"\x00")[0].decode("latin1", "replace")


def main() -> int:
    md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
    with RtdumpIndex(DEFAULT_IMAGE, DEFAULT_RANGES) as idx:
        # Evidence that MakeYC belongs to RAW stills development.
        app = idx.read_off(idx.spans[[s.name for s in idx.spans].index("app")].file_off,
                           [s for s in idx.spans if s.name == "app"][0].length)
        check("raw2yc_present", b"RAW2YC" in app)
        check("raw_make_yc_present", b"AVS_AVP_Dev_RAW_Make_YC" in app)
        check("no_video_avs_make_yc",
              b"AVS_AVP_Dev_MOV_Make_YC" not in app and b"AVS_AVP_Dev_VIDEO_Make_YC" not in app)

        check("makeyc_builder_prologue",
              struct.unpack("<I", idx.read_va(0x1_1EE8A350, 4))[0] == 0xA9B653F3,
              f"0x{struct.unpack('<I', idx.read_va(0x1_1EE8A350, 4))[0]:08x}")
        caller = list(md.disasm(idx.read_va(0x1_1EE8AFD0, 0x40), 0x1_1EE8AFD0))
        check("makeyc_raw_caller",
              any(i.mnemonic == "bl" and i.op_str == "#0x11ee8a350" for i in caller),
              "bl 0x1EE8A350")

        # Video R2Y edge-NR control.
        check("r2y_edge_control_prologue",
              struct.unpack("<I", idx.read_va(0x1_1DABF0D0, 4))[0] == 0xA9B653F3,
              f"0x{struct.unpack('<I', idx.read_va(0x1_1DABF0D0, 4))[0]:08x}")
        edge = list(md.disasm(idx.read_va(0x1_1DABF0D0, 0x1C0), 0x1_1DABF0D0))
        offs = {f"#0x{o:x}" for o in range(0x2f88, 0x2ff0, 4)}
        seen = set()
        for i in edge:
            for token in offs:
                if token in i.op_str:
                    seen.add(token)
        check("r2y_edge_param_offsets", len(seen) >= 8,
              f"{len(seen)} of {len(offs)} offsets present")

        # Caller copies the four video parameter bytes and calls the control.
        vid = list(md.disasm(idx.read_va(0x1_1D4942FC, 0x40), 0x1_1D4942FC))
        check("r2y_caller_calls_control",
              any(i.mnemonic == "bl" and i.op_str == "#0x11dabf0d0" for i in vid),
              "bl 0x1DABF0D0")
        for off in (0xB8, 0xB9, 0xBA, 0xBB):
            check(f"r2y_caller_param_{off:x}",
                  any(i.mnemonic == "ldrb" and f"x26, #0x{off:x}]" in i.op_str for i in vid),
                  f"ldrb [x26,#0x{off:x}]")

        # String table entries.
        p1, pad1 = struct.unpack("<II", idx.read_va(0x1_1DABF0B8, 8))
        p2, pad2 = struct.unpack("<II", idx.read_va(0x1_1DABF0C0, 8))
        check("r2y_string_table",
              p1 == 0x1EC75530 and pad1 == 1 and p2 == 0x1EC75578 and pad2 == 1,
              f"0x{p1:x}/0x{p2:x}")
        check("r2y_edge_cmn_string",
              "r2y_ctrl_edge_cmn" in cstr(idx, 0x1_1EC75530, 120),
              cstr(idx, 0x1_1EC75530, 120))

        # IPU edge/sharpness anchor.
        check("ipu_edge_gain_string",
              "unEdgeNormalizedGain" in cstr(idx, 0x1_1EAC38C0, 96),
              cstr(idx, 0x1_1EAC38C0, 96))

        for name in ("raw2yc_strings.txt", "makeyc_raw_caller.dis",
                     "makeyc_builder.dis", "r2y_edge_control.dis",
                     "r2y_edge_caller.dis", "r2y_edge_params.txt",
                     "ipu_edge_strings.txt"):
            check(f"evidence_{name}", (ROOT / "evidence" / name).exists(), name)

        readme = (ROOT / "README_B15_VIDEO_NR_CORRECTION.md").read_text()
        check("readme_correction", "RAW stills" in readme and "video" in readme)

    ok = all(c["ok"] for c in CHECKS)
    print(json.dumps({"ok": ok, "checks": CHECKS}, indent=2))
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())

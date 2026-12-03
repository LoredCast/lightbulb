#!/usr/bin/env python3
"""Write the B9 disassembly excerpts from the FW 3.7 dump (host-only)."""
from __future__ import annotations

import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "s5ii_os" / "tools" / "instruments"))
from rtdump_index import DEFAULT_IMAGE, DEFAULT_RANGES, RtdumpIndex  # noqa: E402

OUT = Path(__file__).resolve().parents[1] / "evidence"


def dump(idx: RtdumpIndex, lo: int, hi: int) -> str:
    return idx.disassemble_va(lo, hi - lo)


def main() -> int:
    OUT.mkdir(parents=True, exist_ok=True)
    with RtdumpIndex(DEFAULT_IMAGE, DEFAULT_RANGES) as idx:
        header = """ProRes codec format dump function 0x1_1F526C10 and format strings.
The function reads w3 = [x1] (codec format):
  0=422HQ, 1=422, 2=422LT, 3=422PROXY, 4=4444XQ, 5=4444,
  8=RAWHQ, 9=RAW, 10=RAWHQ1pass, 11=RAW1pass.
For 8..11 it also reads [x1+0x18] and prints the Bayer CFA pattern.
"""
        text = header + dump(idx, 0x1_1F526C10, 0x1_1F526DC0)
        text += "\nFormat/CFA strings:\n"
        for va, end in ((0x1_1F9B6B80, 0x1_1F9B6C08),):
            raw = idx.read_va(va, end - va)
            for chunk in raw.split(b"\x00"):
                if chunk:
                    text += f"  0x{va:x}: {chunk.decode('latin1', 'replace')}\n"
                va += len(chunk) + 1
        (OUT / "prores_format_enum.dis").write_text(text, encoding="utf-8")

        header = """MOV sample-entry builder 0x1_1F75D7A0: codec quality -> APR fourcc.
  quality 1 -> apcn (ProRes 422)
  quality 2 -> apch (ProRes 422 HQ)
  quality 3 -> aprn (ProRes RAW)
  quality 4 -> aprh (ProRes RAW HQ)
The fourcc table is at 0x1_1F9EEDC0.
"""
        text = header + dump(idx, 0x1_1F75D7A0, 0x1_1F75DA48)
        text += "\nFourcc table 0x1_1F9EEDC0..0x1_1F9EEDE8:\n"
        raw = idx.read_va(0x1_1F9EEDC0, 0x28)
        for off in range(0, 0x28, 8):
            text += f"  0x{0x1_1F9EEDC0 + off:x}: {raw[off:off+4].decode('latin1', 'replace')}\n"
        (OUT / "prores_mov_fourcc.dis").write_text(text, encoding="utf-8")

        header = """ProRes plug-in task 0x1_1F5272A0: message dispatch.
The task reads a command word at [msg+8] and dispatches frame/control paths.
The frame-validation path at 0x1_1F527D74 checks the frame pointer alignment,
then calls 0x1_1F526A80 (frame-rate/geometry dump) and 0x1_1F526C10
(codec/CFA dump), then 0x1_1F5255A0 (state query).
The actual hardware submission is behind the opaque [x19+0x208] interface and
is not proven by this excerpt.
"""
        text = header + dump(idx, 0x1_1F5272A0, 0x1_1F527380)
        text += "\n\nFrame-validation path:\n"
        text += dump(idx, 0x1_1F527D74, 0x1_1F527E38)
        (OUT / "prores_task_dispatch.dis").write_text(text, encoding="utf-8")

        header = """ProRes configuration method 0x1_1F500450 (vtable slot 0x1_1F9B5780).
It reads width/height from x19+0x1ac/+0x1b0, fills the config struct at
x19+0x2c0, and submits the control object at x19+0x290 via 0x1_1F521B10.
This is configuration/initialization, not proven per-frame Bayer submission.
"""
        text = header + dump(idx, 0x1_1F500450, 0x1_1F500690)
        (OUT / "prores_config_method.dis").write_text(text, encoding="utf-8")

    print("B9 disassembly written to", OUT)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

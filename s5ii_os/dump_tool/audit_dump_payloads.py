#!/usr/bin/env python3
"""Static binary audit for the S5 II, S5 IIX, and S9 AArch64 RAM dumper payloads.

Verifies:
  - 0 FP/NEON instructions
  - 0 LSE atomic instructions
  - 0 undefined symbols
  - exact entry point VAs and cave size budgets
  - required hardware safety instructions (AT S1E1R, MRS PAR_EL1, DC CVAC)
"""
from __future__ import annotations

import re
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
BUILD = HERE / "build"

FP_NEON_RE = re.compile(
    r"\b(fadd|fsub|fmul|fdiv|fmov|fcvt|fcmp|fcsel|fmadd|fmsub|fsqrt|"
    r"scvtf|ucvtf|fcvtzs|fcvtzu|ld1|st1|dup|ins|umov|smov|fmla|fmls|"
    r"v[0-9]+\.|q[0-9]+|d[0-9]+|s[0-9]+|h[0-9]+)\b",
    re.IGNORECASE,
)
LSE_RE = re.compile(
    r"\b(ldadd|ldclr|ldeor|ldset|ldsmax|ldsmin|ldumax|ldumin|swp|cas|casp)[abhl]*\b",
    re.IGNORECASE,
)

TARGETS = [
    {
        "name": "s5ii_ram_dump",
        "entry": 0x11FC16400,
        "max_bytes": 0xB80,  # 0x11FC16400..0x11FC16F7F
        "must_have": ["at\ts1e1r", "par_el1", "dc\tcvac", "dc\tivac", "ic\tiallu"],
        "must_bytes": [0xAA0003E4.to_bytes(4, "little"), 0x11FCF02D4.to_bytes(8, "little")],
    },
    {
        "name": "s5iix_ram_dump",
        "entry": 0x11FC16400,
        "max_bytes": 0xB80,  # 0x11FC16400..0x11FC16F7F
        "must_have": ["at\ts1e1r", "par_el1", "dc\tcvac", "dc\tivac", "ic\tiallu"],
        "must_bytes": [0xAA0003E4.to_bytes(4, "little"), 0x11FCEFD54.to_bytes(8, "little")],
    },
    {
        "name": "s9_ram_dump",
        "entry": 0x11E5AA400,
        "max_bytes": 0x1200,  # 0x11E5AA400..0x11E5AB5FF
        "must_have": ["at\ts1e1r", "par_el1", "dc\tcvac"],
        "must_bytes": [],
    },
]


def run_cmd(cmd: list[str]) -> str:
    r = subprocess.run(cmd, capture_output=True, text=True, check=True)
    return r.stdout


def audit_one(t: dict) -> None:
    elf = BUILD / f"{t['name']}.elf"
    raw = BUILD / f"{t['name']}.bin"
    assert elf.is_file() and raw.is_file(), f"missing build output for {t['name']}"

    data = raw.read_bytes()
    assert 0 < len(data) <= t["max_bytes"], (
        f"{t['name']}: size {len(data)} exceeds budget {t['max_bytes']}"
    )

    nm = run_cmd(["llvm-nm", "-u", str(elf)]).strip()
    assert nm == "", f"{t['name']}: undefined symbols:\n{nm}"

    syms = run_cmd(["llvm-nm", str(elf)])
    m = re.search(r"([0-9a-fA-F]+)\s+T\s+_start\b", syms)
    assert m is not None, f"{t['name']}: missing _start"
    entry = int(m.group(1), 16)
    assert entry == t["entry"], f"{t['name']}: _start {entry:#x} != {t['entry']:#x}"

    dis = run_cmd(["llvm-objdump", "-d", "--no-show-raw-insn", str(elf)])
    fp_hits: list[str] = []
    lse_hits: list[str] = []
    for line in dis.splitlines():
        if "\t" not in line:
            continue
        # Strip address prefix and comments
        insn = line.split("\t", 1)[1].split("//", 1)[0].strip()
        if not insn or insn.startswith(".word") or insn.startswith(".short") or insn.startswith(".byte"):
            continue
        if FP_NEON_RE.search(insn):
            fp_hits.append(line.strip())
        if LSE_RE.search(insn):
            lse_hits.append(line.strip())

    assert not fp_hits, f"{t['name']}: FP/NEON instructions found:\n" + "\n".join(fp_hits[:10])
    assert not lse_hits, f"{t['name']}: LSE atomics found:\n" + "\n".join(lse_hits[:10])

    dis_low = dis.lower()
    for req in t["must_have"]:
        assert req in dis_low, f"{t['name']}: missing required instruction {req!r}"
    for b in t["must_bytes"]:
        assert b in data, f"{t['name']}: missing required constant {b.hex()}"

    print(
        f"OK: {t['name']:<15s} {len(data):4d} / {t['max_bytes']:4d} B "
        f"(entry {entry:#x}, 0 FP/NEON, 0 LSE, 0 undef)"
    )


def main() -> int:
    for t in TARGETS:
        audit_one(t)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

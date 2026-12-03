#!/usr/bin/env python3
"""Strict verifier for the assembled T1 ProRes RAW patch payload.

Checks the source/binary identity and, when Capstone is available, disassembles
the payload and enforces the exact store sequence, data-cache cleans, two
instruction-cache invalidations, and return branch.

If Capstone is unavailable, the verifier still checks the exact size and SHA-256
of the expected binary, but reports that semantic disassembly was skipped.
"""
from __future__ import annotations

import hashlib
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BIN = ROOT / "build" / "prores_raw_patch.bin"
CAVE_LIMIT = 720
RETURN_VA = 0x1_1FCF02D4
EXPECTED_SIZE = 392
EXPECTED_SHA256 = "bff993cd0ca05b68e508b1fcc0807e52e06a1b687ed8d1aa9629f829cd1e3727"

# Exact store sequence: handler restore, two cave saves, seven patch words,
# completion marker.
STORE_PLAN = [
    (0x1_1FCF02D0, 0xAA0003E4, 4, "handler restore"),
    (0x4_1FCF02A0, None, 8, "save x0"),
    (0x4_1FCF02A8, None, 8, "save x30"),
    (0x1_0FA52140, 0x00000004, 4, "master 0x0158 f2 = FHD"),
    (0x1_0FA5214C, 0x000000FA, 4, "master 0x0158 bitrate = 250"),
    (0x1_1E6CA8F0, 0x0EE6B280, 4, "descriptor 0x3B1 bitrate"),
    (0x1_1E75722C, 0xFFFF0158, 4, "P001 sentinel = 0x0158 + 0xFFFF"),
    (0x1_0FA016D8, 0x01010158, 4, "UI hidden alternate"),
    (0x1_0F9F_EF48, 0x00040009, 4, "format buffer fmt=9/vis=4"),
    (0x1_1D063FCC, 0xD2804821, 4, "four-ID predicate mask 0x241"),
    (0x4_1FCF02C0, 0x50524150, 4, "completion marker"),
]
EXPECTED_DCS = [0x1_1FCF02D0] + [a for a, _, _, _ in STORE_PLAN[3:10]]
EXPECTED_BRANCHES = [RETURN_VA]

try:
    from capstone import CS_ARCH_ARM64, CS_MODE_ARM, Cs
    from capstone.arm64 import ARM64_OP_IMM, ARM64_OP_MEM, ARM64_OP_REG
    HAVE_CAPSTONE = True
except Exception:  # noqa: BLE001 - optional dependency in a bare environment
    HAVE_CAPSTONE = False


def _shift(insn) -> int:
    m = re.search(r"lsl #(\d+)", insn.op_str)
    return int(m.group(1)) if m else 0


def _canon(insn, reg: int) -> str:
    name = insn.reg_name(reg)
    if name.startswith("w"):
        return "x" + name[1:]
    return name


def track(code: bytes):
    md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
    md.detail = True
    regs: dict[str, int] = {}
    stores: list[tuple[int, int, int]] = []
    dcs: list[int] = []
    ics: list[int] = []
    branches: list[int] = []
    calls: list[int] = []
    isb = 0
    dsb = 0
    for insn in md.disasm(code, 0):
        ops = insn.operands
        if insn.mnemonic == "movz" and len(ops) >= 2 and ops[0].type == ARM64_OP_REG:
            reg = _canon(insn, ops[0].reg)
            regs[reg] = (ops[1].imm & 0xFFFF) << _shift(insn)
        elif insn.mnemonic == "movk" and len(ops) >= 2 and ops[0].type == ARM64_OP_REG:
            reg = _canon(insn, ops[0].reg)
            shift = _shift(insn)
            imm = (ops[1].imm & 0xFFFF) << shift
            regs[reg] = (regs.get(reg, 0) & ~(0xFFFF << shift)) | imm
        elif insn.mnemonic == "mov" and len(ops) >= 2 and ops[0].type == ARM64_OP_REG:
            reg = _canon(insn, ops[0].reg)
            if ops[1].type == ARM64_OP_IMM:
                regs[reg] = ops[1].imm
            elif ops[1].type == ARM64_OP_REG:
                regs[reg] = regs.get(_canon(insn, ops[1].reg), 0)
            else:
                regs.pop(reg, None)
        elif insn.mnemonic == "str" and len(ops) >= 2 and ops[0].type == ARM64_OP_REG and ops[1].type == ARM64_OP_MEM:
            src = _canon(insn, ops[0].reg)
            mem = ops[1].mem
            base = _canon(insn, mem.base)
            if base in regs:
                width = 4 if insn.reg_name(ops[0].reg).startswith("w") else 8
                stores.append((regs[base] + mem.disp, regs.get(src, 0) & 0xFFFFFFFF, width))
        elif insn.mnemonic == "dc" and "cvac" in insn.op_str and len(ops) >= 2 and ops[1].type == ARM64_OP_REG:
            reg = _canon(insn, ops[1].reg)
            if reg in regs:
                dcs.append(regs[reg])
        elif insn.mnemonic == "ic" and "iallu" in insn.op_str:
            ics.append(insn.address)
        elif insn.mnemonic == "isb":
            isb += 1
        elif insn.mnemonic == "dsb":
            dsb += 1
        elif insn.mnemonic in ("bl", "blr"):
            calls.append(insn.address)
        elif insn.mnemonic in ("br", "b") and len(ops) >= 1 and ops[0].type == ARM64_OP_REG:
            reg = _canon(insn, ops[0].reg)
            if reg in regs:
                branches.append(regs[reg])
    return stores, dcs, ics, branches, calls, isb, dsb


def main() -> int:
    if not BIN.exists():
        print(f"missing {BIN}; run `make prores-patch`", file=sys.stderr)
        return 2
    code = BIN.read_bytes()
    sha = hashlib.sha256(code).hexdigest()
    errors: list[str] = []
    if len(code) > CAVE_LIMIT:
        errors.append(f"payload {len(code)} B > cave {CAVE_LIMIT} B")
    if len(code) != EXPECTED_SIZE:
        errors.append(f"payload size {len(code)} != expected {EXPECTED_SIZE}")

    report: dict = {
        "binary": str(BIN),
        "size": len(code),
        "sha256": sha,
        "semantic_checks": "capstone" if HAVE_CAPSTONE else "skipped (capstone unavailable)",
    }

    if not HAVE_CAPSTONE:
        # Artifact-identity fallback only. The exact expected binary is still
        # checked, but store/cache ordering is not re-derived.
        if sha != EXPECTED_SHA256:
            errors.append(f"binary SHA-256 {sha} != expected {EXPECTED_SHA256}")
        report["ok"] = not errors
        report["errors"] = errors
        print(json.dumps(report, indent=2))
        return 0 if not errors else 1

    stores, dcs, ics, branches, calls, isb, dsb = track(code)
    observed = [(a, v, w) for a, v, w in stores if a >= 0x1_0000_0000]
    report["stores"] = [{"addr": f"0x{a:x}", "value": f"0x{v:08x}", "width": w}
                        for a, v, w in observed]
    report["dc_cvac"] = [f"0x{a:x}" for a in dcs]
    report["ic_iallu"] = len(ics)
    report["branches"] = [f"0x{x:x}" for x in branches]
    report["calls"] = [f"0x{x:x}" for x in calls]

    if [a for a, _, _ in observed] != [a for a, _, _, _ in STORE_PLAN]:
        errors.append("store sequence does not match the expected plan")
    else:
        for (addr, value, width, label), (_, got, got_width) in zip(STORE_PLAN, observed):
            if got_width != width:
                errors.append(f"0x{addr:x} {label}: expected {width}-byte store, got {got_width}")
            if value is not None and got != value:
                errors.append(f"0x{addr:x} {label}: expected 0x{value:08x}, got 0x{got:08x}")
    if dcs != EXPECTED_DCS:
        errors.append(f"dc cvac sequence {[hex(x) for x in dcs]} != {[hex(x) for x in EXPECTED_DCS]}")
    if len(ics) != 2:
        errors.append(f"expected 2 ic iallu, got {len(ics)}")
    if branches != EXPECTED_BRANCHES:
        errors.append(f"branches {[hex(x) for x in branches]} != {[hex(x) for x in EXPECTED_BRANCHES]}")
    if calls:
        errors.append(f"unexpected call instructions: {[hex(x) for x in calls]}")
    if isb < 2 or dsb < 4:
        errors.append(f"insufficient barriers: isb={isb}, dsb={dsb}")
    # With Capstone, the semantic store/cache/control-flow checks are the
    # authority; a rebuilt binary may differ in incidental encoding. The SHA is
    # only the fallback identity check when Capstone is unavailable.
    report["ok"] = not errors
    report["errors"] = errors
    print(json.dumps(report, indent=2))
    return 0 if not errors else 1


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Verify the PWCH base and +0x80/+0x84 firmware evidence."""
import struct
from pathlib import Path

HERE = Path(__file__).resolve().parent

def word(binary: str, base: int, va: int) -> int:
    b = (HERE / binary).read_bytes()
    off = va - base
    return struct.unpack_from("<I", b, off)[0]

def qword(binary: str, base: int, va: int) -> int:
    b = (HERE / binary).read_bytes()
    off = va - base
    return struct.unpack_from("<Q", b, off)[0]

# Wrapper literal: 0x16000000
assert qword("s5ii_impro_pwch_ldiv_8k.bin", 0x1_1DAA_B100, 0x1_1DAA_BC28) == 0x16000000

# Setter writes: +0x84 from a 2-bit field, +0x80 from a full 32-bit field.
assert word("s5ii_impro_p2m_pwch_reg_2k.bin", 0x1_1DAA_4B00, 0x1_1DAA_4F64) == 0xB9008402
assert word("s5ii_impro_p2m_pwch_reg_2k.bin", 0x1_1DAA_4B00, 0x1_1DAA_4F7C) == 0xB9008001

# Raw dump at 0x16007080: +0x80 = 0, +0x84 = 1.
text = (HERE / "pwch0_231926.txt").read_text()
line = next(l for l in text.splitlines() if "16007080" in l)
bytes_ = bytes.fromhex("".join(line.split()[1:17]))
assert struct.unpack_from("<I", bytes_, 0)[0] == 0
assert struct.unpack_from("<I", bytes_, 4)[0] == 1

print("verify_mapping: PASS")

#!/usr/bin/env python3
"""Verify the B5 offline handler-to-container evidence."""
import struct
from pathlib import Path

HERE = Path(__file__).resolve().parent
BIN = HERE / "evidence" / "s5ii_sen_core_16k.bin"
BASE = 0x1_1D4BA270

b = BIN.read_bytes()

def word(va: int) -> int:
    return struct.unpack_from("<I", b, va - BASE)[0]

def qword(va: int) -> int:
    return struct.unpack_from("<Q", b, va - BASE)[0]

assert word(0x1_1D4BA270) == 0xA9B553F3, "site instruction changed"
assert word(0x1_1D4BA374) == 0xF943C443, "literal load changed"
assert qword(0x1_1D4BA788) == 0x1_1786FB38, "container base literal changed"
assert word(0x1_1D4BA37C) == 0xD2805A04, "stride instruction changed"
assert word(0x1_1D4BA384) == 0x7980BC00, "+0x5E link load changed"
assert word(0x1_1D4BA3B0) == 0x7980C400, "+0x62 link load changed"
assert word(0x1_1D4BA3DC) == 0x7980C820, "+0x64 link load changed"
assert word(0x1_1D4BA408) == 0x97FD110E, "call target changed"

print("verify_b5_handler: PASS")

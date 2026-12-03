#!/usr/bin/env python3
"""B12 verifier: join quality/master/descriptor records to the 0x60-byte
encoder mode table and check the corrected ProRes profile mapping.

Checks (all offline, FW 3.7 dump required):
  1. selector table pointer
  2. 0x0158 -> 0x3B1
  3. 0x0159 -> 0x3B3
  4. 0x015B -> 0x3B7
  5. 0x01EF -> 0x40F
  6. 0x0167 -> 0x409
  7. master 0x0158 f2/f5 stock
  8. descriptor 0x3B1 bps/profile stock
  9. mode row 0x1DC3D1A0 geometry/f3c/bps stock
 10. 0x0158 mode row f3c == 9 (RAW)
 11. 0x0159 mode row f3c == 8 (422 HQ)
 12. 0x015B mode row f3c == 7 (422)
 13. live FHD 0x01EF -> f3c == 7, 151 Mbps
 14. live FHD 0x0167 -> f3c == 8, 227 Mbps
 15. no master f1=9 record above 3000 Mbps
 16. the four exposure-patch words are stock
 17. exposure payload size/hash
"""
from __future__ import annotations
import hashlib, json, struct, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
for cand in (ROOT / "s5ii_os" / "tools" / "instruments",
             Path(__file__).resolve().parents[4].joinpath("s5ii_os/tools/instruments")):
    if cand.is_dir():
        sys.path.insert(0, str(cand))
        break
from rtdump_index import DEFAULT_IMAGE, DEFAULT_RANGES, RtdumpIndex  # noqa: E402
from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM  # noqa: E402

TABLE = 0x1_1E7480EC
BASE = 0x1_1CF7DDD8
DESC = 0x1_1E6CA8D8
MASTER = 0x1_0FA4ECE0
MODE_0158 = 0x1_1DC3D1A0
FHD_01EF = 0x1_1DC28BC0
FHD_0167 = 0x1_1DC28C20
PATCH_BIN = ROOT / "s5ii_os" / "build" / "prores_raw_expose.bin"
if not PATCH_BIN.exists():
    PATCH_BIN = Path(__file__).resolve().parents[1] / "patches" / "prores_raw_expose.bin"
PATCH_SHA = "0eadb294328bdbecd4aa1ae1354d15573fa2ccb654aa3ec6b98443a0d206f0d6"

checks: list[dict] = []

def check(name: str, ok: bool, detail: str = "") -> None:
    checks.append({"name": name, "ok": bool(ok), "detail": detail})

def u32(idx, va: int) -> int:
    return struct.unpack("<I", idx.read_va(va, 4))[0]

def u16(idx, va: int) -> int:
    return struct.unpack("<H", idx.read_va(va, 2))[0]

def desc_id(idx, md, qid: int) -> int | None:
    ent = struct.unpack("<h", idx.read_va(TABLE + qid * 2, 2))[0]
    tgt = BASE + (ent << 2)
    val = None
    for ins in md.disasm(idx.read_va(tgt - 0x10, 0x20), tgt - 0x10):
        if ins.address > tgt + 4:
            break
        if ins.mnemonic == "mov" and ins.op_str.startswith("w1, #"):
            try:
                val = int(ins.op_str.split("#")[1], 16)
            except ValueError:
                pass
    return val

def mode_row(idx, va: int) -> tuple[int, int, int, int]:
    width = u32(idx, va + 0x2C)
    height = u32(idx, va + 0x30)
    f3c = u32(idx, va + 0x3C)
    bps = u32(idx, va + 0x54)
    return width, height, f3c, bps

def main() -> int:
    md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
    with RtdumpIndex(DEFAULT_IMAGE, DEFAULT_RANGES) as idx:
        ptr = struct.unpack("<Q", idx.read_va(0x1_1CF7ECF8, 8))[0]
        check("selector_table_pointer", ptr == TABLE, f"0x{ptr:x}")
        for qid, want in ((0x0158, 0x3B1), (0x0159, 0x3B3), (0x015B, 0x3B7),
                          (0x01EF, 0x40F), (0x0167, 0x409)):
            got = desc_id(idx, md, qid)
            check(f"qid_{qid:#06x}_to_{want:#05x}", got == want, f"got {got and hex(got)}")

        m = struct.unpack("<10I", idx.read_va(MASTER + 0x158 * 0, 0x28)) if False else None
        # master records are not indexed by id; scan
        masters = {}
        for i in range(459):
            w = struct.unpack("<10I", idx.read_va(MASTER + i * 0x28, 0x28))
            if w[0] == 0x81FA:
                break
            masters[w[0]] = w
        w = masters[0x0158]
        check("master_0158_f2", w[2] == 0x0A, f"0x{w[2]:x}")
        check("master_0158_f5", w[5] == 2215, str(w[5]))
        check("master_0158_f8_f9", (w[8], w[9]) == (3, 2), f"{w[8]},{w[9]}")

        check("desc_3b1_bps", u32(idx, DESC + 0x18) == 0x840637C0,
              f"0x{u32(idx, DESC + 0x18):08x}")
        check("desc_3b1_profile", u32(idx, DESC + 0x38) == 0x42,
              f"0x{u32(idx, DESC + 0x38):x}")

        width, height, f3c, bps = mode_row(idx, MODE_0158)
        check("mode_0158_geometry", (width, height) == (5728, 3024), f"{width}x{height}")
        check("mode_0158_f3c", f3c == 9, f"0x{f3c:x}")
        check("mode_0158_bps", bps == 0x840533EB, f"0x{bps:08x}")

        for name, va, want_f3c in (("0159", 0x1_1DC3D740, 8), ("015b", 0x1_1DC3D6E0, 7)):
            _, _, f3c, _ = mode_row(idx, va)
            check(f"mode_{name}_f3c", f3c == want_f3c, f"0x{f3c:x}")

        for name, va, want_f3c, want_bps in (("01ef", FHD_01EF, 7, 151_200_000),
                                             ("0167", FHD_0167, 8, 226_900_000)):
            width, height, f3c, bps = mode_row(idx, va)
            check(f"fhd_{name}_geometry", (width, height) == (1920, 1080), f"{width}x{height}")
            check(f"fhd_{name}_f3c", f3c == want_f3c, f"0x{f3c:x}")
            check(f"fhd_{name}_bps", abs(bps - want_bps) < 2_000_000, f"{bps/1e6:.1f}M")

        over = [qid for qid, m in masters.items()
                if m[1] == 9 and m[2] in (4, 6, 0xA) and m[5] > 3000]
        check("no_s5m2_prores_master_above_3000M", not over, str(over))

        check("gate_stock", u32(idx, 0x1_1D063FCC) == 0xD2804861,
              f"0x{u32(idx, 0x1_1D063FCC):08x}")
        check("p001_stock", u32(idx, 0x1_1E75722C) == 0x0000FFFF,
              f"0x{u32(idx, 0x1_1E75722C):08x}")
        check("ui_stock", u32(idx, 0x1_0FA016D8) == 0x010181EF,
              f"0x{u32(idx, 0x1_0FA016D8):08x}")
        check("fmtbuf_stock", u32(idx, 0x1_0F9FEF48) == 0x0004000B,
              f"0x{u32(idx, 0x1_0F9FEF48):08x}")

    if PATCH_BIN.exists():
        data = PATCH_BIN.read_bytes()
        check("payload_size", len(data) == 296, str(len(data)))
        check("payload_sha256", hashlib.sha256(data).hexdigest() == PATCH_SHA,
              hashlib.sha256(data).hexdigest())
    else:
        check("payload_size", False, "missing build/prores_raw_expose.bin")
        check("payload_sha256", False, "missing")

    ok = all(c["ok"] for c in checks)
    out = {"ok": ok, "checks": checks}
    print(json.dumps(out, indent=2))
    return 0 if ok else 1

if __name__ == "__main__":
    raise SystemExit(main())

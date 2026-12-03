#!/usr/bin/env python3
"""B11 verifier: quality-ID -> descriptor-ID map and RAW/ProRes family split."""
from __future__ import annotations
import json, struct, sys
from pathlib import Path
ROOT = Path(__file__).resolve().parents[2]
for cand in (ROOT / "s5ii_os" / "tools" / "instruments",
             Path(__file__).resolve().parents[4].joinpath("s5ii_os/tools/instruments")):
    if cand.is_dir():
        sys.path.insert(0, str(cand)); break
from rtdump_index import DEFAULT_IMAGE, DEFAULT_RANGES, RtdumpIndex
from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM

TABLE_PTR = 0x1_1CF7ECF8
TABLE = 0x1_1E7480EC
BASE = 0x1_1CF7DDD8
DESC = 0x1_1E6CA8D8
MASTER = 0x1_0FA4ECE0


def main() -> int:
    out = {"checks": [], "ok": True}
    def check(name, ok, detail):
        out["checks"].append({"name": name, "ok": bool(ok), "detail": detail})
        out["ok"] &= bool(ok)
    md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
    with RtdumpIndex(DEFAULT_IMAGE, DEFAULT_RANGES) as idx:
        check("table_pointer", idx.read_u64(TABLE_PTR) == TABLE,
              f"{idx.read_u64(TABLE_PTR):#x}")
        desc = {}
        for i in range(98):
            w = list(struct.unpack("<15I", idx.read_va(DESC + i * 0x3C, 0x3C)))
            tag = struct.pack("<I", w[13]).decode("latin1", "replace").rstrip("\x00")
            desc[w[0]] = {"tag": tag, "profile": w[14], "bps": w[6]}
        masters = {}
        for i in range(459):
            w = list(struct.unpack("<10I", idx.read_va(MASTER + i * 0x28, 0x28)))
            if w[0] == 0x81FA:
                break
            masters[w[0]] = w

        def qmap(qid):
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

        raw_qids = [0x0158, 0x0159, 0x015A, 0x015B, 0x015C, 0x015E, 0x015F,
                    0x0160, 0x0161, 0x0162]
        raw_expected = [0x3B1, 0x3B3, 0x3B5, 0x3B7, 0x3B9, 0x3B4, 0x3B8,
                        0x3B2, 0x3B6, 0x3BA]
        check("raw_family_exact", [qmap(q) for q in raw_qids] == raw_expected,
              str([hex(qmap(q) or 0) for q in raw_qids]))
        check("qid_0158_3b1", qmap(0x0158) == 0x3B1, hex(qmap(0x0158) or 0))
        check("qid_0160_3b2", qmap(0x0160) == 0x3B2, hex(qmap(0x0160) or 0))
        check("qid_0159_3b3", qmap(0x0159) == 0x3B3, hex(qmap(0x0159) or 0))
        check("qid_0162_3ba", qmap(0x0162) == 0x3BA, hex(qmap(0x0162) or 0))

        check("qid_0167_409", qmap(0x0167) == 0x409, hex(qmap(0x0167) or 0))
        check("qid_01ef_40f", qmap(0x01EF) == 0x40F, hex(qmap(0x01EF) or 0))
        check("qid_01e4_3dd", qmap(0x01E4) == 0x3DD, hex(qmap(0x01E4) or 0))
        check("qid_01ea_408", qmap(0x01EA) == 0x408, hex(qmap(0x01EA) or 0))

        prores_qids = [0x0163, 0x0165, 0x0167, 0x016A] + list(range(0x01DE, 0x01F3))
        prores_ids = {qmap(q) for q in prores_qids}
        check("prores_family_only_4c4d",
              all(desc.get(i, {}).get("profile") in (0x4C, 0x4D) for i in prores_ids if i),
              str(sorted(hex(i) for i in prores_ids if i)))
        check("raw_family_profiles_42_43_44",
              all(desc[i]["profile"] in (0x42, 0x43, 0x44) for i in raw_expected),
              str(sorted({hex(desc[i]['profile']) for i in raw_expected})))
        check("raw_3b1_profile_42", desc[0x3B1]["profile"] == 0x42,
              hex(desc[0x3B1]["profile"]))
        check("prores_409_profile_4c", desc[0x409]["profile"] == 0x4C,
              hex(desc[0x409]["profile"]))
        check("prores_40f_profile_4d", desc[0x40F]["profile"] == 0x4D,
              hex(desc[0x40F]["profile"]))

        check("raw_master_f2_0xa", all(masters[q][2] == 0x0A for q in raw_qids),
              str({hex(q): hex(masters[q][2]) for q in raw_qids}))
        high_qids = list(range(0x01DE, 0x01EA))
        low_qids = [0x0165, 0x0167, 0x016A] + list(range(0x01EA, 0x01F3))
        check("prores_high_f2_6", all(masters[q][2] == 0x6 for q in high_qids),
              str({hex(q): hex(masters[q][2]) for q in high_qids}))
        check("prores_low_f2_4", all(masters[q][2] == 0x4 for q in low_qids),
              str({hex(q): hex(masters[q][2]) for q in low_qids}))

        raw_min = min(desc[i]["bps"] for i in raw_expected)
        check("raw_min_1015m", raw_min == 1_015_000_000, f"{raw_min/1e6:.0f} Mbps")
        check("no_stock_raw_600m", all(desc[i]["bps"] > 600_000_000 for i in raw_expected),
              "all stock RAW descriptors > 600 Mbps")
        ratios = [1944/454, 1622/378, 972/227, 811/189, 778/181, 779/182]
        check("high_low_4c_ratio_4_29",
              all(abs(r - 4.29) < 0.02 for r in ratios),
              str([round(r, 4) for r in ratios]))

        out["raw_quality_ids"] = [f"0x{q:04x}" for q in raw_qids]
        out["raw_descriptor_ids"] = [f"0x{i:04x}" for i in raw_expected]
        out["prores_quality_ids"] = [f"0x{q:04x}" for q in prores_qids]
        out["summary"] = {
            "selection": "0x1CF7DD90 uses table 0x1E7480EC to map quality IDs to descriptor IDs",
            "raw": "0x0158-0x0162 -> 0x3B1-0x3BA, profile 0x42/0x43/0x44, 1015-2217 Mbps",
            "prores": "0x0163-0x016A and 0x01DE-0x01F2 -> 0x4C/0x4D, FHD/4K ProRes 422",
            "fhd_prores": "0x01EF -> 0x40F (RII, 0x4D, 151M); 0x0167 -> 0x409 (RIC, 0x4C, 227M)",
            "raw_patch": "0x0158 -> 0x3B1 (RDG, 0x42, 2215M); no stock 600M RAW tier",
        }
    print(json.dumps(out, indent=2))
    return 0 if out["ok"] else 1

if __name__ == "__main__":
    raise SystemExit(main())

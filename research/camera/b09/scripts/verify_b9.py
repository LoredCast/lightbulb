#!/usr/bin/env python3
"""B9 host-only verifier.

Checks the B9 corrections against the FW 3.7 RTOS dump:
  * complete raster table through the 0x32 sentinel, including 0x1A
  * master-table w2 counts and the known FHD ProRes records
  * RAW descriptor family 0x3B1-0x3F1 and the 0x43/0x44 two-thirds pairs
  * ProRes 422 descriptor family 0x3F2-0x413 and the live-proven FHD tiers
  * the stock 3840x2560 HEVC mode record and its four fps variants
  * ProRes codec format 8-11 -> RAWHQ/RAW ... and the APR* fourcc mapping
  * absence of 2976x1984 anywhere in the image

No camera access; no writes. Returns 0 only if every check passes.
"""
from __future__ import annotations

import json
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
_INSTRUMENTS_CANDIDATES = [
    ROOT / "s5ii_os" / "tools" / "instruments",
    Path(__file__).resolve().parents[4].joinpath("s5ii_os/tools/instruments"),
]
for _candidate in _INSTRUMENTS_CANDIDATES:
    if _candidate.is_dir():
        sys.path.insert(0, str(_candidate))
        break
else:
    raise SystemExit("rtdump_index.py not found; set the repo path in _INSTRUMENTS_CANDIDATES")
from rtdump_index import DEFAULT_IMAGE, DEFAULT_RANGES, RtdumpIndex  # noqa: E402

RASTER = 0x1_0FA534C0
MASTER = 0x1_0FA4ECE0
RAW_DESC = 0x1_1E6CA8D8
PRORES_DESC = 0x1_1E6CB800
MODE_TABLE = 0x1_1DC30000
MODE_TABLE_END = 0x1_1DC40000

FHD_PRO446 = 150_935_024
FHD_PROHQ = 226_400_000


def cstr(idx: RtdumpIndex, va: int, maxlen: int = 64) -> str:
    return idx.read_va(va, maxlen).split(b"\x00", 1)[0].decode("latin1", "replace")


def u32(idx: RtdumpIndex, va: int) -> int:
    return struct.unpack("<I", idx.read_va(va, 4))[0]


def parse_rasters(idx: RtdumpIndex):
    rows = []
    for i in range(200):
        va = RASTER + i * 0xC
        rid, w, h = struct.unpack("<III", idx.read_va(va, 0xC))
        rows.append({"va": va, "id": rid, "w": w, "h": h})
        if rid == 0x32:
            break
    return rows


def parse_master(idx: RtdumpIndex):
    rows = []
    for i in range(600):
        va = MASTER + i * 0x28
        w = list(struct.unpack("<10I", idx.read_va(va, 0x28)))
        if w[0] == 0x81FA:
            break
        rows.append({"va": va, "w": w})
    return rows


def parse_raw_descriptors(idx: RtdumpIndex):
    rows = []
    for i in range(80):
        va = RAW_DESC + i * 0x3C
        w = list(struct.unpack("<15I", idx.read_va(va, 0x3C)))
        if not (0x3B1 <= w[0] <= 0x3F1):
            break
        tag = struct.pack("<I", w[13]).decode("latin1", "replace").rstrip("\x00")
        rows.append({"va": va, "id": w[0], "tag": tag, "profile": w[14], "bps": w[6]})
    return rows


def parse_prores_descriptors(idx: RtdumpIndex):
    rows = []
    for i in range(40):
        va = PRORES_DESC + i * 0x3C
        w = list(struct.unpack("<15I", idx.read_va(va, 0x3C)))
        tag = struct.pack("<I", w[3]).decode("latin1", "replace").rstrip("\x00")
        if not tag.startswith(("RG", "RH", "RI", "RJ")):
            break
        rows.append({"va": va, "id": w[5], "tag": tag, "profile": w[4], "bps": w[11]})
    return rows


def parse_mode_records(idx: RtdumpIndex):
    rows = []
    for va in range(MODE_TABLE, MODE_TABLE_END, 0x60):
        w = list(struct.unpack("<24I", idx.read_va(va, 0x60)))
        if w[10] != 0x190 or not (1000 <= w[11] <= 8000 and 500 <= w[12] <= 5000):
            continue
        rows.append({"va": va, "w": w})
    return rows


def scan_pair(idx: RtdumpIndex, width: int, height: int):
    hits = []
    for fmt, pat in (("u32", struct.pack("<II", width, height)),
                     ("u16", struct.pack("<HH", width, height))):
        for seg in idx.spans:
            data = idx.read_off(seg.file_off, seg.length)
            pos = 0
            while True:
                p = data.find(pat, pos)
                if p < 0:
                    break
                hits.append((fmt, seg.name, seg.va_start + p))
                pos = p + 1
    return hits


def main() -> int:
    out = {"checks": [], "ok": True}

    def check(name: str, ok: bool, detail: str):
        out["checks"].append({"name": name, "ok": bool(ok), "detail": detail})
        out["ok"] &= bool(ok)

    with RtdumpIndex(DEFAULT_IMAGE, DEFAULT_RANGES) as idx:
        rasters = parse_rasters(idx)
        raster_by_id = {r["id"]: r for r in rasters}
        out["raster_count_incl_sentinel"] = len(rasters)
        out["rasters"] = rasters

        def raster(w, h):
            return any(r["w"] == w and r["h"] == h for r in rasters)

        check("raster_6k_id_01", raster_by_id.get(0x01, {}).get("w") == 5952 and
              raster_by_id.get(0x01, {}).get("h") == 3968,
              "id 0x01 must be 5952x3968")
        check("raster_5_4k_id_04", raster_by_id.get(0x04, {}).get("w") == 5376 and
              raster_by_id.get(0x04, {}).get("h") == 3584,
              "id 0x04 must be 5376x3584")
        check("raster_3_3k_id_09", raster_by_id.get(0x09, {}).get("w") == 3328 and
              raster_by_id.get(0x09, {}).get("h") == 2496,
              "id 0x09 must be 3328x2496")
        check("raster_fhd_id_0e", raster_by_id.get(0x0E, {}).get("w") == 1920 and
              raster_by_id.get(0x0E, {}).get("h") == 1080,
              "id 0x0E must be 1920x1080")
        check("raster_4k_3_2_id_1a", raster_by_id.get(0x1A, {}).get("w") == 3840 and
              raster_by_id.get(0x1A, {}).get("h") == 2560,
              "id 0x1A must be 3840x2560")
        check("raster_sentinel_0x32", rasters[-1]["id"] == 0x32,
              f"last entry id={rasters[-1]['id']:#x}")
        check("raster_3k_absent_in_table", not raster(2976, 1984),
              "no 2976x1984 raster entry")

        master = parse_master(idx)
        out["master_count"] = len(master)
        counts = {}
        for r in master:
            counts[r["w"][2]] = counts.get(r["w"][2], 0) + 1
        out["master_w2_counts"] = {f"0x{k:02x}": v for k, v in sorted(counts.items())}
        check("master_count_459", len(master) == 459, f"records={len(master)}")
        check("master_w2_04_141", counts.get(0x04, 0) == 141, f"w2=4 count={counts.get(0x04, 0)}")
        check("master_w2_1a_0", counts.get(0x1A, 0) == 0, f"w2=0x1A count={counts.get(0x1A, 0)}")
        check("master_w2_0e_0", counts.get(0x0E, 0) == 0, f"w2=0x0E count={counts.get(0x0E, 0)}")
        check("master_w2_01_3", counts.get(0x01, 0) == 3, f"w2=1 count={counts.get(0x01, 0)}")
        check("master_w2_09_11", counts.get(0x09, 0) == 11, f"w2=9 count={counts.get(0x09, 0)}")

        by_id = {r["w"][0]: r["w"] for r in master}
        rec = by_id.get(0x0158)
        check("master_0158_raw_class", rec is not None and rec[2] == 0x0A and rec[5] == 0x8A7,
              f"0x0158={rec}")
        for rid, bps in ((0x0167, 0xE3), (0x01EF, 0x97), (0x01EE, 0xFC)):
            rec = by_id.get(rid)
            check(f"master_{rid:04x}_fhd_w2_4", rec is not None and rec[2] == 4 and rec[5] == bps,
                  f"{rid:#06x}={rec}")
        out["master_known"] = {f"0x{r['w'][0]:04x}": r["w"] for r in master
                               if r["w"][0] in (0x0157, 0x0158, 0x0167, 0x01EE, 0x01EF)}

        raw = parse_raw_descriptors(idx)
        out["raw_descriptor_count"] = len(raw)
        out["raw_descriptors"] = raw
        raw_by_id = {r["id"]: r for r in raw}
        check("raw_desc_65", len(raw) == 65, f"records={len(raw)}")
        check("raw_all_ids_sequential", [r["id"] for r in raw] == list(range(0x3B1, 0x3F2)),
              "0x3B1..0x3F1 contiguous")
        check("raw_all_tags_R", all(r["tag"].startswith("R") for r in raw),
              "every record has an R* tag")
        check("raw_all_profiles_known", all(r["profile"] in (0x42, 0x43, 0x44, 0x4C, 0x4D) for r in raw),
              "profiles limited to 0x42/0x43/0x44/0x4C/0x4D")
        check("raw_desc_3b1_rdg_42_2215", raw_by_id.get(0x3B1, {}).get("tag") == "RDG" and
              raw_by_id.get(0x3B1, {}).get("profile") == 0x42 and
              raw_by_id.get(0x3B1, {}).get("bps") == 0x840637C0,
              f"0x3B1={raw_by_id.get(0x3B1)}")
        check("raw_desc_3b3_rdi_43_1903", raw_by_id.get(0x3B3, {}).get("bps") == 0x716D79C0,
              f"0x3B3={raw_by_id.get(0x3B3)}")
        check("raw_desc_3b7_rdm_44_1268", raw_by_id.get(0x3B7, {}).get("bps") == 0x4B942500,
              f"0x3B7={raw_by_id.get(0x3B7)}")
        ratio = raw_by_id[0x3B7]["bps"] / raw_by_id[0x3B3]["bps"]
        check("raw_pair_3b3_3b7_two_thirds", abs(ratio - 2 / 3) < 0.001, f"ratio={ratio:.6f}")
        for rid, bps in ((0x3DF, 0x269FB200), (0x3E0, 0x203F0140), (0x3E1, 0x1EEF4FC0)):
            check(f"raw_low_tier_{rid:04x}", raw_by_id.get(rid, {}).get("bps") == bps,
                  f"{rid:#06x}={raw_by_id.get(rid)}")
        check("raw_desc_3e5_1989", raw_by_id.get(0x3E5, {}).get("bps") == 0x768DBB40,
              f"0x3E5={raw_by_id.get(0x3E5)}")

        prores = parse_prores_descriptors(idx)
        out["prores_descriptor_count"] = len(prores)
        out["prores_descriptors"] = prores
        pro_by_id = {r["id"]: r for r in prores}
        check("prores_desc_34", len(prores) == 34, f"records={len(prores)}")
        check("prores_all_ids_sequential", [r["id"] for r in prores] == list(range(0x3F2, 0x414)),
              "0x3F2..0x413 contiguous")
        check("prores_all_tags_R", all(r["tag"].startswith("R") for r in prores),
              "every record has an R* tag")
        check("prores_all_profiles_known", all(r["profile"] in (0x43, 0x44, 0x4C, 0x4D) for r in prores),
              "profiles limited to 0x43/0x44/0x4C/0x4D")
        for rid, tag, prof, bps in (
            (0x3FF, "RHD", 0x43, 0x0D787C80),
            (0x405, "RHJ", 0x44, 0x090013C0),
            (0x409, "RIB", 0x4C, 0x0D87BEC0),
            (0x40F, "RIH", 0x4D, 0x090013C0),
        ):
            r = pro_by_id.get(rid, {})
            check(f"prores_desc_{rid:04x}", r.get("tag") == tag and r.get("profile") == prof and
                  r.get("bps") == bps, f"{rid:#06x}={r}")
        ratio = pro_by_id[0x40F]["bps"] / pro_by_id[0x409]["bps"]
        check("prores_pair_409_40f_two_thirds", abs(ratio - 2 / 3) < 0.002, f"ratio={ratio:.6f}")
        check("prores_fhd_422_near_150_935", abs(pro_by_id[0x405]["bps"] - FHD_PRO446) / FHD_PRO446 < 0.001,
              f"RHJ={pro_by_id[0x405]['bps']} live={FHD_PRO446}")
        check("prores_fhd_hq_near_226_4", min(abs(pro_by_id[0x3FF]["bps"] - FHD_PROHQ),
                                              abs(pro_by_id[0x409]["bps"] - FHD_PROHQ)) / FHD_PROHQ < 0.005,
              f"RHD={pro_by_id[0x3FF]['bps']} RIB={pro_by_id[0x409]['bps']} live={FHD_PROHQ}")

        modes = parse_mode_records(idx)
        out["mode_record_count"] = len(modes)
        m32 = [m for m in modes if m["w"][11] == 3840 and m["w"][12] == 2560]
        out["mode_records_3840x2560"] = [
            {"va": m["va"], "w": m["w"]} for m in m32
        ]
        check("mode_4k32_four_variants", len(m32) == 4, f"count={len(m32)}")
        check("mode_4k32_codec_fields", all(m["w"][15] == 4 and m["w"][16] == 0x3C and
                                            m["w"][17] == 4 and m["w"][21] == 48_000_000 for m in m32),
              "all four 3840x2560 records must have f3c=4, f40=0x3C, f44=4, bps=48M")
        check("mode_4k32_fps_codes", sorted(m["w"][13] for m in m32) == [0x13, 0x14, 0x15, 0x16],
              f"f34={[hex(m['w'][13]) for m in m32]}")
        m6k = [m for m in modes if m["w"][11] == 5952 and m["w"][12] == 3968]
        m54 = [m for m in modes if m["w"][11] == 5376 and m["w"][12] == 3584]
        check("mode_6k_192m", any(m["w"][21] == 192_000_000 for m in m6k), f"count={len(m6k)}")
        check("mode_5_4k_192m", any(m["w"][21] == 192_000_000 for m in m54), f"count={len(m54)}")
        check("mode_3k_absent", not any(m["w"][11] == 2976 and m["w"][12] == 1984 for m in modes),
              "no 2976x1984 mode record")

        names = {
            "4k32_24p": cstr(idx, 0x1_1DC1B4E8),
            "4k32_25p": cstr(idx, 0x1_1DC1B488),
            "4k32_23p": cstr(idx, 0x1_1DC1B4B8),
            "4k32_29p": cstr(idx, 0x1_1DC1B458),
            "4k_rawhq_24p": cstr(idx, 0x1_1DC1F468),
            "5_7k_raw_24p": cstr(idx, 0x1_1DC1E428),
        }
        out["rcp_names"] = names
        check("rcp_4k32_24p_name", names["4k32_24p"] ==
              "RCP_MODE_3840x2560_HEVC_420_IBBP_50M_24p", names["4k32_24p"])
        check("rcp_4k32_variants", names["4k32_25p"].endswith("25p") and
              names["4k32_23p"].endswith("23p") and names["4k32_29p"].endswith("29p"),
              str(names))
        check("rcp_4k_rawhq_24p", names["4k_rawhq_24p"] ==
              "RCP_MODE_3840x2160_PRORES_RAW_HQ_24p", names["4k_rawhq_24p"])
        check("rcp_5_7k_raw_24p", names["5_7k_raw_24p"] ==
              "RCP_MODE_5728x3024_PRORES_RAW_24p", names["5_7k_raw_24p"])
        check("rcp_no_4k32_raw", not cstr(idx, 0x1_1DC1B4E8).startswith("RCP_MODE_3840x2560_PRORES"),
              "no 3840x2560 ProRes RAW name at the 4K 3:2 slot")

        check("prores_format_cmp8", u32(idx, 0x1_1F526C68) == 0x71000C3F,
              hex(u32(idx, 0x1_1F526C68)))
        check("prores_format_cmp9", u32(idx, 0x1_1F526C78) == 0x7100247F,
              hex(u32(idx, 0x1_1F526C78)))
        check("prores_format_cmp10", u32(idx, 0x1_1F526C80) == 0x7100287F,
              hex(u32(idx, 0x1_1F526C80)))
        check("prores_format_cmp11", u32(idx, 0x1_1F526C88) == 0x71002C7F,
              hex(u32(idx, 0x1_1F526C88)))
        fmt_strings = {
            0x1_1F9B6BB8: "RAWHQ",
            0x1_1F9B6BC0: "RAW",
            0x1_1F9B6BC8: "RAWHQ1pass",
            0x1_1F9B6BD8: "RAW1pass",
            0x1_1F9B6BE8: "/RGrGbB",
            0x1_1F9B6BF0: "/GrRBGb",
            0x1_1F9B6BF8: "/GbBRGr",
            0x1_1F9B6C00: "/BGbGrR",
        }
        out["prores_format_strings"] = {hex(k): v for k, v in fmt_strings.items()}
        check("prores_format_8_rawhq", cstr(idx, 0x1_1F9B6BB8) == "RAWHQ",
              cstr(idx, 0x1_1F9B6BB8))
        check("prores_format_9_raw", cstr(idx, 0x1_1F9B6BC0) == "RAW",
              cstr(idx, 0x1_1F9B6BC0))
        check("prores_format_10_rawhq1pass", cstr(idx, 0x1_1F9B6BC8) == "RAWHQ1pass",
              cstr(idx, 0x1_1F9B6BC8))
        check("prores_format_11_raw1pass", cstr(idx, 0x1_1F9B6BD8) == "RAW1pass",
              cstr(idx, 0x1_1F9B6BD8))
        check("prores_cfa_strings", all(cstr(idx, k, 24) == v for k, v in fmt_strings.items()
                                       if k >= 0x1_1F9B6BE8), "CFA strings")

        fourcc = {
            0x1F9EEDC0: "apcn",
            0x1F9EEDC8: "apch",
            0x1F9EEDD0: "aprn",
            0x1F9EEDD8: "aprh",
        }
        out["mov_fourcc"] = {hex(k): v for k, v in fourcc.items()}
        check("mov_fourcc_apcn", cstr(idx, 0x1_1F9EEDC0, 8) == "apcn", cstr(idx, 0x1_1F9EEDC0, 8))
        check("mov_fourcc_apch", cstr(idx, 0x1_1F9EEDC8, 8) == "apch", cstr(idx, 0x1_1F9EEDC8, 8))
        check("mov_fourcc_aprn", cstr(idx, 0x1_1F9EEDD0, 8) == "aprn", cstr(idx, 0x1_1F9EEDD0, 8))
        check("mov_fourcc_aprh", cstr(idx, 0x1_1F9EEDD8, 8) == "aprh", cstr(idx, 0x1_1F9EEDD8, 8))
        check("mov_add_aprh", u32(idx, 0x1_1F75D884) == 0x91376021, hex(u32(idx, 0x1_1F75D884)))
        check("mov_add_aprn", u32(idx, 0x1_1F75DA24) == 0x91374021, hex(u32(idx, 0x1_1F75DA24)))
        check("mov_add_apcn", u32(idx, 0x1_1F75D8D4) == 0x91370021, hex(u32(idx, 0x1_1F75D8D4)))
        check("mov_add_apch", u32(idx, 0x1_1F75D9B4) == 0x91372021, hex(u32(idx, 0x1_1F75D9B4)))

        hits = scan_pair(idx, 2976, 1984)
        out["pair_2976x1984_hits"] = [(f, r, va) for f, r, va in hits]
        check("whole_image_no_2976x1984", len(hits) == 0, f"hits={len(hits)}")

        out["summary"] = {
            "raster_table": "complete through sentinel 0x32; 0x1A is 3840x2560",
            "master_table": "459 records; w2=4 is a readout/class, not the output raster",
            "raw_descriptors": "0x3B1-0x3F1, 65 records; 0x43/0x44 pairs are ~2/3",
            "prores_descriptors": "0x3F2-0x413, 34 records; FHD 151M/226-227M tiers match live clips",
            "4k32_mode": "stock 3840x2560 HEVC 420 IBBP 48M, 23/24/25/29p record variants",
            "prores_raw": "format 8=RAWHQ, 9=RAW, 10=RAWHQ1pass, 11=RAW1pass; aprn/aprh mux path proven",
            "camera": "not enrolled on USB; no live RAW clip in B9",
        }

    print(json.dumps(out, indent=2))
    return 0 if out["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())

#!/usr/bin/env python3
"""B10 host-only verifier.

Corrects the B9 descriptor-parser misalignment and checks:
  * one contiguous 98-record descriptor table, 0x3B1..0x412, 0x3C stride
  * both 0x4C/0x4D pair clusters and the exact 1000-Mbps group
  * the stock 3840x2560 HEVC mode records and RCP names
  * the official MP4 Lite mode and the live read-only PTP snapshot
  * ProRes format 8-11 and the aprn/aprh mux mapping
  * absence of 2976x1984 anywhere in the image

No camera access and no writes. The live snapshot is read from evidence/.
"""
from __future__ import annotations

import json
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
for cand in (ROOT / "s5ii_os" / "tools" / "instruments",
             Path(__file__).resolve().parents[4].joinpath("s5ii_os/tools/instruments")):
    if cand.is_dir():
        sys.path.insert(0, str(cand))
        break
else:
    raise SystemExit("rtdump_index.py not found")
from rtdump_index import DEFAULT_IMAGE, DEFAULT_RANGES, RtdumpIndex  # noqa: E402

BASE = 0x1_1E6CA8D8
REC = 0x3C
MODE_TABLE = 0x1_1DC30000
MODE_TABLE_END = 0x1_1DC40000
EVIDENCE = Path(__file__).resolve().parents[1] / "evidence"


def cstr(idx: RtdumpIndex, va: int, n: int = 64) -> str:
    return idx.read_va(va, n).split(b"\x00", 1)[0].decode("latin1", "replace")


def u32(idx: RtdumpIndex, va: int) -> int:
    return struct.unpack("<I", idx.read_va(va, 4))[0]


def parse_table(idx: RtdumpIndex):
    rows = []
    for i in range(200):
        va = BASE + i * REC
        w = list(struct.unpack("<15I", idx.read_va(va, REC)))
        tag = struct.pack("<I", w[13]).decode("latin1", "replace").rstrip("\x00")
        if not tag.startswith("R"):
            break
        rows.append({"va": va, "id": w[0], "tag": tag, "profile": w[14],
                     "w": w, "bps": w[6]})
    return rows


def parse_modes(idx: RtdumpIndex):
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
        rows = parse_table(idx)
        out["descriptor_count"] = len(rows)
        out["descriptor_ids"] = [f"0x{r['id']:04x}" for r in rows]
        out["descriptor_profiles"] = {f"0x{k:02x}": sum(1 for r in rows if r["profile"] == k)
                                      for k in sorted({r["profile"] for r in rows})}

        check("desc_98_records", len(rows) == 98, f"records={len(rows)}")
        check("desc_ids_sequential", [r["id"] for r in rows] == list(range(0x3B1, 0x413)),
              "0x3B1..0x412 contiguous")
        check("desc_all_tags_R", all(r["tag"].startswith("R") for r in rows),
              "every record has an R* tag")
        check("desc_profiles_known",
              all(r["profile"] in (0x42, 0x43, 0x44, 0x4C, 0x4D) for r in rows),
              "profiles limited to 0x42/0x43/0x44/0x4C/0x4D")
        counts = {p: sum(1 for r in rows if r["profile"] == p) for p in (0x42, 0x43, 0x44, 0x4C, 0x4D)}
        check("desc_profile_counts", counts == {0x42: 34, 0x43: 20, 0x44: 20, 0x4C: 12, 0x4D: 12},
              str({f"0x{k:02x}": v for k, v in counts.items()}))
        last = rows[-1]
        check("desc_last_0412", last["id"] == 0x412 and last["tag"] == "RIL" and
              last["profile"] == 0x4D and last["bps"] == 0x07365040,
              f"{last['id']:#06x} {last['tag']} p={last['profile']:#x} {last['bps']}")
        nxt = BASE + len(rows) * REC
        nw = list(struct.unpack("<15I", idx.read_va(nxt, REC)))
        ntag = struct.pack("<I", nw[13]).decode("latin1", "replace").rstrip("\x00")
        check("desc_next_is_not_R", not ntag.startswith("R") and nw[0] == 0x413,
              f"next={nxt:#x} id={nw[0]:#x} tag={ntag!r} profile={nw[14]:#x}")

        by_id = {r["id"]: r for r in rows}
        high_pairs = [(0x3D7, 0x3DD, 0x73DF1600, 0x4D3F6400),
                      (0x3D8, 0x3DE, 0x60ADC180, 0x406EC040),
                      (0x3D9, 0x3DF, 0x39EF8B00, 0x269FB200),
                      (0x3DA, 0x3E0, 0x3056E0C0, 0x203F0140),
                      (0x3DB, 0x3E1, 0x2E5F5680, 0x1EEF4FC0),
                      (0x3DC, 0x3E2, 0x2E6E98C0, 0x1EEF4FC0)]
        low_pairs = [(0x407, 0x40D, 0x1B0F7D80, 0x12002780),
                     (0x408, 0x40E, 0x1687D280, 0x0F053700),
                     (0x409, 0x40F, 0x0D87BEC0, 0x090013C0),
                     (0x40A, 0x410, 0x0B43E940, 0x07829B80),
                     (0x40B, 0x411, 0x0AC9D740, 0x07365040),
                     (0x40C, 0x412, 0x0AD91980, 0x07365040)]
        all_pairs = high_pairs + low_pairs
        ok = True
        details = []
        for a, b, abps, bbps in all_pairs:
            aa, bb = by_id.get(a), by_id.get(b)
            good = (aa and bb and aa["profile"] == 0x4C and bb["profile"] == 0x4D and
                    aa["bps"] == abps and bb["bps"] == bbps and
                    abs(bb["bps"] / aa["bps"] - 2 / 3) < 0.01)
            ok &= bool(good)
            details.append(f"{a:#x}/{b:#x}={'ok' if good else 'FAIL'}")
        check("desc_4c4d_12_pairs", ok and len(all_pairs) == 12, ", ".join(details))

        g1000 = [r for r in rows if r["bps"] == 1_000_000_000]
        check("desc_1000m_16", len(g1000) == 16 and
              [r["id"] for r in g1000] == list(range(0x3BB, 0x3CB)),
              f"count={len(g1000)} ids={[hex(r['id']) for r in g1000[:3]]}...")

        for rid, tag, bps in ((0x3FE, "RHD", 0x0E111300), (0x3FF, "RHE", 0x0D787C80),
                              (0x405, "RHK", 0x090013C0), (0x406, "RHL", 0x090013C0),
                              (0x409, "RIC", 0x0D87BEC0), (0x40F, "RII", 0x090013C0)):
            r = by_id.get(rid, {})
            check(f"fhd_tier_{rid:04x}", r.get("tag") == tag and r.get("bps") == bps,
                  f"{rid:#06x}={r.get('tag')} {r.get('bps')}")

        modes = parse_modes(idx)
        m32 = [m for m in modes if m["w"][11] == 3840 and m["w"][12] == 2560]
        out["mode_records_3840x2560"] = [{"va": m["va"], "w": m["w"]} for m in m32]
        check("mode_3_8k_four_variants", len(m32) == 4, f"count={len(m32)}")
        check("mode_3_8k_codec_fields",
              all(m["w"][15] == 4 and m["w"][16] == 0x3C and m["w"][17] == 4 and
                  m["w"][21] == 48_000_000 for m in m32),
              "f3c=4, f40=0x3C, f44=4, 48 Mbps")
        check("mode_3_8k_fps_codes", sorted(m["w"][13] for m in m32) == [0x13, 0x14, 0x15, 0x16],
              f"f34={[hex(m['w'][13]) for m in m32]}")

        names = {
            "3_8k_24p": cstr(idx, 0x1_1DC1B4E8),
            "3_8k_25p": cstr(idx, 0x1_1DC1B488),
            "3_8k_23p": cstr(idx, 0x1_1DC1B4B8),
            "3_8k_29p": cstr(idx, 0x1_1DC1B458),
            "4k_rawhq_24p": cstr(idx, 0x1_1DC1F468),
            "5_7k_raw_24p": cstr(idx, 0x1_1DC1E428),
        }
        out["rcp_names"] = names
        check("rcp_3_8k_24p", names["3_8k_24p"] ==
              "RCP_MODE_3840x2560_HEVC_420_IBBP_50M_24p", names["3_8k_24p"])
        check("rcp_3_8k_variants",
              names["3_8k_25p"].endswith("25p") and names["3_8k_23p"].endswith("23p") and
              names["3_8k_29p"].endswith("29p"), str(names))
        check("rcp_no_3_8k_raw", not names["3_8k_24p"].startswith("RCP_MODE_3840x2560_PRORES"),
              names["3_8k_24p"])
        check("rcp_4k_rawhq_24p", names["4k_rawhq_24p"] ==
              "RCP_MODE_3840x2160_PRORES_RAW_HQ_24p", names["4k_rawhq_24p"])

        # Live read-only snapshot
        snap_path = EVIDENCE / "live_ptp_snapshot.json"
        snap = json.loads(snap_path.read_text())
        out["live_snapshot_quality"] = snap.get("quality_current_hex")
        out["live_snapshot_quality_name"] = snap.get("quality_current_name")
        check("live_fw_37", "Panasonic3.7" in snap.get("device_info_strings", ""),
              snap.get("device_info_strings", ""))
        check("live_quality_0347", snap.get("quality_current_hex") == "0x0347" and
              snap.get("quality_current_name") == "mp4lite_30p_50mbps_3_8k_10bit",
              f"{snap.get('quality_current_hex')} {snap.get('quality_current_name')}")
        check("live_read_only_flag", snap.get("read_only") is True, str(snap.get("read_only")))

        # Live Service Mode anchors (first read succeeded; later reads timed out)
        sm = json.loads((EVIDENCE / "live_service_mode" / "anchors_success.json").read_text())
        sa = sm["anchors"]
        check("sm_model_0157", sa["model"]["hex"] == "57010000", sa["model"]["hex"])
        check("sm_fw_0374", sa["fw"]["hex"] == "74031002", sa["fw"]["hex"])
        check("sm_active_fmt_0b", sa["active_fmt"]["hex"] == "0b000000", sa["active_fmt"]["hex"])
        check("sm_handler_stock", sa["handler"]["hex"] == "e40300aa", sa["handler"]["hex"])
        check("sm_master_0158_stock",
              sa["master"]["hex"] == "58010000090000000a0000000000000001000000a708000001000000020000000300000002000000",
              sa["master"]["hex"])
        check("sm_descriptor_3b1_stock",
              sa["descriptor"]["hex"] == "b10300000a00000000000000100000000400000004000000c03706840200000016000000010000000000000001300000013000005244470042000000",
              sa["descriptor"]["hex"])
        check("sm_gate_stock", sa["gate"]["hex"] == "614880d2", sa["gate"]["hex"])
        check("sm_p001_stock", sa["p001"]["hex"] == "38003880", sa["p001"]["hex"])
        check("sm_ui_stock", sa["ui"]["hex"] == "ef810101", sa["ui"]["hex"])
        check("sm_fmtbuf_stock", sa["fmtbuf"]["hex"] == "0b000400", sa["fmtbuf"]["hex"])

        # ProRes format/mux proofs
        check("prores_format_cmp8", u32(idx, 0x1_1F526C68) == 0x71000C3F, hex(u32(idx, 0x1_1F526C68)))
        check("prores_format_cmp9", u32(idx, 0x1_1F526C78) == 0x7100247F, hex(u32(idx, 0x1_1F526C78)))
        check("prores_format_cmp10", u32(idx, 0x1_1F526C80) == 0x7100287F, hex(u32(idx, 0x1_1F526C80)))
        check("prores_format_cmp11", u32(idx, 0x1_1F526C88) == 0x71002C7F, hex(u32(idx, 0x1_1F526C88)))
        check("prores_format_8_rawhq", cstr(idx, 0x1_1F9B6BB8) == "RAWHQ", cstr(idx, 0x1_1F9B6BB8))
        check("prores_format_9_raw", cstr(idx, 0x1_1F9B6BC0) == "RAW", cstr(idx, 0x1_1F9B6BC0))
        check("prores_format_10_rawhq1pass", cstr(idx, 0x1_1F9B6BC8) == "RAWHQ1pass", cstr(idx, 0x1_1F9B6BC8))
        check("prores_format_11_raw1pass", cstr(idx, 0x1_1F9B6BD8) == "RAW1pass", cstr(idx, 0x1_1F9B6BD8))
        check("mov_apcn", cstr(idx, 0x1_1F9EEDC0, 8) == "apcn", cstr(idx, 0x1_1F9EEDC0, 8))
        check("mov_apch", cstr(idx, 0x1_1F9EEDC8, 8) == "apch", cstr(idx, 0x1_1F9EEDC8, 8))
        check("mov_aprn", cstr(idx, 0x1_1F9EEDD0, 8) == "aprn", cstr(idx, 0x1_1F9EEDD0, 8))
        check("mov_aprh", cstr(idx, 0x1_1F9EEDD8, 8) == "aprh", cstr(idx, 0x1_1F9EEDD8, 8))
        check("mov_add_aprh", u32(idx, 0x1_1F75D884) == 0x91376021, hex(u32(idx, 0x1_1F75D884)))
        check("mov_add_aprn", u32(idx, 0x1_1F75DA24) == 0x91374021, hex(u32(idx, 0x1_1F75DA24)))

        hits = scan_pair(idx, 2976, 1984)
        out["pair_2976x1984_hits"] = [(f, r, va) for f, r, va in hits]
        check("no_2976x1984", len(hits) == 0, f"hits={len(hits)}")

        out["summary"] = {
            "descriptor": "one contiguous 98-record table 0x3B1..0x412; no second aligned table",
            "4c4d": "12 pairs in two clusters, all ~2/3; w5 3->2",
            "1000m": "16 records 0x3BB..0x3CA, all 1000 Mbps; transport vs encoder unresolved",
            "3_8k": "stock 3840x2560 HEVC 420 48M, officially MP4 Lite 3.8K 10-bit 50M",
            "live": "04DA:2382, FW 3.7, current quality 0x0347 mp4lite_30p_50mbps_3_8k_10bit",
            "prores_raw": "format 8/9/10/11 and aprn/aprh mux proven; internal Bayer producer unproven",
        }

    print(json.dumps(out, indent=2))
    return 0 if out["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())

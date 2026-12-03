#!/usr/bin/env python3
"""B13 verifier: crash-clip fallback evidence and live patch state."""
from __future__ import annotations
import hashlib, json, struct, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CHECKS: list[dict] = []


def check(name: str, ok: bool, detail: str = "") -> None:
    CHECKS.append({"name": name, "ok": bool(ok), "detail": detail})


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def load(name: str) -> dict:
    return json.loads((ROOT / "evidence" / "live" / name).read_text())


def main() -> int:
    clip = ROOT / "evidence" / "clips" / "PS528845.MOV"
    check("crash_clip_exists", clip.exists(), str(clip))
    if not clip.exists():
        print(json.dumps({"ok": False, "checks": CHECKS}, indent=2))
        return 1
    d = clip.read_bytes()
    check("crash_clip_size", len(d) == 21_954_888, str(len(d)))
    check("crash_clip_sha256",
          sha256(clip) == "d5deba8651986b8e496d89567c9c901609c9844862d458201ec224aef845870c",
          sha256(clip))

    i = d.find(b"stsd")
    check("stsd_present", i > 0, hex(i) if i > 0 else "missing")
    stsd_off = i - 4
    ent = stsd_off + 16
    esz, etyp = struct.unpack_from(">I4s", d, ent)
    check("sample_entry_apcn", etyp == b"apcn", etyp.decode("latin1", "replace"))
    width, height = struct.unpack_from(">HH", d, ent + 0x20)
    check("raster_1920x1080", (width, height) == (1920, 1080), f"{width}x{height}")

    j = d.find(b"stsz")
    sample_count = struct.unpack_from(">I", d, j - 4 + 16)[0]
    check("sample_count_30", sample_count == 30, str(sample_count))

    k = d.find(b"mdat")
    mdat_size = struct.unpack_from(">I", d, k - 4)[0]
    check("mdat_unfinalized", mdat_size == 1, str(mdat_size))

    stsd_box = d[stsd_off:stsd_off + struct.unpack_from(">I", d, stsd_off)[0]]
    check("no_aprn_entry", b"aprn" not in stsd_box, "aprn present" if b"aprn" in stsd_box else "absent")
    check("no_aprh_entry", b"aprh" not in stsd_box, "aprh present" if b"aprh" in stsd_box else "absent")

    hashes = (ROOT / "evidence" / "clips" / "HASHES.txt").read_text()
    check("ref_528843_hash",
          "7ee372b424ee52481efb10334288cf1e1bf4073a1494a7642d9de21cc2adac41" in hashes)
    check("ref_528844_hash",
          "d9ad6faa350772ff2f94a791844d4998d7f0a83e8963fed3d52d79fbfa83f1e8" in hashes)

    patch_hashes = {
        "prores_raw_expose.bin": "0eadb294328bdbecd4aa1ae1354d15573fa2ccb654aa3ec6b98443a0d206f0d6",
        "prores_raw_600.bin": "6e858756a396fe95866f89e0b07425acca92b892971704aedd072ba64c2f96e2",
        "prores_raw_600_v30.bin": "fbb240fb1eaaa2c9b5c3730b735f46fad4c7151acf2316e4ad7f2923cd837e06",
        "prores_raw_fhd.bin": "6be58273626feff829482f59676d24ff3fc89d1122bdbb65e5799fe74f302e98",
        "prores_raw_fhd2.bin": "59b79cd50f70c0274c4637e684f97addb8db0c44c14a06cbeea9ca208857442b",
    }
    for name, want in patch_hashes.items():
        p = ROOT / "evidence" / "patches" / name
        check(f"payload_{name}", p.exists() and sha256(p) == want,
              sha256(p) if p.exists() else "missing")

    pre = load("preflight_stock.json")
    check("preflight_ok", pre.get("ok") is True, str(pre.get("fails")))
    state = pre.get("state", {})
    check("preflight_stock_words",
          state.get("gate") == "0xd2804861" and state.get("p001") == "0xffff"
          and state.get("ui") == "0x10181ef" and state.get("fmtbuf") == "0x4000b",
          json.dumps(state))
    check("preflight_mode_row",
          state.get("mode_w") == "0x1660" and state.get("mode_h") == "0xbd0"
          and state.get("mode_f3c") == "0x9", json.dumps(state))

    for name in ("apply_t1a.json", "apply_t1b.json", "apply_t1b_v30.json",
                 "apply_t1d_fhd.json", "apply_t1e_fhd2.json"):
        d2 = load(name)
        check(f"{name}_applied", d2.get("ok") is True and d2.get("stage") == "applied",
              str(d2.get("stage")))

    t1e = load("apply_t1e_fhd2.json")
    check("t1e_master_f2_4", t1e.get("words", {}).get("0x10fa52140", {}).get("got") == "0x00000004",
          str(t1e.get("words", {}).get("0x10fa52140")))

    sel = load("after_selection.json")
    check("selection_active_fmt_9", sel.get("active_fmt") == "0x9", str(sel.get("active_fmt")))
    check("selection_eep_qual_158", sel.get("eep_qual") == "0x158", str(sel.get("eep_qual")))

    speed = load("v30_speed_read.json")
    check("card_is_v30", speed.get("vspeed_u8") == 30, str(speed.get("vspeed_u8")))

    ok = all(c["ok"] for c in CHECKS)
    print(json.dumps({"ok": ok, "checks": CHECKS}, indent=2))
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())

#!/usr/bin/env python3
"""B22 Read-Only Full-Pipeline ISP Audit (B2B / B2R / LTM / TDNR0 / R2Y / CNR).

Captures every silicon-verified noise-reduction, sharpening, and local-contrast
enable/control register across all 6 ISP stages on the Panasonic DC-S5M2
(MC8223 FW 3.7) using strictly read-only USB Service Mode operations
(`op 0x48` MMIO + `op 0x75` DRAM), and emits a concise Active Processing Table
highlighting every stage that remains enabled in V-Log NR -5 / Sharp -5.

ZERO WRITES are performed by this tool (100% read-only audit & offline diff).

Usage (from repo root):
  # Live read-only snapshot of all 6 ISP stages:
  python3 s5ii_os/tools/b22_isp_pipeline_audit.py audit \\
      --out research/evidence/b22_live/isp_audit_vlog_nr0_sharp0.json

  # Offline diff of two snapshots (e.g., stock vs patched, or NR -5 vs NR +5):
  python3 s5ii_os/tools/b22_isp_pipeline_audit.py diff A.json B.json

  # Offline summary of an existing snapshot:
  python3 s5ii_os/tools/b22_isp_pipeline_audit.py summarize A.json
"""

from __future__ import annotations

import argparse
import datetime as _dt
import json
import struct
import sys
import time
from pathlib import Path
from typing import Any, Protocol

REPO_ROOT = Path(__file__).resolve().parents[2]
SCHEMA = "s5ii-b22-isp-pipeline-audit-v1"

# Identity anchors (read-only DRAM)
MODEL_VA = 0x1_0F93_601C
FW_VA = 0x1_0F93_6008
EXPECTED_MODEL = 0x0157
EXPECTED_FW_LOW16 = 0x0374

# Live DRAM PQ contexts & tables (read-only op 0x75)
DRAM_REGIONS: list[tuple[str, int, int]] = [
    ("tdnr_movie_scale_tbl", 0x1_0F88_3E7E, 42),    # 21 x u16 (idx 0..20 = NR 0..10)
    ("tdnr_bldof_packed", 0x1_0F88_1BD8, 16),       # BLDOF[0..3] + BLDBD[0..2]
    ("pq_pro_b2b_elf", 0x1_10C8_5C68, 0x140),       # +0x34 elf_en, +0x9E..+0xC0 scaled
    ("pq_3dnr_live_ctx", 0x1_10C8_9638, 0x90),      # +0x04 tick, +0x3E..0x4D BLD, +0x5E..0x82 WGHT
    ("imx410_mode_ptr", 0x1_172B_1220, 8),          # active IMX410 sensor mode ptr
]

# Complete 6-stage ISP MMIO register audit list (all silicon-verified from rtdump.bin)
MMIO_BLOCKS: list[tuple[str, int, int]] = [
    # Stage 1: PRO / B2B
    ("b2b_elf_mmio", 0x1620_0800, 16),              # 4 words
    # Stage 2: B2R (Demosaic High-Pass Filter — IM_B2R_Fb2r_Ctrl_HighPassFilter)
    ("b2r_hpf_mmio", 0x1622_0970, 56),              # +0x970..+0x9A4
    # Stage 3: LTM (Local Tone Mapping)
    ("ltm_hf_strength", 0x1624_0A3C, 4),
    ("ltm_blend_ctrl", 0x1624_0A90, 4),
    ("ltm_blend_lut", 0x1624_0B3C, 24),
    # Stage 4: TDNR0 (3D Temporal + Spatial NR)
    ("tdnr0_frm_ctl", 0x162C_0040, 8),              # TDNRFRM, TDNRCTL
    ("tdnr0_fmden", 0x162C_0400, 4),                # FMDEN
    ("tdnr0_bld", 0x162C_0470, 36),                 # BLDOF[0..2], BLDSL[0..2], BLDBD (+0x490)
    ("tdnr0_wght", 0x162C_04B0, 88),                # WGHT R/G/B OF & SL
    ("tdnr0_spnr0_en", 0x162C_0680, 4),             # SPNR0EN
    ("tdnr0_spnr1_en", 0x162C_0700, 4),             # SPNR1EN
    ("tdnr0_alpha", 0x162C_0780, 8),                # ALPHASEL, ALPHAVAL
    # Stage 5: R2Y (Pipe 0 — RGB->YUV, YNR, Edge Enhancers, Color NR, Chroma Suppress)
    ("r2y_ynr", 0x1630_2F00, 32),                   # +0x2F00 YNR enable [1:0] + params
    ("r2y_edge_nr", 0x1630_2F40, 8),                # +0x2F40 Edge NR enable [0]
    ("r2y_high_edge", 0x1630_2F80, 40),             # +0x2F80 HighEdge enable [2:0] + params
    ("r2y_med_edge", 0x1630_3000, 40),              # +0x3000 MedEdge enable [2:0] + params
    ("r2y_low_edge", 0x1630_3080, 32),              # +0x3080 LowEdge enable [2:0] + params
    ("r2y_edge_detail", 0x1630_3100, 8),            # +0x3100 EGDTCTL [0], [4]
    ("r2y_edge_comp", 0x1630_3180, 16),             # +0x3180 EGCMPCTL
    ("r2y_edge_curve", 0x1630_3214, 12),            # +0x3214 EGCRVCTL [0]
    ("r2y_slpf", 0x1630_3300, 12),                  # +0x3300 SLPFCTL [0] [4] [16] [20] [24]
    ("r2y_clpf", 0x1630_3400, 24),                  # +0x3400 CLPFCTL [0] [4]
    ("r2y_color_sup", 0x1630_3480, 64),             # +0x3480 CSYCTL [0]
    # Stage 6: CNR (Post-R2Y OTF & OFL Chroma/Luma NR)
    ("cnr_otf_c_en", 0x1640_5000, 4),               # IM_CNR_OTF_Ctrl_C master enable [0]
    ("cnr_otf_c_sub", 0x1640_5038, 32),             # +0x5038..+0x5054 (incl. +0x5048, +0x5054)
    ("cnr_otf_c_mid", 0x1640_5080, 4),              # +0x5080 sub-enable
    ("cnr_otf_c_low", 0x1640_50B0, 4),              # +0x50B0 sub-enable
    ("cnr_otf_c_edge", 0x1640_5100, 4),             # +0x5100 sub-enable
    ("cnr_otf_y_en", 0x1640_5D00, 8),               # IM_CNR_OTF_Ctrl_Y enable
    ("cnr_ofl_c_en", 0x1640_2000, 4),               # Offline CNR C enable
    ("cnr_ofl_y_en", 0x1640_2D00, 8),               # Offline CNR Y enable
]


class ReadOnlyTransport(Protocol):
    def read_dram(self, va: int, length: int) -> bytes: ...
    def read_mmio32(self, va: int) -> int: ...
    def close(self) -> None: ...


class LiveReadOnlyTransport:
    """Strictly read-only wrapper over s5ii_usb_check / s5ii_m5_fbscan."""

    def __init__(self, timeout_ms: int = 8000, pace_ms: float = 4.0) -> None:
        sys.path.insert(0, str(REPO_ROOT))
        from s5ii_usb_check import S5IIReadOnly  # noqa: E402
        import s5ii_m5_fbscan as fb  # noqa: E402

        self._fb = fb
        self._pace_s = max(0.0, pace_ms / 1000.0)
        self._cam = S5IIReadOnly(timeout=timeout_ms)

    def read_dram(self, va: int, length: int) -> bytes:
        data = self._fb.read_bytes75(self._cam, va, length)
        if self._pace_s > 0:
            time.sleep(self._pace_s)
        return data

    def read_mmio32(self, va: int) -> int:
        return int(self._fb.read32(self._cam, va))

    def close(self) -> None:
        self._cam.close()


def _words(raw_hex: str) -> list[int]:
    raw = bytes.fromhex(raw_hex)
    n = len(raw) // 4
    return list(struct.unpack(f"<{n}I", raw[: n * 4]))


def decode_snapshot(snap: dict[str, Any]) -> dict[str, Any]:
    """Decode all 6 ISP stages into a structured active/bypass summary."""
    mmio = snap.get("mmio", {})
    dram = snap.get("dram", {})

    def mwords(name: str) -> list[int]:
        entry = mmio.get(name)
        return _words(entry["bytes"]) if entry else []

    def dbytes(name: str) -> bytes:
        entry = dram.get(name)
        return bytes.fromhex(entry["bytes"]) if entry else b""

    stages: list[dict[str, Any]] = []

    # 1. PRO / B2B ELF
    b2b_raw = dbytes("pq_pro_b2b_elf")
    b2b_en = struct.unpack_from("<I", b2b_raw, 0x34)[0] if len(b2b_raw) >= 0x38 else None
    b2b_scaled_nz = (
        sum(1 for v in struct.unpack_from("<18H", b2b_raw, 0x9E) if v != 0)
        if len(b2b_raw) >= 0xC2
        else None
    )
    stages.append({
        "stage": "1_B2B_ELF",
        "name": "PRO/B2B RAW Spatial ELF NR",
        "active": bool(b2b_en) or bool(b2b_scaled_nz),
        "summary": f"elf_en=0x{b2b_en:x} scaled_nz={b2b_scaled_nz}/18" if b2b_en is not None else "missing",
        "va": "0x1_10C8_5C9C",
    })

    # 2. B2R HPF
    b2r_w = mwords("b2r_hpf_mmio")
    b2r_en = b2r_w[0] if b2r_w else None
    b2r_nz = sum(1 for w in b2r_w if w != 0)
    stages.append({
        "stage": "2_B2R_HPF",
        "name": "B2R Demosaic High-Pass Filter",
        "active": bool(b2r_en & 1) if b2r_en is not None else None,
        "summary": f"ctl=0x{b2r_en:08x} nz={b2r_nz}/{len(b2r_w)}" if b2r_en is not None else "missing",
        "va": "0x1622_0970",
    })

    # 3. LTM
    ltm_hf = mwords("ltm_hf_strength")[0] if mwords("ltm_hf_strength") else None
    ltm_bc = mwords("ltm_blend_ctrl")[0] if mwords("ltm_blend_ctrl") else None
    ltm_lut = mwords("ltm_blend_lut")
    ltm_active = bool(ltm_hf) or any(w not in (0, 0x04000400) for w in ltm_lut[:3])
    stages.append({
        "stage": "3_LTM",
        "name": "LTM Local Tone Mapping / HF",
        "active": ltm_active if ltm_hf is not None else None,
        "summary": f"hf=0x{ltm_hf:x} bld=0x{ltm_bc:x} lut0=0x{ltm_lut[0]:08x}" if ltm_hf is not None and ltm_lut else "missing",
        "va": "0x1624_0A3C",
    })

    # 4a. TDNR0 Temporal WGHT & Alpha
    tbl_raw = dbytes("tdnr_movie_scale_tbl")
    nr0_word = struct.unpack_from("<H", tbl_raw, 0)[0] if len(tbl_raw) >= 2 else None
    tdnr_w = mwords("tdnr0_wght")
    wght0 = (tdnr_w[0] & 0xFFFF) if tdnr_w else None
    alpha_w = mwords("tdnr0_alpha")
    alphasel = alpha_w[0] if len(alpha_w) >= 1 else None
    alphaval = alpha_w[1] if len(alpha_w) >= 2 else None
    bld_w = mwords("tdnr0_bld")
    bldbd = bld_w[8] if len(bld_w) >= 9 else None
    tdnr_bypassed = (alphasel == 1 and alphaval == 0x00FFFFFF)
    stages.append({
        "stage": "4a_TDNR_TEMP",
        "name": "TDNR0 3D Temporal NR",
        "active": not tdnr_bypassed,
        "summary": (
            f"nr0=0x{nr0_word:04x} Wght0={wght0} BLDBD=0x{bldbd:08x} "
            f"ALPHASEL={alphasel} ALPHAVAL=0x{alphaval:06x}"
            if nr0_word is not None and wght0 is not None and alphasel is not None and bldbd is not None
            else "missing"
        ),
        "va": "0x162C_04B0 / 0x162C_0780",
    })

    # 4b. TDNR0 Spatial NR (SPNR0 / SPNR1)
    sp0 = mwords("tdnr0_spnr0_en")[0] if mwords("tdnr0_spnr0_en") else None
    sp1 = mwords("tdnr0_spnr1_en")[0] if mwords("tdnr0_spnr1_en") else None
    stages.append({
        "stage": "4b_TDNR_SPNR",
        "name": "TDNR0 Spatial NR (SPNR0/1)",
        "active": bool((sp0 or 0) | (sp1 or 0)) if sp0 is not None and sp1 is not None else None,
        "summary": f"SPNR0EN=0x{sp0:x} SPNR1EN=0x{sp1:x}" if sp0 is not None and sp1 is not None else "missing",
        "va": "0x162C_0680 / 0x162C_0700",
    })

    # 5a. R2Y YNR
    r2y_ynr = mwords("r2y_ynr")
    ynr_ctl = r2y_ynr[0] if r2y_ynr else None
    ynr_nz = sum(1 for w in r2y_ynr[1:] if w != 0)
    stages.append({
        "stage": "5a_R2Y_YNR",
        "name": "R2Y Luma Noise Reduction",
        "active": bool(ynr_ctl & 0x3) if ynr_ctl is not None else None,
        "summary": f"ctl=0x{ynr_ctl:08x} params_nz={ynr_nz}/{max(0, len(r2y_ynr)-1)}" if ynr_ctl is not None else "missing",
        "va": "0x1630_2F00",
    })

    # 5b. R2Y Edge NR
    r2y_enr = mwords("r2y_edge_nr")
    enr_ctl = r2y_enr[0] if r2y_enr else None
    stages.append({
        "stage": "5b_R2Y_EDGENR",
        "name": "R2Y Edge Noise Reduction",
        "active": bool(enr_ctl & 1) if enr_ctl is not None else None,
        "summary": f"ctl=0x{enr_ctl:08x} param=0x{r2y_enr[1]:08x}" if len(r2y_enr) >= 2 else "missing",
        "va": "0x1630_2F40",
    })

    # 5c. R2Y High / Medium / Low Edge Enhancement (Sharpening)
    he = mwords("r2y_high_edge")
    me = mwords("r2y_med_edge")
    le = mwords("r2y_low_edge")
    he_en = bool(he[0] & 1) if he else False
    me_en = bool(me[0] & 1) if me else False
    le_en = bool(le[0] & 1) if le else False
    stages.append({
        "stage": "5c_R2Y_EDGE",
        "name": "R2Y Sharpening (High/Med/Low Edge)",
        "active": he_en or me_en or le_en,
        "summary": (
            f"High=0x{he[0]:08x}({int(he_en)}) Med=0x{me[0]:08x}({int(me_en)}) "
            f"Low=0x{le[0]:08x}({int(le_en)})"
            if he and me and le
            else "missing"
        ),
        "va": "0x1630_2F80 / 3000 / 3080",
    })

    # 5d. R2Y edge dot-noise (+0x3100) and color-reference edge adjust (+0x3214)
    edt = mwords("r2y_edge_detail")
    ecv = mwords("r2y_edge_curve")
    stages.append({
        "stage": "5d_R2Y_EDGEDETAIL",
        "name": "R2Y Edge Dot-Noise & CRef Edge Adj",
        "active": bool(edt[0] & 0x11 or ecv[0] & 1) if edt and ecv else None,
        "summary": f"detail=0x{edt[0]:08x} curve=0x{ecv[0]:08x}" if edt and ecv else "missing",
        "va": "0x1630_3100 / 0x1630_3214",
    })

    # 5e. R2Y skin low-pass (SkinLpf, +0x3300) and color NR (Color_NR, +0x3400)
    slpf = mwords("r2y_slpf")
    clpf = mwords("r2y_clpf")
    stages.append({
        "stage": "5e_R2Y_LPF",
        "name": "R2Y Skin LPF & Color NR",
        "active": bool(slpf[0] & 0x1110011 or clpf[0] & 0x11) if slpf and clpf else None,
        "summary": f"SLPF=0x{slpf[0]:08x} CLPF=0x{clpf[0]:08x}" if slpf and clpf else "missing",
        "va": "0x1630_3300 / 0x1630_3400",
    })

    # 5f. R2Y color suppression
    csup = mwords("r2y_color_sup")
    stages.append({
        "stage": "5f_R2Y_COLORSUP",
        "name": "R2Y Color Suppression",
        "active": bool(csup[0] & 1) if csup else None,
        "summary": f"ctl=0x{csup[0]:08x}" if csup else "missing",
        "va": "0x1630_3480",
    })

    # 6. Post-R2Y CNR (OTF C & Y)
    cnr_c = mwords("cnr_otf_c_en")
    cnr_y = mwords("cnr_otf_y_en")
    cnr_mid = mwords("cnr_otf_c_mid")
    cnr_low = mwords("cnr_otf_c_low")
    cnr_edge = mwords("cnr_otf_c_edge")
    c_en = bool(cnr_c[0] & 1) if cnr_c else False
    y_en = bool(cnr_y[0] & 1) if cnr_y else False
    stages.append({
        "stage": "6_CNR_OTF",
        "name": "Post-R2Y OTF Chroma & Luma NR",
        "active": c_en or y_en,
        "summary": (
            f"OTF_C=0x{cnr_c[0]:x} (mid={cnr_mid[0] if cnr_mid else '?'} "
            f"low={cnr_low[0] if cnr_low else '?'} edge={cnr_edge[0] if cnr_edge else '?'}) "
            f"OTF_Y=0x{cnr_y[0]:x}"
            if cnr_c and cnr_y
            else "missing"
        ),
        "va": "0x1640_5000 / 0x1640_5D00",
    })

    active_count = sum(1 for st in stages if st["active"] is True)
    return {
        "stage_count": len(stages),
        "active_count": active_count,
        "stages": stages,
    }


def capture_audit(tx: ReadOnlyTransport, label: str = "") -> dict[str, Any]:
    model_u16 = struct.unpack("<H", tx.read_dram(MODEL_VA, 2))[0]
    fw_u32 = struct.unpack("<I", tx.read_dram(FW_VA, 4))[0]

    dram_out: dict[str, Any] = {}
    for name, va, length in DRAM_REGIONS:
        raw = tx.read_dram(va, length)
        dram_out[name] = {"va": f"0x{va:09x}", "len": length, "bytes": raw.hex()}

    mmio_out: dict[str, Any] = {}
    for name, va, length in MMIO_BLOCKS:
        words = [tx.read_mmio32(va + off) for off in range(0, length, 4)]
        raw = struct.pack(f"<{len(words)}I", *words)
        mmio_out[name] = {"va": f"0x{va:08x}", "len": length, "bytes": raw.hex()}

    snap: dict[str, Any] = {
        "schema": SCHEMA,
        "timestamp_utc": _dt.datetime.now(_dt.timezone.utc).isoformat(),
        "label": label,
        "identity": {
            "model_u16": f"0x{model_u16:04x}",
            "fw_u32": f"0x{fw_u32:08x}",
            "identity_ok": (model_u16 == EXPECTED_MODEL and (fw_u32 & 0xFFFF) == EXPECTED_FW_LOW16),
        },
        "dram": dram_out,
        "mmio": mmio_out,
    }
    snap["decoded"] = decode_snapshot(snap)
    return snap


def diff_snapshots(a: dict[str, Any], b: dict[str, Any]) -> dict[str, Any]:
    changes: list[dict[str, Any]] = []
    for section in ("mmio", "dram"):
        sec_a = a.get(section, {})
        sec_b = b.get(section, {})
        for name in sorted(set(sec_a) | set(sec_b)):
            if name not in sec_a or name not in sec_b:
                changes.append({"section": section, "region": name, "status": "missing_in_one"})
                continue
            ba = bytes.fromhex(sec_a[name]["bytes"])
            bb = bytes.fromhex(sec_b[name]["bytes"])
            if ba == bb:
                continue
            va0 = int(sec_a[name]["va"], 16)
            word_diffs = []
            for off in range(0, min(len(ba), len(bb)) // 4 * 4, 4):
                wa = struct.unpack_from("<I", ba, off)[0]
                wb = struct.unpack_from("<I", bb, off)[0]
                if wa != wb:
                    word_diffs.append({
                        "off": f"+0x{off:03x}",
                        "va": f"0x{va0 + off:08x}",
                        "a": f"0x{wa:08x}",
                        "b": f"0x{wb:08x}",
                    })
            changes.append({"section": section, "region": name, "word_diffs": word_diffs})
    return {
        "schema": SCHEMA,
        "a_label": a.get("label", ""),
        "b_label": b.get("label", ""),
        "changed_regions": len(changes),
        "changes": changes,
    }


def print_summary(decoded: dict[str, Any]) -> None:
    print(f"=== S5II 6-Stage ISP Processing Audit ({decoded['active_count']}/{decoded['stage_count']} ACTIVE) ===")
    for st in decoded["stages"]:
        flag = "ACTIVE" if st["active"] is True else ("OFF   " if st["active"] is False else "UNKNWN")
        print(f"  [{flag}] {st['stage']:15s} | {st['name']:34s} | {st['summary']}")


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="B22 Read-Only Full 6-Stage ISP Pipeline Audit.")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_au = sub.add_parser("audit", help="Capture live read-only 6-stage ISP audit over USB")
    p_au.add_argument("--label", default="", help="Optional capture label (e.g. vlog_nr0_sharp0)")
    p_au.add_argument("--out", required=True, help="Output JSON path")
    p_au.add_argument("--timeout-ms", type=int, default=8000)

    p_df = sub.add_parser("diff", help="Diff two B22 ISP audit JSON snapshots offline")
    p_df.add_argument("snap_a")
    p_df.add_argument("snap_b")
    p_df.add_argument("--out", default="")

    p_sm = sub.add_parser("summarize", help="Print decoded 6-stage table for an existing snapshot")
    p_sm.add_argument("snap")

    args = ap.parse_args(argv)

    if args.cmd == "audit":
        tx = LiveReadOnlyTransport(timeout_ms=args.timeout_ms)
        try:
            snap = capture_audit(tx, label=args.label)
        finally:
            tx.close()
        out_p = Path(args.out)
        out_p.parent.mkdir(parents=True, exist_ok=True)
        out_p.write_text(json.dumps(snap, indent=2) + "\n")
        print_summary(snap["decoded"])
        print(f"\nSaved audit to {out_p}")
        return 0

    if args.cmd == "summarize":
        snap = json.loads(Path(args.snap).read_text())
        print_summary(decode_snapshot(snap))
        return 0

    if args.cmd == "diff":
        a = json.loads(Path(args.snap_a).read_text())
        b = json.loads(Path(args.snap_b).read_text())
        res = diff_snapshots(a, b)
        txt = json.dumps(res, indent=2)
        if args.out:
            Path(args.out).write_text(txt + "\n")
        print(txt)
        return 0

    return 1


if __name__ == "__main__":
    raise SystemExit(main())

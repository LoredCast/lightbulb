#!/usr/bin/env python3
"""
Lumix Lantern OS v0.1 — Build-Time Memory Layout & AArch64 Safety Auditor.

Verifies:
  1. Every DRAM region in include/lantern_mem.h lies strictly inside the proven
     180 MiB idle video ring [0x1_C27E_0000 .. 0x1_CDBE_0000] and is pairwise disjoint.
  2. Built LANTERN.TXT <= 3 MiB loader cap and LANTERN.elf (+BSS) <= 4 MiB image slot.
  3. Audio DMA ring (.bss.audio_ring) is 128 B-aligned and inside one 64 MiB window.
  4. LANTERN.elf has 0 undefined symbols, 0 FP/NEON instructions, and 0 LSE atomics.
  5. Stage-1 loader binary <= 512 B.
"""

from __future__ import annotations

import argparse
import hashlib
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
REPO_ROOT = ROOT.parent
MEM_H = ROOT / "include" / "lantern_mem.h"
BUILD = ROOT / "build"
BIN_NAME = "BULB.TXT"
ELF_PATH = BUILD / "BULB.elf"
BIN_PATH = BUILD / BIN_NAME
LOADER_PATH = BUILD / "lantern_loader_payload.bin"
BTN_STUB_PATH = BUILD / "lantern_btn_boot_stub.bin"
BTN_STUB_OBJ = BUILD / "btn_boot_stub.o"
WARM_STUB_PATH = BUILD / "lantern_warm_boot_stub.bin"
WARM_STUB_OBJ = BUILD / "warm_boot_stub.o"
WAD_PATH = REPO_ROOT / "doom" / "freedoom1.wad"
GOLDEN_DOOM_PATH = REPO_ROOT / "doom" / "s5ii_doom" / "build" / "DOOM.TXT"
GOLDEN_DOOM_SHA256 = "fdbea99df64e5808770f684092b83435f2f5b6d7cf2d50637b5720dd99765d04"
MIN_WAD_HEADROOM_BYTES = 512 * 1024


def parse_defines(path: Path) -> dict[str, int]:
    defs: dict[str, int] = {}
    pat = re.compile(r"^#define\s+(LANTERN_[A-Z0-9_]+)\s+(0x[0-9A-Fa-f]+|[0-9]+)(?:UL|U)?\b")
    for line in path.read_text().splitlines():
        m = pat.match(line.strip())
        if m:
            defs[m.group(1)] = int(m.group(2), 0)
    return defs


def check_regions(d: dict[str, int]) -> list[str]:
    errs: list[str] = []
    ring_s = d["LANTERN_RING_START"]
    ring_e = d["LANTERN_RING_END"]
    res_s = d["LANTERN_RESIDENT_BASE"]
    res_e = d["LANTERN_RESIDENT_END"]
    # Memory live while Lightbulb is hidden must be resident, outside the video ring that
    # stock High Resolution mode and video use as a work buffer (issue 13).
    resident = {"IMAGE_SLOT", "STACKS", "KERNEL_HEAP", "LOG_RING", "LOG_MARK", "STATUS_PAGE", "CMD_PAGE",
                "IPC_REGION", "DISP_BACKBUF"}
    regions = [
        ("WAD_WINDOW",   d["LANTERN_WAD_BASE"],          d["LANTERN_WAD_SIZE"]),
        ("IMAGE_SLOT",   d["LANTERN_IMAGE_BASE"],        d["LANTERN_IMAGE_SLOT_SIZE"]),
        ("STACKS",       d["LANTERN_STACK_BASE"],        d["LANTERN_STACK_SIZE"]),
        ("KERNEL_HEAP",  d["LANTERN_KHEAP_BASE"],        d["LANTERN_KHEAP_SIZE"]),
        ("DATASET_STORE",d["LANTERN_DATASET_BASE"],      d["LANTERN_DATASET_SIZE"]),
        ("SAMPLE_RING",  d["LANTERN_SAMPLE_RING_BASE"],  d["LANTERN_SAMPLE_RING_SIZE"]),
        ("EXPORT_STAGE", d["LANTERN_EXPORT_BASE"],       d["LANTERN_EXPORT_SIZE"]),
        ("DOOM_ARENA",   d["LANTERN_DOOM_ARENA_BASE"],   d["LANTERN_DOOM_ARENA_SIZE"]),
        ("LOG_RING",     d["LANTERN_LOG_CACHED"],        d["LANTERN_LOG_SIZE"]),
        ("LOG_MARK",     d["LANTERN_LOGMARK_CACHED"],    d["LANTERN_LOGMARK_SIZE"]),
        ("STATUS_PAGE",  d["LANTERN_STATUS_CACHED"],     d["LANTERN_STATUS_SIZE"]),
        ("CMD_PAGE",     d["LANTERN_CMD_CACHED"],        d["LANTERN_CMD_SIZE"]),
        ("IPC_REGION",   d["LANTERN_IPC_CACHED"],        d["LANTERN_IPC_SIZE"]),
        ("DISP_BACKBUF", d["LANTERN_DISP_BACKBUF_BASE"], d["LANTERN_DISP_BACKBUF_SIZE"]),
        ("FRAME_POOL",   d["LANTERN_FRAME_POOL_BASE"],   d["LANTERN_FRAME_POOL_SIZE"]),
        ("DISP_SCANOUT", d["LANTERN_DISP_SCAN_BASE"],    d["LANTERN_DISP_SCAN_SIZE"]),
    ]

    print(f"Memory Layout Audit (resident 0x{res_s:09x} .. 0x{res_e:09x}, "
          f"video ring 0x{ring_s:09x} .. 0x{ring_e:09x}):")
    for name, base, sz in regions:
        end = base + sz
        where = "resident" if name in resident else "ring"
        print(f"  {name:<14s}  0x{base:09x} .. 0x{end:09x}  ({sz // 1024:>6d} KiB, {where})")
        if name in resident and (base < res_s or end > res_e):
            errs.append(f"{name} [0x{base:x}..0x{end:x}] outside the resident block!")
        if name not in resident and (base < ring_s or end > ring_e):
            errs.append(f"{name} [0x{base:x}..0x{end:x}] outside the video ring!")

    for i in range(len(regions)):
        n1, s1, sz1 = regions[i]
        e1 = s1 + sz1
        for j in range(i + 1, len(regions)):
            n2, s2, sz2 = regions[j]
            e2 = s2 + sz2
            if max(s1, s2) < min(e1, e2):
                errs.append(f"OVERLAP: {n1} [0x{s1:x}..0x{e1:x}] vs {n2} [0x{s2:x}..0x{e2:x}]")
    return errs


def check_elf_and_bins(d: dict[str, int]) -> list[str]:
    errs: list[str] = []
    if not BIN_PATH.exists() or not ELF_PATH.exists():
        return [f"Missing build artifacts ({BIN_PATH} / {ELF_PATH})"]

    bin_sz = BIN_PATH.stat().st_size
    if bin_sz > d["LANTERN_LOADER_MAX_BYTES"]:
        errs.append(f"BULB.TXT ({bin_sz} B) exceeds 3 MiB loader cap!")
    else:
        print(f"  PASS: BULB.TXT size = {bin_sz:,} B (cap {d['LANTERN_LOADER_MAX_BYTES']:,} B)")

    if LOADER_PATH.exists():
        lsz = LOADER_PATH.stat().st_size
        if lsz > 512:
            errs.append(f"Loader {lsz} B > 512 B")
        else:
            print(f"  PASS: Stage-1 loader size = {lsz} B (cap 512 B)")

    if BTN_STUB_PATH.exists():
        bsz = BTN_STUB_PATH.stat().st_size
        if bsz > 512:
            errs.append(f"Button-boot stub {bsz} B > 512 B")
        else:
            print(f"  PASS: Volatile AF-ON+DISP boot stub size = {bsz} B (cap 512 B)")
        if BTN_STUB_OBJ.exists():
            sdis = subprocess.check_output(["llvm-objdump", "-d", str(BTN_STUB_OBJ)], text=True)
            fp_p = re.compile(r"\b(fadd|fsub|fmul|fdiv|fmov|fcvt|scvtf|ucvtf|fcmp|ld1|st1|dup|ushl|addv)\b|\b[vqdsh][0-9]+\b")
            lse_p = re.compile(r"\b(ldadd|ldclr|ldeor|ldset|swp|cas)[abhl]*\b")
            for ln in sdis.splitlines():
                if "\t" not in ln:
                    continue
                ins = ln.split("\t", 2)[-1]
                if fp_p.search(ins) or lse_p.search(ins):
                    errs.append(f"Unsupported insn in btn_boot_stub.o: {ln.strip()}")
                    break

    if WARM_STUB_PATH.exists():
        wsz = WARM_STUB_PATH.stat().st_size
        if wsz > 1488:
            errs.append(f"Warm-boot stub {wsz} B > 1488 B")
        else:
            print(f"  PASS: Volatile warm-resume stub size = {wsz} B (cap 1488 B)")
        if WARM_STUB_OBJ.exists():
            wdis = subprocess.check_output(["llvm-objdump", "-d", str(WARM_STUB_OBJ)], text=True)
            fp_p = re.compile(r"\b(fadd|fsub|fmul|fdiv|fmov|fcvt|scvtf|ucvtf|fcmp|ld1|st1|dup|ushl|addv)\b|\b[vqdsh][0-9]+\b")
            lse_p = re.compile(r"\b(ldadd|ldclr|ldeor|ldset|swp|cas)[abhl]*\b")
            for ln in wdis.splitlines():
                if "\t" not in ln:
                    continue
                ins = ln.split("\t", 2)[-1]
                if fp_p.search(ins) or lse_p.search(ins):
                    errs.append(f"Unsupported insn in warm_boot_stub.o: {ln.strip()}")
                    break

    # Check undefined symbols
    nm_out = subprocess.check_output(["llvm-nm", "-u", str(ELF_PATH)], text=True)
    undefs = [l.strip() for l in nm_out.splitlines() if l.strip()]
    if undefs:
        errs.append(f"Undefined symbols in LANTERN.elf: {undefs[:5]}")
    else:
        print("  PASS: 0 undefined symbols in LANTERN.elf")

    # Check symbol bounds & audio ring alignment / 64 MiB window
    sym_out = subprocess.check_output(["llvm-nm", str(ELF_PATH)], text=True)
    syms: dict[str, int] = {}
    for line in sym_out.splitlines():
        parts = line.split()
        if len(parts) >= 3:
            try:
                syms[parts[2]] = int(parts[0], 16)
            except ValueError:
                pass

    bss_end = syms.get("__stop_doom_bss", 0)
    img_base = d["LANTERN_IMAGE_BASE"]
    if syms.get("__image_load_end", 0) - img_base != bin_sz:
        errs.append("BULB.TXT byte count disagrees with the entry size guard")
    if bss_end == 0 or (bss_end - img_base) > d["LANTERN_IMAGE_SLOT_SIZE"]:
        errs.append(f"Total image+BSS end 0x{bss_end:x} exceeds 4 MiB slot")
    else:
        print(f"  PASS: Total image+BSS = {(bss_end - img_base) // 1024} KiB (cap 4096 KiB)")

    ring_va = syms.get("g_audio_ring", 0)
    if ring_va:
        ring_dma = ring_va + d["LANTERN_UNCACHED_DELTA"]
        if (ring_dma & 0x7F) != 0:
            errs.append(f"g_audio_ring 0x{ring_dma:x} not 128 B-aligned!")
        elif (ring_dma >> 26) != ((ring_dma + 32768) >> 26):
            errs.append(f"g_audio_ring 0x{ring_dma:x} crosses 64 MiB HDMAC window!")
        else:
            print(f"  PASS: g_audio_ring DMA=0x{ring_dma:09x} (128B aligned, single 64MiB window)")

    # Disassembly audit: 0 FP/NEON, 0 LSE atomics
    dis = subprocess.check_output(["llvm-objdump", "-d", str(ELF_PATH)], text=True)
    fp_pat = re.compile(r"\b(fadd|fsub|fmul|fdiv|fmov|fcvt|scvtf|ucvtf|fcmp|ld1|st1|dup|ushl|addv)\b|\b[vqdsh][0-9]+\b")
    lse_pat = re.compile(r"\b(ldadd|ldclr|ldeor|ldset|swp|cas)[abhl]*\b")
    fp_hits = []
    lse_hits = []
    for line in dis.splitlines():
        if "\t" not in line:
            continue
        insn = line.split("\t", 2)[-1]
        if fp_pat.search(insn):
            fp_hits.append(line.strip())
        if lse_pat.search(insn):
            lse_hits.append(line.strip())

    if fp_hits:
        errs.append(f"FP/NEON instructions detected ({len(fp_hits)}): {fp_hits[0]}")
    else:
        print("  PASS: 0 FP/NEON instructions in LANTERN.elf")

    if lse_hits:
        errs.append(f"LSE atomic instructions detected ({len(lse_hits)}): {lse_hits[0]}")
    else:
        print("  PASS: 0 LSE atomic instructions in LANTERN.elf")

    # A6: Explicit WAD headroom check (>= 512 KiB)
    wad_cap = d["LANTERN_WAD_SIZE"]
    if WAD_PATH.exists():
        wad_sz = WAD_PATH.stat().st_size
        headroom = wad_cap - wad_sz
        if headroom < MIN_WAD_HEADROOM_BYTES:
            errs.append(f"WAD headroom {headroom} B < {MIN_WAD_HEADROOM_BYTES} B (WAD={wad_sz}, cap={wad_cap})")
        else:
            print(f"  PASS: WAD headroom = {headroom:,} B ({headroom / 1024:.1f} KiB >= 512 KiB; WAD={wad_sz:,} B / cap={wad_cap:,} B)")
    else:
        print("  WARN: freedoom1.wad not present for headroom check")

    # Gate #12: Frozen standalone DOOM.TXT golden SHA-256 check
    if GOLDEN_DOOM_PATH.exists():
        got_sha = hashlib.sha256(GOLDEN_DOOM_PATH.read_bytes()).hexdigest()
        if got_sha != GOLDEN_DOOM_SHA256:
            errs.append(f"Standalone DOOM.TXT SHA mismatch: got {got_sha}, expected {GOLDEN_DOOM_SHA256}")
        else:
            print(f"  PASS: Standalone DOOM.TXT untouched (SHA {got_sha[:8]}..{got_sha[-4:]})")
    else:
        errs.append(f"Standalone golden DOOM.TXT missing at {GOLDEN_DOOM_PATH}")

    return errs


def main() -> int:
    global BUILD, BIN_NAME, ELF_PATH, BIN_PATH, LOADER_PATH, BTN_STUB_PATH, BTN_STUB_OBJ, WARM_STUB_PATH, WARM_STUB_OBJ
    ap = argparse.ArgumentParser()
    ap.add_argument("--build-dir", default="build")
    ap.add_argument("--bin-name", default="BULB.TXT")
    args = ap.parse_args()
    BUILD = ROOT / args.build_dir
    BIN_NAME = args.bin_name
    ELF_PATH = BUILD / "BULB.elf"
    BIN_PATH = BUILD / BIN_NAME
    LOADER_PATH = BUILD / "lantern_loader_payload.bin"
    BTN_STUB_PATH = BUILD / "lantern_btn_boot_stub.bin"
    BTN_STUB_OBJ = BUILD / "btn_boot_stub.o"
    WARM_STUB_PATH = BUILD / "lantern_warm_boot_stub.bin"
    WARM_STUB_OBJ = BUILD / "warm_boot_stub.o"
    defs = parse_defines(MEM_H)
    errs = check_regions(defs)
    errs.extend(check_elf_and_bins(defs))
    if errs:
        print("\nAUDIT FAILED:")
        for e in errs:
            print(f"  ERROR: {e}")
        return 1
    print(f"\nALL LAYOUT & AARCH64 BINARY AUDITS PASSED ({BIN_NAME}).")
    return 0


if __name__ == "__main__":
    sys.exit(main())

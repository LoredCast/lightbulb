#!/usr/bin/env python3
"""Assemble an on-camera RTOS code/data dump from SD chunk files.

The camera writes ``\\DATA\\RTDMPnn.BIN`` chunks plus ``\\DATA\\RTDMP.TXT``.
This host-side tool verifies each chunk length and FNV-1a checksum, then
concatenates them into one image and records the range map.

Usage:
    python3 rtdump_assemble.py <sd_data_dir> <output_prefix>

Example:
    python3 rtdump_assemble.py /media/card/LUMIX/DATA /tmp/s5ii_rtdump
    python3 rtdump_assemble.py /media/card/LUMIX/DATA /tmp/gui --manifest GUIDMP.TXT
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

FNV_OFFSET = 2166136261
FNV_PRIME = 16777619


def fnv1a(data: bytes) -> int:
    h = FNV_OFFSET
    for b in data:
        h ^= b
        h = (h * FNV_PRIME) & 0xFFFFFFFF
    return h


def parse_manifest(path: Path) -> list[dict]:
    entries: list[dict] = []
    for raw in path.read_text(encoding="utf-8", errors="replace").splitlines():
        line = raw.strip()
        if not line or line.startswith("summary") or line.startswith("error"):
            continue
        m = re.match(
            r"file=(.+?)\s+start=(0x[0-9a-fA-F]+)\s+len=(0x[0-9a-fA-F]+)"
            r"\s+range=(\S+)\s+fnv=(0x[0-9a-fA-F]+)"
            r"(?:\s+offset=(0x[0-9a-fA-F]+))?(?:\s+chunk=(\d+))?"
            r"(?:\s+holes=(\d+))?",
            line,
        )
        if not m:
            continue
        entries.append({
            "file": m.group(1),
            "start": int(m.group(2), 16),
            "len": int(m.group(3), 16),
            "range": m.group(4),
            "fnv": int(m.group(5), 16),
            "offset": int(m.group(6), 16) if m.group(6) is not None else None,
            "chunk": int(m.group(7)) if m.group(7) is not None else len(entries),
            "holes": int(m.group(8)) if m.group(8) is not None else None,
        })
    return entries


def main() -> int:
    ap = argparse.ArgumentParser(description="Assemble an on-camera RTOS dump")
    ap.add_argument("sd_data_dir")
    ap.add_argument("output_prefix")
    ap.add_argument("--manifest", default="RTDMP.TXT",
                    help="Manifest filename in the SD directory, e.g. GUIDMP.TXT or GUI01.TXT")
    ap.add_argument(
        "--allow-mismatch",
        action="store_true",
        help="assemble anyway and mark FNV mismatches (dynamic heap/BSS snapshots)",
    )
    args = ap.parse_args()

    sd_dir = Path(args.sd_data_dir)
    out_prefix = Path(args.output_prefix)
    manifest = sd_dir / args.manifest
    if not manifest.is_file():
        print(f"missing manifest: {manifest}", file=sys.stderr)
        return 1

    entries = parse_manifest(manifest)
    if not entries:
        print("no chunk entries in manifest", file=sys.stderr)
        return 1

    if manifest.name.upper().startswith("GUI") or entries[0]["range"] == "gui":
        # A paused GUI capture also has valid checksums. Require the exact full window.
        va, end = 0x11FCD0000, 0x120E00000
        for i, e in enumerate(entries):
            if (e["range"] != "gui" or e["chunk"] != i or e["start"] != va or
                    not 0 < e["len"] <= end - va):
                print(f"invalid GUI range at chunk {i}", file=sys.stderr)
                return 1
            va += e["len"]
        if va != end or not re.search(r"^summary .* bytes=18022400 errors=0$",
                                      manifest.read_text(), re.MULTILINE):
            print("incomplete GUI dump. Resume in Workbench with SET.", file=sys.stderr)
            return 1
        holes = sum(e["holes"] or 0 for e in entries)
        if holes:
            print(f"WARNING: unreadable GUI pages filled with zeros: {holes}", file=sys.stderr)

    out_prefix.parent.mkdir(parents=True, exist_ok=True)
    image_path = out_prefix.with_suffix(".bin")
    ranges_path = out_prefix.with_name(out_prefix.name + "_ranges.json")

    ranges: list[dict] = []
    total = 0
    mismatched = 0
    open_segs: dict[Path, object] = {}
    try:
        with image_path.open("wb") as out:
            for idx, e in enumerate(entries):
                chunk_path = sd_dir / Path(e["file"].replace("\\", "/")).name
                if not chunk_path.is_file():
                    print(f"missing chunk {idx}: {chunk_path}", file=sys.stderr)
                    return 1
                if e["offset"] is not None:
                    fp = open_segs.get(chunk_path)
                    if fp is None:
                        fp = chunk_path.open("rb")
                        open_segs[chunk_path] = fp
                    fp.seek(e["offset"])  # type: ignore[attr-defined]
                    data = fp.read(e["len"])  # type: ignore[attr-defined]
                else:
                    data = chunk_path.read_bytes()
                if len(data) != e["len"]:
                    print(
                        f"length mismatch {chunk_path}: got {len(data)} expected {e['len']}",
                        file=sys.stderr,
                    )
                    return 1
                got = fnv1a(data)
                fnv_ok = got == e["fnv"]
                if not fnv_ok:
                    mismatched += 1
                    msg = (
                        f"checksum mismatch {chunk_path} offset=0x{e['offset'] or 0:x}: "
                        f"got 0x{got:08x} expected 0x{e['fnv']:08x}"
                    )
                    if not args.allow_mismatch:
                        print(msg, file=sys.stderr)
                        return 1
                    print(f"WARNING: {msg} (allowed; dynamic range)", file=sys.stderr)
                out.write(data)
                ranges.append({
                    "index": idx,
                    "chunk": e["chunk"],
                    "file": chunk_path.name,
                    "offset": e["offset"] if e["offset"] is not None else 0,
                    "range": e["range"],
                    "start": e["start"],
                    "len": e["len"],
                    "fnv1a": f"0x{got:08x}",
                    "fnv_expected": f"0x{e['fnv']:08x}",
                    "fnv_ok": fnv_ok,
                })
                if e["holes"] is not None:
                    ranges[-1]["zero_pages"] = e["holes"]
                total += len(data)
    finally:
        for fp in open_segs.values():
            try:
                fp.close()  # type: ignore[attr-defined]
            except Exception:
                pass

    ranges_path.write_text(json.dumps({
        "image": image_path.name,
        "chunks": len(entries),
        "bytes": total,
        "fnv_mismatches": mismatched,
        "ranges": ranges,
    }, indent=2))

    print(f"wrote {image_path} ({total} B) from {len(entries)} chunks")
    if mismatched:
        print(f"WARNING: {mismatched} chunk(s) had FNV mismatches (dynamic memory)")
    print(f"wrote {ranges_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

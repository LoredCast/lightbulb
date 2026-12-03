#!/usr/bin/env python3
"""Read-only B15 video NR/sharpness differential capture and comparison.

Camera mode uses Service Mode op 0x75 for DRAM and op 0x48 for R2Y MMIO.
It performs no writes, no op 0x76, and no op 0x66 trigger. ``diff`` is host-only
and compares two or more JSON snapshots made by this tool.

Examples (one invocation per menu setting):
  python3 b15_video_nr_diff.py capture --setting-name sharpness \
      --setting-value=-5 --out /tmp/sharp_m5.json
  python3 b15_video_nr_diff.py capture --setting-name sharpness \
      --setting-value 0 --out /tmp/sharp_0.json
  python3 b15_video_nr_diff.py capture --setting-name sharpness \
      --setting-value=5 --out /tmp/sharp_p5.json
  python3 b15_video_nr_diff.py diff /tmp/sharp_{m5,0,p5}.json

The R2Y caller structure is resolved automatically from the per-mode record at
`[0x1_1D496B28] + pipe*0x2d0 + 0x28`. Override it with ``--caller-struct VA``
only when you have a different verified runtime pointer. IPU and CNR addresses
are optional because the string VAs in B15 are labels, not field addresses. Do
not pass the string VAs as field addresses. A zero value is never interpreted
as disabled processing.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import struct
import sys
from pathlib import Path
from typing import Any, Iterable

REPO_ROOT = Path(__file__).resolve().parents[2]
MODEL_VA = 0x1_0F93_601C
FW_VA = 0x1_0F93_6008
R2Y_PARAM_PTR_VA = 0x1_1DABF590
R2Y_CONTROL_TABLE_PTR_VA = 0x1_1DABF598
R2Y_RECORD_ARRAY_PTR_VA = 0x1_1D496B28
R2Y_RECORD_STRIDE = 0x2D0
PIPE_STRIDE = 0x80000
R2Y_PARAM_OFF = 0x2F88
R2Y_PARAM_LEN = 0x60  # 0x2f88..0x2fe4 inclusive, as 32-bit words
SNAPSHOT_SCHEMA = "s5ii-b15-video-nr-snapshot-v1"
DIFF_SCHEMA = "s5ii-b15-video-nr-diff-v1"


def parse_va_field(text: str) -> tuple[str, int]:
    """Parse NAME=VA for optional IPU/CNR measurements."""
    name, sep, raw = text.partition("=")
    if not sep or not name or name.startswith("0x"):
        raise argparse.ArgumentTypeError("expected NAME=VA, for example ucGainEdge=0x1_1D000000")
    try:
        va = int(raw.replace("_", ""), 0)
    except ValueError as exc:
        raise argparse.ArgumentTypeError(f"invalid VA in {text!r}") from exc
    if not (0 < va < (1 << 64)):
        raise argparse.ArgumentTypeError(f"invalid VA in {text!r}")
    return name, va


def read_u64_le(data: bytes) -> int:
    return int.from_bytes(data, "little")


def is_dram_va(va: int) -> bool:
    return (0x1_00000000 <= va < 0x2_00000000) or (0x4_00000000 <= va < 0x5_00000000)


def is_mmio_va(va: int) -> bool:
    # The dump's R2Y parameter base is 0x16300000. It is not a DRAM pointer.
    return 0x1600_0000 <= va < 0x1700_0000


def region(name: str, va: int, data: bytes) -> dict[str, Any]:
    return {
        "name": name,
        "va": va,
        "va_hex": f"0x{va:x}",
        "length": len(data),
        "sha256": hashlib.sha256(data).hexdigest(),
        "bytes": data.hex(),
    }


def make_mock_snapshot(setting_name: str, setting_value: int, pipe: int = 0,
                       caller_struct: int | None = None,
                       ipu_fields: Iterable[tuple[str, int]] = (),
                       cnr_fields: Iterable[tuple[str, int]] = ()) -> dict[str, Any]:
    """Explicit host-only synthetic snapshot; never used unless --mock is given."""
    param_base = 0x1630_0000
    control_base = 0x1_1D010000
    params = bytearray(range(R2Y_PARAM_LEN))
    if setting_name == "sharpness":
        params[0:4] = int(setting_value + 5).to_bytes(4, "little")
    elif setting_name == "nr":
        params[4:8] = int(setting_value + 5).to_bytes(4, "little")
    controls = bytearray(8)
    controls[2] = setting_value & 3
    regions = {
        "r2y_params": region("r2y_params", param_base + (pipe << 19) + R2Y_PARAM_OFF, bytes(params)),
        "r2y_control_table": region("r2y_control_table", control_base, bytes(controls)),
    }
    if caller_struct is not None:
        caller = bytes((setting_value & 3, (setting_value >> 2) & 3,
                        (setting_value >> 4) & 3, (setting_value >> 6) & 3))
        regions["caller_bytes"] = region("caller_bytes", caller_struct + 0xB8, caller)
    for name, va in list(ipu_fields) + list(cnr_fields):
        regions[name] = region(name, va, int(setting_value).to_bytes(4, "little", signed=True))
    return {
        "schema": SNAPSHOT_SCHEMA,
        "mock": True,
        "label": f"mock-{setting_name}-{setting_value}",
        "setting": {"name": setting_name, "value": setting_value},
        "model": "0x157",
        "fw_low16": "0x374",
        "pipe": pipe,
        "pointers": {
            "r2y_param_base": param_base,
            "r2y_control_table_base": control_base,
            "caller_struct": caller_struct,
        },
        "regions": regions,
        "errors": [],
        "note": "HOST-ONLY MOCK. Not a camera measurement and not evidence of a bypass.",
    }


def capture_snapshot(args: argparse.Namespace) -> dict[str, Any]:
    if args.mock:
        return make_mock_snapshot(args.setting_name, args.setting_value, args.pipe,
                                  args.caller_struct, args.ipu_field, args.cnr_field)

    # Delay camera imports so host-only diff/tests do not require pyusb.
    sys.path.insert(0, str(REPO_ROOT))
    from s5ii_usb_check import S5IIReadOnly  # noqa: E402
    import s5ii_m5_fbscan as fb  # noqa: E402

    cam = S5IIReadOnly(timeout=args.timeout)
    errors: list[str] = []
    regions: dict[str, dict[str, Any]] = {}

    def read(name: str, va: int, length: int) -> None:
        try:
            if is_mmio_va(va):
                data = bytearray()
                for off in range(0, length, 4):
                    data += fb.read32(cam, va + off).to_bytes(4, "little")
                regions[name] = region(name, va, bytes(data))
            else:
                regions[name] = region(name, va, fb.read_bytes75(cam, va, length))
        except Exception as exc:  # noqa: BLE001 - report partial evidence explicitly
            errors.append(f"{name} @ 0x{va:x}: {type(exc).__name__}: {exc}")

    try:
        model = int.from_bytes(fb.read_bytes75(cam, MODEL_VA, 2), "little")
        fw = int.from_bytes(fb.read_bytes75(cam, FW_VA, 4), "little") & 0xFFFF
        if model != 0x0157 or fw != 0x0374:
            raise RuntimeError(f"unexpected body/FW: model=0x{model:04x}, fw_low16=0x{fw:04x}")

        param_base = read_u64_le(fb.read_bytes75(cam, R2Y_PARAM_PTR_VA, 8))
        control_base = read_u64_le(fb.read_bytes75(cam, R2Y_CONTROL_TABLE_PTR_VA, 8))
        if not is_mmio_va(param_base):
            raise RuntimeError(f"R2Y parameter base is not in the expected MMIO window: 0x{param_base:x}")
        if not is_dram_va(control_base):
            raise RuntimeError(f"R2Y control-table base is not a DRAM VA: 0x{control_base:x}")

        caller_struct = args.caller_struct
        if caller_struct is None:
            record_array = read_u64_le(fb.read_bytes75(cam, R2Y_RECORD_ARRAY_PTR_VA, 8))
            if not is_dram_va(record_array):
                raise RuntimeError(f"R2Y mode-record array is not a DRAM VA: 0x{record_array:x}")
            record = record_array + args.pipe * R2Y_RECORD_STRIDE
            caller_struct = read_u64_le(fb.read_bytes75(cam, record + 0x28, 8))
            if not is_dram_va(caller_struct):
                raise RuntimeError(f"R2Y nested config struct is not a DRAM VA: 0x{caller_struct:x}")

        read("r2y_params", param_base + (args.pipe << 19) + R2Y_PARAM_OFF, R2Y_PARAM_LEN)
        # The current control byte is [base + pipe*4 + 2]. Read both slots so a
        # later pipe comparison does not require guessing the table size.
        read("r2y_control_table", control_base, 8)
        read("caller_bytes", caller_struct + 0xB8, 4)
        for name, va in args.ipu_field:
            read(name, va, 4)
        for name, va in args.cnr_field:
            read(name, va, 4)
    finally:
        cam.close()

    return {
        "schema": SNAPSHOT_SCHEMA,
        "mock": False,
        "label": args.label or f"{args.setting_name}-{args.setting_value}",
        "setting": {"name": args.setting_name, "value": args.setting_value},
        "model": "0x157",
        "fw_low16": "0x374",
        "pipe": args.pipe,
        "pointers": {
            "r2y_param_base": param_base,
            "r2y_control_table_base": control_base,
            "caller_struct": caller_struct,
        },
        "regions": regions,
        "errors": errors,
        "note": "Read-only op 0x75 (DRAM) and op 0x48 (R2Y MMIO) capture. No bypass is inferred.",
    }


def setting_order(snapshots: list[dict[str, Any]]) -> tuple[list[dict[str, Any]], bool]:
    values = [s.get("setting", {}).get("value") for s in snapshots]
    if all(isinstance(v, (int, float)) for v in values):
        ordered = sorted(snapshots, key=lambda s: s["setting"]["value"])
        return ordered, True
    return snapshots, False


def monotonic(values: list[int], ordered: bool) -> bool | None:
    if not ordered or len(values) < 2 or len(set(values)) < 2:
        return None
    steps = [b - a for a, b in zip(values, values[1:])]
    return all(d >= 0 for d in steps) or all(d <= 0 for d in steps)


def diff_snapshots(snapshots: list[dict[str, Any]]) -> dict[str, Any]:
    if len(snapshots) < 2:
        raise ValueError("diff requires at least two snapshots")
    schemas = {s.get("schema") for s in snapshots}
    if schemas != {SNAPSHOT_SCHEMA}:
        raise ValueError(f"unsupported snapshot schema(s): {sorted(schemas)}")
    setting_names = {s.get("setting", {}).get("name") for s in snapshots}
    if len(setting_names) > 1:
        raise ValueError(f"do not mix setting names in one differential: {sorted(setting_names)}")
    pipes = {s.get("pipe") for s in snapshots}
    if len(pipes) > 1:
        raise ValueError(f"do not mix R2Y pipes in one differential: {sorted(pipes)}")
    snapshots, numeric_order = setting_order(snapshots)
    names = sorted({name for s in snapshots for name in s["regions"]})
    result_regions: dict[str, Any] = {}

    for name in names:
        present = [s["regions"][name] for s in snapshots if name in s["regions"]]
        if len(present) != len(snapshots):
            result_regions[name] = {"error": "region missing from one or more snapshots"}
            continue
        vas = [r["va"] for r in present]
        if len(set(vas)) != 1:
            result_regions[name] = {
                "error": "base VA changed; bytes are not comparable",
                "vas": [f"0x{va:x}" for va in vas],
            }
            continue
        lengths = [r["length"] for r in present]
        if len(set(lengths)) != 1:
            result_regions[name] = {"error": "region length changed", "lengths": lengths}
            continue
        raw = [bytes.fromhex(r["bytes"]) for r in present]
        changes = []
        for off in range(lengths[0]):
            values = [b[off] for b in raw]
            if len(set(values)) > 1:
                changes.append({
                    "offset": off,
                    "offset_hex": f"0x{off:x}",
                    "values": values,
                    "monotonic": monotonic(values, numeric_order),
                })
        words = []
        for off in range(0, lengths[0] - 3, 4):
            values = [int.from_bytes(b[off:off + 4], "little") for b in raw]
            if len(set(values)) > 1:
                words.append({
                    "offset": off,
                    "offset_hex": f"0x{off:x}",
                    "values": values,
                    "values_hex": [f"0x{v:x}" for v in values],
                    "monotonic": monotonic(values, numeric_order),
                })
        result_regions[name] = {
            "va": present[0]["va"],
            "va_hex": present[0]["va_hex"],
            "sha256": [r["sha256"] for r in present],
            "changed_bytes": changes,
            "changed_u32le": words,
            "candidate": bool(changes),
            "interpretation": "Responsive field only; not proof of NR/sharpness control or bypass.",
        }

    return {
        "schema": DIFF_SCHEMA,
        "mock": all(bool(s.get("mock")) for s in snapshots),
        "series": [
            {
                "label": s.get("label"),
                "setting": s.get("setting"),
                "mock": bool(s.get("mock")),
                "errors": s.get("errors", []),
            }
            for s in snapshots
        ],
        "numeric_setting_order": numeric_order,
        "regions": result_regions,
        "note": "Only consistently responsive fields are patch candidates. Zero is not proof of bypass.",
    }


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    sub = ap.add_subparsers(dest="cmd", required=True)
    cap = sub.add_parser("capture", help="read-only capture via op 0x75 (or explicit --mock)")
    cap.add_argument("--setting-name", required=True, choices=("sharpness", "nr"))
    cap.add_argument("--setting-value", required=True, type=int)
    cap.add_argument("--label")
    cap.add_argument("--pipe", type=int, default=0, choices=(0, 1))
    cap.add_argument("--caller-struct", type=lambda s: int(s.replace("_", ""), 0))
    cap.add_argument("--ipu-field", action="append", type=parse_va_field, default=[],
                     help="NAME=VA; may be repeated. String VAs are not field VAs")
    cap.add_argument("--cnr-field", action="append", type=parse_va_field, default=[],
                     help="NAME=VA; may be repeated")
    cap.add_argument("--timeout", type=int, default=8000)
    cap.add_argument("--mock", action="store_true", help="explicit host-only synthetic capture")
    cap.add_argument("--out", type=Path, required=True)
    dif = sub.add_parser("diff", help="host-only comparison of two or more snapshots")
    dif.add_argument("snapshots", nargs="+", type=Path)
    dif.add_argument("--out", type=Path)
    args = ap.parse_args()

    if args.cmd == "capture":
        result = capture_snapshot(args)
        text = json.dumps(result, indent=2) + "\n"
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_text(text)
        print(text, end="")
        return 1 if result["errors"] else 0

    snapshots = [json.loads(p.read_text()) for p in args.snapshots]
    result = diff_snapshots(snapshots)
    text = json.dumps(result, indent=2) + "\n"
    if args.out:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_text(text)
    print(text, end="")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

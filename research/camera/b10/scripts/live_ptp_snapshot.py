#!/usr/bin/env python3
"""Read-only PTP snapshot of the live S5 II (04DA:2382).

Only GetDeviceInfo (0x1001), OpenSession (0x1002), GetDevicePropDesc (0x9108),
GetDevicePropValue (0x9402), and CloseSession (0x1003) are sent. No Set opcode,
no movie start/stop, no firmware write.

The current quality is mapped through psm_mode_table.tsv. Raw descriptors are
saved under evidence/live_ptp_descriptors/.
"""
from __future__ import annotations

import hashlib
import json
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
REPO = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(REPO / "transfer_pkg" / "s5ii_verification_core_lite_2026-11-28" / "repo"))
from s5ii_ptp_props import PTP, RC_OK  # noqa: E402

OUT = Path(__file__).resolve().parents[1] / "evidence"
RAW = OUT / "live_ptp_descriptors"
PROPS = [
    0x06000010,  # MovConfig
    0x06000011,  # C_Movie_Mode
    0x06000012,  # HDMI_Mode
    0x06000013,  # Quality_Mode
    0x06000014,  # Rec_Mode
    0x020000A2,  # ImageFormat
]


def load_quality_table(path: Path) -> dict[int, str]:
    table = {}
    try:
        for line in path.read_text(encoding="utf-8", errors="ignore").splitlines():
            parts = line.split("\t")
            if len(parts) < 2:
                continue
            try:
                table[int(parts[0], 16)] = parts[1]
            except ValueError:
                continue
    except OSError:
        pass
    return table


def main() -> int:
    OUT.mkdir(parents=True, exist_ok=True)
    RAW.mkdir(parents=True, exist_ok=True)
    table = load_quality_table(REPO / "psm_mode_table.tsv")
    result = {"read_only": True, "properties": {}, "raw_files": []}
    ptp = PTP(timeout=3000)
    try:
        rc, di = ptp.xfer(0x1001)
        result["device_info_rc"] = f"0x{rc:04x}"
        result["device_info_len"] = len(di)
        result["device_info_strings"] = "".join(
            ch for ch in di.decode("utf-16le", "replace") if 32 <= ord(ch) < 127
        )[:200]
        rc, opener = ptp.open_session()
        result["open_session_rc"] = f"0x{rc:04x}"
        result["open_session_via"] = opener
        if not ptp.opened:
            raise SystemExit("could not open PTP session")

        for prop in PROPS:
            entry = {}
            rc, desc = ptp.xfer(0x9108, (prop,))
            entry["desc_rc"] = f"0x{rc:04x}"
            entry["desc_len"] = len(desc)
            if rc == RC_OK and desc:
                rp = RAW / f"desc_{prop:08x}.bin"
                rp.write_bytes(desc)
                entry["desc_sha256"] = hashlib.sha256(desc).hexdigest()
                result["raw_files"].append(rp.name)
            rc2, value = ptp.xfer(0x9402, (prop,))
            entry["value_rc"] = f"0x{rc2:04x}"
            entry["value_len"] = len(value)
            if rc2 == RC_OK and value:
                rp = RAW / f"value_{prop:08x}.bin"
                rp.write_bytes(value)
                entry["value_sha256"] = hashlib.sha256(value).hexdigest()
                entry["value_hex"] = value.hex()
                result["raw_files"].append(rp.name)
                if len(value) >= 10 and struct.unpack_from("<I", value, 0)[0] == prop:
                    size = struct.unpack_from("<I", value, 4)[0]
                    v = value[8:8 + size]
                    entry["parsed_value_hex"] = v.hex()
                    if size == 2 and len(v) >= 2:
                        entry["parsed_u16"] = struct.unpack_from("<H", v)[0]
            result["properties"][f"0x{prop:08x}"] = entry

        # Quality descriptor is a special list; read it separately for the current mode.
        rc, qdesc = ptp.xfer(0x9108, (0x06000013,))
        if rc == RC_OK and qdesc:
            rp = RAW / "desc_quality_06000013.bin"
            rp.write_bytes(qdesc)
            result["raw_files"].append(rp.name)
            # Current quality is the first u16 after the 20-byte header in the
            # Panasonic descriptor form used by the live body.
            current = struct.unpack_from("<H", qdesc, 0x58)[0] if len(qdesc) >= 0x5A else None
            result["quality_current_raw"] = current
            result["quality_current_hex"] = f"0x{current:04x}" if current is not None else None
            result["quality_current_name"] = table.get(current, "(unknown)") if current is not None else None
    finally:
        ptp.close()

    (OUT / "live_ptp_snapshot.json").write_text(json.dumps(result, indent=2) + "\n")
    lines = ["Read-only PTP snapshot of 04DA:2382", ""]
    lines.append(f"DeviceInfo: {result.get('device_info_rc')} {result.get('device_info_len')}B")
    lines.append(f"  strings: {result.get('device_info_strings')}")
    lines.append(f"OpenSession: {result.get('open_session_rc')} via {result.get('open_session_via')}")
    lines.append("")
    lines.append(f"Current quality: {result.get('quality_current_hex')} {result.get('quality_current_name')}")
    lines.append("")
    for prop, entry in result["properties"].items():
        lines.append(f"{prop}: desc {entry.get('desc_rc')} {entry.get('desc_len')}B; "
                     f"value {entry.get('value_rc')} {entry.get('value_len')}B")
        if "parsed_u16" in entry:
            lines.append(f"  parsed u16: {entry['parsed_u16']}")
        if "value_hex" in entry:
            lines.append(f"  value: {entry['value_hex']}")
    lines.append("")
    lines.append("No Set opcode, movie start/stop, or firmware write was sent.")
    (OUT / "live_ptp_snapshot.txt").write_text("\n".join(lines) + "\n")
    print("\n".join(lines))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

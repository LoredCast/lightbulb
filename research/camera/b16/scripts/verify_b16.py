#!/usr/bin/env python3
"""B16 verifier: R2Y transport/caller chain and Gate 0 candidate evidence."""
from __future__ import annotations

import json
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
for cand in (ROOT.parent / "s5ii_os" / "tools" / "instruments",
             Path(__file__).resolve().parents[4].joinpath("s5ii_os/tools/instruments")):
    if cand.is_dir():
        sys.path.insert(0, str(cand))
        break
from rtdump_index import DEFAULT_IMAGE, DEFAULT_RANGES, RtdumpIndex  # noqa: E402
from rtdump_xrefs import find_adrp_xrefs  # noqa: E402

CHECKS: list[dict] = []


def check(name: str, ok: bool, detail: str = "") -> None:
    CHECKS.append({"name": name, "ok": bool(ok), "detail": detail})


def u64(idx: RtdumpIndex, va: int) -> int:
    return struct.unpack("<Q", idx.read_va(va, 8))[0]


def u32(idx: RtdumpIndex, va: int) -> int:
    return struct.unpack("<I", idx.read_va(va, 4))[0]


def cstr(idx: RtdumpIndex, va: int) -> str:
    return idx.read_va(va, 256).split(b"\0")[0].decode("latin1", "replace")


def main() -> int:
    with RtdumpIndex(DEFAULT_IMAGE, DEFAULT_RANGES) as idx:
        check("r2y_param_base_is_mmio", u64(idx, 0x1_1DABF590) == 0x16300000,
              f"0x{u64(idx, 0x1_1DABF590):x}")
        check("r2y_control_base_is_heap", u64(idx, 0x1_1DABF598) == 0x1_17D1A518,
              f"0x{u64(idx, 0x1_1DABF598):x}")
        check("r2y_record_array", u64(idx, 0x1_1D496B28) == 0x1_1786FB38,
              f"0x{u64(idx, 0x1_1D496B28):x}")
        check("nested_config_pointer", u64(idx, 0x1_1786FB38 + 0x28) == 0x1_17862EA8,
              f"0x{u64(idx, 0x1_1786FB38 + 0x28):x}")
        check("nested_bytes_zero_in_dump", idx.read_va(0x1_17862EA8 + 0xB8, 4) == b"\0" * 4)

        check("r2y_control_prologue", u32(idx, 0x1_1DABF0D0) == 0xA9B653F3)
        check("r2y_caller_loads_nested", u32(idx, 0x1_1D493DD0) == 0xF940167A)
        check("r2y_caller_bl_control", u32(idx, 0x1_1D494328) == 0x9418AB6A)
        check("r2y_control_packs_2bit_fields",
              u32(idx, 0x1_1DABF24C) == 0x39400882 and u32(idx, 0x1_1DABF274) == 0x331A0782)
        check("r2y_control_writes_mmio_params",
              u32(idx, 0x1_1DABF494) == 0xB92F8020 and u32(idx, 0x1_1DABF518) == 0xB92FE431)
        check("r2y_optional_extended_block_null", u32(idx, 0x1_1D494324) == 0xF90067FF)

        expected = {
            0x1_1EAFB65F: "D_CE_IMGPIPE_SKIPC_CNR_OFL_CTRL is not skipped",
            0x1_1EAFBA6F: "D_CE_IMGPIPE_SKIPC_CNR_OFL_CTRL is skipped",
            0x1_1EAFBB17: "D_CE_IMGPIPE_SKIPC_CNR_INT is skipped",
            0x1_1EAFC34F: "D_CE_IMGPIPE_SKIPC_CNR_OTF_CTRL is not skipped",
        }
        for va, text in expected.items():
            check(f"cnr_string_{va:x}", text in cstr(idx, va), cstr(idx, va))
            check(f"cnr_no_ptr64_{va:x}", len(idx.find_ptr64(va, va)) == 0)

        # Absence of a direct xref is evidence only; it does not prove the
        # setter is absent from every possible runtime region.
        check("cnr_no_direct_adrp_xref", len(find_adrp_xrefs(idx, 0x1_1EAFB65F, 0x1_1EAFB65F)) == 0)
        check("ipu_gain_string_present", "ucGainEdge" in cstr(idx, 0x1_1EAC37E0))
        check("ipu_gain_no_direct_adrp_xref", len(find_adrp_xrefs(idx, 0x1_1EAC37E0, 0x1_1EAC37E0)) == 0)

        for name in ("r2y_pointer_values.txt", "cnr_skip_strings.txt",
                     "r2y_edge_control_writes.dis", "libpvc_mmap.dis",
                     "ptpip_exmem_call.dis", "r2y_caller_prologue.dis"):
            check(f"evidence_{name}", (ROOT / "evidence" / name).exists(), name)

        mmap_text = (ROOT / "evidence" / "libpvc_mmap.dis").read_text()
        check("libpvc_mmap_offset_semantics", "and" in mmap_text and "mmap@plt" in mmap_text)
        ptpip_text = (ROOT / "evidence" / "ptpip_exmem_call.dis").read_text()
        check("ptpip_maps_request_pa_len", "pvc_mmap@plt" in ptpip_text)

        for name in ("b15_video_nr_diff.py", "b15_readout_snapshot.py", "test_b15_video_nr_diff.py"):
            check(f"tool_{name}", (ROOT / "tools" / name).exists(), name)

        trace = (ROOT / "notes" / "B15_OFFLINE_TRACE.md").read_text()
        check("trace_marks_unproven", "not" in trace and "unmapped" in trace and "zero" in trace)
        gate = (ROOT / "notes" / "GATE0_NORMAL_MODE_AUDIT.md").read_text()
        check("gate0_candidate_not_pass", "candidate evidence, not Gate 0 proof" in gate)
        check("gate0_has_exmem_evidence", "O_RDWR" in gate and "pvc_mmap" in gate and "0x7003" in gate)

        test = subprocess.run([sys.executable, str(ROOT / "tools" / "test_b15_video_nr_diff.py")],
                              capture_output=True, text=True)
        check("host_tests_12_pass", test.returncode == 0 and "Ran 12 tests" in test.stderr,
              test.stderr.strip().splitlines()[-3:] if test.stderr else test.stdout[-200:])

    ok = all(c["ok"] for c in CHECKS)
    print(json.dumps({"ok": ok, "checks": CHECKS}, indent=2))
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())

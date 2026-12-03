#!/usr/bin/env python3
"""
Regenerate assets/catalog/patches.json and tests/data/golden_apply.json from a
Python bridge that defines build_patch_catalog() (the original
lightbulb_studio/bridge/lightbulb_bridge.py).

  python3 -I tools/gen_catalog.py path/to/lightbulb_bridge.py

Run it whenever the patch table changes on the firmware side, then rebuild and
run the tests: the golden file proves the native app issues exactly the same
USB writes as the Python reference.
"""
import importlib.util
import json
import sys
from argparse import Namespace
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def load(path):
    spec = importlib.util.spec_from_file_location("lb_bridge", path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    m = load(sys.argv[1])
    cat = m.build_patch_catalog()
    out = {"os_version": "Lightbulb OS v1.3", "fw_target": "MC8223 FW 3.7", "patches": cat}
    (ROOT / "assets/catalog/patches.json").write_text(json.dumps(out, indent=1))

    cases = []

    def run(pairs):
        holder = {}

        def opener(_mock):
            holder["t"] = m.MockTransport()
            return holder["t"]

        m._open_transport = opener
        r = m.cmd_patch_apply(Namespace(mock=True, selections=json.dumps(dict(pairs)), dry_run=False))
        return {"selections": [[k, v] for k, v in pairs], "ops_count": r["ops_count"],
                "skipped": len(r["skipped"]), "writes": [[a, v] for a, v in holder["t"].writes]}

    for p in cat:
        for i in range(1, len(p["choices"])):
            cases.append(run([(p["id"], i)]))
    cases.append(run([(p["id"], len(p["choices"]) - 1) for p in cat]))
    (ROOT / "tests/data/golden_apply.json").write_text(json.dumps(cases))
    print(f"{len(cat)} patches, {len(cases)} golden cases written")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

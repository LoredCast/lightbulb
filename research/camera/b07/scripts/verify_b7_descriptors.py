#!/usr/bin/env python3
"""Host-only verifier for the B7 ProRes RAW descriptor/profile family."""
import json, struct, sys
from pathlib import Path
sys.path.insert(0, 's5ii_os/tools/instruments')
from rtdump_index import RtdumpIndex, DEFAULT_IMAGE, DEFAULT_RANGES

REC = 0x3C
ADDRS = {
    0x3B1: 0x1_1E6CA8D8,
    0x3B2: 0x1_1E6CA914,
    0x3B3: 0x1_1E6CA950,
    0x3B4: 0x1_1E6CA98C,
}
EXPECT = {
    0x3B1: ('RDG', 0x42, 0x840637C0),
    0x3B2: ('RDH', 0x42, 0x8424BC40),
    0x3B3: ('RDI', 0x43, 0x716D79C0),
    0x3B4: ('RDJ', 0x43, 0x5E97B2C0),
}
MASTER = 0x1_0FA52138
UI = 0x1_0F9F_EF48

def main():
    out = {'checks': [], 'ok': True}
    with RtdumpIndex(DEFAULT_IMAGE, DEFAULT_RANGES) as idx:
        for did, va in ADDRS.items():
            b = idx.read_va(va, REC)
            w = list(struct.unpack('<15I', b))
            tag = struct.pack('<I', w[13]).decode('latin1', 'replace').rstrip('\x00')
            ok = (w[0] == did and tag == EXPECT[did][0]
                  and w[14] == EXPECT[did][1] and w[6] == EXPECT[did][2])
            out['checks'].append({'id': hex(did), 'va': hex(va), 'tag': tag,
                                  'profile': hex(w[14]), 'bitrate': hex(w[6]),
                                  'ok': ok})
            out['ok'] &= ok
        m = list(struct.unpack('<10I', idx.read_va(MASTER, 40)))
        out['checks'].append({'name': 'master_0158', 'id': hex(m[0]),
                              'f1': m[1], 'f2': m[2], 'fps': m[3],
                              'mbps': m[5], 'ok': m[0] == 0x158 and m[1] == 9})
        out['ok'] &= (m[0] == 0x158 and m[1] == 9)
        ui = idx.read_va(UI, 4)
        out['checks'].append({'name': 'ui_format_buffer', 'hex': ui.hex(),
                              'ok': ui == bytes.fromhex('0b000400')})
        out['ok'] &= (ui == bytes.fromhex('0b000400'))
    print(json.dumps(out, indent=2))
    return 0 if out['ok'] else 1

if __name__ == '__main__':
    raise SystemExit(main())

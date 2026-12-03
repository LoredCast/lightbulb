#!/usr/bin/env python3
"""Host-only checks for the B7 raster table and RCM register names."""
import json, struct, sys
from pathlib import Path
sys.path.insert(0, 's5ii_os/tools/instruments')
from rtdump_index import RtdumpIndex, DEFAULT_IMAGE, DEFAULT_RANGES

RASTER = 0x1_0FA534CC
RCM_NAMES = [b'R_RCM_RCM_HUFF_0', b'R_RCM_RCM_ENC_TOTAL_SIZE',
             b'R_RCM_RCM_DEC_TOTAL_SIZE', b'R_RCM_RCM_GM_1']

def main():
    out = {'checks': [], 'ok': True}
    with RtdumpIndex(DEFAULT_IMAGE, DEFAULT_RANGES) as idx:
        rasters = []
        for a in range(RASTER, RASTER + 0x100, 0xC):
            i, w, h = struct.unpack('<III', idx.read_va(a, 0xC))
            if i == 0 or i > 0x40:
                break
            rasters.append((i, w, h))
        out['rasters'] = [{'id': i, 'w': w, 'h': h} for i, w, h in rasters]
        def has(w, h):
            return any(x == w and y == h for _, x, y in rasters)
        checks = [
            ('6k_open_gate_present', has(5952, 3968)),
            ('3_3k_4x3_present', has(3328, 2496)),
            ('3k_open_gate_absent', not has(2976, 1984)),
            ('no_2976_1984_u16_pair', len(idx.find_bytes(struct.pack('<HH', 2976, 1984), ranges=('program', 'app'))) == 0),
            ('no_2976_1984_u32_pair', len(idx.find_bytes(struct.pack('<II', 2976, 1984), ranges=('program', 'app'))) == 0),
        ]
        for name, ok in checks:
            out['checks'].append({'name': name, 'ok': ok})
            out['ok'] &= ok
        for name in RCM_NAMES:
            ok = len(idx.find_bytes(name, ranges=('program', 'app'))) > 0
            out['checks'].append({'name': name.decode(), 'ok': ok})
            out['ok'] &= ok
    print(json.dumps(out, indent=2))
    return 0 if out['ok'] else 1

if __name__ == '__main__':
    raise SystemExit(main())

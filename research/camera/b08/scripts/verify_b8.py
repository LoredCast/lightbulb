#!/usr/bin/env python3
"""Host-only B8 verifier: full raster table, master usage, RD descriptors,
raw_compress string, and ProRes config-method pointer."""
import json, struct, sys
sys.path.insert(0, 's5ii_os/tools/instruments')
from rtdump_index import RtdumpIndex, DEFAULT_IMAGE, DEFAULT_RANGES

RASTER = 0x1_0FA534CC
MASTER = 0x1_0FA4ECE0
RD = 0x1_1E6CA8D8
RAW_STR = 0x1_1EBBB208
RAW_PTR = 0x1_1D7AC380
CONFIG_FN = 0x1_1F500450
CONFIG_SLOT = 0x1_1F9B5780

def main():
    out = {'checks': [], 'ok': True}
    with RtdumpIndex(DEFAULT_IMAGE, DEFAULT_RANGES) as idx:
        rasters = []
        for a in range(RASTER, RASTER + 0x200, 0xC):
            i, w, h = struct.unpack('<III', idx.read_va(a, 0xC))
            if i == 0 or w == 0 or h == 0:
                break
            rasters.append((i, w, h))
        out['rasters'] = [{'id': i, 'w': w, 'h': h} for i, w, h in rasters]
        def has_raster(w, h):
            return any(x == w and y == h for _, x, y in rasters)
        # master table usage
        counts = {}
        m0158 = None
        for j in range(459):
            w = list(struct.unpack('<10I', idx.read_va(MASTER + j * 0x28, 0x28)))
            if w[0] == 0x81FA:
                break
            counts[w[2]] = counts.get(w[2], 0) + 1
            if w[0] == 0x158:
                m0158 = w
        # RD descriptors
        rds = []
        for k in range(20):
            w = list(struct.unpack('<15I', idx.read_va(RD + k * 0x3C, 0x3C)))
            tag = struct.pack('<I', w[13]).decode('latin1', 'replace').rstrip('\x00')
            if not tag.startswith('RD'):
                break
            rds.append((w[0], tag, w[14], w[6]))
        checks = [
            ('raster_6k_present', has_raster(5952, 3968)),
            ('raster_5_4k_present', has_raster(5376, 3584)),
            ('raster_4k_3_2_present', has_raster(3840, 2560)),
            ('raster_3_3k_present', has_raster(3328, 2496)),
            ('raster_3k_absent', not has_raster(2976, 1984)),
            ('master_4k_3_2_unused', counts.get(0x1A, 0) == 0),
            ('master_5_4k_used', counts.get(0x04, 0) > 0),
            ('master_6k_used', counts.get(0x01, 0) > 0),
            ('master_3_3k_used', counts.get(0x09, 0) > 0),
            ('master_0158_bitrate', m0158 is not None and m0158[5] == 0x8A7),
            ('rd_count_10', len(rds) == 10),
            ('rd_3b1_2215', any(r[0] == 0x3B1 and r[3] == 0x840637C0 for r in rds)),
            ('rd_3b3_1903', any(r[0] == 0x3B3 and r[3] == 0x716D79C0 for r in rds)),
            ('rd_3b9_1015', any(r[0] == 0x3B9 and r[3] == 0x3C7FABC0 for r in rds)),
            ('raw_compress_string', b'raw_compress = %d (0:uncomp, 4:dng)' in idx.read_va(RAW_STR, 0x40)),
            ('raw_compress_ptr', idx.read_u64(RAW_PTR) == RAW_STR),
            ('config_fn_pointer', idx.read_u64(CONFIG_SLOT) == CONFIG_FN),
        ]
        for name, ok in checks:
            out['checks'].append({'name': name, 'ok': ok})
            out['ok'] &= ok
        out['master_counts'] = {hex(k): v for k, v in sorted(counts.items())}
        out['rd'] = [{'id': hex(i), 'tag': t, 'profile': hex(p), 'bps': hex(b)} for i, t, p, b in rds]
    print(json.dumps(out, indent=2))
    return 0 if out['ok'] else 1

if __name__ == '__main__':
    raise SystemExit(main())

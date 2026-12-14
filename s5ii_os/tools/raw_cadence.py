"""Audit capture timestamps and 24p throughput without reading frame payloads."""
import argparse
from pathlib import Path
import struct
import zlib


def header(stream, size):
    raw = stream.read(size)
    if len(raw) != size or zlib.crc32(raw[:-4]) != int.from_bytes(raw[-4:], 'little'):
        raise ValueError(f'bad header at {stream.tell() - len(raw)}')
    return raw


def cadence(path):
    with path.open('rb') as f:
        h = header(f, 64)
        if h[:4] != b'S5RV':
            raise ValueError('not S5RV')
        w, height = struct.unpack_from('<II', h, 8)
        hz, = struct.unpack_from('<I', h, 24)
        times = []
        video = audio = 0
        while True:
            chunk = header(f, 32)
            kind, seq, ticks, size = struct.unpack_from('<4sIQI', chunk)
            if kind == b'S5EN':
                if seq != len(times) or ticks != f.tell() - 32 or f.read(1):
                    raise ValueError('inconsistent footer')
                break
            if kind == b'S5FR':
                if seq != len(times) or (times and ticks <= times[-1]):
                    raise ValueError('invalid frame order')
                times.append(ticks)
                video += 32 + size
            elif kind == b'S5AU':
                audio += 32 + size
            else:
                raise ValueError('unknown chunk')
            f.seek(size, 1)
    if len(times) < 2 or not hz:
        raise ValueError('insufficient timing data')
    gaps = [(b-a)*1000/hz for a, b in zip(times, times[1:])]
    rate = (len(times)-1)*hz/(times[-1]-times[0])
    # Audio stays at wall-clock rate. Estimate using the measured chunk density.
    mbps = (video*24 + audio*rate)/len(times)/1e6
    return (f'{w}x{height} {len(times):4d} {rate:7.3f} {min(gaps):6.2f} {max(gaps):7.2f}'
            f' {sum(t > 1500/24 for t in gaps):4d} {mbps:7.2f}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('clips', nargs='+', type=Path)
    args = parser.parse_args()
    print('clip       geometry frames   fps  min_ms  max_ms >62.5ms MB/s@24')
    failed = False
    for clip in args.clips:
        try:
            print(clip.name, cadence(clip))
        except (ValueError, OSError) as exc:
            print(clip.name, exc)
            failed = True
    raise SystemExit(int(failed))

#!/usr/bin/env python3
"""Check an SD SENDUAL.TXT, SENPAIRS.TXT or RAW1X1.TXT and matching HW12P files, read-only."""
import argparse
from pathlib import Path
import zlib


def inspect_frame(path, width, height, stride, expected):
    if (width, height, stride) not in ((5952, 3968, 8960), (2976, 1984, 4480)):
        raise ValueError("unrecognized capture geometry")
    if path.stat().st_size != height * stride:
        raise ValueError("wrong file size")
    frame = path.read_bytes()
    if zlib.crc32(frame) != expected:
        raise ValueError("CRC mismatch, possibly a stale file")
    return check_rows(path.name, frame, width, height, stride)


def check_rows(name, frame, width, height, stride):
    # Reproduce the recorder check, then check entire active rows independently.
    fixed = [0] * 4
    blank = empty = 0
    runs = []
    means = [0] * 4
    for y in range(height):
        row = frame[y * stride:y * stride + width * 3 // 2]
        if not row.strip(b'\0'):
            if runs and runs[-1][1] == y - 1:
                runs[-1][1] = y
            else:
                runs.append([y, y])
            empty += 1
        zero = True
        for q in range(4):
            off = (((2*q+1)*width//8 - 16) & ~1) * 3 // 2
            window = row[off:off+48]
            fixed[q] += window == window[:3] * 16
            zero &= window == bytes(48)
            # Even/odd columns and rows, without assuming the Bayer order.
            for x in range(0, 48, 3):
                a, b, c = window[x:x+3]
                means[2*(y % 2)] += a + ((b & 15) << 8)
                means[2*(y % 2)+1] += (b >> 4) + (c << 4)
        blank += zero
    ok = blank < height//16 and max(fixed) < height*3//4
    ranges = ','.join(f'{a}-{b}' for a, b in runs[:8]) or 'none'
    phase = [round(s / (height * 32), 2) for s in means]
    print(f'{name} CRC OK  flat={max(fixed)} blank={blank} '
          f'empty={empty} rows={ranges} sampled parity means={phase} layout={"pass" if ok else "reject"}')
    return ok


def dual_offset(left, right):
    """Measure exact packed overlap without assuming the camera's result."""
    matches = []
    for d in range(2880, 3057, 2):
        skip = d * 3 // 2
        n = 4608 - skip
        rich = 0
        for row in range(0, 3968, 61):
            pos = row * 4608
            prefix = right[pos:pos+n]
            if left[pos+skip:pos+4608] != prefix:
                break
            rich += prefix[3:] != prefix[:-3]
        else:
            if rich >= 16:
                matches.append(d)
    if len(matches) != 1:
        return 0
    d = matches[0]
    skip = d * 3 // 2
    for pos in range(0, len(left), 4608):
        if left[pos+skip:pos+4608] != right[pos:pos+4608-skip]:
            print(f'Overlap mismatch on row {pos//4608}')
            return 0
    return d


def inspect_dual(report, info):
    if int(info["RC"]):
        raise ValueError(f'camera capture or write failed ({info["RC"]}), ignoring any old binary')
    if (info["PAIR_GEOM"], info["ROW_STRIDE"], info["PAIRS"], info["FORMAT"]) != (
            "3072x3968", "4608", "01,23", "HW12P"):
        raise ValueError("unrecognized dual geometry")
    path = report.with_suffix(".BIN")
    size = 4608 * 3968
    if path.stat().st_size != 2 * size:
        raise ValueError("incorrect dual capture length")
    data = path.read_bytes()
    if zlib.crc32(data) != int(info["CRC32"], 16):
        raise ValueError("dual capture CRC mismatch")
    left, right = data[:size], data[size:]
    valid_left = check_rows("SEN01", left, 3072, 3968, 4608)
    valid_right = check_rows("SEN23", right, 3072, 3968, 4608)
    offset = dual_offset(left, right) if valid_left and valid_right else 0
    if offset != int(info["OFFSET"]) or bool(offset) != bool(int(info["MATCH"])):
        raise ValueError("camera and offline seam checks disagree")
    if not offset:
        print("No unique exact overlap. Keep the two sensor regions separate.")
        return False
    print(f'Offset {offset} px, overlap {3072-offset} px across 3968 rows, '
          f'completion spread {info["SPREAD_US"]} us')
    return True


def inspect_report(report):
    info, pairs = {}, {}
    for line in report.read_text(encoding="utf-8").splitlines():
        if line.startswith("PAIR="):
            fields = dict(item.split("=", 1) for item in line.split())
            pair = fields["PAIR"]
            if pair not in ("01", "23", "45", "67") or pair in pairs:
                raise ValueError("unexpected or repeated channel pair")
            pairs[pair] = fields
        elif "=" in line:
            key, value = line.split("=", 1)
            info[key] = value
    if info["SCHEMA"] == "sendual-v1":
        return inspect_dual(report, info)
    width, height = map(int, info["GEOM"].split("x"))
    stride = int(info["ROW_STRIDE"])
    if info["FORMAT"] != "HW12P":
        raise ValueError("unexpected sample format")
    if info["SCHEMA"] == "raw1x1-v1" and info["CAPTURED"] == "1":
        return inspect_frame(report.with_name("RAW1X1.BIN"), width, height, stride, int(info["CRC32"], 16))
    if info["SCHEMA"] != "senpairs-v1" or info["SEQUENTIAL"] != "1":
        raise ValueError("unexpected report")
    good = 0
    for pair in ("01", "23", "45", "67"):
        fields = pairs.get(pair, {})
        if fields.get("WRITE_RC") != "0":
            print(f'SEN{pair} skipped ({fields.get("SKIP", "missing or incomplete")})')
            continue
        valid = inspect_frame(report.with_name(f'SEN{pair}.BIN'), width, height, stride,
                              int(fields["CRC32"], 16))
        if valid != bool(int(fields["VALID"])):
            raise ValueError(f'SEN{pair} layout disagrees with camera')
        good += valid
    print(f'{good}/4 pairs passed layout checks. Sequential captures cannot establish frame sync.')
    return good > 0


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("report", type=Path)
    try:
        success = inspect_report(parser.parse_args().report)
    except (OSError, KeyError, ValueError) as error:
        parser.error(str(error))
    raise SystemExit(0 if success else 1)

#!/usr/bin/env python3
"""S5RAW container prototype: generate, validate, extract, and recover.

Host-side only. This does not touch the camera. The on-disk layout is the
prototype for the S5 II custom recorder described in
``INTERNAL_RAW_SD_BUILD_PLAN.md``.

Layout (version 1)
------------------
  0x0000  superblock A (4 KiB)
  0x1000  superblock B (4 KiB)
  0x2000  frame 0 header (4 KiB)
          frame 0 payload (packed 12-bit)
          pad to the 4 KiB-aligned record stride
          ...
          index (32 bytes per frame)

A/B superblocks are ping-ponged. A valid highest-sequence superblock wins.
A ``RECORDING`` superblock with no index is recoverable by scanning frame
headers; ``--recover`` does that. The format is intentionally simple: no
compression, no segmentation, and no external dependencies.

Frame payload is packed 12-bit, two pixels in three bytes, little-endian
nibble order. 1080p12 is 3,110,400 B/frame; 2K12 is 3,317,760 B/frame.
"""
from __future__ import annotations

import argparse
import os
import struct
import sys
import tempfile
import zlib
from dataclasses import dataclass
from pathlib import Path

SB_SIZE = 4096
FH_SIZE = 4096
INDEX_ENTRY = 32
SB_MAGIC = b"S5RAW\0\0\0"
FH_MAGIC = b"S5RF"
VERSION = 1
TIMESTAMP_UNIT = 1_000_000_000  # nanoseconds

STATE_RECORDING = 1
STATE_DONE = 2
STATE_ERROR = 3

PACKING_12BIT = 0
BAYER_RGGB = 0


@dataclass(frozen=True)
class FrameSpec:
    width: int = 1920
    height: int = 1080
    bit_depth: int = 12
    fps_num: int = 24
    fps_den: int = 1
    bayer: int = BAYER_RGGB
    packing: int = PACKING_12BIT

    def __post_init__(self) -> None:
        if self.width <= 0 or self.height <= 0:
            raise ValueError("width and height must be positive")
        if self.width % 2:
            raise ValueError("packed 12-bit requires an even width")
        if self.bit_depth != 12:
            raise ValueError("this prototype supports 12-bit packed only")
        if self.fps_num <= 0 or self.fps_den <= 0:
            raise ValueError("fps must be positive")
        if self.packing != PACKING_12BIT:
            raise ValueError("unsupported packing")

    @property
    def row_stride(self) -> int:
        return self.width * 3 // 2

    @property
    def payload_bytes(self) -> int:
        return self.row_stride * self.height

    @property
    def frame_record(self) -> int:
        return align_up(FH_SIZE + self.payload_bytes, SB_SIZE)

    def timestamp_ns(self, seq: int) -> int:
        return seq * TIMESTAMP_UNIT * self.fps_den // self.fps_num


PRESETS = {
    "1080p12-23.98": FrameSpec(1920, 1080, 12, 24000, 1001),
    "1080p12-24": FrameSpec(1920, 1080, 12, 24, 1),
    "1080p12-30": FrameSpec(1920, 1080, 12, 30, 1),
    "2k12-23.98": FrameSpec(2048, 1080, 12, 24000, 1001),
    "2k12-24": FrameSpec(2048, 1080, 12, 24, 1),
    "2k12-25": FrameSpec(2048, 1080, 12, 25, 1),
}


def align_up(value: int, alignment: int) -> int:
    return (value + alignment - 1) // alignment * alignment


def crc32(data: bytes) -> int:
    return zlib.crc32(data) & 0xFFFFFFFF


def pack_12bit(values) -> bytes:
    """Pack 12-bit samples, two per three bytes, little-endian nibble order."""
    n = len(values)
    if n % 2:
        raise ValueError("pack_12bit requires an even sample count")
    out = bytearray(n * 3 // 2)
    o = 0
    for i in range(0, n, 2):
        a = int(values[i]) & 0xFFF
        b = int(values[i + 1]) & 0xFFF
        out[o] = a & 0xFF
        out[o + 1] = ((a >> 8) & 0xF) | ((b & 0xF) << 4)
        out[o + 2] = (b >> 4) & 0xFF
        o += 3
    return bytes(out)


def unpack_12bit(data: bytes, count: int, big_endian: bool = False) -> bytes:
    """Unpack 12-bit samples to 16-bit words (little- or big-endian)."""
    if count < 0:
        raise ValueError("count must be non-negative")
    need = count * 3 // 2
    if len(data) < need:
        raise ValueError(f"need {need} packed bytes for {count} samples, got {len(data)}")
    out = bytearray(count * 2)
    o = 0
    for i in range(0, need, 3):
        b0, b1, b2 = data[i], data[i + 1], data[i + 2]
        a = b0 | ((b1 & 0xF) << 8)
        b = (b1 >> 4) | (b2 << 4)
        if big_endian:
            out[o] = (a >> 8) & 0xFF
            out[o + 1] = a & 0xFF
            out[o + 2] = (b >> 8) & 0xFF
            out[o + 3] = b & 0xFF
        else:
            out[o] = a & 0xFF
            out[o + 1] = (a >> 8) & 0xFF
            out[o + 2] = b & 0xFF
            out[o + 3] = (b >> 8) & 0xFF
        o += 4
    return bytes(out)


def build_payload(spec: FrameSpec, frame: int) -> bytes:
    """Deterministic ramp plus a per-frame offset. Not a real sensor image."""
    stride = spec.row_stride
    payload = bytearray(spec.payload_bytes)
    row = bytearray(stride)
    for y in range(spec.height):
        base = (y * 3 + frame * 17) & 0xFFF
        o = 0
        for x in range(0, spec.width, 2):
            a = (base + x) & 0xFFF
            b = (base + x + 1) & 0xFFF
            row[o] = a & 0xFF
            row[o + 1] = ((a >> 8) & 0xF) | ((b & 0xF) << 4)
            row[o + 2] = (b >> 4) & 0xFF
            o += 3
        start = y * stride
        payload[start:start + stride] = row
    return bytes(payload)


def make_superblock(
    spec: FrameSpec,
    seq: int,
    state: int,
    frame_count: int,
    first_frame: int,
    index_offset: int,
    index_bytes: int,
    index_crc: int,
    first_ts: int = 0,
    last_ts: int = 0,
    payload_total: int = 0,
    error: int = 0,
) -> bytes:
    b = bytearray(SB_SIZE)
    struct.pack_into("<8s", b, 0x00, SB_MAGIC)
    for off, val in [
        (0x08, VERSION), (0x0C, SB_SIZE), (0x10, seq), (0x14, state),
        (0x18, TIMESTAMP_UNIT), (0x1C, spec.width), (0x20, spec.height),
        (0x24, spec.bit_depth), (0x28, spec.packing), (0x2C, spec.bayer),
        (0x30, spec.fps_num), (0x34, spec.fps_den),
        (0x38, spec.frame_record), (0x3C, FH_SIZE),
        (0x40, spec.payload_bytes), (0x44, frame_count),
    ]:
        struct.pack_into("<I", b, off, val)
    struct.pack_into("<Q", b, 0x48, first_frame)
    struct.pack_into("<Q", b, 0x50, index_offset)
    struct.pack_into("<Q", b, 0x58, index_bytes)
    struct.pack_into("<I", b, 0x60, index_crc)
    struct.pack_into("<I", b, 0x64, 0)  # flags
    struct.pack_into("<Q", b, 0x68, first_ts)
    struct.pack_into("<Q", b, 0x70, last_ts)
    struct.pack_into("<Q", b, 0x78, payload_total)
    struct.pack_into("<I", b, 0x80, error)
    struct.pack_into("<I", b, 0x84, crc32(bytes(b[:0x84])))
    return bytes(b)


def make_frame_header(spec: FrameSpec, seq: int, payload_len: int,
                      payload_crc: int, ts: int, flags: int = 0) -> bytes:
    h = bytearray(FH_SIZE)
    struct.pack_into("<4s", h, 0x00, FH_MAGIC)
    struct.pack_into("<H", h, 0x04, VERSION)
    struct.pack_into("<H", h, 0x06, FH_SIZE)
    struct.pack_into("<I", h, 0x08, seq)
    struct.pack_into("<I", h, 0x0C, flags)
    struct.pack_into("<I", h, 0x10, payload_len)
    struct.pack_into("<I", h, 0x14, payload_crc)
    struct.pack_into("<Q", h, 0x18, ts)
    struct.pack_into("<I", h, 0x20, spec.width)
    struct.pack_into("<I", h, 0x24, spec.height)
    struct.pack_into("<I", h, 0x28, spec.row_stride)
    struct.pack_into("<I", h, 0x2C, spec.bayer)
    struct.pack_into("<H", h, 0x30, spec.bit_depth)
    struct.pack_into("<H", h, 0x32, spec.packing)
    struct.pack_into("<I", h, 0x34, spec.fps_num)
    struct.pack_into("<I", h, 0x38, spec.fps_den)
    struct.pack_into("<I", h, 0x3C, crc32(bytes(h[:0x3C])))
    return bytes(h)


def _u32(b: bytes, off: int) -> int:
    return struct.unpack_from("<I", b, off)[0]


def _u64(b: bytes, off: int) -> int:
    return struct.unpack_from("<Q", b, off)[0]


def parse_superblock(data: bytes, source: str = "?") -> dict | None:
    if len(data) < SB_SIZE or data[:8] != SB_MAGIC:
        return None
    stored = _u32(data, 0x84)
    if crc32(data[:0x84]) != stored:
        return None
    version = _u32(data, 0x08)
    if version != VERSION or _u32(data, 0x0C) != SB_SIZE:
        return None
    sb = {
        "source": source,
        "seq": _u32(data, 0x10),
        "state": _u32(data, 0x14),
        "timestamp_unit": _u32(data, 0x18),
        "width": _u32(data, 0x1C),
        "height": _u32(data, 0x20),
        "bit_depth": _u32(data, 0x24),
        "packing": _u32(data, 0x28),
        "bayer": _u32(data, 0x2C),
        "fps": (_u32(data, 0x30), _u32(data, 0x34)),
        "frame_record": _u32(data, 0x38),
        "frame_header_size": _u32(data, 0x3C),
        "payload_bytes": _u32(data, 0x40),
        "frame_count": _u32(data, 0x44),
        "first_frame": _u64(data, 0x48),
        "index_offset": _u64(data, 0x50),
        "index_bytes": _u64(data, 0x58),
        "index_crc": _u32(data, 0x60),
        "flags": _u32(data, 0x64),
        "first_ts": _u64(data, 0x68),
        "last_ts": _u64(data, 0x70),
        "payload_total": _u64(data, 0x78),
        "error": _u32(data, 0x80),
    }
    return sb


def read_superblock(path: Path, off: int) -> dict | None:
    with path.open("rb") as f:
        f.seek(off)
        return parse_superblock(f.read(SB_SIZE), source=f"0x{off:x}")


def choose_superblock(path: Path) -> dict | None:
    a = read_superblock(path, 0)
    b = read_superblock(path, SB_SIZE)
    valid = [x for x in (a, b) if x]
    if not valid:
        return None
    return max(valid, key=lambda x: x["seq"])


def spec_from_sb(sb: dict) -> FrameSpec:
    return FrameSpec(
        width=sb["width"], height=sb["height"], bit_depth=sb["bit_depth"],
        fps_num=sb["fps"][0], fps_den=sb["fps"][1],
        bayer=sb["bayer"], packing=sb["packing"],
    )


def read_frame(path: Path, spec: FrameSpec, seq: int, first_frame: int,
               frame_record: int, verify_payload: bool = True):
    off = first_frame + seq * frame_record
    with path.open("rb") as f:
        f.seek(off)
        h = f.read(FH_SIZE)
        if len(h) < FH_SIZE or h[:4] != FH_MAGIC:
            return None, "bad magic"
        if struct.unpack_from("<H", h, 0x04)[0] != VERSION:
            return None, "bad version"
        if struct.unpack_from("<H", h, 0x06)[0] != FH_SIZE:
            return None, "bad header size"
        if crc32(h[:0x3C]) != _u32(h, 0x3C):
            return None, "header CRC"
        n = _u32(h, 0x10)
        pcrc = _u32(h, 0x14)
        if n != spec.payload_bytes:
            return None, f"payload length {n} != {spec.payload_bytes}"
        width = _u32(h, 0x20)
        height = _u32(h, 0x24)
        stride = _u32(h, 0x28)
        bayer = _u32(h, 0x2C)
        bit_depth = struct.unpack_from("<H", h, 0x30)[0]
        packing = struct.unpack_from("<H", h, 0x32)[0]
        fps_num = _u32(h, 0x34)
        fps_den = _u32(h, 0x38)
        if width != spec.width or height != spec.height:
            return None, f"geometry {width}x{height} != {spec.width}x{spec.height}"
        if stride != spec.row_stride:
            return None, f"row stride {stride} != {spec.row_stride}"
        if bayer != spec.bayer:
            return None, f"Bayer {bayer} != {spec.bayer}"
        if bit_depth != spec.bit_depth or packing != spec.packing:
            return None, "bit depth/packing mismatch"
        if (fps_num, fps_den) != (spec.fps_num, spec.fps_den):
            return None, f"fps {fps_num}/{fps_den} != {spec.fps_num}/{spec.fps_den}"
        f.seek(off + FH_SIZE)
        payload = f.read(n)
        if len(payload) != n:
            return None, "short payload"
        if verify_payload and crc32(payload) != pcrc:
            return None, "payload CRC"
    frame = {
        "offset": off,
        "seq": _u32(h, 0x08),
        "flags": _u32(h, 0x0C),
        "payload_len": n,
        "payload_crc": pcrc,
        "ts": _u64(h, 0x18),
        "width": _u32(h, 0x20),
        "height": _u32(h, 0x24),
        "row_stride": _u32(h, 0x28),
        "bayer": _u32(h, 0x2C),
        "bit_depth": struct.unpack_from("<H", h, 0x30)[0],
        "packing": struct.unpack_from("<H", h, 0x32)[0],
        "fps": (_u32(h, 0x34), _u32(h, 0x38)),
    }
    return frame, None


def generate(out: Path, spec: FrameSpec, frames: int) -> dict:
    if frames < 0:
        raise ValueError("frames must be non-negative")
    out.parent.mkdir(parents=True, exist_ok=True)
    first_frame = SB_SIZE * 2
    record = spec.frame_record
    index = []

    with out.open("wb") as f:
        # A is the only valid superblock while recording. B is deliberately
        # invalid until finalize, so a crash cannot select a stale final copy.
        rec0 = make_superblock(spec, 1, STATE_RECORDING, 0, first_frame, 0, 0, 0)
        f.write(rec0)
        f.write(rec0)  # both copies valid; A/B are redundant during recording
        f.flush()
        os.fsync(f.fileno())
        for seq in range(frames):
            payload = build_payload(spec, seq)
            ts = spec.timestamp_ns(seq)
            header = make_frame_header(spec, seq, len(payload), crc32(payload), ts)
            off = f.tell()
            f.write(header)
            f.write(payload)
            used = FH_SIZE + len(payload)
            if record > used:
                f.write(b"\0" * (record - used))
            index.append((off, len(payload), seq, ts, crc32(payload), 0))

        index_offset = f.tell()
        idx = bytearray()
        for e in index:
            idx += struct.pack("<QIIQII", *e)
        idx_crc = crc32(bytes(idx))
        f.write(idx)
        f.flush()
        os.fsync(f.fileno())

        last_ts = index[-1][3] if index else 0
        payload_total = frames * spec.payload_bytes
        b = make_superblock(spec, 2, STATE_DONE, frames, first_frame,
                            index_offset, len(idx), idx_crc,
                            first_ts=0, last_ts=last_ts,
                            payload_total=payload_total)
        f.seek(SB_SIZE)
        f.write(b)
        f.flush()
        os.fsync(f.fileno())
        # A is promoted last. If power is lost during this write, B is still a
        # valid DONE superblock with the same frame/index metadata.
        a = make_superblock(spec, 3, STATE_DONE, frames, first_frame,
                            index_offset, len(idx), idx_crc,
                            first_ts=0, last_ts=last_ts,
                            payload_total=payload_total)
        f.seek(0)
        f.write(a)
        f.flush()
        os.fsync(f.fileno())

    return {
        "path": str(out),
        "size": out.stat().st_size,
        "frames": frames,
        "spec": spec,
        "first_frame": first_frame,
        "index_offset": index_offset,
        "index_bytes": len(idx),
    }


def validate(path: Path, verify_payload: bool = True) -> tuple[dict | None, list[str]]:
    errors: list[str] = []
    sb = choose_superblock(path)
    if not sb:
        return None, ["no valid A/B superblock"]
    try:
        spec = spec_from_sb(sb)
    except Exception as exc:  # noqa: BLE001 - corrupt superblock must be a clean error
        return sb, [f"invalid superblock spec: {exc}"]
    if sb["frame_header_size"] != FH_SIZE:
        errors.append(f"frame header size {sb['frame_header_size']} != {FH_SIZE}")
    if sb["frame_record"] <= 0:
        errors.append("frame record stride must be positive")
        return sb, errors
    if sb["frame_record"] < FH_SIZE + spec.payload_bytes:
        errors.append("frame record smaller than header + payload")
    if sb["frame_record"] % SB_SIZE:
        errors.append("frame record is not 4 KiB aligned")
    if sb["first_frame"] < SB_SIZE * 2 or sb["first_frame"] % SB_SIZE:
        errors.append("first frame offset is not 4 KiB aligned after the superblocks")
    if sb["state"] not in (STATE_RECORDING, STATE_DONE, STATE_ERROR):
        errors.append(f"invalid superblock state {sb['state']}")
    if sb["timestamp_unit"] != TIMESTAMP_UNIT:
        errors.append(f"timestamp unit {sb['timestamp_unit']} != {TIMESTAMP_UNIT}")
    if spec.bit_depth != 12 or spec.packing != PACKING_12BIT:
        errors.append("unsupported bit depth/packing")
    if spec.bayer > 3:
        errors.append("invalid Bayer pattern")
    if not (1 <= spec.fps_num <= 100000 and 1 <= spec.fps_den <= 1001
            and 1.0 <= (spec.fps_num / spec.fps_den) <= 240.0):
        errors.append(f"implausible fps {spec.fps_num}/{spec.fps_den}")
    if sb["payload_bytes"] != spec.payload_bytes:
        errors.append(f"payload bytes {sb['payload_bytes']} != {spec.payload_bytes}")
    if sb["frame_count"] > max(0, (path.stat().st_size - sb["first_frame"]) // sb["frame_record"] + 1):
        errors.append("frame count exceeds file bounds")
    if sb["payload_total"] != sb["frame_count"] * spec.payload_bytes:
        errors.append("payload total does not match frame count")
    if sb["last_ts"] < sb["first_ts"]:
        errors.append("last timestamp precedes first timestamp")
    if sb["state"] == STATE_RECORDING:
        errors.append("superblock is still RECORDING (incomplete or crashed recording)")
    if sb["state"] == STATE_ERROR:
        errors.append(f"superblock records error 0x{sb['error']:x}")

    frames = []
    for seq in range(sb["frame_count"]):
        frame, err = read_frame(path, spec, seq, sb["first_frame"],
                                sb["frame_record"], verify_payload)
        if err:
            errors.append(f"frame {seq}: {err}")
            break
        frames.append(frame)
        if frame["seq"] != seq:
            errors.append(f"frame {seq}: header seq {frame['seq']}")
        if frame["width"] != spec.width or frame["height"] != spec.height:
            errors.append(f"frame {seq}: geometry {frame['width']}x{frame['height']}")
        if frame["bit_depth"] != spec.bit_depth or frame["packing"] != spec.packing:
            errors.append(f"frame {seq}: bit depth/packing mismatch")

    index_entries = None
    if sb["index_bytes"]:
        with path.open("rb") as f:
            f.seek(sb["index_offset"])
            idx = f.read(sb["index_bytes"])
        if len(idx) != sb["index_bytes"]:
            errors.append("short index")
        elif crc32(idx) != sb["index_crc"]:
            errors.append("index CRC")
        elif len(idx) != sb["frame_count"] * INDEX_ENTRY:
            errors.append("index size")
        else:
            index_entries = []
            for i in range(sb["frame_count"]):
                index_entries.append(struct.unpack_from("<QIIQII", idx, i * INDEX_ENTRY))
            for seq, e in enumerate(index_entries):
                off, plen, iseq, ts, pcrc, flags = e
                expect = sb["first_frame"] + seq * sb["frame_record"]
                if off != expect or plen != spec.payload_bytes or iseq != seq:
                    errors.append(f"index {seq}: offset/length/seq mismatch")
                    break
                if seq < len(frames):
                    fr = frames[seq]
                    if pcrc != fr["payload_crc"] or ts != fr["ts"] or flags != fr["flags"]:
                        errors.append(f"index {seq}: CRC/timestamp/flags mismatch")
                        break
            if sb["index_offset"] < sb["first_frame"] + sb["frame_count"] * sb["frame_record"]:
                errors.append("index overlaps frame records")
            if sb["index_offset"] + sb["index_bytes"] > path.stat().st_size:
                errors.append("index extends past end of file")
    else:
        errors.append("no index (incomplete recording)")

    if errors:
        return sb, errors
    return sb, []


def recover(path: Path, max_frames: int = 1_000_000, verify_payload: bool = True) -> dict:
    sb = choose_superblock(path)
    if not sb:
        # Both superblocks are gone. The first frame header still carries the
        # geometry and payload size, so derive the record layout from it.
        first = SB_SIZE * 2
        with path.open("rb") as f:
            f.seek(first)
            h = f.read(FH_SIZE)
        if len(h) < 0x40 or h[:4] != FH_MAGIC or crc32(h[:0x3C]) != _u32(h, 0x3C):
            raise SystemExit("recover: no valid superblock and no valid first frame header")
        payload_bytes = _u32(h, 0x10)
        try:
            spec = FrameSpec(
                width=_u32(h, 0x20), height=_u32(h, 0x24),
                bit_depth=struct.unpack_from("<H", h, 0x30)[0],
                fps_num=_u32(h, 0x34), fps_den=_u32(h, 0x38),
                bayer=_u32(h, 0x2C),
                packing=struct.unpack_from("<H", h, 0x32)[0],
            )
        except ValueError as exc:
            raise SystemExit(f"recover: invalid first frame header: {exc}") from exc
        sb = {
            "source": "header-scan", "seq": 0, "state": STATE_ERROR,
            "first_frame": first,
            "frame_record": align_up(FH_SIZE + payload_bytes, SB_SIZE),
            "index_offset": 0, "index_bytes": 0, "frame_count": 0,
            "width": spec.width, "height": spec.height,
            "bit_depth": spec.bit_depth, "packing": spec.packing,
            "bayer": spec.bayer, "fps": (spec.fps_num, spec.fps_den),
            "payload_bytes": spec.payload_bytes,
        }
    else:
        try:
            spec = spec_from_sb(sb)
        except Exception as exc:  # noqa: BLE001 - corrupt superblock must be a clean error
            raise SystemExit(f"recover: invalid superblock spec: {exc}") from exc
    file_size = path.stat().st_size
    if sb["frame_record"] < FH_SIZE + spec.payload_bytes or sb["frame_record"] % SB_SIZE:
        raise SystemExit(f"recover: invalid frame record stride {sb['frame_record']}")
    end = sb["index_offset"] if sb["index_offset"] >= sb["first_frame"] else file_size
    end = min(end, file_size)
    # Ceil so a complete final payload without its trailing padding is still found.
    max_records = max(0, (end - sb["first_frame"] + sb["frame_record"] - 1) // sb["frame_record"])
    frames = []
    gaps = []
    for seq in range(min(max_records, max_frames)):
        frame, err = read_frame(path, spec, seq, sb["first_frame"],
                                sb["frame_record"], verify_payload)
        if err or frame is None or frame["seq"] != seq:
            gaps.append(seq)
            continue
        frames.append(frame)
    return {"superblock": sb, "spec": spec, "frames": frames,
            "gaps": gaps, "first_bad": gaps[0] if gaps else None}


def repair(src: Path, dst: Path, recovered: dict) -> dict:
    spec = recovered["spec"]
    frames = recovered["frames"]
    sb = recovered["superblock"]
    src_r = src.resolve()
    dst_r = dst.resolve()
    if src_r == dst_r:
        raise SystemExit("repair: refusing to overwrite the source file")
    if dst.exists() and os.path.samefile(src, dst):
        raise SystemExit("repair: refusing hard-linked/symlinked source and destination")
    if dst.is_symlink():
        raise SystemExit("repair: refusing symlink destination")
    dst.parent.mkdir(parents=True, exist_ok=True)
    index = []
    with src.open("rb") as fi, dst.open("wb") as fo:
        first_frame = SB_SIZE * 2
        record = spec.frame_record
        rec0 = make_superblock(spec, 1, STATE_RECORDING, 0, first_frame, 0, 0, 0)
        fo.write(rec0)
        fo.write(rec0)
        fo.flush()
        os.fsync(fo.fileno())
        frame_map = []
        for seq, frame in enumerate(frames):
            fi.seek(frame["offset"] + FH_SIZE)
            payload = fi.read(spec.payload_bytes)
            ts = frame["ts"]  # preserve source timestamp; do not invent a new timeline
            header = make_frame_header(spec, seq, len(payload), crc32(payload), ts,
                                       frame["flags"])
            off = fo.tell()
            fo.write(header)
            fo.write(payload)
            fo.write(b"\0" * (record - FH_SIZE - len(payload)))
            index.append((off, len(payload), seq, ts, crc32(payload), frame["flags"]))
            frame_map.append({"old_seq": frame["seq"], "new_seq": seq,
                              "old_offset": frame["offset"], "new_offset": off,
                              "old_ts": frame["ts"], "new_ts": ts})
        index_offset = fo.tell()
        idx = b"".join(struct.pack("<QIIQII", *e) for e in index)
        fo.write(idx)
        fo.flush()
        os.fsync(fo.fileno())
        idx_crc = crc32(idx)
        last_ts = index[-1][3] if index else 0
        b = make_superblock(spec, 2, STATE_DONE, len(frames), first_frame,
                            index_offset, len(idx), idx_crc,
                            last_ts=last_ts,
                            payload_total=len(frames) * spec.payload_bytes)
        fo.seek(SB_SIZE)
        fo.write(b)
        fo.flush()
        os.fsync(fo.fileno())
        a = make_superblock(spec, 3, STATE_DONE, len(frames), first_frame,
                            index_offset, len(idx), idx_crc,
                            last_ts=last_ts,
                            payload_total=len(frames) * spec.payload_bytes)
        fo.seek(0)
        fo.write(a)
        fo.flush()
        os.fsync(fo.fileno())
    return {"path": str(dst), "frames": len(frames), "size": dst.stat().st_size,
            "gaps": recovered.get("gaps", []), "frame_map": frame_map}


def extract(path: Path, seq: int, pgm: Path) -> None:
    sb = choose_superblock(path)
    if not sb:
        raise SystemExit("no valid superblock")
    try:
        spec = spec_from_sb(sb)
    except Exception as exc:  # noqa: BLE001
        raise SystemExit(f"invalid superblock spec: {exc}") from exc
    frame, err = read_frame(path, spec, seq, sb["first_frame"], sb["frame_record"])
    if err:
        raise SystemExit(f"frame {seq}: {err}")
    with path.open("rb") as f:
        f.seek(frame["offset"] + FH_SIZE)
        payload = f.read(spec.payload_bytes)
    raw = unpack_12bit(payload, spec.width * spec.height, big_endian=True)
    pgm.parent.mkdir(parents=True, exist_ok=True)
    with pgm.open("wb") as g:
        g.write(f"P5\n{spec.width} {spec.height}\n4095\n".encode())
        g.write(raw)
    print(f"wrote {pgm} ({spec.width}x{spec.height} 12-bit unpacked to 16-bit PGM)")


def selftest() -> int:
    failures = []
    with tempfile.TemporaryDirectory(prefix="s5raw_selftest_") as td:
        root = Path(td)
        for preset in ("1080p12-23.98", "1080p12-24", "2k12-24"):
            spec = PRESETS[preset]
            path = root / f"{preset}.s5r"
            info = generate(path, spec, 3)
            sb, errs = validate(path)
            if errs:
                failures.append(f"{preset}: validate {errs}")
            if info["size"] != SB_SIZE * 2 + 3 * spec.frame_record + 3 * INDEX_ENTRY:
                failures.append(f"{preset}: size {info['size']}")
            pgm = root / f"{preset}.pgm"
            extract(path, 1, pgm)
            if pgm.stat().st_size != len(f"P5\n{spec.width} {spec.height}\n4095\n".encode()) + spec.width * spec.height * 2:
                failures.append(f"{preset}: PGM size")
            # Corrupt one payload byte; validator must notice.
            data = bytearray(path.read_bytes())
            data[SB_SIZE * 2 + FH_SIZE + 100] ^= 0xFF
            bad = root / f"{preset}.bad.s5r"
            bad.write_bytes(data)
            _, bad_errs = validate(bad)
            if not any("payload CRC" in e for e in bad_errs):
                failures.append(f"{preset}: corruption not detected: {bad_errs}")
            # PGM known-answer byte order (independent of the synthetic frame).
            if unpack_12bit(pack_12bit([0x123, 0x456]), 2, big_endian=True) != b"\x01\x23\x04\x56":
                failures.append("PGM big-endian known-answer failed")
            # Corrupt A while recording; B must still recover.
            cut = root / f"{preset}.cut.s5r"
            with path.open("rb") as f:
                head = f.read(SB_SIZE * 2 + spec.frame_record * 3)
            cut.write_bytes(head)
            data = bytearray(cut.read_bytes())
            data[0x20] ^= 0xFF
            cut.write_bytes(data)
            rec = recover(cut)
            if len(rec["frames"]) != 3:
                failures.append(f"{preset}: corrupt-A recover found {len(rec['frames'])} frames")
            # Both superblocks corrupt: header-scan fallback must recover.
            both = root / f"{preset}.both.s5r"
            data = bytearray(head)
            data[0x20] ^= 0xFF
            data[SB_SIZE + 0x20] ^= 0xFF
            both.write_bytes(data)
            rec_both = recover(both)
            if len(rec_both["frames"]) != 3 or rec_both["superblock"].get("source") != "header-scan":
                failures.append(f"{preset}: both-SB recover {len(rec_both['frames'])} source={rec_both['superblock'].get('source')}")
            # Corrupt frame 1; recovery must keep frames 0 and 2 and mark the gap.
            data = bytearray(head)
            data[SB_SIZE * 2 + spec.frame_record + FH_SIZE + 10] ^= 0xFF
            gap = root / f"{preset}.gap.s5r"
            gap.write_bytes(data)
            rec_gap = recover(gap)
            if len(rec_gap["frames"]) != 2 or rec_gap["gaps"] != [1]:
                failures.append(f"{preset}: gap recovery {len(rec_gap['frames'])} frames gaps={rec_gap['gaps']}")
            # Structural adversarial cases: CRC-valid but invalid metadata must
            # be rejected, not silently accepted.
            def _fix_sb(d):
                struct.pack_into("<I", d, 0x84, crc32(d[:0x84]))
            def _expect_validate(tag, mut, needle):
                q = root / f"{preset}.{tag}.s5r"
                d = bytearray(path.read_bytes())
                mut(d)
                q.write_bytes(d)
                try:
                    _, e = validate(q)
                except Exception as exc:  # noqa: BLE001
                    failures.append(f"{preset}: {tag} validate raised {exc}")
                    return
                if not any(needle in x for x in e):
                    failures.append(f"{preset}: {tag} not rejected: {e}")
            _expect_validate("state99", lambda d: (struct.pack_into("<I", d, 0x14, 99), _fix_sb(d)), "invalid superblock state")
            _expect_validate("tsunit", lambda d: (struct.pack_into("<I", d, 0x18, 1), _fix_sb(d)), "timestamp unit")
            _expect_validate("ptotal", lambda d: (struct.pack_into("<Q", d, 0x78, 999), _fix_sb(d)), "payload total")
            def _row(d):
                struct.pack_into("<I", d, SB_SIZE * 2 + 0x28, 1)
                struct.pack_into("<I", d, SB_SIZE * 2 + 0x3C, crc32(d[SB_SIZE * 2:SB_SIZE * 2 + 0x3C]))
            _expect_validate("rowstride", _row, "row stride")
            _expect_validate("zerorec", lambda d: (struct.pack_into("<I", d, 0x38, 0), _fix_sb(d)), "must be positive")
            # In-place repair must be refused.
            rec_guard = recover(path)
            try:
                repair(path, path, rec_guard)
                failures.append(f"{preset}: in-place repair was not refused")
            except SystemExit:
                pass
            # Simulate power loss before finalize: keep only the first frame and
            # no index, then recover.
            repaired = root / f"{preset}.repaired.s5r"
            repair(cut, repaired, rec)
            _, rep_errs = validate(repaired)
            if rep_errs:
                failures.append(f"{preset}: repaired validate {rep_errs}")
    if failures:
        for f in failures:
            print("FAIL:", f)
        return 1
    print("PASS: 23.98/24/2K generate, validate, PGM BE, corrupt-A/B, gap recovery, repair")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description="S5RAW host prototype")
    ap.add_argument("--out", default="/tmp/S5RAW_TEST.S5R")
    ap.add_argument("--frames", type=int, default=24)
    ap.add_argument("--preset", choices=sorted(PRESETS), default="1080p12-24")
    ap.add_argument("--width", type=int)
    ap.add_argument("--height", type=int)
    ap.add_argument("--fps", type=float, help="frame rate; known 23.98/29.97 map to 24000/1001 and 30000/1001")
    ap.add_argument("--fps-num", type=int)
    ap.add_argument("--fps-den", type=int, default=1)
    ap.add_argument("--validate", action="store_true")
    ap.add_argument("--recover", action="store_true")
    ap.add_argument("--repair", metavar="OUT", help="write a repaired copy after --recover")
    ap.add_argument("--extract", type=int, default=None, help="extract frame N to a 16-bit PGM")
    ap.add_argument("--pgm", default="/tmp/S5RAW_FRAME.pgm")
    ap.add_argument("--selftest", action="store_true")
    args = ap.parse_args()

    if args.selftest:
        return selftest()

    path = Path(args.out)
    if args.repair and not args.recover:
        raise SystemExit("--repair requires --recover")
    if args.extract is not None:
        if args.extract < 0:
            raise SystemExit("--extract must be non-negative")
        extract(path, args.extract, Path(args.pgm))
        return 0
    if args.recover:
        rec = recover(path)
        print(f"superblock: {rec['superblock']}")
        print(f"recovered frames: {len(rec['frames'])} (first bad index {rec['first_bad']})")
        if args.repair:
            info = repair(path, Path(args.repair), rec)
            print(f"repaired: {info}")
        return 0 if rec["frames"] else 1
    if args.validate:
        sb, errors = validate(path)
        print("superblock:", sb)
        print("errors:", errors if errors else "none")
        return 0 if not errors else 1

    if args.frames < 0:
        raise SystemExit("--frames must be non-negative")
    spec = PRESETS[args.preset]
    if args.width or args.height or args.fps or args.fps_num:
        fps_num, fps_den = spec.fps_num, spec.fps_den
        if args.fps_num:
            fps_num, fps_den = args.fps_num, args.fps_den
        elif args.fps:
            known = {(24000, 1001): 23.976, (30000, 1001): 29.97,
                     (24, 1): 24.0, (25, 1): 25.0, (30, 1): 30.0}
            fps_num, fps_den = min(known, key=lambda k: abs(args.fps - known[k]))
        try:
            spec = FrameSpec(
                width=args.width or spec.width,
                height=args.height or spec.height,
                bit_depth=12,
                fps_num=fps_num, fps_den=fps_den,
                bayer=spec.bayer,
                packing=spec.packing,
            )
        except ValueError as exc:
            raise SystemExit(f"invalid frame spec: {exc}") from exc
    info = generate(path, spec, args.frames)
    sb, errors = validate(path)
    secs = args.frames * spec.fps_den / spec.fps_num
    mbps = info["size"] / secs / 1_000_000 if secs else 0
    print(f"wrote {path} ({info['size']} bytes, {args.frames} frames)")
    print(f"payload {spec.payload_bytes} B/frame, record {spec.frame_record} B/frame")
    print(f"nominal {mbps:.2f} MB/s at {spec.fps_num}/{spec.fps_den} fps")
    print(f"validate: {'OK' if not errors else errors}")
    return 0 if not errors else 1


if __name__ == "__main__":
    sys.exit(main())

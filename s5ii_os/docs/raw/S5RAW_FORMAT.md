# S5RAW v1 — container and writer contract

**Status:** host-validated prototype; camera writer not yet run. This is a host prototype, not a production recording format; camera-side crash consistency is unproven.
**Tool:** [`tools/s5raw_container.py`](../../tools/s5raw_container.py)  
**Scope:** uncompressed 12-bit packed Bayer, one file, no segmentation. This is
the first custom-recorder format, not a CinemaDNG replacement.

---

## 1. Why this format

- One contiguous record per frame, 4 KiB aligned, so a writer can append a
  record with a deterministic sequence of 64 KiB `DFS_Write` calls.
- Header and payload CRCs make a bad frame detectable without parsing the
  whole file.
- A/B superblocks allow a valid final header even if the last update is lost.
- The frame index is a separate contiguous object, so recovery can rebuild it
  by scanning frame headers.
- No compression in v1. It proves the tap → queue → packer → DFS chain before a
  lossless codec is added.

## 2. Layout

```text
0x0000  superblock A (4096 B)
0x1000  superblock B (4096 B)
0x2000  frame 0 header (4096 B)
        frame 0 payload (packed 12-bit)
        zero pad to record stride
        ...
        frame N-1
        index (32 B per frame)
```

`record_stride = align_up(4096 + width*height*12/8, 4096)`.

| Raster | Payload/frame | Record stride | 24-frame file |
|---|---:|---:|---:|
| 1920×1080 12-bit | 3,110,400 B | 3,117,056 B (`0x2F9000`, 761×4 KiB) | 74,818,304 B (71.35 MiB) |
| 2048×1080 12-bit | 3,317,760 B | 3,321,856 B (`0x32B000`, 811×4 KiB) | 79,733,504 B |

Presets cover exact 24p and **23.98p (`24000/1001`)**; the file size is the same for both, only the timestamps differ.

## 3. Superblock (4096 B, little-endian)

| Offset | Type | Field |
|---:|---|---|
| `0x00` | 8 B | magic `S5RAW\0\0\0` |
| `0x08` | u32 | version = 1 |
| `0x0C` | u32 | superblock size = 4096 |
| `0x10` | u32 | sequence (higher wins) |
| `0x14` | u32 | state: 1 recording, 2 done, 3 error |
| `0x18` | u32 | timestamp unit = 1,000,000,000 (ns) |
| `0x1C` | u32 | width |
| `0x20` | u32 | height |
| `0x24` | u32 | bit depth (12) |
| `0x28` | u32 | packing (0 = 12-bit packed) |
| `0x2C` | u32 | Bayer pattern (0 = RGGB) |
| `0x30` | u32 | fps numerator |
| `0x34` | u32 | fps denominator |
| `0x38` | u32 | frame record stride |
| `0x3C` | u32 | frame header size = 4096 |
| `0x40` | u32 | payload bytes/frame |
| `0x44` | u32 | frame count |
| `0x48` | u64 | first frame offset |
| `0x50` | u64 | index offset |
| `0x58` | u64 | index bytes |
| `0x60` | u32 | index CRC32 |
| `0x64` | u32 | flags |
| `0x68` | u64 | first timestamp (ns) |
| `0x70` | u64 | last timestamp (ns) |
| `0x78` | u64 | total payload bytes |
| `0x80` | u32 | error code |
| `0x84` | u32 | superblock CRC32 over `0x00..0x83` |

`0x88..0xFFF` are zero. Both A and B are 4096 B; at start both are written as
`RECORDING` with seq 1, so a single corrupted copy does not lose the recording.
The parser picks the valid superblock with the highest sequence. A `RECORDING`
superblock with no index is recoverable by scanning frames.

## 4. Frame header (4096 B)

| Offset | Type | Field |
|---:|---|---|
| `0x00` | 4 B | magic `S5RF` |
| `0x04` | u16 | version = 1 |
| `0x06` | u16 | header size = 4096 |
| `0x08` | u32 | frame sequence |
| `0x0C` | u32 | flags |
| `0x10` | u32 | payload bytes |
| `0x14` | u32 | payload CRC32 |
| `0x18` | u64 | timestamp (ns) |
| `0x20` | u32 | width |
| `0x24` | u32 | height |
| `0x28` | u32 | row stride |
| `0x2C` | u32 | Bayer pattern |
| `0x30` | u16 | bit depth |
| `0x32` | u16 | packing |
| `0x34` | u32 | fps numerator |
| `0x38` | u32 | fps denominator |
| `0x3C` | u32 | header CRC32 over `0x00..0x3B` |

`0x40..0xFFF` are zero. Payload starts at `frame_offset + 4096`.

## 5. Index entry (32 B)

```text
u64 offset
u32 payload_bytes
u32 frame_seq
u64 timestamp_ns
u32 payload_crc
u32 flags
```

The index is written after the last frame. Its CRC and location are in the
final superblock. A crash before finalize leaves no index; `--recover` scans
all record boundaries, keeps valid frames, and reports gaps. It can write a
repaired copy; the repaired copy preserves source timestamps and emits an
`old_seq`/`new_seq` frame map, but it still compacts missing frames, so it is a
recovery artifact, not a frame-exact restore. CRC is **CRC-32/ISO-HDLC** (the zlib polynomial), not a custom
CRC.

## 6. Packing

Packed 12-bit, two pixels in three bytes, little-endian nibble order:

```text
byte0 = a[7:0]
byte1 = a[11:8] | (b[3:0] << 4)
byte2 = b[11:4]
```

Rows are packed independently; `row_stride = width * 3 / 2`. For 1920 width the
stride is 2,880 B; for 2048 width it is 3,072 B.

Known-answer vector: samples `0x123, 0x456` pack to `23 61 45`. Unpacked to a
big-endian 16-bit PGM they are `01 23 04 56`. PGM extraction is **big-endian**;
the internal container is little-endian.

## 7. Writer contract (camera)

1. Open a fresh `.BIN` name; `.S5R` extension visibility is unproven.
2. Write both A and B as `RECORDING` seq 1 (redundant; one corrupt copy must not lose the recording).
3. For each frame: write 4 KiB header + payload + zero pad in 64 KiB chunks.
4. Track bytes actually written; loop on short writes; never assume a single
   call consumed `w2`.
5. On clean stop: write index, then final B (seq 2), then final A (seq 3).
6. `DFS_Close` is the commit point. Check every status; a non-zero close is a
   failed file.
7. Use the same cached/uncached alias consistently. Fill cached → `dc cvac` →
   pass cached; or fill uncached → pass uncached. Never mix.
8. There is no fsync in the DFS ABI; on the host generator, `flush`/`os.fsync`
   is used at the A/B and finalize boundaries.

## 8. Validation and recovery

```bash
python3 tools/s5raw_container.py --frames 24 --out /tmp/test.s5r
python3 tools/s5raw_container.py --validate --out /tmp/test.s5r
python3 tools/s5raw_container.py --preset 2k12-24 --frames 24 --out /tmp/2k.s5r
python3 tools/s5raw_container.py --extract 0 --pgm /tmp/frame.pgm --out /tmp/test.s5r
python3 tools/s5raw_container.py --recover --out /tmp/cut.s5r
python3 tools/s5raw_container.py --selftest
```

`--selftest` checks 23.98p/24p/2K generation, CRC validation, PGM byte order,
corruption detection, corrupt-A recovery from B, both-superblock header-scan
recovery, mid-file gap recovery, structural-invariant rejection, and repair.

## 9. Deliberate limits

- **No compression.** 1080p12-24 is 74.65 MB/s payload; 2K12-24 is 79.63 MB/s.
- **Host payload is synthetic.** The generator writes a deterministic ramp; it does not model noisy Bayer or a real sensor frame.
- **No 14-bit or packed-10-bit.** FrameSpec supports 12-bit packed only.
- **No segmentation.** A 2 GiB rollover is design-only; v1 files are single.
- **No audio, metadata, or preview.**
- **No session UUID.** A stale B from a previous file could win after truncation/reuse; v1 assumes a fresh file name per recording.
- **No guarantee of 4 MiB `DFS_Write`.** 64 KiB is proven; larger calls are a
  measurement gate, not a v1 assumption.
- **Recovery assumes the frame headers survive.** A card/filesystem failure that
  loses the record boundaries is out of scope.
- **Host-only crash consistency.** A/B superblocks and `os.fsync` are host
  approximations; the camera DFS has no fsync and its power-loss ordering is
  unproven.

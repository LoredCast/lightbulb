# NRF2 (Neon RAW research format), version 2

Distinct from S5RAW v1. Extension `.nr2`. All multibyte values little-endian. Every record has a self-contained fixed 96-byte header followed by exactly `payload_length` bytes (no padding). CRC-32/ISO-HDLC as in zlib. Not an authenticated format. Never interpret a CRC as proof of hardware provenance. Header repeated for every record; recovery validates candidate magic, header CRC, bounds, payload CRC, codec and identity. Header CRC covers bytes 0–91. Payload CRC is 0 for zero-length control records.

| Offset | Field | Type |
|---:|---|---|
| 0 | `NRF2` | 4 bytes |
| 4 | version=2 | u16 |
| 6 | type 1 begin, 2 frame, 3 end | u16 |
| 8 | header size=96 | u32 |
| 12 | session ID (nonzero) | u64 |
| 20 | segment index | u32 |
| 24 | width | u32 |
| 28 | height | u32 |
| 32 | significant bits (8–16) | u32 |
| 36 | CFA: RGGB=0, GRBG=1, BGGR=2, GBRG=3 | u32 |
| 40 | FPS numerator | u32 |
| 44 | FPS denominator | u32 |
| 48 | codec ID | u32 |
| 52 | codec parameter | u32 |
| 56 | original frame sequence | u64 |
| 64 | original timestamp in nanoseconds | u64 |
| 72 | payload length | u32 |
| 76 | payload CRC | u32 |
| 80 | flags (zero in current format) | u32 |
| 84 | count | u32 |
| 88 | reserved (zero) | u32 |
| 92 | header CRC | u32 |

Begin contains first frame sequence/time and count=0; frame count is zero-based in the segment; end repeats last sequence/time and count=number of frames. A committed segment has exactly one begin, contiguous increasing frame sequence, increasing timestamps, exactly one end, no trailing bytes. Segment rollover is independent; session/mode same and segment index increments. Empty recording creates no segment. Full mode is repeated and immutable within segment. Segment limit applies to actual bytes including begin/end. Repair produces new segments of contiguous surviving frames, retaining original sequence/time and writing a recovery manifest. Original segment number in a repaired file is remapped; original source hash and gaps are recorded. Recovery does not infer unavailable edge frames.

## Codec registry

ID 1: bitpacked raw, LSB-first little-endian sample stream; exactly ceil(width × height × bits / 8) bytes. End padding bits zero. Width even, no original row padding stored. 12-bit compatible sample order with legacy S5RAW.

ID 2: lossless same-color DPCM, max-width bitpack. First byte 0 = full codec-1 fallback, 1 = block stream. Row-local blocks up to 32 even samples. One-byte tag 255 = packed raw block, 0..(bits+1) = residual width. Two literal samples (bits each) then zigzag-coded residual versus sample x−2 (k bits each). LSB-first; each block zero-padded to whole byte. Total output at most raw bytes + 1. No guaranteed compression.

ID 3: lossy scalar truncation. Parameter shift s (1 ≤ s < bits); write each sample >> s in bits−s bits. Reconstruction left shifts s; max absolute error 2^s−1. No entropy coding or dithering. Explicit opt-in.

ID 4: lossy fixed-rate adaptive block. Parameter k (2–8, < bits). Row-local blocks up to 64 even samples. Eight-byte header: u16 min0, step0, min1, step1 (even and odd positions). `L=2^k−1`; step=ceil((max−min)/L) for each parity. `q=round((sample−min)/step)`, clamp to 0..L; constant blocks use step=0 and q=0. Pack q LSB-first with zero pad. Decode clamp(min+q×step, sample_max). Max possible absolute error floor(ceil((2^bits−1)/L)/2); 12-bit k=4 gives max 136 DN, measured local errors generally smaller on synthetic structured data. Full block uses 8+8k bytes; 2K width divisible by 64 gives 5 bits/sample at k=4, exactly 2.4:1 relative to 12-bit. No claim of visually lossless or gradeability. Explicit opt-in.

## Extending

`portable/neon.h` ABI version 2. Codec operations: ID, flags (lossless bit), size bound, encode, decode. Future codecs must define a canonical byte stream, parameter validation and output bounds; provide independent decoder, randomized malformed input tests, reference vectors, real-scene ratios and target timing. Register codec ID in the host reader/exporter too; unknown formats fail closed. Current prefix plugin supports append-only formats; formats requiring seeks, multiple streams, timecode, audio or directory-per-frame semantics need an additional container/sink adapter and separate durability tests. Do not pretend changing an enum implements ProRes RAW, BRAW, CinemaDNG or MOV.

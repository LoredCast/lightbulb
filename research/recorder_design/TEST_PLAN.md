# TEST_PLAN — host and camera gates

**Rule:** a gate is not passed by a plausible explanation. It passes by a recorded command,
output, hash, or file.

---

## 1. Host tests (no camera)

### H0 — Container baseline

```bash
cd src/s5ii_lantern
python3 tools/s5raw_container.py --frames 24 --preset 1080p12-23.98 --out /tmp/h0.s5r
python3 tools/s5raw_container.py --validate --out /tmp/h0.s5r
```

Pass: 74,818,304 B, `errors: none`.

### H1 — 2K variant

```bash
python3 tools/s5raw_container.py --frames 24 --preset 2k12-23.98 --out /tmp/h1.s5r
python3 tools/s5raw_container.py --validate --out /tmp/h1.s5r
```

Pass: 79,733,504 B, `errors: none`.

### H2 — Self-test

```bash
python3 tools/s5raw_container.py --selftest
```

Pass: `PASS: 23.98/24/2K generate, validate, PGM BE, corrupt-A/B, gap recovery, repair`.

### H3 — Short-write / slow-sink / power pull

The mock sink must inject:

- 1-byte, 4 KiB, 64 KiB short writes;
- 10/100/300 ms stalls;
- card-full;
- card removal;
- truncation at 1 s / 5 s / finalize.

Pass: resolved short writes produce identical bytes; 300 ms stalls recover; truncated files
recover all complete frames; no out-of-bounds writes.

### H4 — Codec

- Uncompressed: byte-exact round-trip.
- DPCM+Rice: byte-exact on 100 synthetic and noisy frames; max frame time < period.
- Fixed-rate block: documented near-lossless ratio/PSNR; not called lossless.
- Fuzz/truncation: decoder returns an error, not a crash.

### H5 — CinemaDNG export

- Convert 24 S5RAW frames to DNG sequence.
- Validate with `dcraw`/`rawpy`/Resolve.
- Check CFA pattern, black/white levels, bit depth, timestamps.

---

## 2. Camera tests (Service Mode, T1)

### C0 — 64 KiB DFS

- op-0x66 `TSK1155`, 64 KiB write to `\S5GATE.BIN`, read back.
- Pass: status 0, exact 64 KiB, file visible, no hang.

### C1 — Passively read one frame

- No register writes.
- Read `PWSAA[0]`, invalidate D-cache, copy, verify geometry.
- Pass: expected `PRHSIZE/PRVSIZE/PWLSIZE`, no ISP error, stock preview alive.

### C2 — One frame through the writer

- Tap one frame → S5RAW writer → SD.
- Pass: file validates, frame geometry/Bayer/bit alignment correct.

### C3 — 24 frames

- Pass: no gaps, 24 valid frames, stock preview alive.

### C4 — 10 s at 1080p/2K

- V90 card, measured ≥90 MB/s, no drops, thermal log.
- Pass: file validates, rate margin documented.

### C5 — 60 s

- Pass: thermal stable, no drops, clean stop, recovery after power pull.

### C6 — Mode matrix

Run each mode through `MODE_MATRIX.md` promotion:

- 1080p 23.98/24/25/29.97/30;
- 2K 23.98/24/25;
- only then 1440p/3K with compression.

### C7 — Fault recovery

- Power pull at 1 s / 5 s / finalize.
- Card removal.
- Slow card.
- Pass: complete frames recover or a clean error is reported; no hang.

---

## 3. Stop conditions

Stop immediately on:

- `PWEF`/`PWXF` or no PWF within timeout;
- stock preview/recorder failure;
- buffer-full;
- write latency >100 ms repeatedly;
- card removal;
- thermal warning;
- unexpected reset;
- any register value outside the snapshot.

Recovery: restore registers; battery pull for a volatile hang.

---

## 4. Evidence to record

For every camera run:

- model/FW, mode, tap geometry, codec, card, temperature;
- register snapshot before/after;
- statuses, bytes written, max latency, dropped frames;
- file SHA-256 and validator output;
- photos/screenshots if relevant;
- pass/fail and next action.

Do not record “PASS” without the file hash and validator output.

# MODE_MATRIX — candidate modes and promotion rules

All rates are payload-only unless stated. Add 1–3% for container/filesystem overhead.
The **tap raster** must be measured; a downstream SRO downscale does not reduce the PWCH rate.

---

## 1. Candidate modes

| Mode | Raw 12-bit MB/s | Uncompressed SD? | Compression needed | Tap requirement | Status |
|---|---:|---|---|---|---|
| 1080p 23.98/24 | 74.6 | **yes** | none | 1920×1080 tap, ≥90 MB/s | **first target** |
| 1080p 25 | 77.8 | yes, marginal | none | 1920×1080 tap | probe |
| 1080p 29.97/30 | 93.3 | no | ~1.1:1 | 1920×1080 tap | probe |
| 2K 23.98/24 | 79.6 | **yes** | none | 2048×1080 P2M crop | **second target** |
| 2K 25 | 82.9 | marginal | none/~1.1 | 2048×1080 | probe |
| 1440p 24 | 132.7 | no | ~2:1 | 2560×1440 crop | codec gate |
| 1440p 25 | 138.2 | no | ~2:1 | 2560×1440 crop | codec gate |
| 3K 3:2 24p | 212.7 | no | ~3:1 | 2976×1984 downsample | codec + sensor |
| 3K 65:24 24p | 117.7 | no | ~2:1 | 2976×1098 crop | codec + sensor |
| 4K 10-bit 24p | 265.4 | no | ~3:1 | 3840×2160 | only 110 MB/s path |
| 4K 12-bit 24p | 318.5 | no | ~4:1+ | 4K | SSD/HDMI |
| 5.7K 12-bit 24p | ~624 | no | ~7:1+ | 6K | SSD/HDMI |
| 1080p 50/60 | 149–186 | no | ~2:1 | 1080p high-fps mode | separate sensor gate |

`0x3E5` 1989 Mbps is **not** a mode target; its raster is unresolved and its rate is 248.6 MB/s.

---

## 2. How a mode is promoted

1. **Read-only probe**
   - read `PRHSIZE/PRVSIZE/PRLSIZE` and `PWLSIZE`;
   - confirm the stream is active and the geometry is stable.
2. **One passive frame**
   - no register writes;
   - validate geometry, stride, Bayer, bit alignment, no tearing.
3. **24 passive frames**
   - no gaps, no stock preview/recorder failure.
4. **10 s**
   - measured ≥90 MB/s (or ≥1.2× target), no drops, thermal log.
5. **60 s**
   - thermal/rate stability, recovery.
6. **Codec gate** if compressed:
   - encode/decode round-trip; ratio on noisy frames; max frame time.
7. **Promote**
   - set status `PASS` only if all gates pass;
   - `DEGRADED` if it works but misses margin/thermal;
   - `FAIL` if it cannot be made safe;
   - `UNTESTED` otherwise.

---

## 3. Registry schema

```json
{
  "mode_id": "1080p12-2398",
  "tap": {"width": 1920, "height": 1080, "stride": 2880, "bits": 12, "bayer": "RGGB"},
  "fps": {"num": 24000, "den": 1001},
  "codec": "s5raw_raw12",
  "compression": "none",
  "payload_mbps": 74.65,
  "measured_mbps": null,
  "status": "UNTESTED",
  "notes": "",
  "evidence": []
}
```

The registry is data; adding a mode should not require a rebuild.

---

## 4. How modes are judged

- A similar name in the encoder menu is not proof of a mode.
- A synthetic source alone is not proof.
- A 2008×1376 tap is not 1080p.
- 4K/5.7K RAW to SD is not proven.
- A mode that requires sensor-register changes is a separate, higher-risk track.

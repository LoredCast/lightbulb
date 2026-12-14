# Direct RAW cadence on the S5 II

## Camera recordings from 2026-12-13

These measurements predate the new encoder, queue scheduling and AUTO changes. They describe the recorded scenes. A short clip can draw on the RAM buffer and cannot establish sustained speed for long takes.

| Clip | Storage and tap | Raster | Frames | Measured fps | Longest interval (ms) | Mean encode (ms) | Estimated MB/s at 24p |
| --- | --- | --- | ---: | ---: | ---: | ---: | ---: |
| 186 | SD binned V30 | 2984×1248 | 116 | 23.983 | 43.02 | 20.6 | 27.0 |
| 187 | SD binned LL12 AUTO, all lossless | 2984×1248 | 183 | 23.973 | 43.01 | 20.7 | 31.1 |
| 185 | USB HS binned V30 | 2984×1248 | 150 | 18.320 | 168.00 | 23.6 | 27.9 |
| 188 | SD binned LL12 AUTO, 28 lossless | 2984×1992 | 125 | 18.241 | 85.03 | 33.5 | 47.0 |
| 189 | SD binned V30 | 2984×1992 | 118 | 19.481 | 85.00 | 33.4 | 43.2 |
| 191 | SD oversampled V30 | 2976×1248 | 75 | 18.248 | 73.81 | 50.2 | 30.0 |
| 182 | USB HS direct LL12 AUTO, all lossless | 5952×2496 | 21 | 2.485 | 459.00 | 136.1 | 155.9 |
| 183 | USB HS direct V30 | 5952×2496 | 25 | 2.524 | 458.00 | 135.1 | 146.8 |

A 24p frame has 41.67 ms available. The card's earlier 64 MiB in-camera benchmark gave 33.4 MB/s overall and 35.0 MB/s in the tail. The SSD mounted at USB High Speed. Its binned clip averaged 21 MB/s including capture and final drain. This measures the recording path, not the standalone drive. RAW178 and RAW184 ended with stop code 4. The saved SSD status identified an overlap check failure. A failed pipelined capture now gets one fresh acquisition and verification before termination.

On the first frame of RAW188, replaying the ISO 640 encoder at 24p including stereo audio required about 51.0 MB/s lossless, 62.0 MB/s at 1.00σ, 45.4 MB/s at 2.00σ and 35.6 MB/s at 3.60σ. The selector chose 3.60σ under a simulated 35 MB/s budget. Even this may drop frames on that card.

## Check another take

Run `python3 tools/raw_cadence.py path/to/RAWnnn.BIN` from s5ii_os. Multiple clips are accepted. It verifies header CRCs, order, counts and footer size, then uses the time between first and last captured frames. The 62.5 ms gap threshold is 1.5 periods at 24p. Payloads are skipped. Decode in Studio to check the image data.

Compare with the matching TXT on the card. The one-decimal HUD rounds measured fps. A reading of 24.0 can include 23.976. The nominal file rate comes from a short sensor timing sample and can differ from sustained cadence.

- `AVG_ENCODE_US` includes sensor unpacking or downsampling. `ENCODE_OVER_BUDGET` counts frames where encoding alone consumed the measured sensor period.
- `STREAM_WAIT_MS` counts blocking writer waits during successful stream frames. The existing SD or SSD wait total includes final drain.
- `AVG_APPEND_US` includes ring copies, audio, blocking waits and, for wide frames, interleaved I/O and header finalization.
- `WAIT_OVER_BUDGET` counts frames that would have fitted the period through append after subtracting blocking waits. Other delays such as redraw and capture retries can also cause drops.
- `AVG_FULL_SLOT_US` measures submission to retirement of full slots, including scheduling delays. Typical slots are 4 MiB for binned clips and 1 MiB for wide clips. `FULL_SLOT_COUNT` excludes partial flushes.
- `SEN_RETRIES` counts discarded pipelined captures retried after sync or overlap failure.

For a sustained check, record the same scene for at least 60 seconds with audio on. Start with 3K Binned, 2.39:1 and fixed lossless on SD, repeat on SSD, then compare full-height 3K Binned in 12-bit AUTO. Check cadence, dropped frames, audio overflow, lossless frame count and stopping reason together.

## Second camera run on build cf816d92

Rates below use capture timestamps from the BIN files. The drop counts and timing counters come from the matching TXT files. A frame at 24000/1001 fps has 41.71 ms. Each clip stopped cleanly. The SSD mounted at USB High Speed with a clean exFAT check.

| Clip | Storage and raster | fps | Dropped | Mean encode, ms | Encode over budget | Wait over budget |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| 192–194 | USB oversampled 2976×1248 | 11.01–11.73 | 54–78 | 53.7–55.8 | All | 0 |
| 195–197 | USB binned 2984×1248 | 18.91–21.86 | 21–31 | 20.2–24.1 | 0 | 18–20 |
| 198 | USB direct 5952×2496 | 2.25 | 106 | 132.8 | 12 / 12 | 0 |
| 199 | USB direct 5952×3968 | 1.51 | 143 | 213.3 | 10 / 10 | 0 |
| 200 | USB binned 2984×1992 | 10.74 | 74 | 38.0 | 23 | 11 |
| 201 | SD binned 2984×1992 | 23.25 | 13 | 30.2 | 3 | 5 |
| 202 | SD oversampled 2976×1248 | 18.69 | 17 | 48.9 | 113 / 113 | 0 |
| 203 | SD oversampled 2976×1248 | 17.70 | 23 | 51.6 | 90 / 90 | 0 |

Zero wait misses can coexist with long writes if encoding already used the whole frame period. RAW202 and RAW203 had zero actual blocking time. RAW199 spent 3.8 seconds blocked on writes as well as exceeding the CPU budget on every frame. RAW195–197 took 193–219 ms to retire a 4 MiB slot. This includes scheduling and USB transfer time. RAW201 took 122 ms per slot, about 34.3 MB/s. After ten lossless frames it spent the rest of the clip at the previous 3.60σ ceiling.

### Offline replay and follow-up

Re-encoding each first lossless frame at ISO 640 with LEFT gives the following estimated MB/s at 24 fps including 0.192 MB/s for stereo PCM. These are size estimates for one scene, with no allowance for stalls.

| Clip | 2.00σ | 3.60σ | 5.00σ | 6.00σ |
| --- | ---: | ---: | ---: | ---: |
| RAW201 | 47.49 | 37.26 | 32.60 | 30.15 |
| RAW197 | 30.43 | 24.07 | 21.08 | 19.60 |
| RAW202 | 31.92 | 24.98 | 21.90 | 20.37 |
| RAW199 | 229.89 | 173.12 | 149.89 | 138.79 |

Test STREAM with 24p Auto (Lossy) for 60 seconds each on SD binned open gate and USB binned 2.39. Compare against identical framing with fixed LL12 and inspect shadow texture at the stronger steps. For oversampling, repeat RAW202 on SD. Keep the matching TXT files.

- `BAND_SUM_US_PER_FRAME` sums elapsed work across concurrent workers. Cache maintenance and two-row sensor conversion are included and also reported in `CACHE_SUM_US_PER_FRAME` and `SEN_CONVERT_SUM_US_PER_FRAME`. These sums can exceed wall time.
- `USB_WRITE_BYTES` and `USB_WRITE_COUNT` describe full-size successful commands. `USB_AVG_CBW_US`, `USB_AVG_DATA_US` and `USB_AVG_CSW_US` separate command, data and status times. `USB_MAX_WRITE_US` measures the slowest whole command.

## Third camera run on build 46e4ed70

The table uses the frame timestamps in all 16 files and the encoder wall times from their sidecars. MB/s is the estimated file rate at 24 fps for these scenes. All SSD takes negotiated USB High Speed.

| Clips | Destination and readout | Measured fps | Mean encode per take, ms | MB/s at 24 fps |
| --- | --- | ---: | ---: | ---: |
| 204–205 | SSD binned 2984×1248 | 23.975–23.976 | 20.9–22.3 | 25.1–30.9 |
| 206–207 | SSD binned 2984×1992 | 20.03–20.39 | 32.5–32.9 | 27.3–34.3 |
| 208–209 | SSD oversampled 2976×1984 | 7.56–7.64 | 76.5–81.0 | 44.2–49.8 |
| 210–211 | SSD oversampled 2976×1248 | 17.60–18.07 | 51.3–52.5 | 28.3–31.8 |
| 212 | SSD full 5952×2496 | 4.15 | 111.4 | 90.4 |
| 213 | SSD full 5952×3968 | 3.13 | 175.7 | 143.6 |
| 214, 218–219 | SD oversampled 2976×1984 | 7.53–7.79 | 77.9–83.8 | 44.1–44.8 |
| 215–217 | SD oversampled 2976×1248 | 17.46–18.54 | 49.5–53.0 | 28.0–32.5 |

RAW204 and RAW205 had no gaps over 62.5 ms in 257 and 214 frames respectively. Every oversampled frame exceeded its encode budget with zero blocking stream waits. Conversion alone occupied 81–84 ms summed across the three workers for the 2.39 crop. Open gate also had to capture and encode serially. RAW212 spent another 81.3 ms per frame in append. The USB path retired 4 MiB slots in about 134 ms on RAW204–207, roughly 31 MB/s. Faster storage alone cannot resolve a 111 ms encode at a 41.7 ms target.

### Capture changes to verify on camera

The recorder first checks two packed frames. When memory permits, it then tries DMA into 16-bit words containing 12-bit samples. The overlap must match on every row and sampled levels must agree with the packed reference. A failed trial selects packed capture. The word path averages matching Bayer colours using integer operations and retains the phase detection pixel correction. The file format and the fixed codec settings are unchanged.

A second capture bank lets the sensor fill the next frame while workers process the current one. When needed this reuses the idle game cache and reset game arena. The next game launch may reload its data. Full 6K 2.39 can queue a whole encoded frame while the previous write finishes. The larger full readouts still use stripes.

Record the same scene for 60 seconds with audio and 24p Auto (Lossy). Compare 6K to 3K at 2.39, 16:9 and open gate. For full 6K 2.39 check the negotiated link in USBSSD.TXT first. Check for these fields in each new RAW sidecar.

- `SEN_DMA_BITS=16` indicates the word path. A value of 12 indicates packed capture.
- `SEN_BANKS=2` indicates overlapping capture and processing.
- `SEN_STRIPES=0` indicates whole-frame output.
- Compare `SEN_RETRIES`, `AVG_ENCODE_US`, `STREAM_WAIT_MS`, frame timestamps, colour and the centre seam with the earlier clips. Host tests establish pixel equivalence for test inputs. They cannot measure the camera's DMA behaviour or sustained fps.

## Fourth camera run on build 5a4a68fb

Every take used the SSD at USB High Speed. The first seven used two sensor DMA banks with 16-bit words. The reader validated the frame headers, order and footer, using the first and last frame times to measure cadence.

| Clip | Readout | Frames | Measured fps | Mean encode, ms | Estimated MB/s at 24p |
| --- | --- | ---: | ---: | ---: | ---: |
| 220 | Oversampled 2976×1248 | 121 | 13.616 | 70.53 | 26.95 |
| 221 | Oversampled 1920×1080 | 163 | 22.805 | 39.97 | 16.88 |
| 222 | Oversampled 2976×1984 | 47 | 8.886 | 109.37 | 30.48 |
| 223 | Oversampled 2976×1674 | 60 | 10.377 | 92.61 | 27.87 |
| 224 | Full 5952×2496, 24p Auto | 62 | 8.173 | 109.97 | 91.47 |
| 225 | Full 5952×2496, LL12 Auto | 25 | 6.839 | 107.47 | 114.48 |
| 226 | Oversampled 2976×1248 | 57 | 13.714 | 70.11 | 29.48 |
| 227 | Binned 2984×1248 | 76 | 23.977 | 23.92 | 28.25 |
| 228 | Binned 2984×1992, LL12 Auto | 70 | 16.061 | 37.74 | 34.91 |
| 229 | Binned 2984×1992, 24p Auto | 66 | 13.789 | 40.23 | 36.64 |

RAW220 and RAW226 spent 117–120 ms in sensor conversion summed across workers. Packed DMA in the preceding run took 81–84 ms at that crop. RAW221 had zero blocking writer waits and exceeded the encoding budget on 78 of 163 frames. Its 1080p output uses a central 3840×2160 Bayer input. The wider 2976×1248 output samples 5952×2496.

RAW228 and RAW229 reported 34 and 48 stale completion events. A small delay could previously cost a whole frame while waiting for a fresh sensor edge. The SSD retired 4 MiB blocks in 133–138 ms. Offline replay of RAW228's first frame at ISO 640 needed about 44.9 MB/s at 2σ and 28.9 MB/s at 6σ with stereo audio. The latter leaves little room for scene changes.

### Changes after RAW229

- Oversampling uses packed capture again with aligned 64-bit loads, two capture banks and integer averaging of matching Bayer colours. Check `SEN_DMA_BITS=12` and `SEN_BANKS=2`.
- On tall binned streams with enough workspace a dedicated capture task freezes each bank at paired frame completion and posts its sensor timestamp to a three-bank queue. `SRO_BANKS=3` identifies this path. `SRO_QUEUE_FULL` counts pauses while all banks were occupied. A task creation failure uses the earlier two-bank loop.
- Full 6K CinemaScope with verified 16-bit capture can feed both sensor spans directly to the LEFT encoder. Prediction continues across a block-aligned seam. The source still has 12 significant bits. Check `SEN_DMA_BITS=16`, `SEN_STRIPES=0` and `SEN_CONVERT_SUM_US_PER_FRAME`. The conversion counter excludes work inside the encoder.
- The explicit 24p Auto preset keeps LEFT prediction throughout the take. It starts at a stronger quantizer on large USB 2 streams. Fixed codecs retain their quality settings. See [rate control](S5RAW2_SPECS.md#64-rate-control).

Prioritize 60-second 24p Auto recordings with 6K to 3K at 1080p, binned open gate and 6K to 3K at 2.39. Test full 6K CinemaScope with a verified SuperSpeed connection. The old 6K CPU and transfer times both exceeded the 41.7 ms budget. Host pixel tests and simulated storage runs cannot establish the new on-camera rate.

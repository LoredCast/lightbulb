# SD throughput verdict for 1989 Mbps mode `0x3E5`

**Date:** 2026-11-28  
**Scope:** read-only analysis. No camera, USB, PTP, service command, or recording action was executed.

---

## 0. Verdict

**NO-GO for sustained internal RAW recording to SD at 1989 Mbps.**

- `1989 Mbps = 248.6 MB/s`.
- The S5 II SD path is roughly **90–110 MB/s** in third-party in-camera tests.
- The firmware's normal media gate treats **>799 Mbps** as **USB-SSD-only**.
- The SD speed-class gate only knows V30/V60/V90; V90 guarantees **90 MB/s**, not 250 MB/s.
- Even the best UHS-II cards measure **258–269 MB/s** in a good reader, only +4% to +8% over the payload, before camera overhead.

A very short, low-detail clip might start and live in DRAM buffer for a few seconds. That is a **recorder-acceptance probe**, not a usable SD recording path.

---

## 1. The arithmetic

| Mode | Mbps | MB/s | S5 II SD path (~90–110 MB/s) |
|---|---:|---:|---|
| 400 Mbps All-I | 400 | 50.0 | fits |
| 600 Mbps All-I | 600 | 75.0 | fits on V90 |
| 800 Mbps All-I | 800 | 100.0 | at/above the measured path; firmware USB-gated |
| **`0x3E5` RAW** | **1989** | **248.6** | **2.26× short** |
| `5_7k_raw_16bit`-named 24p | 2215 | 276.9 | 2.5× short |
| `5_7k_raw_16bit`-named 25p | 2310 | 288.8 | 2.6× short |
| `5_7k_raw_16bit`-named 30p | 2769 | 346.1 | 3.1× short |

---

## 2. Firmware evidence

### 2.1 The `>799 Mbps` USB-SSD gate

`0x1_1D06_4EE0` checks MOV (`fmt == 6`) and `mbps > 799` (`cmp w0, #0x31f`). Its five callers require:

```text
[0x1_1608_CBE0 + 0x6BF5] == 1   ; USB-SSD recording active
```

When `+0x6BF5 == 0`, they clear the SD slots and block recording. This is why 800 Mbps and the 5.7K 16-bit RAW modes are USB-gated.

### 2.2 The SD speed-class gate

`0x1_1CF8_5420` reads the card's Video Speed Class from `[0x1_15D7_1B18]` and branches on `rec->mbps`:

| Bitrate | Required class |
|---:|---|
| 200 Mbps | V30 (`vspeed > 29`) |
| 400 Mbps | V60 (`vspeed > 59`) |
| 600 Mbps | V90 (`vspeed > 89`) |

There is no higher SD class in the path. A V90 card is allowed to drop to 90 MB/s after cache exhaustion and still be V90-compliant.

### 2.3 What this means for `0x3E5`

`0x3E5` is 1989 Mbps, i.e. above the `>799` gate. The normal path would require USB-SSD. The hidden `mov_test` path bypasses the gate by calling `RecStart` directly, but it cannot make the SD medium faster. The recorder may accept the request, buffer briefly, then stop/drop/fail when the card cannot keep up.

---

## 3. Camera and card measurements

### 3.1 SD host controller — UHS-II is present, but the qualified path is 600 Mbps

The recording slot is driven by **`sdd.ko`**, which implements both UHS-I and UHS-II:

| Block | Address | Capability |
|---|---|---|
| `sdd` ch1 UHS-I | `0x19820000` | 4-bit SDHCI; SDR104 ~200 MHz -> ~100 MB/s |
| `sdd` ch1 UHS-II | `0x19828000` | 2-lane differential; HD312 **312 MB/s theoretical** |
| `sdd` ch2 UHS-I | `0x19824000` | same as ch1 |
| `sdd` ch2 UHS-II | `0x1982C000` | same as ch1 |

`gSD1U2_Speed_Range`/`gSD2U2_Speed_Range` are `1`; `MD_SD1U2_Initialize` sets operation mode 6. A UHS-II card should negotiate UHS-II; a UHS-I card lands at SDR104 ~100 MB/s. The live negotiated rate is **unknown** because there is no card-insert log in the artifacts.

**DTB correction:** `mmc0@19830000` (`sd-uhs-sdr25`, IRQ 186) is **not** the recording slot. The `sdd` card-slot controllers use hwirqs 221/224/226/229 (`0xDD/0xE0/0xE2/0xE5`). The DTB node is a separate 4-bit controller, most likely WiFi/SDIO. `sd-uhs-sdr25` therefore does **not** prove the card slot is UHS-I-only.

Even with UHS-II hardware, the **qualified** SD envelope is at most 600 Mbps (75 MB/s; S5 II X figure; the plain S5 II is lower); MOV >799 Mbps is hard-gated to USB-SSD. UHS-II gives the bus headroom, but the camera-side sustained path is still the practical limit.

### 3.2 Recorder buffering makes the failure mode a stop, not a clean take

The actual media path is `StcConductorRecMov`, not the 2 KiB `cnm_edt` metadata ring:

- **10-second media reserve:** `10 × 1989 Mbps / 8` ≈ **2.49 GB** free before start.
- **Buffer-full margin:** `1.5 s × bitrate/8 + 1.5 MB` ≈ **374 MB** minimum; speed-scaled to **≈470–520 MB** on a ~90–100 MB/s card.
- **Flow control:** 50% / 80% stream-buffer occupancy throttles the producer.
- **Slow card:** backpressure, then `Buffer Full!!!` and a controlled `Layer Stop!!!` (state 7).
- **Hang risk:** blocking `DFS_Write` and a 100 ms × 10000 open-retry loop (up to 1000 s).

So an insufficient card does not silently produce a clean clip. It stops, drops, or hangs; a partial file may lack the final `moov`.

### 3.3 S5 II camera path

Third-party in-camera tests place the S5 II SD write path at roughly **90–110 MB/s**:

- Memory Card Lab: ~110 MB/s best case; the camera "does not even begin to exhaust modern UHS-II SD cards."
- Alik Griffin: V90 cards cleared at ~88–92 MB/s.
- Panasonic S5 II X manual: SD recording is limited to **600 Mbps (75 MB/s)**; MOV at 800 Mbps or more requires an external SSD.

These are external measurements, but they are consistent with the firmware's V90 ceiling and the `>799` USB gate.

### 3.2 Best UHS-II cards in a reader

"Sustained" is a short-run reader test, not a 30–60 minute in-camera recording.

| Card | Class | Sustained reader write | vs 248.6 MB/s |
|---|---|---:|---:|
| Nextorage NX-F2PRO | UHS-II V90 | 269 MB/s | +8.2% |
| PNY EliteX-PRO90 | UHS-II V90 | 263 MB/s | +5.8% |
| SanDisk Extreme Pro SDSDXDM 64GB | UHS-II V90 | 259 MB/s | +4.2% |
| OWC Atlas Ultra V90 | UHS-II V90 | 259 MB/s | +4.2% |
| Angelbird AV Pro SD MK2 V90 | UHS-II V90 | 258 MB/s | +3.8% |
| Sony Tough G V90 | UHS-II V90 | 245 MB/s | −1.5% |
| SanDisk SDSDXDK 128GB | UHS-II V90 | 216 MB/s long-run | −13% |
| Kingston Canvas React Plus V90 | UHS-II V90 | 237 MB/s | −4.7% |
| Lexar 2000x Gold V90 | UHS-II V90 | 210 MB/s | −15.5% |

No card reaches the +10% margin target (273.5 MB/s). The best is +8.2%, and that is in a reader, not the camera.

---

## 4. Why the `mov_test raw` lead still matters — but not as an SD path

The lead is a real `RecStart` with a RAW-profile recorder mode, and it bypasses the normal whitelist/`w2` gate. It is useful as a **recorder-acceptance probe**:

- Does the S5 II recorder accept mode `0x3E5` at all?
- Does it start the RAW encoder, or reject at the encoder/resource layer?
- Does it produce a partial file before the SD underrun?

It is **not** a path to a usable 5.7K 16-bit clip on the S5 II:

- the mode is 1989 Mbps, above the SD path;
- the S5 II has no USB DFS sink;
- the four 5.7K 16-bit modes are 277–346 MB/s, even further out of reach.

The most plausible interpretation is that `0x3E5` is a shared S5 II X / SSD or engineering test mode. On the S5 II, the medium and the missing USB DFS sink are both blockers.

---

## 5. If a probe is still attempted

Treat it as a **short recorder-acceptance probe**, not a recording test:

- expendable SD card, freshly formatted in camera;
- best available UHS-II V90 card (Nextorage, PNY, SanDisk SDSDXDM 64GB, OWC, Angelbird);
- 3–5 seconds maximum;
- low-detail scene (lens cap) to minimize actual encoder output;
- expect a stop/error/partial file;
- image the card before repairing;

But first prove the **shell transport** with a harmless `help`/`ls`. `mov_test` is an HJ Shell command, not a PTP property; the current USB tooling sends framed vendor ops, not text.

---

## 6. Bottom line

- **1989 Mbps to SD on the S5 II: no.**
- **1989 Mbps to SD on the S5 II X: no** (SD ceiling 600 Mbps; SSD required).
- **1989 Mbps to USB SSD on the S5 II X: feasible** with a validated ≥300 MB/s SSD.
- **1989 Mbps via HDMI RAW to an external recorder: feasible** with a compatible recorder.
- **Up to 600 Mbps to SD on the S5 II X: feasible** with a validated V90 UHS-II card.

The S5 II’s realistic stock internal path is **400 Mbps All-I on SD** (proven), or **600 Mbps All-I on a V90 card** (not yet tested). Internal RAW at 1989 Mbps is an SSD/recorder-class mode, not an SD mode.

**New viable RAW route (candidate):** table-patch RAW record `0x0158` to **1080p 23.98p 12-bit ProRes RAW HQ at ~250 Mbps (~31 MB/s)**, MOV `aprh`. The pair is the class-4/profile-`0x42`/`RDG` HQ tier. It fits V90 comfortably and uses the live-proven ProRes encoder/muxer, but Stage 0 (whether the RAW front-end feeds a 1080p Bayer frame) and recorder/profile acceptance are still unproven. See `INTERNAL_RAW_SD_BUILD_PLAN.md`.

This throughput verdict is independent of the other two blockers: `mov_test` is not reachable over 04DA:2370 as-is, and the `raw` branch leaves the mode's codec-type field at `+0x90 = 0`, so the event handler takes the default codec path. Even if both were fixed, the SD medium still cannot sustain 248.6 MB/s.


---

## Sources

- SD Association, speed classes: https://www.sdcard.org/developers/sd-standard-overview/speed-class/
- SD Association, bus speed: https://www.sdcard.org/developers/sd-standard-overview/bus-speed-default-speed-high-speed-uhs-sd-express/
- Panasonic S5 II X manual, SD recording ceiling: https://eww.pavc.panasonic.co.jp/dscoi/DC-S5M2X/html/DC-S5M2X_DVQP2992_eng/0007.html
- Panasonic SD compatibility: https://av.jpn.support.panasonic.com/support/global/cs/dsc/connect/sd/dc_s5m2x.html
- Memory Card Lab, S5 II: https://www.memorycard-lab.com/-Cameras/Panasonic-Lumix-S5-II
- Alik Griffin, S5 II cards: https://alikgriffin.com/best-sd-memory-card-panasonic-s5-ii
- Alik Griffin, card reader tests: https://alikgriffin.com/ultimate-guide-memory-cards/
- Have Camera Will Travel, SD card table: https://havecamerawilltravel.com/photographer/fastest-sd-cards/
- CameraMemorySpeed, SanDisk 128GB: https://cameramemoryspeed.com/reviews/sd-cards/sandisk-extreme-pro-300-mbs-uhs-ii-128gb-sdxc-memory-card/
- CameraMemorySpeed, Sony Tough: https://cameramemoryspeed.com/reviews/sd-cards/sony-tough-sf-g64t-uhs-ii-64gb-sdxc-memory-card
- Angelbird AV Pro SD MK2 V90: https://angelbird.com/prod/av-pro-sd-v90-mk2-2400

External measurements are third-party, not from this camera session. They are consistent with the local firmware gates (`>799 Mbps` USB-SSD-only; V90 SD class ceiling).

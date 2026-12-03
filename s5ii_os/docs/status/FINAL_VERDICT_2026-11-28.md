# Final verdict — S5 II RAW / SSD / boot-hook research

**Date:** 2026-11-28  
**Target:** Panasonic DC-S5 II (`MC8223`), firmware 3.7  
**Scope:** host-side read-only analysis plus prior live read-only evidence. No camera, USB, PTP, service command, recording action, flash, EEPROM, NVRAM, sensor, or boot-chain write was performed for this report.

---

## 0. Bottom line

| Question | Answer |
|---|---|
| Can the S5 II record mode `0x3E5` at 1989 Mbps to SD? | **No.** 1989 Mbps = 248.6 MB/s; the qualified SD envelope is at most 600 Mbps (75 MB/s; the S5 II X figure; the plain S5 II is lower) and MOV >799 Mbps is USB-SSD-gated. |
| Is `mov_test mov rec start raw` a viable internal-RAW path? | **No.** Blocked at three independent layers: shell transport, incomplete codec descriptor, and SD throughput. |
| Is internal 5.7K 16-bit ProRes RAW stock-accessible? | **No.** The four IDs are whitelist-rejected and USB-host/media-gated; the S5 II has no USB DFS sink. |
| Is there a working boot hook? | **No working persistent boot hook.** Boot chain/auth/SD-autoload mapped; H1/H2/H3 are volatile runtime hooks; H1/H2 code execution is live-proven in Service Mode. |
| Is external HDMI RAW stock? | **Yes** — 12 `hdmi_raw` modes in both XMLs; firmware/menu path proven, live external-recorder capture untested. |
| Can the S5 II record to a USB-C SSD? | **No sink in the audited stock path** — `dfs` is SD-only; `sdd.ko` is the V11 SD driver; an alternate `rootfs2`/task sink is strongly inferred absent, not byte-proven. The S5 II X is the SSD-capable body. |
| Is any of this “absolutely safe”? | **No.** The only zero-risk choice is not to run the unsupported recording mode. |

---

## 1. SD speed — the decisive no-go

```text
1989 Mbps / 8 = 248.6 MB/s
2769 Mbps / 8 = 346.1 MB/s   (5.7K 16-bit 30p nominal)
```

Hard limits:

- **Qualified SD envelope:** at most 600 Mbps = **75 MB/s** (S5 II X figure; the plain S5 II is lower). MOV >799 Mbps is hard-gated to USB-SSD.
- **SD speed-class gate:** 200 Mbps → V30, 400 Mbps → V60, 600 Mbps → V90. There is no higher SD class.
- **V90** guarantees **90 MB/s minimum sustained**, not 250 MB/s.
- **UHS-I SDR104:** ~100 MB/s.
- **UHS-II HD312:** 312 MB/s theoretical; the recording driver `sdd.ko` implements UHS-II, and the DTB `sd-uhs-sdr25` node is a **different controller**, not the slot.
- **Third-party in-camera S5 II measurements:** ~90–110 MB/s.
- **Best UHS-II cards in a reader:** 258–269 MB/s sustained, only +4% to +8% over 248.6 MB/s, before camera overhead.

**Conclusion:** 1989 Mbps is ~3.3× the qualified SD rate and ~2.3–2.8× the measured camera path. A short, low-detail clip might live in DRAM buffer for a few seconds, but it is not a usable SD recording path. A full test is a **NO-GO**.

See [`SD_THROUGHPUT_VERDICT.md`](../codec/SD_THROUGHPUT_VERDICT.md).

---

## 2. `mov_test mov rec start raw` — three independent blockers

### 2.1 Transport: not reachable over the current USB link

`mov_test` is an **HJ Shell** command, not a USB PTP property. The 170-entry table is referenced only from the shell module; `mov_test`'s handler is not in the 04DA:2370 dispatcher.

`04DA:2370` is a **FunctionFS vendor interface** (`ff/a0/b0`), not CDC-ACM. `usbd` has CDC code, but the observed service interface is FFS, and there is no getty. The RTOS shell's physical UART/CDC binding is unidentified. Sending ASCII into the FFS bulk endpoint is an unvalidated guess.

**Gate S is closed.** A real HJ Shell prompt must be demonstrated before any `mov_test` command.

### 2.2 Descriptor: the `raw` branch leaves codec type at zero

The event-4 consumer is:

```text
0x1_1CE568D0 type 4 -> 0x1_1F84CBE0 -> 0x1_1F84A090
```

`0x1_1F84A090` dispatches on the mode struct's **codec-type field at `+0x90`**. The explicit RAW/ProRes branches are types `2/3`, `5/6`, `4`, and `8`; type `0` takes the **default path `0x1_1F84AB40`**.

The shell's `raw` branch writes only:

```text
mode[0x00] = 0x3E5
mode[0x80..0x8F] = {1,0,0,1}
```

It does **not** write `+0x90`. The mode struct was zeroed, so the handler sees `codec_type = 0` and takes the default/generic path, not the explicit RAW branch. This is a concrete static failure point.

### 2.3 Medium: 1989 Mbps cannot be sustained

Even if the transport and codec field were fixed, the SD path is ~90–110 MB/s (qualified 75 MB/s). 1989 Mbps is 248.6 MB/s. The S5 II has no USB DFS sink.

The recorder's own media path is `StcConductorRecMov`, not the 2 KiB `cnm_edt` metadata ring. It requires a **10-second media reserve (~2.49 GB)** and keeps a **~374–520 MB buffer-full margin**. On a slow card it applies backpressure at 50%/80% occupancy, then logs `Buffer Full!!!` and performs a controlled `Layer Stop!!!`. A blocking `DFS_Write` or the 100 ms × 10000 open-retry loop can hang. There is no preallocation; an interrupted file can lack the final `moov`.

The expected outcome is a buffer-full stop, dropped frames, or a partial file — not a usable RAW clip. `mov_test`'s `[success] Rec Start complete` only means the request was **queued**; it is not acceptance evidence.

### 2.4 Encoder reality — real RAW code exists, but acceptance is unproven

The S5 II `app` is not just a descriptor shell: it contains a real ProRes RAW **encode** init path. `SetInitParamEncode` accepts profiles 8–11 (`RAW`, `RAWHQ`, `RAW1pass`, `RAWHQ1pass`), and `proresIf` accepts Bayer formats 0–3. ProRes 422/HQ is live-proven on the S5 II; the same IP/plugin is present.

But three things remain unresolved:

- the mode-row profile `0x42` → plugin profile 8–11 mapping was not found;
- `0x3E5` has **no matching master quality record** in the 459-record table;
- the event-4 recorder consumer is largely outside the dumped spans.

Subjective estimate: **~50–60%** that the recorder/encoder accepts the mode and starts RAW init; **~15–25%** that it produces a valid, playable ProRes RAW file on SD. The low file probability is dominated by the SD bandwidth, not the encoder.

`doBootActivate` waits with `TMO_FEVR` (infinite); a failed RAW codec boot could hang the camera. That is a real safety risk for any future test.

The smallest read-only confidence check is an **S5 II X app/postboot diff** of the ProRes plugin (`0x1_1F5254F0`, `0x1_1F5226D0`, `0x1_1F527B80`, `0x1_1F593A60`), followed by a plugin capability/profile query. Do not start a recording to answer this.

### 2.5 What mode `0x3E5` is

- RAW-class (`+0x14 = 5`), 1989 Mbps, 29.97p, profile `0x42`, tag bytes `RGC\0` (printed `CGR`).
- **Not** one of the four `*_5_7k_raw_16bit`-named records (`0x0157/0x0158/0x015D/0x0160`).
- Its raster is **unresolved**: C4K/UHD-class is the better structural match for the six-member 59.94/50p family and the `prores_*_c4k_raw_12bit` names; 5.7K-class is the better bitrate match. The exact raster is not encoded in the 60-byte row.
- Expected container if the default path somehow resolves RAW: QuickTime `.MOV` with `aprn`/`aprh`; inferred, not proven.

See [`REC_START_RAW_ANALYSIS.md`](../raw/REC_START_RAW_ANALYSIS.md).

---

## 3. Boot hooks — results exist, but no working hook

| Item | Status |
|---|---|
| Boot chain | Reconstructed: `loader1` → 1,724,928 B stage-1 → app manifest/image → EL1. Load table 8 slots × 0x20 B; 7 used. |
| Boot-time authentication | **No authentication identified in the inspected `loader1`/stage-1 code.** `loader1` has no AES/SHA/ECDSA instructions/constants; mask ROM unknown. `.UPD` ECDSA/CRC/AES is update-path only. |
| Stock SD autoload | **No positive path** in `loader1`, 49/49 init scripts, `/etc/fstab`, daemons, DFS data paths, or service commands. 304/308 RTOS tasks/mask ROM/menu/updater unknown. |
| H1 op `0x66` + cave | Service-mode-only volatile hook; live-proven code execution via the Doom loader. |
| H2 `TSK4302` input | Only candidate that could affect stock mode; survival into stock mode unproven. |
| H3 `DFS_Open` | Highest blast radius; not a first hook. |
| Persistent boot hook | **None.** Would require a NAND/boot-chain write + new SDHCI/FAT code; high risk, not tried. |
| Boot hook = shortcut? | **No.** Code execution only; no sensor mode table, ISP RAW tap, RAW writer, or USB DFS sink. |

**“Volatile” means battery-pull-cleared, not normal-switch-cleared.** A normal switch can preserve DRAM; H2/H3 survival is unproven.

See [`BOOT_HOOK_STATUS.md`](../boot/BOOT_HOOK_STATUS.md) and [`BOOT_HOOK_FINAL_REPORT.md`](../boot/BOOT_HOOK_FINAL_REPORT.md).

---

## 4. What remains real and useful

1. **External HDMI RAW** — stock 12 `hdmi_raw` modes in both XMLs; firmware/menu path proven. Use a compatible external RAW recorder. No boot hook or custom encoder. Live capture is not yet tested in this dossier.
2. **S5 II X USB-SSD** — the IIX body has the official SSD workflow; the S5 II does not. Panasonic documents SSD-based ProRes 422/HQ recording, while RAW is an external-HDMI workflow. There is no established official **internal ProRes RAW to SSD** route; do not present SSD as one.
3. **400 Mbps All-I on SD** — proven on the S5 II.
4. **600 Mbps All-I on V90 SD** — gate is proven; production not yet tested (no V90 card in the prior session).
5. **Volatile Service-Mode code execution** — the existing op-0x66/H2 path is real, but it is not a boot hook and does not solve sensor/RAW/SSD.

---

## 5. Safety verdict

**No test is absolutely safe.** The specific 1989 Mbps recording test is not worth running:

- the shell transport is unreachable over the current link;
- the mode descriptor is incomplete (`+0x90 = 0`);
- the SD medium cannot sustain the rate;
- the S5 II has no USB DFS sink.

If a recorder-acceptance probe is ever attempted, use [`MOV_TEST_SAFETY_PLAN.md`](../raw/MOV_TEST_SAFETY_PLAN.md) exactly: Gate S first, G1–G10, 3.0 s target / 5.0 s hard cap, validated UHS-II V90 card measured ≥250 MB/s sustained, two-person stop authority, image the card before mounting, post-test `eep_ow` diff. But Gate S is currently closed, so the correct action is **do not run**.

**Current state:** all direct changes are volatile as of now. **Caveat:** Stage 3a's stock quality setter wrote `eep_ow+0xF0C6`/`0xFB80`; that is a stock menu side effect, documented and reset via stock Reset. The only other persistent output is the `ROOTFS1.BIN` dump on SD.

---

## 6. If the goal is to *build* internal RAW to SD

### Primary path — table-patch the stock encoder

The best path is not a new encoder and not `mov_test`. It is a **six-location / seven-word RAM table patch** that repurposes RAW record `0x0158` and descriptor `0x3B1` to:

```text
1920×1080, 23.98p, 12-bit ProRes RAW HQ
~250 Mbps / ~31 MB/s
MOV, aprh
```

This uses the stock ProRes encoder, MOV muxer, and DFS sink — all live-proven for FHD ProRes 422/HQ. It is SD-comfortable, below the proven 400 Mbps path, and below the `>799` USB gate. The six locations (seven 32-bit writes) are master `0x0158` (`w2 0xA→4`, `w5 2215→250`), descriptor `0x3B1` bitrate, four-ID reject predicate `0x243→0x241`, **P001 sentinel at `0x1_1E75722C`** (`0x0000FFFF → 0xFFFF0158`), the hidden UI alternate at `0x1_0FA016D8`, and `fmt=9` at **`0x1_0F9F_EF48`**. All volatile RAM; the code write needs an I-cache invalidate. **Selecting/confirming the quality writes `eep_ow` (`+0xF0C6`/`+0xFB80`) and survives a battery pull; dump it and use stock Reset.** **Byte-verify every address/word before applying anything.** The earlier `0x1F9FEF48` address was wrong (missing `0x0F`), and the P001 write is a single `0xFFFF0158` at the sentinel; the parser is a flat u16 scan and stops at `0xFFFF`, so P002 is untouched.

**Stage 0 is not closed.** The `0x0158`/`0x3B1` pair is the class-4/profile-`0x42`/tag-`RDG` **RAW HQ** tier, so expect `aprh`; standard `aprn` would need the unverified class-3/profile-`0x43` family (`0x3B3`–`0x3B6`, with `0x015A` a candidate master). Master `f2=4` selects FHD mode codes downstream, but the ProRes width/height are read from a separate message/format block (candidate `0x171500B0/B4`), not directly from `w2`. A read-only live comparison of a stock FHD ProRes mode vs a 5.7K RAW mode is required before claiming 1080p RAW. A format block reporting 1920×1080 is necessary but not sufficient; the actual encoder input geometry, stride, packing, and buffer ownership must match.

### S9 precedent

The S9 Magic Lumix project is a **developer demo, not a released/open/measured/portable implementation**. It is closed-source, firmware-version-specific, has no public installer/binary/source/samples, and no S5 II build (the developer does not own an S5 II). Its 2.8K-ish 2976-wide RAW is developer-claimed: 10/12-bit selectable, 24p only, full-frame 6K downsample (no crop), proprietary format, 47–76 MB/s from ~3 s clips; 3K 48p RAW is not claimed. 6K XPAN 48p is ~200 Mbps compressed video (HEVC inferred), not RAW. Treat it as a target ladder, not a port.

### Custom-build ladder

If the stock table patch fails, the custom build is realistic at a lower raster:

| Target | Payload | Fit |
|---|---:|---|
| 1080p 12-bit 24p | **74.6 MB/s** | V90 +20.6% payload-only (~17% after overhead); first proof only if tap is 1920×1080 |
| 2K 12-bit 24p | **79.6 MB/s** | V90 +13% pre-overhead (~10–12% after); P2M crop, flagship |
| 2K 12-bit 25p | 82.9 MB/s | V90 +8.6% pre-overhead (~5–7% after) |
| 1440p 12-bit 25p 2:1 | 69.1 MB/s | needs true 2:1 lossless |
| 1440p 14-bit 24p 2:1 | 77.4 MB/s | V90 stretch; 14-bit not in v1 container |
| 4K 10-bit 24p 3:1 | 88.5 MB/s | only ~110 MB/s path |
| 4K 12/14-bit | 318–465 MB/s | SSD/HDMI |
| `0x3E5` / 5.7K | 249–346 MB/s | encoded ProRes rate, not sensor raw; not SD |

**Build order:** T0 read-only → T1 volatile Service Mode payload → optional T2 warm-switch → T5 NAND programmer/dump → T3 stage-1 block-1 bootstrap (or postboot-module patch) → optional T4 loader1. T1 gives a lower-risk service-mode prototype, but permanent damage is not ruled out (persistent menu/EEPROM writes and runtime hangs exist); T3 is address-feasible but not install-proven; T4 is not required and is the high-brick path. T3/T4/T5 have not been tried.

The host container prototype is implemented at [`tools/s5raw_container.py`](../../tools/s5raw_container.py): 24-frame 1080p12 24p file = 74,818,304 B (71.35 MiB), 2K12-24 file = 79,733,504 B; exact 23.98p preset, CRC-validated A/B superblocks, corrupt-A/B and both-superblock recovery, gap recovery, structural-invariant rejection, repair mapping, big-endian PGM extraction, exact 23.98p support, and self-test. The 128 MiB pool claim is withdrawn: use ≤24–28 MiB until high-ring bulk access is proven.

See [`INTERNAL_RAW_SD_BUILD_PLAN.md`](../raw/INTERNAL_RAW_SD_BUILD_PLAN.md).

## 7. Evidence

- [`REC_START_RAW_ANALYSIS.md`](../raw/REC_START_RAW_ANALYSIS.md) — full RecStart/event-4/transport trace.
- [`SD_THROUGHPUT_VERDICT.md`](../codec/SD_THROUGHPUT_VERDICT.md) — SD/UHS/card analysis.
- [`MOV_TEST_SAFETY_PLAN.md`](../raw/MOV_TEST_SAFETY_PLAN.md) — gates, abort criteria, recovery.
- [`BOOT_HOOK_STATUS.md`](../boot/BOOT_HOOK_STATUS.md) — one-page boot-hook answer.
- [`BOOT_HOOK_FINAL_REPORT.md`](../boot/BOOT_HOOK_FINAL_REPORT.md) — full boot-chain audit.
- [`SERVICE_COMMAND_AUDIT_2026-11-28.md`](../boot/SERVICE_COMMAND_AUDIT_2026-11-28.md) — 170-command audit.
- [`XPAN_RAW_FINAL_REPORT.md`](../raw/XPAN_RAW_FINAL_REPORT.md) — sensor/XPAN/RAW analysis.
- [`../neon_handoff_usbhost/08_OTHER_TRACKS_FULL_EVIDENCE.md`](../../../research/usb_host/08_OTHER_TRACKS_FULL_EVIDENCE.md) — full non-SSD dossier.
- `../neon_handoff_usbhost/05_SSD_LIMIT_VERIFICATION.md` — SSD negative.

No camera action was taken. The service interface was last checked as `NO_CAMERA` (`04DA:2370` absent); the body may be present in stock mode. No live stage has been run.

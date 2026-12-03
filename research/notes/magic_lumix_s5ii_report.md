# S5 II internal RAW → SD — Magic Lumix precedent, port feasibility, and staged plan

**Date:** 2026-11-28  
**Target:** Panasonic DC-S5 II (`MC8223`), firmware 3.7  
**Scope:** host-side, read-only. No camera, USB, PTP, service command, flash, EEPROM, sensor, or boot-chain write. No repo files modified. Scratch work only under `/tmp/opencode`.

**Confidence tags:** `[PROVEN]` = directly read from a local artifact or official spec; `[VERIFIED]` = multiple independent public sources; `[CLAIM]` = developer/outlet claim, not independently measured; `[INFERRED]` = reasoned from evidence; `[ESTIMATE]` = project risk/effort estimate, not measured; `[UNKNOWN]` = no evidence; `[UNRELIABLE]` = contradicted or contaminated claim.

---

## 0. Bottom line

1. **The S9 precedent is real as a behavioural claim, but it is not a portable implementation.** Magic Lumix is a closed-source, paid, S9-specific firmware hook plus an SD-card payload. As of the reviewed posts it has no public source, no public binary, and no independently verified sample files.
2. **What it actually does:** a one-time USB app performs a **firmware write/hook** on the S9 (not an official `.UPD` update), after which the camera auto-runs a payload from SD at boot. The payload provides menus, Quake, 6K XPAN 48p **compressed video**, and a **3K 24p 10/12-bit lossless RAW** mode written to SD in a custom format.
3. **It is not 6K RAW, and not 3K 48p RAW.** 6K XPAN 48p cannot be RAW to SD at usable quality on this hardware; the physically coherent reading is HEVC compressed video. 3K RAW is full-frame 3K downsampled from 6K at cinema 24p, 47–76 MB/s, 10/12-bit selectable. 48p RAW was explicitly not yet tested.
4. **There is no S5 II build.** The developer says the S5 II/IIX are “very likely” for 6K XPAN 48p and on the roadmap, but has not tested or released an S5 II version. Magic Lumix is tied to S9 firmware 2.1 and a specific model.
5. **A port is a clean-room reimplementation, not a binary port.** The S5 II shares the L²/Milbeaut M20V platform, the 24.2 MP sensor family, the Venus Engine, the `.UPD` container, and much of the partition layout, but its `program`/`postboot` code is encrypted and model-specific. The S9 `program` and S5 II `program` are the same size but both encrypted; no byte-level code diff is possible without an S9 live/decrypted dump.
6. **The local S5 II project already has the two hardest execution pieces:** volatile Service-Mode code execution (Doom loader) and a mapped PWCH RAW tap. It does **not** have a boot-time SD loader, a NAND write primitive, a recovery path, a sensor mode table, or a movie RAW writer. Those are the port’s real blockers.
7. **Minimal useful port:** a volatile, no-flash prototype that records **3K 24p 10/12-bit lossless RAW to SD** and separately enables **6K XPAN 48p compressed video**. This avoids the persistent boot write entirely. Persistent boot autoload is a separate high-risk project and should only be attempted on a donor body with a hardware NAND backup/restore.

---

## 1. What the S9 Magic Lumix precedent actually does

### 1.1 Install and boot model

| Question | Answer | Confidence |
|---|---|---|
| How is it installed? | A Magic Lumix app talks to the camera over USB **once** and “opens it up”. The developer explicitly says: “It involves a firmware write.” | `[CLAIM]` — direct developer statements; not independently observed |
| Is it an official firmware update? | **No.** “It doesn’t go via firmware update.” It is not a modified `.UPD` package. | `[CLAIM]` — direct developer statement |
| What persists? | A firmware hook that runs the SD payload automatically at boot. It survives normal use; the developer calls it “install it once and you’re good to go.” | `[CLAIM]` |
| What is on SD? | The Magic Lumix payload, menus, apps (Quake), and the custom RAW encoder/writer. | `[CLAIM]` |
| Does it need Service Mode after install? | **No.** “No service mode, no firmware update for new features.” | `[CLAIM]` |
| Exact write target | **Unknown.** Could be a NAND code patch (`program`/postboot/stage-1/loader1), an EEPROM boot flag, or a boot-header change. The developer has not disclosed it. | `[UNKNOWN]` |
| Is it model/FW specific? | **Yes.** S9 firmware 2.0 first; 2.1 is the current target. Tied to “a particular firmware version, the latest one released.” | `[CLAIM]` |
| Is it open source? | **No.** “It’ll remain closed source for a few months.” A later post says “I might open source Magic Lumix this weekend” (2026-11-27), but no repo was found. | `[PROVEN]` for no public repo at review time; `[CLAIM]` for future intent |
| Is it free? | A paid app/download was reported at ~$25; some features are Patreon early access. The installer and some features were announced as free “this week” (week of 2026-11-24). | `[CLAIM]` — mixed paid/free messaging |

**Key correction to the local dossier:** `s5ii_firmware_research(1).md` describes “one-time USB setup + SD card boot” without saying what the USB step writes. `s5ii_dual_track_plan.md` is correct to warn that “runs from SD” does not mean “never writes firmware.” The public evidence resolves this: **it does involve a firmware write.** The exact write target remains undisclosed.

### 1.2 Feature reality

| Feature | What is claimed | What is physically coherent | Confidence |
|---|---|---|---|
| **6K XPAN 48p** | Full-frame 6K 65:24 at 48 fps on S9; 60 fps to come. | Compressed video (almost certainly HEVC 10-bit 4:2:0), not RAW. A 6K 48p RAW stream would be ~900 MB/s uncompressed and cannot go to SD. Exact raster/bitrate not published; 5952×2198 is the natural 65:24 crop of the 5952-wide sensor. | `[VERIFIED]` demo; `[INFERRED]` codec/raster |
| **3K RAW** | Full-frame 3K, 10/12-bit selectable, lossless compression, to SD. Custom format, Mac converter to BRAW/CDNG later. | 2976×1984 (3:2), 2976×1674 (16:9), 2976×1576 (17:9), 2976×1266 (2.35:1), 2976×1098 (65:24), cinema 24p. Measured by developer at 76.19 / 72.38 / 67.34 / 49.63 / 47.02 MB/s. | `[CLAIM]` — developer posts; no independent samples |
| **3K 48p RAW** | Not claimed. Developer: “I’ve not tested the internal lossless raw video compression at frame rates over cinema 24p yet”; “Full frame 3K open gate 48p in V-LOG is likely to happen for sure” (compressed V-LOG, not RAW). | 3K 48p RAW would be ~94–152 MB/s, above the guaranteed SD path. | `[CLAIM]` for V-LOG; `[INFERRED]` for RAW limit |
| **6K RAW** | Not claimed. | Not SD-feasible. | `[INFERRED]` / arithmetic |
| **Encoder** | 3K RAW uses a custom lossless RAW format; 6K XPAN likely uses the stock HEVC encoder with a new sensor mode. | Yes: custom RAW packer/encoder; stock video encoder for XPAN. | `[CLAIM]` for RAW format; `[INFERRED]` for XPAN codec |
| **S5 II support** | “The S5 II and S5 IIX are very likely to be able to shoot full frame 6K XPAN 48fps as well, as they share a lot in common with the S9.” On the roadmap. | No build, no test, no date. | `[CLAIM]` — roadmap only |

### 1.3 What is verified vs claimed

**Verified/credible:**
- Magic Lumix exists and runs on an S9; Quake and 6K XPAN 48p were demonstrated. Multiple independent outlets reported it.
- The install model is one-time USB provisioning, then SD-card autoload at boot.
- The developer states it involves a firmware write, not an official firmware update.
- The project is closed source and model/FW-specific at the time of review.

**Claimed, not independently verified:**
- 3K RAW at 10/12-bit, lossless, 47–76 MB/s, to SD.
- The custom RAW format and converter.
- 6K XPAN 48p exact raster, bitrate, recording duration, and card requirements.
- S5 II compatibility.

**No verified public release found:**
- L-Rumors (2026-11-11) and MirrorlessWorld both classify Magic Lumix as a developer claim with no public build/source and no independently verified shooting-feature unlock. The situation may have changed on 2026-11-28/29, but no verified build was found.

---

## 2. Evidence tables

### 2.1 Local evidence

| Artifact | What it says / shows | Confidence | Notes |
|---|---|---|---|
| `s5ii_firmware_research(1).md` | Magic Lumix is closed-source, S9 FW 2.1, shares S5 II sensor/L² platform; claims 6K XPAN 48p and 3K 10/12-bit RAW to SD via one-time USB + SD boot. | `[CLAIM]` | Secondary summary; no Magic Lumix binary, source, logs, or samples. |
| `s5ii_firmware_research.md` | Same; adds “Track Magic Lumix S9 (FW 2.1)” and asserts “public S9 homebrew research translates directly to the S5 II.” | `[CLAIM]` / `[INFERRED]` | The “translates directly” line is an assumption, not evidence. |
| `s5ii_dual_track_plan.md` | Public reports: SD-card auto-execution, Quake 60 fps, 6K XPAN 48p; S5 II on roadmap; closed source; “one-time USB provisioning involving a firmware write followed by SD loading”; warns “runs from SD” ≠ “never writes firmware.” | `[CLAIM]` | The most accurate local summary of the install model. |
| `s5ii_os/XPAN_RAW_FINAL_REPORT.md` | S9 is `MC8259`, 172,915,712 B, 55 partitions; `program` 46,923,776 B and `compress_pr` 16,777,216 B, both encrypted; no S9 sensor table; 48/60p XPAN needs sensor-side partial-height readout; S5 II has no movie RAW writer. | `[PROVEN]` for sizes/encryption; `[INFERRED]` for sensor conclusion | Strong technical context; does not contain Magic Lumix code. |
| `s5ii_os/READONLY_DUMPS_2026-11-28.md` | S9 `raw_kizu_c/d`, `hm_c_ddr`, `hm_d_ddr` are high-entropy encrypted; no plaintext sensor table. S5 II `raw_kizu_*` are zero. | `[PROVEN]` | The local `.UPD` route cannot yield the S9 sensor table. |
| `s5ii_os/BOOT_HOOK_STATUS.md` | No working S5 II boot hook; no stock SD body-code autoload; H1/H2/H3 are volatile runtime hooks; persistent boot hook would require NAND/boot-chain write; no documented recovery. | `[PROVEN]` for audited surfaces; `[UNKNOWN]` globally | Directly contradicts any assumption that S5 II already has an SD autoload. |
| `s5ii_os/BOOT_HOOK_FINAL_REPORT.md` | S5 II boot chain: `loader1` → 1,724,928 B stage-1 → app manifest at NAND sector `0x16600` → EL1; load table 8×0x20 B, 7 used, slot 7 reserved; `loader1` is unauthenticated and has no SDHCI references; no boot-time auth found. | `[PROVEN]` | The boot-chain basis for any port. |
| `S5II_BOOT_AND_SERVICE_STUDY.md` | `.UPD` has ECDSA P-256 + AES-CTR per-model/partition; stock SD updater is user-triggered and writes flash; no SD autoload in audited surfaces. | `[PROVEN]` | `.UPD` is not a viable install path. |
| `s5ii_os/SERVICE_COMMAND_AUDIT_2026-11-28.md` | 170-command service table; `mov_test mov rec start raw` is a real RecStart but unreachable over `04DA:2370`; no SD boot hook; no USB host/SSD sink. | `[PROVEN]` | The hidden RAW path is not a shortcut. |
| `s5ii_os/SD_THROUGHPUT_VERDICT.md` | S5 II SD path ~90–110 MB/s; qualified gate 600 Mbps/75 MB/s; V30=30, V60=60, V90=90 MB/s; 1989 Mbps=248.6 MB/s is not SD-usable. | `[PROVEN]` local gates + third-party measurements | The bandwidth ceiling for the port. |
| `s5ii_os/INTERNAL_RAW_SD_BUILD_PLAN.md` | Existing build plan: T0 read-only → T1 volatile RAW tap/packer/DFS → T2 warm-switch survival → T5 hardware NAND programmer → T3 postboot NAND patch → T4 loader1/boot-chain. Risk estimates: T3 10–30% first attempt, 2–5% with donor/programmer; T4 40–70%, 10–20%; T5 5–15% board damage. | `[ESTIMATE]` for risk numbers; `[PROVEN]` for architecture | The best existing plan; this report adds the Magic Lumix precedent and the S9 diff. |
| `S9___V21.bin` (local official firmware) | 172,915,712 B; `MC8259`; 55 partitions; `loader1` 131,072 B encrypted; `program` 46,923,776 B encrypted; `compress_pr` 16,777,216 B encrypted; `boot` 5,632 B all `0xFF`; `dsh_adj` present; `music` absent; merged `lut_data`; `vkizu_data` larger. | `[PROVEN]` — parsed locally with `pana_unpack.py` | No Magic Lumix code; official firmware only. |
| `S5m2_V37.bin` (local official firmware) | 179,207,168 B; `MC8223`; 58 partitions; same `program`/`compress_pr` sizes; `loader1` 131,072 B encrypted; `boot` 5,632 B all `0xFF`; `music`, `grid_data`, `wifi2_info`, separate `lut_data`/`lut2_data`. | `[PROVEN]` — parsed locally | Same core layout, different model-specific partitions. |
| `S5II_MEMORY_MAP.md`, `s5ii_firmware_research.md` | S5 II app region `0x1_1CA3_9000..0x1_1FCD_FFFF`; `program` header at `0x1_0F93_6000` with version `0x0374` and model `0x0157`; `0x5004` model-config path; PWCH RAW tap; SEN/SRO/ISP registers. | `[PROVEN]` | The S5 II-specific addresses a port must use. |

### 2.2 Public evidence

| Source | What it establishes | Confidence | Notes |
|---|---|---|---|
| EOSHD featured article, “Mighty Panasonic S9 gets full frame 48fps in XPAN 6K mode…” (2026-11-19, updated 2026-11-24) | Hook inserted into firmware; runs Magic Lumix from SD automatically at boot; no service mode; S9 FW 2.0, 2.1 to come; S5 II/IIX “very likely” for 6K XPAN 48p. | `[CLAIM]` / `[VERIFIED]` for demo | Primary developer article. |
| EOSHD forum, page 4 (2026-11-19) | “It involves a firmware write, so you are putting your camera’s life in the hands of the developer.” | `[CLAIM]` — direct developer statement | The clearest statement that it is persistent, not RAM-only. |
| EOSHD forum, page 5 (2026-11-24) | “It needs to be an app… talk to the camera via USB to open it up, that’s done only once and then the features get loaded onto an SD card. It doesn’t go via firmware update.” “RAW video is working… 10bit/12bit selectable… full frame 3K downsampled from 6K.” “Latest firmware 2.1 is now working.” | `[CLAIM]` | Resolves the install model. |
| EOSHD forum, page 8 (2026-11-25/26) | 3K RAW clip rates: 2976×1984 76.19 MB/s; 16:9 72.38; 17:9 67.34; 2.35:1 49.63; 65:24 47.02 MB/s. “S9 RAW will be my own format… Mac OS app… BRAW or Cinema DNG.” | `[CLAIM]` | No sample files or independent measurement. |
| EOSHD forum, page 9 (2026-11-27) | “Still on track for this weekend… XPAN 6K 48p, Quake and first version of 3K RAW recording.” | `[CLAIM]` | Release was imminent, not verified as shipped. |
| EOSHD forum, page 1 (2026-11-11) | “It’ll remain closed source for a few months.” “Installing/enabling it for first time is not a neat package yet.” | `[CLAIM]` | Closed-source status. |
| EOSHD profile (2026-11-27) | “I might open source Magic Lumix this weekend.” “Activated via my Magic Lumix app over USB… then everything runs off the card… tied to a particular firmware version.” | `[CLAIM]` | Open-sourcing was floated, not confirmed. |
| L-Rumors roundup (2026-11-11) | “A public build, source package and independently verified shooting-feature unlock have not been established. RAW recording and other suggested additions remain prospective.” | `[VERIFIED]` independent assessment | Contradicts any claim of a verified public release at that date. |
| MirrorlessWorld hack database (checked 2026-11-26) | Magic Lumix: “Developer claim… No verified public release… runs from the card.” | `[VERIFIED]` independent assessment | Same conclusion. |
| DPReview, “The vibe code revolution…” (2026-11-21) | S9 got a 65:24 XPan mode; brick reports exist. | `[VERIFIED]` | Good independent risk context. |
| CineD, “Camera Firmware Hacks Explained” (2026-11-19) | Three install classes: card loader (one-time boot flag), service-mode settings, patched firmware. “Runs from the card” does not mean “cannot hang.” Recovery advice. | `[VERIFIED]` | Generic but directly applicable. |
| Newsshooter / PhotographyBlog S9 specs/review | S9 uses the same 24.2 MP full-frame sensor as S5 II and the same Venus Engine; Panasonic has suggested it is not identical. | `[VERIFIED]` | Exact die/readout differences remain `[UNKNOWN]`. |
| Panasonic S9 manual / specs | Stock S9 6K is 5952×3968 or 5952×3136 at 23.98–29.97p, 200 Mbps HEVC 4:2:0 10-bit; no 48p XPAN; UHS-II V90 supported. | `[PROVEN]` | Establishes the stock baseline the hack extends. |

### 2.3 Claims to discard

| Claim | Why it is unreliable |
|---|---|
| “Magic Lumix verifies 13 firmware signatures and updates 19 temporary RAM values; it survives normal power-switch until battery pull.” (EOSHD forum user `nevercinema`, 2026-11-24) | This is a description of the **S5 Mark I `s5-unlocker`** (FW 2.9, 13 anchors, 19 halfwords, suspend-to-RAM), not Magic Lumix. It contradicts the developer’s own statements that Magic Lumix involves a firmware write and runs from SD at boot. `[UNRELIABLE]` |
| “It is just a RAM patch; battery pull restores stock.” | Contradicted by “It involves a firmware write” and the SD-autoload-at-boot design. RAM-only would not survive a battery pull, which users inevitably do. `[UNRELIABLE]` |
| “Magic Lumix is open source / free.” | No public repo or source was found; the developer says closed source for a few months; a paid app (~$25) was reported. `[UNRELIABLE]` at the time of review. |
| “The S5 II can already do this; it is just model-gated.” | The S5 II has no stock SD autoload, no boot hook, no movie RAW writer, and no sensor mode table. Model-gating alone does not explain the missing code. `[UNRELIABLE]` |

---

## 3. Port feasibility

### 3.1 Shared platform and partitions

| Item | S9 (`MC8259`, FW 2.1) | S5 II (`MC8223`, FW 3.7) | Meaning | Confidence |
|---|---|---|---|---|
| `.UPD` size / partitions | 172,915,712 B / 55 | 179,207,168 B / 58 | Same container family, different model payload | `[PROVEN]` |
| `loader1` | 131,072 B, encrypted | 131,072 B, encrypted | Same boot-stage size; contents not comparable offline | `[PROVEN]` size; `[UNKNOWN]` code |
| `program` | 46,923,776 B, encrypted | 46,923,776 B, encrypted | Same app partition size; not a byte-level match | `[PROVEN]` size; `[UNKNOWN]` code |
| `compress_pr` | 16,777,216 B, encrypted | 16,777,216 B, encrypted | Same compressed-program partition size | `[PROVEN]` |
| Core partition order | Same through `lens_hist` | Same through `lens_hist` | Strong shared boot/layout heritage | `[PROVEN]` |
| Model-specific partitions | `dsh_adj`; no `music`; merged `lut_data`; larger `vkizu_data`; single `wifi_info` (262,144 B); different `postboot*_r` sizes | `music`, `grid_data`; separate `wifi_info` (131,072 B) + `wifi2_info` (262,144 B); separate `lut_data`/`lut2_data`; different `postboot*_r` sizes | Code and resource layout differ; no binary port | `[PROVEN]` |
| Body / thermal / media | Single SD slot; no fan; ~10-min 6K limit | Dual UHS-II SD slots; active fan; ~30-min 6K limit | S5 II is a better sustained host, but that does not supply the missing code | `[VERIFIED]` public specs / local docs |
| Identical plaintext partitions | `boot` all `0xFF`; `kizu_data`, `xtk`, `menu_save`, `pzm_data`, etc. are blank/all-zero | Same | Not evidence of shared code; these are padding/blank | `[PROVEN]` |
| `.UPD` security | ECDSA P-256; AES-CTR per-model/partition | Same | Cross-flashing a modified `.UPD` is cryptographically blocked | `[PROVEN]` |

**Conclusion:** the S9 and S5 II are close enough that the *architecture* ports, but not the *code*. The encrypted `program`/`postboot` partitions differ, and the model-specific app header/feature tables differ. A port needs S5 II-specific addresses and tables, not an S9 binary.

### 3.2 Model gates

| Gate | Evidence | Consequence |
|---|---|---|
| `.UPD` model ID (`MC8223` vs `MC8259`) | `.UPD` header `+0x00C`; local parse | The camera/updater checks the model; a modified S9 `.UPD` will not install on S5 II. `[PROVEN]` |
| ECDSA P-256 + per-model AES-CTR | Local crypto analysis | Any modified `.UPD` fails signature; cross-model decryption is not possible with public data. `[PROVEN]` |
| `program` header model number | S5 II `0x1_0F93_601C = 0x0157` (`MC8223`); version `0x0374`; drives Linux menu model via `0x5004` | S9 has a different compiled-in model header; a port must build S5 II-specific code or patch the header carefully. `[PROVEN]` for S5 II; `[INFERRED]` for S9 |
| Magic Lumix app model/FW check | Developer: tied to a particular firmware version; S9 only | The installer will not “just work” on S5 II; no S5 II support exists. `[CLAIM]` |
| Payload model/FW checks | Unknown; likely | A raw S9 payload on S5 II would likely refuse or crash. `[UNKNOWN]` |

### 3.3 Boot chain differences

| Item | S5 II | S9 | Consequence |
|---|---|---|---|
| Boot ROM → `loader1` | `loader1` at `0x0820_0000`, 128 KiB, unauthenticated | Same size/partition; likely same family | A hook in `loader1` is theoretically possible but highest risk. `[PROVEN]` S5 II; `[INFERRED]` S9 |
| Storage in `loader1` | Cadence NAND at `0x1980_0000`; **no SDHCI**; fixed load table at NAND sector 0 | Unknown; likely same | The stock loader cannot read SD. A boot hook must add SDHCI/FAT code or run later in the app. `[PROVEN]` S5 II; `[UNKNOWN]` S9 |
| Load table | 8 slots × 0x20 B; slots 0–6 used; slot 7 reserved; `loader1` copies slot 0 (1,724,928 B stage-1) | Likely same | Slot 7 is an interesting recovery/research lead, but unproven. `[PROVEN]` S5 II; `[INFERRED]` S9 |
| App manifest | NAND sector `0x16600` → `0x4_2D0E_0000`; skipped on warm resume | Unknown | A boot hook could target the app manifest or app startup instead of `loader1`. `[PROVEN]` S5 II; `[UNKNOWN]` S9 |
| Boot-time auth | None found in `loader1`/stage-1; `.UPD` auth is update-path only | Unknown; likely same | If you can write NAND, a code patch may boot; but writing NAND is the blocker. `[PROVEN]` S5 II; `[UNKNOWN]` S9 |
| Stock SD autoload | None found in `loader1`, 49/49 init scripts, `/etc/fstab`, DFS data paths, 212 USB opcodes | Magic Lumix adds one | S5 II needs a new boot-time SD loader; it does not exist. `[PROVEN]` for audited surfaces; `[UNKNOWN]` globally |
| Working boot hook | None | Magic Lumix hook exists (location undisclosed) | The S9 precedent proves feasibility, not portability. `[CLAIM]` |

**Conclusion:** the S5 II boot chain is well mapped and unauthenticated at the first stages, but it has no SD path and no documented NAND write primitive. A Magic Lumix-style hook on S5 II would require (a) a way to write NAND/EEPROM persistently and (b) a new boot-time SD/FAT loader. Both are missing.

### 3.4 Sensor / ISP differences

| Item | S5 II | S9 | Consequence |
|---|---|---|---|
| Sensor | 24.2 MP full-frame BSI, PDAF; same family as S9 per multiple outlets; Panasonic says not identical | 24.2 MP full-frame BSI, PDAF | Exact readout mode support is `[UNKNOWN]`; the S9 48p proof is encouraging but not conclusive. `[VERIFIED]` family; `[UNKNOWN]` exact die |
| Processor | Socionext Milbeaut M20V `SC2006`, quad A53, T-Kernel + Linux AMP | Same L² family (inferred) | Shared architecture, different firmware. `[PROVEN]` S5 II; `[INFERRED]` S9 |
| Stock 6K 65:24 video | None; 65:24 is stills-only; no 6K 65:24 movie raster | None stock; Magic Lumix adds it | The mode must be created, not enabled from a hidden menu. `[PROVEN]` S5 II |
| Sensor mode table | No IMX410/sensor mode table in `rtdump.bin`; only an AE ISO-gain table | Magic Lumix has one, not public | The missing table is the first write-dependent artifact. `[PROVEN]` absence; `[UNKNOWN]` contents |
| RAW tap | PWCH[0..7] at `0x1600_7000 + ch*0x100`; `PWSAA/PWSAB/PWLSIZE/PWDW`; `ce_imgpipe_sen_pwch_process` rotates rings | Unknown; likely similar | The S5 II tap is proven enough to prototype. `[PROVEN]` layout; `[INFERRED]` ownership |
| RAW encoder/writer | DNG stills encode and ProRes RAW 5.7K records exist; **no movie RAW writer** | Custom 3K lossless RAW writer | A port needs a new movie RAW encoder/writer. `[PROVEN]` absence in S5 II; `[CLAIM]` S9 |
| 6K XPAN 48p | Not stock; sensor-side partial-height readout would be required | Demonstrated | Feasible in principle; needs sensor/SENTOP/P2M/PWCH work. `[INFERRED]` medium |
| 3K RAW | Not stock; requires RAW tap + codec + writer | Demonstrated at 24p | Feasible in principle; the hard part is the codec/writer, not the tap. `[INFERRED]` medium-high |

### 3.5 SD bandwidth math

| Mode | Pixels/frame | 12-bit raw MB/s | Lossless ratio needed for 75 MB/s | SD verdict |
|---|---:|---:|---:|---|
| 1080p 24p | 2.07 MP | 74.6 | 1.0× (uncompressed) | V90-safe; good first proof |
| 2K 24p | 2.21 MP | 79.6 | 1.06× | V90-safe |
| 3K 3:2 24p | 5.91 MP | 212.7 | 2.8× | V90-safe at the developer’s 76 MB/s (2.8:1) |
| 3K 65:24 24p | 3.27 MP | 117.7 | 1.6× | V60/V90; developer measured 47 MB/s |
| 3K 3:2 48p | 5.91 MP | 425.3 | 5.7× | Above guaranteed V90; marginal |
| 6K 65:24 48p | 13.08 MP | 941.6 | 12.6× | Not SD-feasible as RAW |
| 6K XPAN 48p HEVC 200 Mbps | — | 25 MB/s | — | V30-safe as compressed video |

**Notes:**
- S5 II measured in-camera SD path: **~90–110 MB/s**; qualified gate 600 Mbps/75 MB/s; V90 guarantees 90 MB/s, not 250 MB/s.
- 3K 3:2 24p at 76 MB/s is just above the 75 MB/s qualified gate; a V90 card is required. 3K 65:24 at 47 MB/s needs V60 by the camera’s speed-class logic; a V30 card may work in practice but is outside its guarantee.
- 6K RAW 48p is not a “compression tuning” problem; it is roughly an order of magnitude beyond the SD path.
- 6K XPAN 48p as HEVC is bandwidth-trivial; the problem is the sensor readout mode, not the card.

### 3.6 Port scorecard

| Target | Feasibility | Why | Confidence |
|---|---|---|---|
| **6K XPAN 48p compressed video** | **Medium** | S9 precedent; same sensor family; S5 II has fan and dual UHS-II; needs sensor partial-height mode + SENTOP/P2M/PWCH timing + stock encoder. | `[INFERRED]` |
| **3K 24p 10/12-bit lossless RAW to SD** | **Medium-high** | S5 II PWCH RAW tap, DFS writer, CPU/RAM; needs a custom lossless codec and container. 47–76 MB/s fits V90. | `[INFERRED]` |
| **3K 48p RAW** | **Low-medium** | 94–152 MB/s; needs >4.5:1 lossless and a V90+ card; developer has not tested >24p RAW. | `[INFERRED]` |
| **6K 48p RAW** | **Very low** | ~900 MB/s uncompressed; even 10:1 is ~94 MB/s; not a practical SD path. | `[INFERRED]` / arithmetic |
| **Persistent boot autoload (Magic Lumix-style)** | **Low near-term** | No documented S5 II NAND write primitive; no recovery; needs a new SDHCI/FAT boot loader. | `[PROVEN]` missing pieces |
| **Binary port of Magic Lumix** | **Not feasible** | Closed source, S9-specific, no public binary/source, encrypted model-specific firmware. | `[PROVEN]` |

---

## 4. Available vs missing artifacts

### 4.1 Available

| Artifact | What it gives | Status |
|---|---|---|
| `S5m2_V37.bin` (`MC8223`, FW 3.7) | Official firmware container, partition table, encrypted payloads | `[PROVEN]` |
| `S5m2XV27.bin` (`MC8223X`) | IIX comparison for model/feature gates | `[PROVEN]` |
| `S9___V21.bin` (`MC8259`, FW 2.1) | Official S9 container/partition table; no Magic Lumix code | `[PROVEN]` |
| S5 II live dumps (`rtdump.bin`, `loader1`, `SVCWIN.BIN`, rootfs1/2, `sdd.ko`, SEN/ISP/app spans) | Boot chain, app code, service commands, SD driver, RAW tap, model header | `[PROVEN]` |
| S5 II memory map / DTB / partition map | Addresses, MMIO bases, model/config paths | `[PROVEN]` |
| Volatile Service-Mode code execution (Doom loader, H1 op `0x66` + cave) | A way to run a payload without flash | `[PROVEN]` live |
| H1/H2/H3 hook sites | Runtime hook candidates; H2 may survive a normal switch | `[PROVEN]` site; `[UNKNOWN]` survival |
| DFS ABI / `sdd.ko` / SD throughput data | File writer and card limits | `[PROVEN]` |
| PWCH RAW tap | Bayer frame source for a custom recorder | `[PROVEN]` layout; `[INFERRED]` ownership |
| DNG stills encoder, ProRes RAW 5.7K records | Reusable encode knowledge / possible lower-res RAW path | `[PROVEN]` code; `[UNKNOWN]` movie acceptance |
| `pana_unpack.py`, `fwscan.py`, disassembly/tooling | Offline container and code analysis | `[PROVEN]` |

### 4.2 Missing

| Artifact | Why it matters | Status |
|---|---|---|
| S9 live/decrypted `loader1`, `program`, `postboot`, rootfs | Without it, no code-level diff of the Magic Lumix hook; only the encrypted container is available | `[UNKNOWN]` |
| S9 sensor mode table / S9 `ce_sensorctrl` data | The 6K XPAN 48p mode is the key missing sensor artifact | `[UNKNOWN]` |
| Magic Lumix installer/binary/source | No code to port; only a behavioural claim | `[UNKNOWN]` / closed |
| Magic Lumix custom RAW format spec / converter | Needed to read the 3K RAW files; developer says Mac app later | `[UNKNOWN]` |
| S5 II boot-time SD/FAT loader | No stock SD autoload; a hook must add one | `[PROVEN]` missing |
| S5 II NAND write/erase primitive | Required for persistent install; service table has EEPROM writes but no proven NAND code write | `[PROVEN]` missing for audited surfaces; `[UNKNOWN]` globally |
| S5 II recovery path (NAND dump/restore, mask ROM) | Required before any persistent write; no documented way back from a brick | `[UNKNOWN]` |
| S5 II movie RAW writer/lossless codec | Required for custom RAW; no movie RAW writer in stock code | `[PROVEN]` missing |
| Independent Magic Lumix samples/measurements | All 3K RAW/XPAN specs are developer claims | `[UNKNOWN]` |
| S5 II Magic Lumix build | Does not exist; S5 II is roadmap only | `[PROVEN]` |

### 4.3 Open source or binary/claim?

**Closed source / commercial claim.** The developer says it will remain closed source for a few months; a paid app (~$25) was reported; no GitHub repository was found. A later post floats open-sourcing “this weekend,” but that is unconfirmed. L-Rumors and MirrorlessWorld both classify it as a developer claim with no verified public build/source. Therefore:

- There is **no code to port** at the time of review.
- The precedent gives **architecture and feasibility evidence**, not an implementation.
- Any S5 II work is a clean-room build using local S5 II reverse-engineering.

---

## 5. Required writes

| Write target | What would be written | Persistence | Needed for | Risk | Status |
|---|---|---|---|---|---|
| **SD card** | Magic Lumix-style payload, custom encoder, LUTs, media files | Persistent on card; safe | All custom features | Low; card corruption possible on failed write | Allowed; use a disposable card and image it first |
| **DRAM** | Payload code, frame buffers, tables | Volatile; battery pull clears; normal switch may preserve | Volatile prototype | Hang/crash; no permanent brick | Existing H1/op `0x66` path |
| **Sensor registers** | IMX410-class Y window/frame length, SENTOP/P2M/PWCH timing | Volatile | 6K XPAN 48p | High: sensor hang, artifacts, thermal; watchdog/restore required | Not executed; write class 5 |
| **ISP/PWCH/encoder registers** | RAW tap ring, geometry, encoder config | Volatile | 3K RAW / XPAN | Medium-high: pipeline hang, corrupt frames | Not executed |
| **NAND `program`/postboot** | Small hook/stub for boot-time SD autoload | Persistent | Magic Lumix-style boot | High: boot hang; Service Mode may survive if app-region only | No proven write primitive or recovery |
| **NAND `loader1`/boot header/load table** | Boot-chain patch | Persistent | Earliest autoload | Very high: brick; no documented recovery | T4 |
| **EEPROM `eep_ow`/`eep_fix`** | Boot flag/model config | Persistent | Possible boot flag / model gate | High: calibration/model corruption | Service table has `write_ow`/`write_fix`/`write_rom`, but reachability/effect unproven |
| **`.UPD` package** | Modified official firmware | Persistent | Full custom firmware | Cryptographically blocked (ECDSA/AES) | Blocked |
| **USB installer** | Host-side app writing camera firmware | Persistent | One-time install | Power loss during write can brick | Charged battery/UPS; donor body |

**Important distinction:** “persistent write” in the user’s goal can mean persistent **SD artifacts** (safe) or persistent **camera firmware** (high risk). Magic Lumix uses both: a firmware hook plus an SD payload. The SD part is not the dangerous part; the firmware write is.

---

## 6. Risks

| Risk | Severity | Evidence | Mitigation |
|---|---|---|---|
| **Brick from a bad boot/NAND write** | **Critical** | No documented NAND recovery; mask ROM unknown; developer: “officially no known way back from a brick yet”; “if you start to mod the bootloader and make firmware writes, a bug there can be fatal.” Local estimates: T3 10–30% first attempt, 2–5% with donor/programmer; T4 40–70%, 10–20%. | Use a donor body, hardware NAND backup/restore, T3 (postboot) before T4 (`loader1`). The hardware programmer step (T5) itself carries a ~5–15% board-damage estimate. |
| **Power loss during USB firmware install** | **Critical** | Firmware write is one-time; interrupted write can leave a non-booting body. | Fully charged battery or dummy battery/UPS; no hubs; verify write/readback; keep stock firmware. |
| **Closed-source, unauditable code** | **High** | Magic Lumix is closed; developer says “not 100% reliable”; AI-generated code risk. | Closed source. |
| **Firmware/version lock** | **High** | Magic Lumix tied to S9 FW 2.1; Panasonic updates may block; no downgrade. | FW 3.7 baseline; archive official firmware. |
| **SD card too slow / gate rejection** | **Medium-high** | S5 II ~90–110 MB/s; V90=90 MB/s; 3K 3:2 76 MB/s; 3K 48p 94–152 MB/s; 6K RAW ~900 MB/s. | Use UHS-II V90 for 3K 3:2; V60+ for 65:24; never assume V30 for >30 MB/s; test with synthetic writes. |
| **Thermal / long-take instability** | **Medium-high** | S9 has 10-min 6K limit and no fan; S5 II has a fan and 30-min 6K limit; 48p increases heat. | Test 10–30 min takes; monitor thermal warnings; use external power; stop on artifacts. |
| **SD corruption / partial file** | **Medium** | Recorder backpressure then `Layer Stop!!!`; partial file may lack `moov`; no preallocation. | Image card before; use disposable card; keep a second card; validate files offline. |
| **Model/FW mismatch crash** | **Medium-high** | S9 payload/FW is model-specific; S5 II addresses/tables differ. | Build S5 II-specific payload with model/FW checks. |
| **Supply/continuity** | **Medium** | Closed-source project may change/disappear; paid app; no source. | Keep offline copies of installer, payload, official firmware, and notes. |

---

## 7. Concrete port plan

### Stage 0 — read-only diff and gate work (no writes)

**Goal:** determine whether a code-level port is possible, and whether a persistent install is even reachable.

1. **Acquire an S9 live/decrypted dump.** The local `S9___V21.bin` is encrypted. Without an S9 live DRAM dump or decrypted `program`/`loader1`, there is no code-level diff. Options:
   - S9 donor in Service Mode with a read primitive (if one exists);
   - hardware NAND dump;
   - a disclosed Magic Lumix installer analysis (not public).
2. **Compare the boot/app chain:** S9 `loader1` vs S5 II `loader1`; S9 `program` header model/version vs S5 II `0x1_0F93_6000` (`0x0374`, `0x0157`); app manifest/load table; rootfs init.
3. **Compare the feature tables:** sensor mode table, `ce_sensorctrl` VD entries, P2M/PWCH geometry, RAW use cases, quality/encoder rows. Use the schema in `XPAN_RAW_FINAL_REPORT.md` §6.2.
4. **Audit the S5 II write surface:** service command table (`write_ow`, `write_fix`, `write_rom`, `eb/ew/ed/eq`), USB `usbd`/`ua`/`ua_p2`, `cam.fcgi`, `nvmd.ko`, `mtd-utils`. Look for a NAND erase/write path or a Linux-side code-exec vulnerability. This is read-only static analysis; no commands.
5. **Audit recovery:** mask ROM behavior, NAND layout, OOB, hardware programmer options, Service Mode survival. Determine whether a full NAND dump/restore is possible.
6. **Build a model/FW gate map:** `MC8223`/`MC8259`, `0x0157`/S9 model number, `.UPD` model ID, per-model keys, `program` header checks.

**Gate 0:** if there is no S9 plaintext and no NAND write/restore path, the work so far ends at the volatile prototype.

**Effort (estimate):** ~2–4 weeks. **Risk:** zero camera writes.

### Stage 1 — volatile prototype (no flash, battery-pull recovery)

**Goal:** prove the full RAW-to-SD chain and the XPAN sensor mode without any persistent write.

Use the existing Service-Mode volatile path (H1 op `0x66` + cave / Doom loader). The camera runs a payload in DRAM; battery pull restores stock.

1. **SD baseline:** synthetic DFS writes; measure 90–110 MB/s; verify V90/V60 cards; image cards before use.
2. **RAW tap:** attach to the PWCH ring; capture one Bayer frame; save to SD; validate raster, bit depth, Bayer pattern, stride, and cache coherence.
3. **1080p/2K uncompressed RAW:** pack 12-bit, write 1080p 24p (74.6 MB/s) or 2K 24p (79.6 MB/s); validate file/frame count. This is the safest first proof.
4. **3K 24p lossless RAW:** implement a simple lossless codec (DPCM+Rice or fixed-rate block); target 47–76 MB/s; test 3:2, 16:9, 17:9, 2.35:1, 65:24; validate bit depth (10/12-bit selectable).
5. **XPAN sensor mode:** first 5952×2198 at 24/25/30p; then 48p. Synchronize SENTOP `VHSET/SGSET/SGVADR/CHOUTCTL/SENDWCTL`, P2M `PTRMV/PTRMVW`, PWCH `PWLSIZE/PWDSA*`; use a watchdog and restore. Measure cadence, unique frames, artifacts, thermal.
6. **6K XPAN 48p compressed video:** use the stock HEVC encoder with the new sensor mode; measure bitrate, duration, card, thermal. This is not RAW; keep it a separate track.

**Gate 1:** 10 s+ continuous 1080p/2K RAW; 3K 24p RAW at ≥47 MB/s with no dropped frames; 6K XPAN 48p compressed clip; clean restore after each run. If 3K 24p cannot sustain, fall back to 2K/1080p.

**Effort (estimate):** ~4–8 weeks. **Risk:** hang/crash; no permanent brick if no flash writes.

### Stage 2 — persistent install prototype (only with recovery)

**Goal:** Magic Lumix-style boot autoload on a **donor** body.

**Preconditions (hard gates):**
1. Proven NAND write/erase/readback primitive (10 cycles + power loss) on a disposable partition.
2. Full NAND dump/restore with OOB, two independent dumps, hardware programmer.
3. Verified stock-mode scratch memory region for the recorder (the 180 MiB video ring is idle in Service Mode but active in stock recording).
4. A recovery path that preserves Service Mode.

**Design:**
- Prefer **T3**: patch a non-Service-Mode postboot module or app-region entry with a 4-byte branch + ~200-byte stub; the stub chain-loads a recorder/payload from SD. Leaves Service Mode recovery intact.
- **T4** (`loader1`/boot header/load table) has the highest brick risk.
- Implement a boot-time SD/FAT loader. Options: reuse stock DFS if it is up at the hook point; use the native FAT path; or write a minimal SDHCI/FAT driver. This is a major missing artifact.
- Add model/FW checks (`MC8223`, FW 3.7) and a checksum/signature on the SD payload.
- Add a “no card / invalid payload → stock boot” fallback.

**Gate 2:** recover a deliberately corrupted hook on a donor; if recovery fails, the work ends there.

**Effort (estimate):** ~2–6 weeks after Stage 1. **Risk:** 10–30% brick first attempt; 2–5% with donor/programmer (local estimate).

### Stage 3 — recovery and productization

1. **Recovery:** hardware NAND backup/restore, Service Mode re-entry, stock firmware re-flash, documented uninstall.
2. **Installer:** USB app with model/FW check, battery/power check, backup, write, verify, rollback; no official `.UPD` modification.
3. **Validation:** long takes (10–30 min), thermal, card matrix (V60/V90), playback, metadata, converter, power loss.
4. **Optional:** 3K 48p RAW (only if codec/card headroom is proven); 6K RAW is out of scope for SD.

**Effort (estimate):** ~4–8 weeks. **Risk:** medium; productization is where regressions and support burden appear.

---

## 8. Recommendation

**Plan:**
- Stage 0 read-only diff and write-surface audit.
- Stage 1 volatile prototype: 1080p/2K RAW first, then 3K 24p lossless RAW; 6K XPAN 48p compressed video as a separate track.
- Use a disposable SD card and a donor body for anything beyond volatile.

**Limits:**
- S9 firmware and Magic Lumix payloads are built for a different model.
- Modified `.UPD` packages are blocked by ECDSA/AES.
- There is no proven NAND restore for `loader1`/boot header patches.
- 6K RAW to SD: the bandwidth is not there.
- “Runs from SD” does not mean “no firmware write”; the S9 precedent explicitly involves a firmware write.

**Most likely deliverable:** a volatile, service-mode-launched **3K 24p 10/12-bit lossless RAW** recorder and a **6K XPAN 48p compressed video** mode on the S5 II, with no persistent firmware change. Persistent boot autoload would be a separate project.

---

## 9. Sources

### Local

- `s5ii_firmware_research(1).md`
- `s5ii_firmware_research.md`
- `s5ii_dual_track_plan.md`
- `s5ii_os/XPAN_RAW_FINAL_REPORT.md`
- `s5ii_os/READONLY_DUMPS_2026-11-28.md`
- `s5ii_os/BOOT_HOOK_STATUS.md`
- `s5ii_os/BOOT_HOOK_FINAL_REPORT.md`
- `S5II_BOOT_AND_SERVICE_STUDY.md`
- `s5ii_os/SERVICE_COMMAND_AUDIT_2026-11-28.md`
- `s5ii_os/SD_THROUGHPUT_VERDICT.md`
- `s5ii_os/INTERNAL_RAW_SD_BUILD_PLAN.md`
- `s5ii_os/FINAL_VERDICT_2026-11-28.md`
- `S5II_MEMORY_MAP.md`
- `S5m2_V37.bin`, `S9___V21.bin`

### Public

- EOSHD featured article: https://eoshd.com/featured/mighty-panasonic-s9-gets-full-frame-48fps-in-xpan-6k-mode-with-magic-lumix-hack/
- EOSHD forum thread: https://www.eoshd.com/comments/topic/90652-magic-lumix-panasonic-s9-and-gx80-officially-hacked/
- EOSHD forum page 4 (firmware write quote): https://www.eoshd.com/comments/topic/90652-magic-lumix-panasonic-s9-and-gx80-officially-hacked/page/4/
- EOSHD forum page 5 (10/12-bit, one-time USB): https://www.eoshd.com/comments/topic/90652-magic-lumix-panasonic-s9-and-gx80-officially-hacked/page/5/
- EOSHD forum page 8 (3K RAW rates): https://www.eoshd.com/comments/topic/90652-magic-lumix-panasonic-s9-and-gx80-officially-hacked/page/8/
- EOSHD forum page 9 (3K RAW release): https://www.eoshd.com/comments/topic/90652-magic-lumix-panasonic-s9-and-gx80-officially-hacked/page/9/
- L-Rumors roundup: https://l-rumors.com/here-is-the-full-list-of-all-sigma-and-panasonic-hack-projects/
- MirrorlessWorld hacks database: https://mirrorlessworld.com/hacks.php
- DPReview, “The vibe code revolution”: https://www.dpreview.com/articles/the-vibe-code-revolution-ai-hackers-are-rewriting-what-your-camera-can-do/
- CineD, “Camera Firmware Hacks Explained”: https://www.cined.com/how-camera-firmware-hacks-work-risks-recovery-explained/
- Panasonic S9 specs/manual: https://panasonic.com/au/consumer/lumix-cameras-video-cameras/lumix-cameras/lumix-s-cameras/dc-s9kgn.specs.html
- Newsshooter S9: https://www.newsshooter.com/2024/05/22/panasonic-lumix-s9/
- PhotographyBlog S9 vs S5 II: https://photographyblog.com/articles/panasonic_lumix_s9_vs_panasonic_lumix_s5_ii_which_is_better

---

*No camera was contacted. No USB, PTP, service command, recording action, flash, EEPROM, sensor, or boot-chain write was performed. No repo files were modified.*

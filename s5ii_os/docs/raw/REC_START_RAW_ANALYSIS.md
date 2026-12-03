# `mov_test mov rec start raw` — what it is and what it is not

**Date:** 2026-11-28  
**Scope:** read-only static analysis of `rtdump.bin` and `SVCWIN.BIN`. No camera, USB, PTP, service command, recording action, flash, EEPROM, sensor, or boot-chain write was performed.

**Artifacts:**
- `dumps/full_ram_dump_261MB_2026-11-28/rtdump.bin` — SHA-256 `b38ad07a5566b1ac523efb3ba98084da14d4e12da4cabe015d27d03acf1e44d2`
- `evidence/readonly_dumps_2026-11-28/SVCWIN.BIN` — SHA-256 `4545c38203330bb7b8632cc1cdc595c346dcd80bc2fe3f06bd592d4553429ab0` (patched cave only)

---

## 0. Bottom line

`mov_test mov rec start raw` is a **real recorder-start request**, not a log-only test.

It is also **not** a shortcut to the four 5.7K ProRes RAW 16-bit modes. The `raw` token is hard-coded to recorder mode **`0x3E5`**, a different RAW-class mode (1989 Mbps, 29.97p, profile `0x42`). It bypasses the normal quality whitelist and the `w2 > 4` media gate because it calls `RecStart` directly with a recorder mode, but it still has to pass the recorder's own acceptance checks, encoder/resource checks, and file-sink selection.

**Three independent blockers make it non-viable on the S5 II:**

1. **Transport:** `mov_test` is not reachable over `04DA:2370` as-is; that link is FunctionFS vendor ops, not a text shell.
2. **Descriptor:** the `raw` branch leaves `mode+0x90` (codec type) at 0, so the event handler takes the default codec path, not the explicit RAW branch.
3. **Medium:** 1989 Mbps = 248.6 MB/s, far above the S5 II SD path (~90–110 MB/s); the S5 II has no USB DFS sink.

What it can prove, if it works:

- the hidden path reaches a real `RecStart`, not a UI/log stub;
- the recorder's acceptance/rejection behavior for a RAW-tagged mode request can be observed — but the codec field is 0, so it may take the generic path rather than the RAW branch;
- the event-4 handler and downstream state machine can be probed.

What it cannot prove by itself:

- that the four `*_5_7k_raw_16bit`-named quality IDs (`0x0157/0x0158/0x015D/0x0160`) are usable;
- that the ProRes RAW muxer produces a valid `aprn`/`aprh` track;
- that 5.7K 16-bit, 6K open-gate, 48/60 fps, or XPAN work (the 16-bit label is a service-name match, not a proven encoded bit depth);
- that a usable clip can be sustained: **1989 Mbps is 248.6 MB/s, far above the S5 II SD path (~90–110 MB/s).** The SD test is a recorder-acceptance probe, not a recording path.

The exact raster of mode `0x3E5` is **contested between two independent tracks**:

- One track favors **C4K/UHD-class RAW 12-bit**: the six-member family includes 59.94/50p and structurally matches the SVCWIN `prores_*_c4k_raw_12bit` names.
- The other favors **5.7K-class RAW 12-bit**: 1989 Mbps is 95.8% of the 5.7K 16-bit 29.97p value scaled to 12-bit (2077 Mbps), while C4K 12-bit at the named 972 Mbps would be far lower.

The C4K/UHD family match is the better structural evidence; the 5.7K bitrate match is the better arithmetic evidence. **Do not rely on the raster.** Treat it as `C4K/UHD-class or 5.7K-class, exact raster unresolved` until a mode→raster table or live test settles it.

---

## 1. The command tree

`mov_test` is a command in the **HJ Shell v0.02** factory/service text console. The 170-entry table at `0x1_1FD21298` is referenced only from the shell module (`0x1_1D11FC08`, `0x1_1D120280`), not from the USB PTP opcode dispatch. The shell has `xmodem`, `script`, `keytest`, `ls`, `echo`, `wait`, and a test-console menu. The exact physical transport used to reach the shell (UART vs USB CDC) is not proven by the strings, but it is a shell command, not a PTP property.

Handler:

```text
handler: 0x1_1D204210
argv[0] = "mov_test"
```

It prints its arguments, rejects anything whose second token is not `mov`, then tail-branches with `argc-2` and `&argv[2]`:

```text
0x1_1D204210  mov_test handler
0x1_1D2042DC  b 0x1_1D2008C0
```

Inside `0x1_1D2008C0` the effective argv is:

```text
argv[0] = "rec"
argv[1] = "start" | "stop" | "pause" | ...
argv[2] = "qfhd60mov" | "qfhd60mp4" | "prores" | "prores_c4k" | "raw" | ...
```

The `rec start` branch first builds a zeroed `0xE8`-byte mode struct and a second parameter struct, then compares `argv[2]` against a chain of mode tokens. The relevant comparisons:

| Token | Comparison site | Mode written | Mode-table row | Bitrate | Codec tag |
|---|---|---:|---:|---:|---:|---|
| `qfhd60mov` | `0x1_1D200B40` | `0x2CF` | 192 | 150 Mbps | `PDA` |
| `qfhd60mp4` | `0x1_1D20118C` | `0x29A` | 139 | 150 Mbps | `ODA` |
| `prores` | `0x1_1D2023B4` | `0x3F7` | 484 | 663 Mbps | `RGU` |
| `prores_c4k` | `0x1_1D202A44` | `0x3DF` | 460 | 648 Mbps | `RFU` |
| **`raw`** | **`0x1_1D202C34`** | **`0x3E5`** | **466** | **1989 Mbps** | **`RGC`** (see note) |

At the `raw` branch:

```text
0x1D202C34  ldr  x1, [x0, #0xc38]   ; "raw"
0x1D202C38  ldr  x0, [x20, #0x10]   ; argv[2]
0x1D202C3C  bl   0x1CA36BBC         ; strcmp
0x1D202C40  cbnz w0, 0x1D202E88     ; not "raw"
0x1D202C44  mov  w0, #0x3e5
0x1D202C48  str  w0, [sp, #0xa0]    ; mode struct +0x00
0x1D202C4C  adrp x0, 0x1D203000
0x1D202C50  ldr  q0, [x0, #0xc00]
0x1D202C54  str  q0, [sp, #0x120]   ; default fields
0x1D202C58  b    0x1D200B68         ; common RecStart tail
```

The string is at `0x1_1DF1DA28` (`"raw"`). The comparison is exact; no extra arguments are required.

### 1.1 Reachability: NO-GO over the current USB link

`mov_test` is an HJ Shell command, not a USB PTP property. The 170-entry table is referenced only from the shell module (`0x1_1D11FC08`, `0x1_1D120280`); `mov_test`'s handler `0x1_1D204210` is not referenced by the 04DA:2370 service dispatcher.

`04DA:2370` is a **FunctionFS vendor interface** (`ff/a0/b0`, OUT `0x01`, BULK-IN `0x81`, INT-IN `0x82`), not CDC-ACM. `usbd` contains CDC-ACM code and `/dev/ttyGS` strings, but the observed service interface is FFS, and there is no getty on the Linux side. The shell parser uses an RTOS-internal ring-buffer console; its physical UART/CDC binding is **not identified**. Sending ASCII into the FFS bulk endpoint is an unvalidated guess.

**Consequence:** the recording test cannot be sent through the current USB link as-is. Gate S is **closed** until a real HJ Shell prompt is demonstrated on an identified transport. If the only host-visible channel remains 04DA:2370 FFS/vendor ops, `mov_test` is unreachable.

**Tag note:** the mode table stores the bytes `52 47 43 00` (`RGC\0`). Read as a little-endian u32 it is `0x00434752`; read as the low 24 bits in big-endian order it prints `CGR`. The service audit uses `CGR`; this report uses the in-memory bytes `RGC` and notes the equivalence. The writer's on-disk byte order is not proven.

The `RecStart` tail:

```text
0x1D200B68  add  x2, sp, #0x80      ; params/context struct
0x1D200B6C  mov  x1, x22            ; 0xE8-byte mode struct at sp+0xa0
0x1D200B70  ldr  x0, [x23, #0xbd0]  ; recorder global
0x1D200B74  bl   0x1CE509F0         ; RecStart wrapper
```

The third argument is a context struct whose first pointer is the logging callback `0x1_1D2005E0`. That callback prints recorder event IDs (`0x227..0x259`); it is not a file path.

---

## 2. What mode `0x3E5` actually is

The recorder/encoder mode table is at:

```text
base:  0x1_1E6C47D0
rows:  650
stride: 0x3C (60 bytes)
row 466: 0x1_1E6CB508
```

Row 466 bytes:

```text
e5 03 00 00  0a 00 00 00  03 00 00 00  10 00 00 00
04 00 00 00  05 00 00 00  40 bb 8d 76  02 00 00 00
0b 00 00 00  01 00 00 00  00 00 00 00  6b 30 00 00
6b 30 00 00  52 47 43 00  42 00 00 00
```

Decoded as 15 little-endian u32 words:

```text
[0x3E5, 0xA, 0x3, 0x10, 0x4, 0x5, 0x768DBB40, 0x2,
 0xB, 0x1, 0x0, 0x306B, 0x306B, 0x00434752, 0x42]
```

| Offset | Value | Meaning |
|---:|---:|---|
| `+0x00` | `0x3E5` | recorder mode ID |
| `+0x04` | `0xA` | codec family: RAW (`10`) |
| `+0x08` | `3` | frame-rate code: 29.97p |
| `+0x0C` | `0x10` | constant |
| `+0x10` | `4` | constant |
| `+0x14` | `5` | RAW sub-class (`4` includes the four `*_5_7k_raw_16bit` rows **and** a smaller-raster family; `5` = the adjacent RAW sub-family; exact semantics unresolved) |
| `+0x18` | `0x768DBB40` | 1,989,000,000 bit/s = **1989 Mbps** |
| `+0x1C` | `2` | constant |
| `+0x20` | `0xB` | constant |
| `+0x24` | `1` | constant |
| `+0x28` | `0` | constant |
| `+0x2C` | `0x306B` | constant/line parameter |
| `+0x30` | `0x306B` | constant/line parameter |
| `+0x34` | `52 47 43 00` | tag bytes `RGC\0`; as a big-endian fourCC this prints `CGR` |
| `+0x38` | `0x42` | RAW profile, same as the four 5.7K RAW rows |

**Field-semantics caveat:** the row has `+0x10 = 4` and `+0x14 = 5`. Earlier reports call this “class 5”; the model audit calls it “class 4 / sub-class 5.” Which byte is the class and which is the bit-depth/profile sub-field is unresolved. Use **“RAW-class”** rather than relying on the class number.

### 2.1 It is not one of the four `*_5_7k_raw_16bit` records

The four master quality records are 40-byte records in the table at `0x1_0FA4ECE0`:

| Master ID | Master VA | Bitrate | `w2` | `w3` fps | `w8` | `w9` | Encoder row |
|---:|---|---:|---:|---:|---:|---:|---:|
| `0x0157` | `0x1_0FA52110` | 2769 | `0xA` | 3 | 3 | 2 | 412 (`0x3AF`) |
| `0x0158` | `0x1_0FA52138` | 2215 | `0xA` | 0 | 3 | 2 | 414 (`0x3B1`) |
| `0x015D` | `0x1_0FA52200` | 2310 | `0xA` | 2 | 3 | 2 | 413 (`0x3B0`) |
| `0x0160` | `0x1_0FA52278` | 2217 | `0xA` | 1 | 3 | 2 | 415 (`0x3B2`) |

The corresponding encoder rows are class `+0x14 = 4`, profile `+0x38 = 0x42`, tags `RDE/RDF/RDG/RDH`. Their exact bitrates match the SVCWIN quality names:

```text
prores_30p_2769mbps_5_7k_raw_16bit
prores_24p_2215mbps_5_7k_raw_16bit
prores_25p_2310mbps_5_7k_raw_16bit
prores_c24p_2217mbps_5_7k_raw_16bit
```

Mode `0x3E5` has bitrate 1989, class 5, tag `RGC`. It is a **different RAW mode**, not one of those four.

**Bit-depth caveat:** the `5_7k_raw_16bit` label comes from the SVCWIN menu names. The project's master-table decoder labels the same bytes `6k_5.9k_open_gate`, `prores_raw_hq_12bit`, and `12bit_raw`. No encoded bit depth or raster is proven; the four IDs are a **bitrate/frame-rate/name match**, not a measured 16-bit fact. Reconcile `master_459.csv`/`rtdump_gate.py` labels before using "5.7K 16-bit" as a premise.

### 2.2 What the 1989 Mbps family suggests

Rows 464–469 are a coherent class-5 family:

| Row | ID | Bitrate | FPS code | Tag |
|---:|---:|---:|---:|---|
| 464 | `0x3E3` | 3977 | 4 | `RGA` |
| 465 | `0x3E4` | 3318 | 16 | `RGB` |
| **466** | **`0x3E5`** | **1989** | **3** | **`RGC`** |
| 467 | `0x3E6` | 1659 | 7 | `RGD` |
| 468 | `0x3E7` | 1591 | 0 | `RGE` |
| 469 | `0x3E8` | 1591 | 11 | `RGF` |

The bitrates scale with frame rate: 3977 (59.94p), 3318 (50p), 1989 (29.97p), 1659 (25p), 1591 (23.98/24p). That is six mode variants / five distinct bitrate points (23.98 and 24 share 1591).

The next rows 470–475 are the same pattern at lower bitrates (2652/2212/1326/1106/1061), i.e. a second, smaller raster.

Two interpretations fit the numbers:

1. **5.7K 12-bit** — 1989 is ~72% of the 5.7K 16-bit 29.97p value (2769), close to 12/16 = 75%.
2. **C4K 12-bit** — the S5 IIX's named internal RAW is C4K 12-bit; 1989 would be a high-quality C4K variant.

The 59.94p row being ~2× the 29.97p row is consistent with a single raster at multiple frame rates, but it does not settle 5.7K vs C4K. The exact raster is **not proven** from the 60-byte row; it needs a live test or a separate mode→raster table.

A second independent trace reaches a different emphasis: it maps `0x3E5` to the **5.7K-class `5728x3024` ProRes RAW group**, with the closest name `RCP_MODE_5728x3024_PRORES_RAW_23p` (medium confidence), and explicitly rules out C4K. The disagreement is instructive:

- the RCP `5728x3024` RAW group has four members (23/24/29/25p), while `0x3E5` sits in a six-member family that includes 59.94/50p;
- the six-member family is a better structural match for the C4K/UHD groups, which have 59.94/50p members;
- the 1989 Mbps value is lower than the 5.7K 16-bit 29.97p value (2769), which is consistent with either 5.7K 12-bit or a high-quality C4K variant.

The safe conclusion is **C4K/UHD-class or 5.7K-class RAW, exact raster unresolved**. The six-member 59.94/50p family structurally matches the C4K 12-bit names; the 1989 Mbps value also fits a 5.7K 12-bit variant. The exact raster is not encoded in the mode row; a live test or a mode→raster table would settle it.

---

## 2.3 SD throughput: the 1989 Mbps mode is not sustainable on this body

This is the most important practical result.

```text
1989 Mbps / 8 = 248.6 MB/s
2769 Mbps / 8 = 346.1 MB/s
2217 Mbps / 8 = 277.1 MB/s
```

The firmware's normal media path already encodes the limit:

- `0x1_1D06_4EE0` returns true for MOV and `mbps > 799`, and its five callers require `[0x1_1608_CBE0 + 0x6BF5] == 1` (USB-SSD active). With `+0x6BF5 == 0`, they clear the SD slots and block recording. `[PROVEN]`
- The SD speed-class gate only knows V30/V60/V90: 200 Mbps requires V30, 400 Mbps requires V60, 600 Mbps requires V90 (`vspeed > 89`). There is no higher SD class in the path. `[PROVEN]`
- V90 is a **minimum sustained 90 MB/s** guarantee, not 250 MB/s. `[PROVEN standard]`
- The recording slot is driven by `sdd.ko`, which implements UHS-II (ch1/ch2 at `0x19820000`/`0x19828000` and `0x19824000`/`0x1982C000`). The DTB `mmc0@19830000` / `sd-uhs-sdr25` node is a **separate controller**, not the slot. UHS-I SDR104 is ~100 MB/s; UHS-II is 312 MB/s theoretical. The live negotiated rate is unknown.
- Third-party in-camera tests place the S5 II SD path at roughly **90–110 MB/s**, and the S5 II X manual limits SD recording to **600 Mbps (75 MB/s)**; higher rates require an external SSD. `[EXTERNAL, consistent with the firmware gate]`
- The best UHS-II cards measure **258–269 MB/s** sustained in a good reader, only +4% to +8% over 248.6 MB/s, before camera overhead. `[EXTERNAL]`

Therefore:

- **1989 Mbps is 2.26× the measured S5 II SD path** and 2.76× the V90 floor.
- Even the best UHS-II card has less than the 10% headroom normally required, and the camera does not exhaust it anyway.
- The four 5.7K 16-bit modes (277–346 MB/s) are correctly USB-gated; 1989 Mbps is also above the SD path even though it is below the UHS-II theoretical bus.

**Verdict: NO-GO for a sustained internal RAW recording to SD at 1989 Mbps.** A very short, low-detail clip might start and live in DRAM buffer for a few seconds, but it is not a usable SD recording path and does not validate sustained operation. The recorder's own 10-second media reserve (~2.49 GB) and ~374–520 MB buffer margin make the failure mode a controlled `Layer Stop!!!` (or a blocking-write hang), not a clean take. The mode is best interpreted as a shared IIX/SSD or engineering test mode, not an S5 II SD mode. On the S5 II there is no USB DFS sink to receive it.

**Combined with the transport and codec-field findings, the `mov_test raw` lead is not a viable S5 II internal-RAW path.** It is useful only as a static case study of a hidden recorder test that is blocked at three independent layers: shell reachability, incomplete mode descriptor, and SD throughput.

`[PROVEN firmware gate; EXTERNAL camera throughput; INFERRED that a short buffer-limited start may occur]`

---

## 3. What the path bypasses

The normal 5.7K RAW route is blocked twice:

1. **Four-ID whitelist** — `0x1_1D063FB0` returns true only for `{0x0157, 0x0158, 0x015D, 0x0160}`. The normal quality validator calls it and rejects on true.
2. **`w2 > 4` media gate** — `0x1_1D064EA0` reads the current master record's `+0x8` (`w2`) and returns `w2 > 4`. For the four records `w2 = 0xA`, so they are routed to the USB-host/media path, not SD.

`mov_test mov rec start raw` bypasses both because it does **not** go through the quality validator or the master-record setter. It writes a recorder mode ID into a mode struct and calls `RecStart`. The whitelist and `w2` gate are not in that call path.

That is the genuine significance of the lead: it is the only stock-reachable code path found so far that starts the recorder with a RAW-coded mode without passing the normal quality gate.

It does **not** bypass:

- the recorder's own mode acceptance/resource checks;
- the encoder's RAW-profile support on this body;
- the file-sink/volume selection;
- the muxer's ability to write a valid `aprn`/`aprh` track;
- any model/feature check inside the recorder task.

---

## 4. RecStart mechanics — where the file sink is

`0x1_1CE509F0` is a thin wrapper:

```text
0x1CE509F0  lock module 0x80 (0x1D1EA2C0)
0x1CE50A1C  tail-call 0x1F83FA10
```

`0x1_1F83FA10`:

```text
- sets recorder state = 1
- copies the 0xE8-byte mode struct through 0x1F41623C
- stores the mode/context/callback pointers in the recorder global
- posts recorder event 4 through 0x1CE566B0
- returns 0
```

`0x1CE566B0` is a message post:

```text
queue-id global: 0x1_1E7D1178 -> 18
message struct:  0x1_15CF9EF0
  +0x00 = event ID (4)
  +0x08 = payload pointer
```

The event-4 consumer is an RTOS message pump at `0x1_1CE568D0`:

```text
0x1CE568D0  receive(type 4)
  -> 0x1F84CBE0
     -> 0x1F84A090  (flags 0x10000000 start branch)
```

`0x1F84A090` dispatches on the copied mode struct's **codec-type field at `+0x90`**. The explicit RAW/ProRes branches are type `2/3`, `5/6`, `4`, and `8`; anything else, including `0`, takes the **default path `0x1F84AB40`**.

### 4.1 The `raw` branch leaves the codec-type field at zero

The shell's `raw` branch at `0x1D202C2C` only writes:

```text
mode[0x00] = 0x3E5
mode[0x80..0x8F] = {1,0,0,1}
```

It does **not** write `mode+0x90`. The mode struct was zeroed, so the handler sees `codec_type = 0` and takes the default/generic path. Other shell branches explicitly set the codec field (e.g. `0x1D203358` sets `+0x90 = 8`, `+0x94 = 8`, `+0xA0 = 0x470`, `+0xA4 = 4`). Whether the default path can resolve the RAW encoder from the recorder object is **not proven**, but this is a concrete static failure point, not just a runtime unknown. `[PROVEN code; outcome UNKNOWN]`

There is **no `DFS_Open`, `DFS_Write`, `DFS_Close`, mount, or volume selection** in the `RecStart` path. A return of 0 means **queued**, not accepted.

**Correction to the earlier REC_FS claim:** the chain `0x1EE2EA68 -> 0x1F85B7C0 -> 0x1F84D8D0 -> 0x1F84E5A0 -> 0x1F84DD10 -> DFS_Open` is the **`cnm_edt_api.c` metadata/index path**, not the 1989 Mbps video-payload writer. It appends **16-byte records** into a **128-record / 2 KiB ring**, flushes up to 2048 bytes per `DFS_Write`, and writes a **40-byte header** (`0x28`) with state 1 at open and state 2 at finalize. `[PROVEN]`

The actual media/throughput path is `StcConductorRecMov`:

- **10-second media reserve:** `10 × bitrate/8` ≈ **2.49 GB** for 1989 Mbps. If remaining media is below this, the recorder logs `Media Full!!` and sends event 2.
- **Buffer-full margin:** `1.5 s × bitrate/8 + 1.5 MB` ≈ **374 MB** minimum; speed-scaled to **≈470–520 MB** on a ~90–100 MB/s card.
- **Flow control:** producer throttles at 50% / 80% stream-buffer occupancy (500 ms / 1000 ms waits).
- **Slow-card policy:** backpressure first, then `Buffer Full!!!` and a controlled `Layer Stop!!!` (state 7). A `DROP_ENC` event exists but is not proven in this exact path.
- **Hang risk:** `DFS_Write` is blocking; the file-open retry loop is 100 ms × 10000 (up to 1000 s). A stalled card can stall the task.

The event-4 -> media-state-machine handoff is asynchronous and unproven. The volume is whatever that task selects; the traced path is **DFS/SD-oriented**, but the exact volume is **not fully traced**. Do not assume SD without a pre-test sink trace.

### 4.2 Expected container if the default path resolves RAW

The MOV muxer recognizes `apcn`/`apch` (ProRes 422/HQ) and `aprn`/`aprh` (ProRes RAW/RAW HQ), and has an explicit family-`0xA` RAW path. If the default codec path still resolves the RAW encoder, the expected output is a QuickTime `.MOV` with an `aprn` or `aprh` sample entry; `aprn` is somewhat more likely but both are candidates. The internal tag `RGC` is **not** a container fourCC.

Bitrate calibration against the known 5.7K 16-bit row gives a 5.7K 12-bit expectation of ~2077 Mbps (0x3E5 = 1989, 95.8%), but C4K/UHD-class is the better structural match for the six-member 59.94/50p family and the `prores_*_c4k_raw_12bit` names. The exact raster/bit depth is not encoded in the 60-byte row; treat it as **unresolved**, not a proven fact.

---

## 5. What the ProRes audit adds

The independent ProRes RAW audit confirms the backend is present, not absent:

- 52 `RCP_MODE_*PRORES_RAW*` names, including `5728x3024`, `5376x4032`, `4800x3600`, `4096x2160`, `3840x2160`, `3392x2544`, and `5376x3024`.
- A coherent encoder-mode family for the four `*_5_7k_raw_16bit`-named records (`0x3AF`–`0x3B2`, tags `RDE`–`RDH`, profile `0x42`; 16-bit label contested), adjacent to 422 HQ and 422 rows.
- ProRes codec type mapping `0x407 → ProRes_RAW`, `0x408 → ProRes_RAWHQ` at `0x1_1F723D10`.
- MOV sample-entry names `Apple ProRes RAW` / `Apple ProRes RAW HQ` and fourCCs `aprn` / `aprh`.
- ProRes encode/record framework (`Video Encode Prores Plug-in`, `StcCodecIfEncMovVclProres`, `StcStandardIfRecProres`).

The model/encoder audit adds an important qualification: the S5 II `app` contains a **real ProRes RAW encode init path**, not just descriptors. `SetInitParamEncode` accepts profiles 8–11 (`RAW`, `RAWHQ`, `RAW1pass`, `RAWHQ1pass`), and `proresIf` accepts Bayer formats 0–3. ProRes 422/HQ is live-proven on the S5 II; the same IP/plugin is present.

Still unresolved:

- mode-row profile `0x42` → plugin profile 8–11 mapping was not found;
- `0x3E5` has **no matching master quality record** in the 459-record table;
- the event-4 recorder consumer is largely outside the dumped spans;
- `doBootActivate` waits with `TMO_FEVR` (infinite), so a failed RAW codec boot could hang the camera.

Estimate: **~50–60%** that the recorder/encoder accepts the mode and starts RAW init; **~15–25%** that it produces a valid, playable ProRes RAW file on SD. The low file probability is dominated by SD bandwidth, not the encoder. `mov_test`'s `[success] Rec Start complete` only means the request was **queued**; it is not acceptance evidence.

This corrects the older “no movie RAW writer” wording. The accurate statement is:

> **The ProRes RAW encoder-mode descriptors, codec mapping, and MOV container knowledge are present. What is not proven is that the S5 II recorder accepts the RAW profile and writes a valid file.**

The `vRecTest_*ProresRaw*` functions are logging/test hooks, not a production writer. They print a 0x88-byte test struct and do not create a file.

---

## 6. What a test would mean

> **Given the SD-throughput verdict, this is a recorder-acceptance probe, not a
> recording test.** A full 1989 Mbps take is a NO-GO on SD. See
> `SD_THROUGHPUT_VERDICT.md` and `MOV_TEST_SAFETY_PLAN.md`. The probe is only
> defensible after Gate S (proven HJ Shell transport) and a card measured at
> ≥250 MB/s sustained.

The command is:

```text
mov_test mov rec start raw
```

Stop with:

```text
mov_test mov rec stop
```

Required conditions:

- camera in service mode and at the **HJ Shell** console (not a PTP property write);
- confirm the shell transport used by the existing tooling before sending the command;
- an expendable, freshly formatted SD card with known free space;
- camera idle, no important settings;

Expected outcomes:

| Outcome | Meaning |
|---|---|
| `RecStart` returns an error | The recorder rejected mode `0x3E5` (resource, model, encoder, or volume gate). The lead is still informative: it identifies the rejection layer. |
| Returns success, file appears | Recorder accepted and created a file. This does **not** prove a valid RAW recording; inspect the container, fourCC, raster, bit depth, `moov`/`mdat`, frame count, and whether it is `aprn`/`aprh`. A partial `mdat` with no `moov` is not a valid clip. |
| Returns success, no file | Recorder state moved but the muxer/sink failed. Trace the event-4 consumer and the DFS path. |
| Hang/crash | Power-cycle and treat mode `0x3E5` as unsafe on this body. |

A successful `0x3E5` probe would **not** prove the four `*_5_7k_raw_16bit` IDs. A mode-ID patch at `0x1D202C44` to `0x3AF`/`0x3B0`/`0x3B1`/`0x3B2` would target them directly, but it is **not an SD test**: those rates are 277–346 MB/s, far above the S5 II SD path. It only makes sense with a USB DFS sink (absent stock) or an external recorder. The patch is DRAM-resident until battery pull; a normal switch may preserve DRAM, so it is not "normal-switch-reversible." It requires app-region reload proof, a full backup/restore plan, and separate approval.

A negative `0x3E5` result does not kill the 5.7K path; it only says this particular recorder mode is rejected.

---

## 7. Risk

No flash/EEPROM/NVRAM/calibration/sensor/boot-chain write is present in the traced `RecStart` path. The downstream recorder may still persist last-used settings or counters. A pre/post `eep_ow` diff is mandatory, and `op 0x9C`, `wr` and EEPROM setters are not part of the test. It does start a real recording, so the risks are:

- a partial/empty file on the SD card; there is no preallocation, so an interrupted file may lack the final `moov`;
- recorder state left active if `stop` is not accepted;
- a hang requiring battery removal;
- SD filesystem corruption if power is cut mid-write.

These are bounded **only if all gates in `MOV_TEST_SAFETY_PLAN.md` pass**; an expendable card alone is insufficient. No camera test was run for this report. The command was not run.

---

## 8. Verdict

**The lead is real as a hidden recorder test, but it is not a viable internal-RAW path on the S5 II.** Three independent blockers:

1. **Transport:** `mov_test` is not reachable over 04DA:2370 as-is; the service link is FFS vendor ops, not a text shell. Gate S is closed.
2. **Descriptor:** the `raw` branch leaves `mode+0x90` (codec type) at zero, so the event handler takes the default codec path, not the explicit RAW branch.
3. **Medium:** 1989 Mbps = 248.6 MB/s, far above the S5 II SD path (~90–110 MB/s); the firmware treats >799 Mbps as USB-SSD-only. The S5 II has no USB DFS sink.

- It is a genuine `RecStart` with a RAW-profile recorder mode, and it bypasses the normal whitelist/`w2` gate.
- Its mode `0x3E5` is a RAW-class mode (`+0x14 = 5`) at 1989 Mbps, 29.97p. Its raster is **unresolved**: C4K/UHD-class is the better structural match for the 59.94/50p family and the `prores_*_c4k_raw_12bit` names, while 5.7K-class is the better bitrate match. It is not one of the four `*_5_7k_raw_16bit`-named records.
- The expected file, if the default codec path somehow resolves RAW, is a QuickTime `.MOV` with `aprn`/`aprh`; this is inferred, not proven.
- The ProRes RAW backend and MOV container knowledge exist; recorder acceptance and the event-4 -> state-machine handoff are unproven.

**Do not pursue this as an S5 II internal-RAW-to-SD path.** The viable route is a different one: patch the stock tables to repurpose RAW record `0x0158`/descriptor `0x3B1` to 1080p 23.98p 12-bit ProRes RAW **HQ** (~250 Mbps, `aprh`), which fits SD and uses the live-proven ProRes encoder/muxer. The pair is the class-4/profile-`0x42`/`RDG` HQ tier; standard `aprn` would need the unverified class-3/profile-`0x43` family. Stage 0 (1080p RAW front-end) is not closed. That path is documented in `INTERNAL_RAW_SD_BUILD_PLAN.md`; it does not use `mov_test`. For a probe of this command, only after a real HJ Shell prompt is demonstrated and the codec-type field is understood; even then it is not a recording path.

---

## 9. Evidence index

| Item | VA / file offset |
|---|---|
| `mov_test` handler | `0x1_1D204210` |
| `mov_test` dispatcher | `0x1_1D2008C0` |
| `"raw"` string | `0x1_1DF1DA28` |
| `raw` comparison / mode write | `0x1_1D202C34` / `0x1_1D202C44` |
| RecStart tail | `0x1_1D200B68` |
| RecStart wrapper | `0x1_1CE509F0` |
| RecStart core | `0x1_1F83FA10` |
| event post | `0x1_1CE566B0` |
| mode table base | `0x1_1E6C47D0` |
| mode row 466 | `0x1_1E6CB508` |
| master table base | `0x1_0FA4ECE0` |
| `0x0157` record | `0x1_0FA52110` |
| four-ID predicate | `0x1_1D063FB0` |
| `w2 > 4` gate | `0x1_1D064EA0` |
| ProRes codec mapper | `0x1_1F723D10` |
| REC_FS “Output buffer data to SD” | `0x1_1E742640`, `0x1_1E7426D8`, `0x1_1E742738` |
| REC_FS DFS_Open/Write | `0x1_1F84DD34`, `0x1_1F84E0A0`, `0x1_1F84E0CC` |
| `vRecTest_*ProresRaw*` strings | `0x1_1EABA1D8..0x1_1EABA220` |
| `sfw_front_module_prores_raw.c` | `0x1_1EAC0C10` |
| SVCWIN 5.7K RAW 16-bit names | `0x1_1FD70160..0x1_1FD702E2` |
| SVCWIN C4K RAW 12-bit names | `0x1_1FD6D4A8..0x1_1FD6D528` |

# Service Command Audit — 2026-11-28

**Scope:** read-only static analysis of `SVCWIN.BIN` and `rtdump.bin`. No service command, camera, USB, PTP, or recording action was executed.

**Artifacts:**
- `research/evidence/readonly_dumps_2026-11-28/SVCWIN.BIN`
  SHA-256 `4545c38203330bb7b8632cc1cdc595c346dcd80bc2fe3f06bd592d4553429ab0`
- `dumps/full_ram_dump_261MB_2026-11-28/rtdump.bin`
  SHA-256 `b38ad07a5566b1ac523efb3ba98084da14d4e12da4cabe015d27d03acf1e44d2`

---

## 1. Table integrity

- Table at file offset `0x51298`, VA `0x1_1FD21298`.
- 170 entries × 24 bytes `{u64 name_ptr, u64 handler, u64 help_ptr}`.
- 170 unique names; 170 unique handler VAs; all name/help pointers resolve.
- 169 handlers land in `rtdump.bin`; `qr_test` lands inside `SVCWIN.BIN` (`0x10B70`), consistent with the service-window tail.

`service_commands.tsv` matches the binary names/handlers exactly; only CRLF/Shift-JIS formatting differs.

---

## 2. Key command behavior

| Command | Handler | Actual behavior |
|---|---|---|
| `sethosttrue` / `sethostfalse` | `0x1_1FC21FE0` / `0x1_1FC21FC0` | Sub-micon diagnostic bool/log (`sub_micon_ctrl_util.c`); **not** USB host, VBUS, ICC, or DFS. |
| `hdmi_raw` | `0x1_1CE3E570` | AVIO external HDMI RAW output; overrides VFmt `+0x24`/`+0x28`, calls `AVIO_ChangeVFmt`; no RecStart/DFS. |
| `rec_test` | `0x1_1D276090` | Diagnostic test dispatcher (focus, still, burst, HDMI, raw-development tests); no recorder start. |
| `rec_mode_ctrl` | `0x1_1CF30830` | Debug rec-mode parameter setter; modes 0/1/2/3; no RecStart/quality setter/whitelist/DFS. |
| `mov_test` | `0x1_1D204210` | HJ Shell movie test CLI. Hidden `mov rec start raw` path is a **real RecStart** with mode `0x3E5`, tag `CGR`, 1989 Mbps, 29.97p. Mode `0x3E5` is a class-5 RAW mode, not one of the four `*_5_7k_raw_16bit`-named records (16-bit label contested). |
| `sfwmode` | `0x1_1FC23090` | Sleep/wake FileWrite test for burst measurement; not ProRes RAW. |
| `rd` / `wr` | `0x1_1FC21AF0` / `0x1_1FC21BA0` | DFS file-to-memory / memory-to-file helpers. They use already-mounted DFS volumes; no host start or mount. |
| `dfs` | `0x1_1CF3AE60` | Disabled stub: `[error] Invalid Command. (DFS_TEST_ENABLE = 0)`. |
| `set_capture_param` | `0x1_1CF82A70` | Sets capture directory (8 bytes) and file-name prefix (3 bytes) only. |
| `keypad` / `key_input` | `0x1_1FC21AC0` / `0x1_1CFD39A0` | Key test / virtual key injection; no codec, record, or USB action. |
| `smu` / `smu64` / `smumemlog` | `0x1_1CF2F440` / `0x1_1CF2F780` / `0x1_1CF2F6C0` | Shared-memory allocator (`SMU_AllocMemory`, `SMU_ReleaseMemory`, `SMUC_Command_*`); not sensor management. |

---

## 3. `mov_test` hidden RAW path

`mov_test` parses a CLI. The advertised help is:

```text
mov rec start [qfhd30 or qfhd60mov or qfhd60mp4 or qfhd]
```

The code also accepts hidden tokens:

```text
prores      0x3F7  entry 484  UGR  663 Mbps
prores_c4k  0x3DF  entry 460  UFR  648 Mbps
raw         0x3E5  entry 466  CGR  1989 Mbps
```

The `raw` mode record at `0x1_1E6C47D0` + 466×0x3C:

```text
[0x3E5, 0xA, 0x3, 0x10, 0x4, 0x5, 0x768DBB40, 0x2, 0xB, 0x1, 0x0,
 0x306B, 0x306B, "CGR", 0x42]
```

`0x768DBB40` low 32 bits = 1,989,000,000 bit/s = 1989 Mbps.

The tag field is stored as bytes `52 47 43 00` (`RGC\0`); this table prints the low 24 bits in big-endian order as `CGR`. Both refer to the same field. The on-disk fourCC byte order is not proven.

The path calls:

```text
0x1CE509F0 (lock module 0x80)
  -> 0x1F83FA10 (RecStart)
       recording state = 1
       copies 0xE8-byte mode struct
       stores handle + mode + path/context
       notify recorder (0x1CE566B0)
```

This is a genuine recorder-start request, not a log-only test. It is an HJ Shell engineering/test command, not a stock menu feature. **Reachability is a separate gate:** the shell transport (UART vs CDC-ACM vs FunctionFS text) is not proven, and the existing tooling sends framed vendor ops. Prove the transport with a harmless `help`/`ls` before sending `mov_test`.

**Mode identity:** `0x3E5` is **not** one of the four `*_5_7k_raw_16bit`-named quality records. Those map to encoder rows `0x3AF`/`0x3B0`/`0x3B1`/`0x3B2` (class 4, 2769/2310/2215/2217 Mbps). `0x3E5` is RAW-class (`+0x14 = 5`), 1989 Mbps, 29.97p, tag `CGR`; its raster is **unresolved**: C4K/UHD-class is the better structural match for the 59.94/50p family and the `prores_*_c4k_raw_12bit` names; 5.7K-class is the better bitrate match. Exact raster is not encoded in the 60-byte row.

**What it bypasses:** `RecStart` does not call the four-ID whitelist `0x1_1D063FB0` or the `w2 > 4` gate `0x1_1D064EA0`. It writes a recorder mode ID into a 0xE8-byte struct and queues it. It still must pass the recorder's own acceptance, encoder/resource, volume, and muxer checks.

**File sink:** `RecStart` itself does not call DFS; a return of 0 means queued. The named REC_FS chain (`0x1EE2EA68 -> 0x1F85B7C0 -> 0x1F84D8D0 -> DFS_Open`) is the **`cnm_edt_api.c` metadata/index path** (16-byte records, 2 KiB ring, 40-byte header), not the 1989 Mbps payload writer. The media path is `StcConductorRecMov`: 10 s reserve (~2.49 GB), ~374–520 MB buffer margin, backpressure then `Layer Stop!!!`; blocking DFS writes can hang. The target is most likely SD, but the event-4 consumer is asynchronous and not fully traced.

**Throughput:** 1989 Mbps = **248.6 MB/s**. The S5 II SD path is roughly **90–110 MB/s**; the firmware's normal gate treats >799 Mbps as USB-SSD-only, and the SD speed-class gate tops at V90 (90 MB/s). A short buffer-limited start may occur, but this is **not a usable SD recording path**. The mode is best interpreted as a shared IIX/SSD or engineering test mode; the S5 II has no USB DFS sink.

**Event-4 consumer and codec field:** the event-4 message is consumed by `0x1CE568D0` type 4 -> `0x1F84CBE0` -> `0x1F84A090`, which dispatches on mode-struct `+0x90` (codec type). The `raw` branch leaves `+0x90 = 0`, so it takes the **default path `0x1F84AB40`**, not the explicit RAW branch. This is a concrete static failure point. `[PROVEN code; outcome UNKNOWN]`

**Transport:** `mov_test` is not reachable over 04DA:2370 as-is; that link is a FunctionFS vendor-op bridge, not a text shell. Gate S is closed until a real HJ Shell prompt is demonstrated on an identified transport.

Static analysis cannot confirm that the S5 II recorder accepts mode `0x3E5`. The S5 II `app` does contain a real ProRes RAW encode-init path (profiles 8–11, Bayer 0–3), but the mode-row `0x42`→8–11 mapping is unknown, `0x3E5` has no master quality record, the codec field is zero, and the shell transport is unreachable over the current USB link. Estimate: ~50–60% acceptance, ~15–25% valid SD file. It is not a viable S5 II internal-RAW path as-is. The viable route is a table patch of RAW record `0x0158` to 1080p23.98 12-bit (~250 Mbps), which uses the stock encoder/muxer and fits SD; see `INTERNAL_RAW_SD_BUILD_PLAN.md`. `REC_START_RAW_ANALYSIS.md` remains the audit of the dead `mov_test` path.

The stock XMLs expose **no** internal ProRes RAW item:
- `MC8223_allmenu.xml`: 0 ProRes videoquality items; 12 HDMI RAW external items.
- `MC8223X_allmenu.xml`: 42 ProRes 422/422HQ internal items; 12 HDMI RAW external items; no `prores_raw`.

---

## 4. External HDMI RAW

Handler usage:

```text
raw(0:OFF, 1:FULL, 2:S35, 3:S35Anamo, 4:mFTS, 5:mFTSAnamo,
    6:5.7K, 7:5.8K, 8:4.4K)
rate(4:30p, 6:60p, 10:120p)
```

It requires 3 tokens, validates `raw 0..8` and `rate 1..12`, logs `HDMI_output/raw/rawrate`, and applies AVIO VFmt. It does not call RecStart or DFS. Both S5 II and S5 IIX XMLs contain 12 `hdmi_raw` videoquality items (5.9K 200 Mbps, C4K 150/100 Mbps, A4K), titled `HDMI RAW ...`. This is stock **external** output.

---

## 5. USB host / SSD

The `USB_StartHost` entry/state-setter path is (it posts a host-mode message; a physical VBUS/role switch is unproven):

```text
evm_usbif.c USB_StartHost 0x1D087FE0
  -> 0x1FCE12F0  message poster (w4=0x10AB, M_SET_USB_HOST), not ICC
```

Its only caller is `0x1CF63D98` inside the `evm_UsbHost_ctrl.c` state machine
`0x1CF63D00`, polled from the main loop at `0x1D0ABC1C`. The `0x1FCE12F0`
function it calls is a message poster (`w4=0x10AB`), not an ICC host request.

A direct BL scan of all 170 service handlers found **no** call to `0x1D087FE0`,
`0x1CF63D00`, or `0x1FCE12F0`. `sethosttrue/false` do not reach it.
`rd`/`wr` can write a DFS path if a USB volume were already mounted, but they
cannot start host or mount one. `dfs` is disabled. This leaves the stock SSD
negative unchanged.

---

## 6. Verdict

- **External RAW:** stock, real, external HDMI only.
- **Internal ProRes RAW:** quality records, encoder-mode family, codec mapping,
  and MOV `aprn`/`aprh` knowledge exist but are not in stock menus; `mov_test
  mov rec start raw` is a hidden real RecStart with `0x3E5`/`CGR`, a class-5 RAW
  mode distinct from the four `*_5_7k_raw_16bit`-named records; recorder acceptance
  unverified. The recorder's REC_FS path is DFS/SD-oriented.
- **Service command USB host:** none. `sethosttrue` is a sub-micon flag.
- **SD boot hook:** no execution command in the service table; `rd`/`wr` are
  file helpers only.
- **Sensor management:** `smu` is shared memory; not sensor.

No camera or service command was executed.

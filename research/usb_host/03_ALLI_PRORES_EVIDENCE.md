# All-I and ProRes Evidence

> **Update:** the stock-S5-II SSD question is closed. `dfs` opens only
> `/dev/sdd0`/`/dev/sdd1`, and `sdd.ko` was recovered from the live rootfs1 dump
> as the **V11 SD device driver** (no USB/SCSI/UAS imports or strings). The verdict
> is **`PROVEN` for the audited `dfs`/`sdd.ko` path**; the un-dumped alternate
> windows are strongly inferred absent. See
> `05_SSD_LIMIT_VERIFICATION.md`. The earlier
> “end-to-end remains UNKNOWN” wording in §6 is resolved: the stock `dfs` has no
> USB volume, so there is no stock USB-SSD recording sink. The 400M and FHD
> ProRes results below are unchanged.

## 1. 400 Mbps All-I — produced

**Status:** PASS (2026-11-28), volatile three-region patch.

Mode:

- External QID `0x017A`, internal ID `0x00A2`
- `mov_30p_400mbps_c4k_10bit`
- C4K 4096×2160, 29.97p, H.264 High 4:2:2 Intra, 10-bit
- 399,875,253 bps

Clip:

- `PS528801.MOV`
- 341,948,706 B
- SHA-256 `0ddc0fcb54c92d9c715e3716e8ac0d542b47fe788ee385da8743ede101a7c186`
- 195/195 I-frames
- 6.5065 s
- clean MOV finalization

Patch applied:

| Target | Stock | Patch |
|---|---|---|
| `P001 pair[0]` `0x1_1E75_70E0` | `f8 01 f8 81` | `a2 00 a2 80` |
| NTSC template idx 1 `0x1_0FA0_0348` | `38 81 01 01 …` | `a2 00 01 01 …` |
| Live buffer idx 1 `0x1_0F9F_F0A8` | `38 81 01 01 …` | `a2 00 04 01 …` |

All three regions were restored. The active quality word remained `0x00A2`
after restore. **400M-specific persistence across a battery pull was not
independently verified**; only ProRes persistence was directly observed. Do not
infer 400M persistence from this test.

## 2. 600 Mbps All-I — candidate, not tested

Rank #1: `0x009E` (`0x01E5`, `mov_60p_600mbps_c4k_422_10bit`)

- Internal ID `0x009E`
- Master VA `0x1_0FA5_1710` (`off 0x0012_B710`)
- C4K 4096×2160, 59.94p, 600 Mbps
- APS-C 1.5× crop
- f1=6, f2=6, f3=7, w5=600, w6=0, w8=1, w9=1

Media gate:

- `0x1_1D06_4EE0` returns 0 for 600M (`mbps > 799` false).
- `0x1_1CF8_5420` checks 600M and requires SD Video Speed Class > 89
  (**V90**) via `[0x1_15D7_1B18]`.
- 600M = 75 MB/s; V90 minimum 90 MB/s.
- No USB host/media gate applies.

Potential patch:

| Target | Stock | Proposed |
|---|---|---|
| `P001 pair[10]` `0x1_1E75_7108` | `38 00 38 80` | `9e 00 9e 80` |
| NTSC template idx 1 `0x1_0FA0_0348` | `38 81 01 01 …` | `9e 00 01 01 …` |
| Live buffer idx 1 `0x1_0F9F_F0A8` | `38 81 01 01 …` | `9e 00 04 01 …` |

`P001 pair[10]` is a zero-loss duplicate of `P001 pair[1]` (`0x0038/0x8038`),
so no unique stock mode is removed.

Status: **not tested**; no V90 card available.

## 3. 800 Mbps All-I — USB host-gated

Rank #1: `0x009A` (`0x01E4`, `mov_60p_800mbps_c4k_422_10bit`)

- Internal ID `0x009A`
- Master VA `0x1_0FA5_1670` (`off 0x0012_B670`)
- C4K 4096×2160, 59.94p, 800 Mbps
- APS-C 1.5× crop
- 800M = 100 MB/s, above V90 guaranteed 90 MB/s

Gate:

- `0x1_1D06_4EE0`: fmt==6 and mbps > 799 → returns 1.
- Five callers check `[0x1_1608_CBE0 + 0x6BF5] == 1` (USB host/power state;
  **not** a proven SSD-mount flag) and clear/reject SD slots when it is 0.
- Live dump `+0x6BF5` = 0.
- Relevant callers: `0x1_1CF7_F410`, `0x1_1CF8_0CA4`, `0x1_1CF8_53D4`,
  `0x1_1D06_592C`, `0x1_1D06_E8FC`.

Potential patch uses the same `P001 pair[10]` and template slots with
`9a 00 9a 80`, `9a 00 01 01`, `9a 00 04 01`.

Status: setter/UI may accept, but recording is predicted to be blocked on
SD-only hardware. **Do not attempt on SD.**

## 4. ProRes — FHD produced

### Stage 3a — menu/format/quality

Two-region patch:

| Target | Stock | Patch |
|---|---|---|
| Format buffer slot 0 `0x1_0F9F_EF48` | `0b 00 04 00 …` | `09 00 04 00 …` |
| `P001 pair[10]` `0x1_1E75_7108` | `38 00 38 80` | `ef 01 ef 81` |

- ProRes became selectable.
- FHD ProRes 422 151 Mbps (`0x01EF`) appeared.
- After confirm: `active_fmt = 9`, active quality = `0x01EF`.
- Proxy `+0x5AD2` = 0 (OFF).
- No recording in Stage 3a.

### Stage 3b — recording

- The S5 II booted the ProRes codec and produced a valid clip.
- `PS528802.MOV`
- 313,889,936 B
- SHA-256 `f6baf6b3c735bd3561b8b5da8211f5abd972ed5dc57bf09fed51994568023d5c`
- ProRes Standard 422
- 1920×1080, 29.97p, 10-bit 4:2:2
- 150,935,024 bps
- 480/480 I-frames
- 16.016 s
- clean MOV finalization

This proves the ProRes IP block is present/enabled for FHD. The
`doBootActivate()` `TMO_FEVR` wait did not hang.

## 5. ProRes media gate

`0x1_1D06_4EA0`:

```
if fmt != 9: return 0
return record->f2 > 4
```

- FHD ProRes `f2=4` → returns 0 → SD-card eligible.
- C4K ProRes `f2=6`, 5.8K `f2=11` → returns 1 → same five-caller USB host/media
  gate.
- C4K/5.8K ProRes require `+0x6BF5 == 1`, but that flag is a host/power state,
  not proof of a mounted SSD.

Candidates:

| Mode | Internal ID | QID | Raster | Mbps | f2 | Gate |
|---|---|---|---|---|---|---|
| C4K ProRes 422 | `0x01E6` | `0x02A0` | 4096×2160 29.97p | 648 | 6 | USB host |
| 5.8K ProRes 422 | `0x01D0` | `0x0302` | 5776×3056 29.97p | 1293 | 11 | USB host |
| 5.8K ProRes HQ | `0x01CC` | `0x02FE` | 5776×3056 29.97p | 1939 | 11 | USB host |
| FHD ProRes 422 | `0x01EF` | `0x02AC` | 1920×1080 29.97p | 151 | 4 | SD |
| FHD ProRes 422 HQ | `0x0167` | `0x02AB` | 1920×1080 29.97p | 227 | 4 | SD |

C4K/5.8K ProRes is **NO-GO on SD-only**. FHD ProRes 422 and FHD ProRes 422 HQ
are **GO** and produced.

### FHD ProRes 422 HQ — produced 2026-11-28

- Internal ID `0x0167`, QID `0x02AB`
- `prores_30p_227mbps_422_hq_10bit`
- Master VA `0x1_0FA5_27F0` (`off 0x0012_C7F0`)
- 1920×1080, 29.97p, 227 Mbps, ProRes 422 HQ
- `f2=4`, so `0x1_1D06_4EA0` returns 0 (SD-eligible)
- Already in `prores_ntsc[28]` at `0x1_0FA0_16A8`
- Bitrate row `RIB` (1 row)
- Patch: format slot `0x1_0F9F_EF48` `0B→09`; `P001 pair[10]`
  `0x1_1E75_7108` `38 00 38 80 → 67 01 67 81`
- No ProRes UI-template substitution needed
- **Produced:** `PS528803.MOV`, 204,823,576 B, SHA-256
  `f4665925968c7e710de4afbb1a0fbeb8248dbc0988f51653a20b2db84486ba4d`
- 1920×1080, 29.97p, 10-bit 4:2:2, 226,397,401 bps, 210/210 I-frames,
  7.007 s, clean MOV
- Reset the persistent setting after the test.

## 6. USB host / `+0x6BF5` state

- Live dump `+0x6BF5` = 0.
- **Correction:** the three addresses previously called the “USB-SSD stack”
  (`0x1_1CF8_2970`, `0x1_1CF8_1D90`, `0x1_1CE7_4770`) are **battery code**
  (`evm_battery.c`, `bat_main.c`), not USB storage code.
- `+0x6BF5` is written by `0x1_1D01_C020` and `0x1_1D01_3E84` and is a **USB
  host/power state flag**, not a proven SSD-mount flag.
- The S5 II image contains USB host control/message code:
  `evm_UsbHost_ctrl.c`, `evm_usb_msg_handler.c`, `evm_usbif.c`,
  `M_SET_USB_HOST`, `ucUSBHost`.
- Stock S5 II menu: with an SSD connected directly to the camera, **no
  USB-SSD recording option appears**.
- The host-control code is present, but the missing piece is not a menu/model
  gate over a present file backend: the Core-0 Linux `dfs` is SD-only
  (`/dev/sdd0`/`/dev/sdd1`), and the stock S5 II has no USB-backed DFS volume.
  This is a file-service sink negative, `PROVEN` for the audited `dfs`; the
  `0x1FCE` window is now dumped (MSC target/gadget, not a host mount), and the
  unrecovered rootfs2/remaining tasks are strongly inferred to contain no
  alternate sink.
- Local follow-up: the `M_SET_USB_HOST` handler sets RTOS state
  `0x1_15D7_10FC`, but does not call `evm_usbif`, VBUS, or host-role hardware.
- The S5 II kernel supports USB storage enumeration, but no stock file service
  consumes `/dev/sda`: `dfs` is SD-only. Setting `+0x6BF5` alone does not create
  the missing sink. The stock end-to-end negative is `PROVEN` for the audited
  DFS path; alternate un-dumped windows are strongly inferred absent.

## 7. Persistent setting side effect

- Selecting ProRes saved `fmt=9`/quality `0x01EF` as a persistent camera
  setting.
- A battery pull did **not** clear it; the camera booted back into ProRes.
- The stock menu Reset restored:
  - `active_fmt=6`
  - quality `0x0138`
  - stock format buffer
  - stock `P001 pair[10]`
  - stock anchors.

The saved fields and restore path are now resolved: format `eep_ow+0xF0C6`
(mirror `0x1_0F81_F0C6`), ProRes quality `eep_ow+0xFB80` (mirror
`0x1_0F81_FB80`), setters `0x1CF78A80`/`0x1CF78D60`, cold-boot restore
`0x1D0408A0`, validator fallback `0x1D001C40`. MOV selection writes
`0xF0C6=6` and `0xFB7E` but does not clear `0xFB80`.

## 8. Questions for this review

1. Where is the saved format/quality field most likely stored?
2. Which boot path reloads it, and what is the safest post-test reset?
3. What enables USB host mode, and exactly what does `+0x6BF5` track?
4. Is USB-SSD a model/menu gate or an absent backend?
5. If USB-SSD can be activated, which target is best: 800M All-I, C4K ProRes,
   or 5.8K ProRes?
6. Rank the next live experiments with exact required state and risks.

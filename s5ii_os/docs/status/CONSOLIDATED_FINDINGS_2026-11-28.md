# S5 II — Consolidated Findings (2026-11-28)

**Scope:** host-side, read-only static analysis plus prior live read-only evidence.
No camera, USB, PTP, rig, or device write was performed in this session.

---

## 1. SSD recording — stock answer is NO for the audited DFS/sdd path

> **Resolved:** the live rootfs1 dump yielded `sdd.ko`; `modinfo` reports
> **“V11 SD device driver”** and the module has no USB/SCSI/UAS imports or
> strings. `/dev/sdd0`/`/dev/sdd1` are the SD slots. Evidence:
> `research/evidence/rootfs1_live_2026-11-28/` (ROOTFS1.BIN SHA-256
> `98d430b6…944f`; sdd.ko SHA-256 `ac8ed5fe…3fe8`). See
> `neon_handoff_usbhost/05_SSD_LIMIT_VERIFICATION.md`.

The S5 II has a real generic USB host stack:

- `/etc/init.d/usbhoststart` loads `xhci-plat-hcd`, `dwc3-milbeaut hostmode=1`,
  and sets a `usb_storage` quirk.
- `/etc/init.d/usbhostinit` loads `uhadev` and starts `uha`.
- RTOS has `evm_UsbHost_ctrl.c` (`0x1_1CF6_3D00`) and `evm_usbif.c` media
  selector (`0x1_1D08_81E0`) that can represent USB-SSD as media mode 3 when
  `+0x6BF5 == 1`.

But the S5 II Linux file service `dfs` is **SD-only**:

| `s5ii_dfs.elf` offset | String |
|---:|---|
| `0x6CB28` | `modprobe sdd debug_log_addr=...` |
| `0x6CB60` | `/dev/sdd0` |
| `0x6CE88` | `/dev/sdd1` |
| `0x6CDC0..0x6CE10` | `FAT12`/`FAT16`/`FAT32`/`EXFAT` |

No `/dev/sda`, `/dev/uhadev`, `/mnt/usb`, `usb-storage`, or UAS string. The live
rootfs `/dev` shows `/dev/sdd0`/`/dev/sdd1` as character devices `c 80,0`/`c 80,1`,
while `/dev/sda` is the block device `b 8,0`; the live `/etc/fstab` has no USB
entry. The recorder writes through DFS, so there is **no USB-backed DFS volume**.
This is a structural negative, not a missing menu/trigger; `sdd.ko` is
byte-verified as the V11 SD device driver. It matches Panasonic's S5 IIX-only
statement.

**Consequence:** 800 Mbps All-I and C4K/5.8K ProRes cannot be enabled on the
S5 II by a `+0x6BF5` write. The host stack is for tethering/service; it is not
an SSD recording backend. The earlier 5-byte/4-byte write experiments were
withdrawn as non-probative.

Reports: `SSD_RECORDING_FINAL_REPORT.md`, `USB_HOST_LINUX_STACK_REPORT.md`.

---

## 2. Boot hook — no SD autoload; warm-resume survival needs one marker write

- **Boot chain:** `loader1` reads a 2 KiB header from NAND sector 0 into
  `0x0840_C990`; it is an 8 × `0x20` table (7 used). `loader1` copies RTOS
  stage-1 (`0x4_0F92_6000`, 1,724,928 B). Linux `zboot`/`Image.gz`/DTB/rootfs
  are loaded later; the 46.9 MB `program` is staged at `0x4_2D0E_0000` via the
  second-stage manifest at NAND sector `0x16600`.
- **No boot-time authentication found:** `loader1` has no AES/SHA/ECDSA
  instructions or tables and only range-validates copies. `.UPD` package
  verification (CRC32, ECDSA P-256, AES-CTR, SHA-256) is separate and strong.
- **Warm resume:** with resume flag `0x0840_C98D != 0`, `loader1` skips the
  first 785,408 B of RTOS stage-1 only; the second-stage app manifest read is
  skipped separately. App-region reload is unknown.
  This is the boot-chain mechanism that could preserve app-region code across a
  normal switch.
- **SD autoload:** no `DFS_Read` → `blr`/`br`/`ic iallu` body-code execution
  path found in the audited loader/RTOS/Linux surfaces. SD data reads exist
  (media, lens, update, `\USBTEST0.tmp`), but not execution.
- **Service fork:** loader and boot images are identical for service/normal;
  earliest observed divergence is Linux `usbd` gadget profile selection
  (`0x404D18`, VID/PID at `0x4022E4`/`0x40231C`). The key-combo producer is
  outside every dump.
- **Hook sites:**
  - **H1** op `0x66` handler/cave `0x1_1FCF_02D0`, 720 B cave — service-mode
    only, volatile. The archived `rtdump.bin` service dump has non-zero code/data
    in the cave; the later live session found it zero and restored it. Full
    stock-byte backup/restore remains mandatory; never assume a zero page.
  - **H2** `TSK4302` input site `0x1_1D0A_BA10` (stock `0x97FFFCAC`, dump
    `0x94B11218`) — the only candidate that could affect stock mode if it
    survives a normal switch.
  - **H3** `DFS_Open` wrapper `0x1_1CF_325D0` — highest blast radius.
- **Write-dependent limit:** whether the RTOS stage-1 reloads the app region on
  a warm resume, and whether a Service-Mode hook is reached in stock mode.
  Minimal experiment: a benign 4-byte marker in an unused app padding slot,
  normal power switch, read back; then the existing site-A survival test.
  Not executed.

Report: `BOOT_HOOK_FINAL_REPORT.md`.

---

## 3. Persistent ProRes setting — `eep_ow`, not `eep_fix`/`menu_save`

- Format: `eep_ow+0xF0C6` → mirror `0x1_0F81_F0C6`.
- ProRes quality: `eep_ow+0xFB80` → mirror `0x1_0F81_FB80`.
- Live projections: `0x1_1609_1ADA` (fmt), `0x1_1609_2594` (ProRes quality).
- Format setter `0x1CF78A80` writes `eep_ow+0xF0C6`; quality setter
  `0x1CF78D60` writes `eep_ow+0xFB80` for `fmt=9`.
- Cold-boot restore `0x1D0408A0` reads `eep_ow+0xF0C6` / `0xFB80`; the
  validator failure falls back to the saved quality via `0x1D001C40`, which is
  why `0x01EF` survived a battery pull with stock `P001`.
- Selecting MOV writes `0xF0C6=6` and MOV quality `0xFB7E`; it does **not**
  clear the ProRes field `0xFB80`. Stock Reset is the only observed clean path.

Report: `PERSIST_SETTING_FINAL_REPORT.md`.

---

## 4. XPAN / internal RAW — no stock 6K 65:24 video mode; no internal movie RAW

### 4.1 65:24

- `65:24` is a **stills-photo aspect only**: `MC8223_allmenu.xml` has exactly
  two `menu_item_id_asprat_65:24` items (`cmd_type="aspectratio"`), and zero
  `videoquality`/`videofilter` entries. UTF-16 UI strings:
  `0x1_1F1FC998` (`"65:24"`) and `0x1_1F2BC450` (`"65:24 / L 13M"`).
- There is **no 6K 65:24 movie raster** in the master quality table or
  `RCP_MODE` names. 6K open gate is 5952×3968 (3:2); 6K 17:9 is 5952×3136;
  5.8K is 5728×3024.
- A 2200-line window **is** numerically representable in the Milbeaut P2M
  downstream trim: `PTRMV` (14-bit), `PTRMVW` (16-bit). The independent sensor
  audit corrected the old claim that the packer writes `PTRMXVEN`; no stores to
  `+0x60..+0x70` were found, so the enable path is unproven. P2M/LDIV/PWCH are
  after the sensor's SLVS-EC output; they cannot shorten sensor
  integration/readout time. A 48/60 fps XPAN mode needs a **sensor-side
  partial-height readout mode**, which is not in `rtdump.bin`.
- First write-dependent step: program an IMX410-class Y-window/frame-length
  mode (`0x0346/47`, `0x034A/4B`, `0x034E/4F`, `0x0340/41`, `0x0100/0110/0111`
  per external IMX410 knowledge) and synchronize SENTOP `VHSET`/`SGSET`/
  `SGVADR`/`CHOUTCTL`/`SENDWCTL` plus P2M/PWCH geometry. Not executed.

### 4.2 Internal RAW — DNG stills plus gated ProRes RAW

- The stills/DNG encode path is present in code/strings (`STL_DNG_RAW_ENCODE`, `COMPRESSED_DNG`,
  `Isp_Front_raw_worker_task`).
- The four records `0x0157`, `0x0158`, `0x015D`, `0x0160` are now corrected to
  **`*_5_7k_raw_16bit`-named**; their bitrates 2769/2215/2310/2217 match the
  `prores_*_5_7k_raw_16bit` service names. The 16-bit label is a service-name
  match; the master-table decoder labels the same bytes 6K/12-bit, so the encoded
  bit depth/raster is contested. The earlier 12-bit 6K HQ label and
  master VAs were off by nine records.
- `0x1_1D06_3FB0` rejects exactly those four IDs. Their `w2=0xA` also makes
  `0x1_1D064EA0` return `f2 > 4`, routing them to the USB-host/media gate, not
  SD. A stock SD-only S5 II still cannot record them internally.
- The ProRes RAW backend is present: a coherent encoder-mode family for the
  four `*_5_7k_raw_16bit`-named records (`0x3AF`–`0x3B2`), codec mapping `0x407 -> ProRes_RAW`
  / `0x408 -> ProRes_RAWHQ`, and MOV `aprn`/`aprh` knowledge. The earlier “no
  movie RAW writer” wording is too strong; recorder acceptance is still unproven.
- The service table contains a hidden `mov_test mov rec start raw` path that
  calls real `RecStart` with mode `0x3E5`, tag `CGR`, 1989 Mbps, 29.97p. This is
  a different class-5 RAW mode, **not** one of the four `*_5_7k_raw_16bit`-named
  records (16-bit is a service-name match; encoded bit depth/raster contested). It
  is 5.7K/4K-class; the exact raster is unresolved. It bypasses the whitelist
  and `w2 > 4` gate, but still must pass recorder/encoder/volume checks. The
  named REC_FS chain is the `cnm_edt_api.c` metadata/index path, not the 1989
  Mbps payload writer; the media path is `StcConductorRecMov`, with a 10 s
  reserve (~2.49 GB) and a ~374–520 MB buffer margin. But **1989 Mbps is
  248.6 MB/s, far above the S5 II SD path (~90–110 MB/s)**; the firmware's normal
  gate treats >799 Mbps as USB-SSD-only and the SD speed-class gate tops at V90
  (90 MB/s). The slow-card policy is backpressure then `Layer Stop!!!`, with a
  blocking-write hang risk. A short buffer-limited start may occur, but it is
  not a usable SD recording path.
  `mov_test` is an HJ Shell command, not a USB PTP property; 04DA:2370 is
  FunctionFS vendor ops, not a text shell, so the shell transport is unreachable
  as-is. The event-4 handler `0x1F84A090` dispatches on mode `+0x90`; the `raw`
  branch leaves it at 0, so it takes the default codec path `0x1F84AB40`, not
  the explicit RAW branch. Acceptance is unverified; this is not a viable
  internal-RAW path.
- Stock **HDMI RAW output** is separately confirmed by 12 XML modes and the
  `hdmi_raw` AVIO handler. It is external-only.
- Next step: a **read-only** trace of the event-4 consumer/output volume first.
  A short `mov_test ... raw` probe is only allowed after Gate S (proven HJ Shell
  transport) and G1–G10 in `MOV_TEST_SAFETY_PLAN.md` pass; it is a recorder-
  acceptance probe, not a usable SD recording. No custom
  encoder until the sink and acceptance are resolved.

Report: `XPAN_RAW_FINAL_REPORT.md`.

---

## 5. HIL

`s5ii_lantern` audit/test/HIL: **13/13 host-side gates passed** after the static work. This is host tooling/audit only, not a camera hardware or safety validation.

# USB-C SSD Recording on the DC-S5M2 (MC8223, FW 3.7) — Final Static Report

> **Resolution (2026-11-28):** `sdd.ko` was recovered from the live rootfs1
> SquashFS (`\DATA\ROOTFS1.BIN`, 3,541,669 B, SHA-256
> `98d430b6c0394c9ffa7af6600d0e5bf86269045bc83d30ab7c5a76a4a962944f`).
> The module is 459,896 B, SHA-256
> `ac8ed5fe3862b98f96a9884776cbeecb3c75a33b9354f7f178a23d5922f03fe8`, build ID
> `feda6ce8f236728c81ce26884d0bc8b6de944a59`. `modinfo` reports
> **“V11 SD device driver”**; it imports no `usb`/`scsi`/`uas` symbols and
> contains no USB/SCSI strings. Therefore `/dev/sdd0`/`/dev/sdd1` are the SD
> slots. The stock-S5-II DFS-path negative is **`PROVEN`**; an alternate sink in
> the unrecovered `rootfs2` bytes and remaining un-dumped RTOS tasks is
> **strongly inferred absent**, not byte-proven. The `0x1FCE` service window is
> now dumped and is MSC target/gadget + message posting, not a host mount.
> Evidence: `research/evidence/rootfs1_live_2026-11-28/`. The self-contained
> verification handout is
> `neon_handoff_usbhost/05_SSD_LIMIT_VERIFICATION.md`.

**Date:** 2026-11-28  
**Scope:** static analysis of `rtdump.bin`/firmware plus the later read-only live
rootfs1 dump used to recover `sdd.ko`. No flash, EEPROM, NVRAM, calibration, sensor,
or boot-chain write was made; the only persistent camera-side output was
`\DATA\ROOTFS1.BIN` on the SD card. No further write experiment was run.
`rtdump.bin` was not modified.  
**RTOS image:** `dumps/full_ram_dump_261MB_2026-11-28/rtdump.bin`,
SHA-256 `b38ad07a5566b1ac523efb3ba98084da14d4e12da4cabe015d27d03acf1e44d2`
(261,100,784 B; spans `program`/`bss`/`heap`/`app`).  
**Firmware images:** `S5m2_V37.bin` (`MC8223`, 179,207,168 B) and
`S5m2XV27.bin` (`MC8223X`, 179,207,168 B).

All addresses are written as `0x1_XXXXXXXX` (VA). "off" is the file offset in
`rtdump.bin` unless a different file is named.

---

## 1. Executive Answer

| Question | Answer | Basis |
|---|---|---|
| Does the S5 II have the **hardware** for USB-C host / SSD? | **Yes** `[PROVEN]` | DWC3 USB 3.1 DRD at `0x1988_0000` in the DTB; USB-C 10 Gbps on both bodies; same PCB class as the IIX. |
| Does the S5 II **firmware** contain a Linux USB host stack? | **Yes** `[PROVEN]` | `/etc/init.d/usbhoststart` loads `xhci-plat-hcd.ko` and `dwc3-milbeaut.ko hostmode=1`; `usb_storage` quirk is written; `uha`/`uhadev.ko` are present. |
| Does the RTOS contain real USB host/media control code? | **Yes** `[PROVEN]` | `evm_UsbHost_ctrl.c` state machine at `0x1_1CF6_3D00`; `evm_usbif.c` media selector at `0x1_1D08_81E0` returns USB-SSD (mode 3) iff `+0x6BF5 == 1`. |
| Is the **generic** USB host stack present? | **Yes** `[PROVEN]` | `/etc/init.d/usbhoststart` + `xhci-plat-hcd.ko` + `dwc3-milbeaut.ko hostmode=1` + `uha`/`uhadev.ko`; also used for USB tethering (`ipheth.ko`, `rndis_host.ko`). Presence of a host stack is **not** evidence of an SSD recording sink. |
| Is `+0x6BF5` an "SSD mounted" flag? | **No** `[PROVEN]`/`[INFERRED]` | It is a battery/power-qualified USB host/power state flag; it gates five media checks but does not itself perform a mount or a host-role switch. |
| Can stock S5 II **record to an SSD today**? | **No — `PROVEN` for the DFS path; strongly inferred no alternate** | The S5 II Linux file service `dfs` opens only `/dev/sdd0` and `/dev/sdd1`; it contains no `/dev/sda`, `/dev/uhadev`, `/mnt/usb`, `usb-storage`, or UAS string (§5.4). Recording writes files through DFS; no USB DFS volume = no USB-SSD write sink. `sdd.ko` is byte-verified as the SD driver. |
| Is this a pure **model/menu gate** over a present backend? | **No — the S5 II file-service sink is absent** `[PROVEN]` | The generic host stack exists, but the S5 II `dfs` has no USB backend. This is a **structural missing-sink negative**, not merely a hidden trigger, and it matches the S5 IIX-only feature statement. The `sdd.ko` identity is byte-verified. |
| Is the backend a **stub**? | **No** `[PROVEN]` | The FSM and media selector are real code with real consumers (media manager, recorder gate). |
| Is the Linux **mount/write layer missing**? | **Yes — `PROVEN`** | `usbhoststart` contains no `mount`; no udev/mdev/hotplug; `dfs` only handles `/dev/sdd0`/`/dev/sdd1`; no `usb`/`sda`/`uhadev` string in `dfs`. |

**Short version:** the S5 II is *hardware-capable* and contains a **real generic USB host
stack** (`usbhoststart`, `uha`, `evm_UsbHost_ctrl`, `evm_usbif`), but its Linux file
service `dfs` opens only `/dev/sdd0`/`/dev/sdd1`. Because the recorder's file writes go
through `dfs`, the stock S5 II has **no USB-SSD recording sink**; the USB host stack is
for tethering/service and does not change this. The `dfs` path set is a decisive,
structural negative; `sdd.ko` is byte-verified as the SD driver. No RTOS state
write can create a DFS USB volume. This
matches the S5 IIX-only status of USB-SSD recording.

---

## 2. `evm_usbif.c` — 0x1_1D08_6520 … 0x1_1D08_82F8

### 2.1 Window boundaries and source attribution

- `0x1_1D08_6520` is **not** code: it is a literal-pool entry holding
  `0x000000011E759730`, the pointer to the string `evm_usbif.c` `[PROVEN]`.
- The first function in the window starts at `0x1_1D08_6530` `[PROVEN]`.
- `0x1_1D08_82F8` is the next literal-pool entry (pointer to `evm_usbif.c` again);
  the last code before it belongs to the function beginning at `0x1_1D08_82xx`.
- The same source string is referenced at `0x1_1D08_7628`, `0x1_1D08_7FD0`,
  `0x1_1D08_8070`, and `0x1_1D08_82F8` `[PROVEN]`.

### 2.2 Message dispatcher — function start `0x1_1D08_5FE0`

`0x1_1D08_6000` is **mid-function**; the real entry is `0x1_1D08_5FE0` `[PROVEN]`.
The function reads the command word at `[msg+0x8]` and dispatches:

| Command | Handler | Handler behavior | Status |
|---|---|---|---|
| `0x1010` | `0x1_1D08_60B0` | checks `[msg+0x10] == 5`, then `0x1_1CF3_E760` | `[PROVEN]` |
| `0x10AB` | `0x1_1CF6_45C0` | `M_SET_USB_HOST`: writes `3` to `0x1_15D7_10FC`; calls `0x1CB9_0650(0x2D3)` then `0x1CB8_FEB0(0x2D3)` | `[PROVEN]` |
| `0x10AC` | `0x1_1CF6_4600` | `M_SET_USB_POWERASSIST`: writes `0` to `0x1_15D7_10FC`; same two calls | `[PROVEN]` |
| `0x10AF` | `0x1_1D08_6098` → `0x1_1D08_6930` | USB power-assist state machine (`[0x1_160B_8850]`, `[0x1_160B_884C]`); no host role | `[PROVEN]` |
| `0x1000` | `0x1_1D08_6C00` | USB device/interface teardown; then `0x1_1D02_4ED0(8)`; returns `0xF010_0002` | `[PROVEN]` |
| `0x1001`, `0x1002` | `0x1_1D08_6098` | same as `0x10AF` | `[PROVEN]` |
| other | — | returns the command unchanged | `[PROVEN]` |

**Note:** the earlier `USBSSD_MAP_REPORT.md` §8.1 pairing (`0x10AF → 0x1CF6_4600`) is
off by one; the correct dispatch is `0x10AC → 0x1CF6_4600`, `0x10AF → 0x1D08_6930`.
This does not change the conclusion.

### 2.3 Mode-4 sub-command dispatcher — `0x1_1D08_6120`

The service-mode async callback registered by `0x1FCE_0ED0` is `0x1_1D08_6120`
`[PROVEN]` (prior work; confirmed here):

- It accepts `w0 <= 0x33` (52 entries).
- Jump table: `int16` array at `0x1_1E75_9698` (`0x1_1D08_6500` holds the pointer),
  base `0x1_1D08_6160`, target = base + `sxth(entry) * 4` `[PROVEN]`.
- Many entries are `-8` or `-13` (invalid/default); the valid entries fan out into the
  `evm_usbif` blocks below.
- The table pointer is confirmed at off `0xCCB_7610`; the literal `0x1E759698` is at
  `0x1_1D08_6500` (off `0xCCB_74F0`) `[PROVEN]`.

### 2.4 Function map inside the window

| Function | Role (inferred from call graph and stores) | Evidence |
|---|---|---|
| `0x1_1D08_6530` | USB interface deinit/reset; clears `+0xDC1`-class state, `+0x4E4`, `+0xDAC`, `+0x2542`, host state word | `[PROVEN]` stores/calls |
| `0x1_1D08_6610` | power-on/attach init: `0x1D1E_A160(3)` semaphore, `0x1D1E_A1A0(0x2000,-1)`, `0x1FCE_0ED0`, sets `0x1_160B_8850 = 1` | `[PROVEN]` |
| `0x1_1D08_6660` | sets `0x1_160B_884C = 3`, clears mode bytes, notifies `0x1FCE_0C40`, returns `1` | `[PROVEN]` |
| `0x1_1D08_6700` | event gate: if `[0x1_160B_88xx] != 0` return, else `0x1D08_6610` | `[PROVEN]` |
| `0x1_1D08_6720` | USB device connection-type handler (w0 1..11); builds a 76-B notification at `sp+0x20` and calls `0x1FCE_0BA0`; updates `0x1_160B_8846/884C/8850` | `[PROVEN]` |
| `0x1_1D08_6930` | `M_SET_USB_POWERASSIST` state machine; switches on `0x1_160B_884C`, sets `0x1_160B_8850 = 2`, `+0x1CB0`/`+0x1CAF` | `[PROVEN]` |
| `0x1_1D08_6B30` | `if ([0x1_160B_8850] == 2) 0x1D08_6660();` host/device state helper | `[PROVEN]` |
| `0x1_1D08_6BE0` | returns `[0x1_160B_8850] == 2` | `[PROVEN]` |
| `0x1_1D08_6C00` | if `[0x1_160B_8850] != 3` return; deinit `0x1D08_6530`, clears `+0x1CB0`/`+0x1CAF`/`+0xDCF`, `+0x1CAF=2`, calls `0x1CFF_D420`, then handles media type 0/4/5/7/9 | `[PROVEN]` |
| `0x1_1D08_6D10` | getter: `[0x1_160B_8850]` | `[PROVEN]` |
| `0x1_1D08_6D30` | getter: `[0x1_160B_884C]` | `[PROVEN]` |
| `0x1_1D08_6D50` | setter for `0x1_160B_8850`/`884C` + `0x1D1E_A160/A1A0` mutex | `[PROVEN]` |
| `0x1_1D08_7430` | host/mode state update using `0x1_160B_8868` | `[PROVEN]` |
| `0x1_1D08_78B0` | predicate: `([0x1_160B_8850]-1 <= 1) && [0x1_160B_884C] == 9` and `[0x1_160B_8846] != 0` | `[PROVEN]` |
| `0x1_1D08_7FE0` | `USB_StartHost` entry: sets USB device state 0/1/2 at `0x1_160B_8858` and posts message `0x10AB` via `0x1FCE_12F0`; it does **not** itself perform a physical VBUS/role switch. Physical host start is unproven. | `[PROVEN]` state/message; `[UNKNOWN]` physical role switch |
| `0x1_1D08_8080` | notify only: `0x1FCE_13B0` | `[PROVEN]` |
| `0x1_1D08_80A0` | sets mode byte `0x1_160B_8868` (0/1) with `+0x6BF5` checks; calls `0x1CF6_4540/4520` | `[PROVEN]` |
| **`0x1_1D08_81E0`** | **media selector** (see §2.5) | `[PROVEN]` |
| `0x1_1D08_8300` | host/media transition wrapper around `0x1D08_81E0`; calls `0x1CF6_46E0/4640/4560` | `[PROVEN]` |
| `0x1_1D08_84E0` | second host/media transition path | `[PROVEN]` |
| `0x1_1D08_88B0` | called once from the TSK4302 command loop at `0x1D0A_BBCC` | `[PROVEN]` |
| `0x1_1D08_8AB0` | called from 14 sites (command loop, recorder/media) | `[PROVEN]` |

**No MMIO in the window.** A scan of every `ADRP` in
`0x1_1D08_6520..0x1_1D08_8400` finds **zero** pages in `0x1980_0000..0x19A0_0000`
(DWC3/xHCI), `0x0D00_0000..0x0D20_0000` (GIC), or any other MMIO range `[PROVEN]`.
The module is a pure state/message layer.

### 2.5 Media selector `0x1_1D08_81E0` (the real "USB-SSD" switch)

The function returns `w19` (media available) and writes a mode `w20` through `x21`:

```
b = *(u8*)(0x1_1608_CBE0 + 0x6000)
if (b[0x6A0A] == 1) { ... b[0x6A25] == 1 -> mode 0, == 2 -> mode 1 ... }
if (b[0x6BFA] == 1) { ... b[0x6BFB] ... }
if (b[0x6A23] == 1) -> mode 0
if (b[0x6A08] == 1) -> mode 1
else:
    w20 = (b[0x6BF5] == 1) ? 3 : 2
    w19 = (b[0x6BF5] == 1) ? 1 : 0
if (0x1D03_4120() == 0) { w20 = 3; w19 = 0; }   // not available
```

- **Mode 3 is the USB-SSD media**; mode 2 is the normal SD/other media `[INFERRED,
  strongly from the callers and the `+0x6BF5` gate]`.
- Callers: `0x1_1CF6_4178` (host FSM), `0x1_1D03_5DBC`, `0x1_1D04_0348` (media manager),
  `0x1_1D08_8314` `[PROVEN]`.
- `0x1_1D04_0348` calls the selector, then reads `0x1_1CF6_3C10` (host state `10FC`) and
  requires state `3` or `7` before proceeding; otherwise it arms a 1000 ms retry timer
  `[PROVEN]`. This is a real media-selection state machine, not a stub.
- `0x1_1D03_4120` is a one-byte getter at `0x1_15E6_6ACE`; in the live dump it is `03`
  `[PROVEN]`, so the "not available" override is not active at dump time.

**Consequence:** the S5 II can *represent* USB-SSD as a media type. Representation is not
a write sink; the selector only chooses a mode number.

---

## 3. `0x1_15D7_10FC` / `0x1_15D7_10F8` — Full Trace

### 3.1 Pointer xrefs (complete)

`rtdump_xrefs.py xref 0x1_15D7_10F8 0x1_15D7_10FF` returns **11 qword pointers**, and
**all 11 are inside `0x1_1CF6_3C20..0x1_1CF6_4638`** `[PROVEN]`:

| Pointer site | Target |
|---|---|
| `0x1CF6_3C20` | `10FC` |
| `0x1CF6_3C60` | `10FC` |
| `0x1CF6_3C68` | `10F8` |
| `0x1CF6_43C8` | `10F8` |
| `0x1CF6_43D0` | `10FC` |
| `0x1CF6_44C8` | `10FC` |
| `0x1CF6_4590` | `10FC` |
| `0x1CF6_4598` | `10F8` |
| `0x1CF6_45B0` | `10F8` |
| `0x1CF6_45F8` | `10FC` |
| `0x1CF6_4638` | `10FC` |

There is **no** ADRP+ADD xref and **no pointer from any other module** `[PROVEN]`.
The two words are module-local to `evm_UsbHost_ctrl.c`.

### 3.2 Readers / writers

| Site | Access | Meaning |
|---|---|---|
| `0x1CF6_3C10` | read `10FC` | getter `usb_host_state()` |
| `0x1CF6_3C30` | read `10F8`, `10FC` | returns `1` iff **both are zero** (idle) |
| `0x1CF6_3D00` | read/write both | main FSM (states 0..7) |
| `0x1CF6_4420` | read `10FC` | if `(state & ~4) == 3` and `[0x1_0FA4_B844] == 2` and `+0x6BF5 == 1` → `0x1D04_01C0` + `0x1CF6_3CB0` |
| `0x1CF6_45A0` | read `10F8` | getter |
| **`0x1CF6_45C0`** | **write `10FC = 3`** | `M_SET_USB_HOST` |
| **`0x1CF6_4600`** | **write `10FC = 0`** | `M_SET_USB_POWERASSIST` / clear |
| `0x1CF6_4640` | read/write a *different* global (`0x1_0FA4_B840`, via `0x1CF6_46B0`) | USB UI state, not `10FC` |

`10F8` is written only by the FSM itself (e.g. `0x1CF6_3F80` sets `10F8 = 1` after a
successful state-3 transition). There is **no external writer** `[PROVEN]`.

Live values in `rtdump.bin`: `10F8 = 0`, `10FC = 0` `[PROVEN]` — host FSM idle at dump
time (camera was in PC/tether mode).

### 3.3 Main FSM `0x1_1CF6_3D00`

- Single direct caller: **`0x1_1D0A_BC1C`**, inside TSK4302 (`0x1D0A_B800`, Core 2), the
  main command/event loop `[PROVEN]`. The FSM is polled once per loop iteration, not by a
  dedicated USB task.
- `10F8 == 1` path calls `0x1D02_7770`; `10F8 == 0` path calls `0x1CB6_5F60`. Both are
  mode guards (PC/device connection), not host control `[INFERRED]`.
- State `10FC == 3` path (`0x1CF6_3F0C`): checks `+0x6BFA == 0x201`, calls
  `0x1D03_EDF0`, then `0x1D08_78B0`; on success sets `10FC = 3`, `10F8 = 1`, and calls
  `0x1D08_7FE0` / `0x1D08_8080` / `0x1FCE_10C0(5,0)` `[PROVEN]`.
- The FSM calls the `evm_usbif` getters/setters: `0x1D08_6D10` (7×), `0x1D08_6B30`
  (2×), `0x1D08_78B0` (3×), `0x1D08_7FE0`, `0x1D08_8080`, `0x1D08_81B0`,
  `0x1D08_81E0`, `0x1D08_84E0` `[PROVEN]`.
- It calls the service functions `0x1_1FCE_10C0` (2×) and tails/relays
  into `0x1_1FCE_12F0`, `0x1_1FCE_13B0`, `0x1_1FCE_1430` via `evm_usbif` `[PROVEN]`.
  `SVCWIN.BIN` now covers this window; `0x1FCE12F0` posts message `0x10AB`
  (`M_SET_USB_HOST`) and does **not** issue an ICC command.
- **No MMIO, no ICC write, no mount call** is visible anywhere in
  `0x1_1CF6_3C00..0x1_1CF6_5000` `[PROVEN for the dumped range]`. A full ADRP scan finds
  zero pages in DWC3/xHCI/GIC ranges.

### 3.4 The precise limit

`rtdump.bin`'s `app` span ends at **`0x1_1FCD_0000`**. The service/PTP module at
`0x1_1FCE_xxxx` is now covered by the live `SVCWIN.BIN`
(`0x1_1FCD_0000..0x1FD8_0000`). The disassembly shows:

> `0x1FCE12F0` writes the requested host mode and posts message `0x10AB`
> (`M_SET_USB_HOST`) through `0x1D3B3890`. It does **not** issue an ICC command.
> `0x1FCE10C0`/`0x1FCE13B0`/`0x1FCE1430` still need message-consumer tracing, but
> the old “undumped ICC host request” inference is not supported.

The SVCWIN USB-storage code is MSC target/gadget (`usb_mnt_middle.c`,
`usb_mnt_msc_middle.c`, `MATSHITA`/`LEICA` INQUIRY, `\USBTEST0.tmp`), not a
host-side SSD mount. This does not affect the SSD recording conclusion.

It does **not** affect the SSD recording conclusion: even a fully proven host trigger
would only enumerate an SSD, and the S5 II file service `dfs` has no USB volume to write
to (§5.4). The trigger gap explains *how* tethering/service host mode starts, not whether
an SSD file sink exists.

---

## 4. `M_SET_USB_HOST` / `M_SET_USB_POWERASSIST` and `0x1_1CC3_0120`

### 4.1 The `0x1_1CC3_0120` table is a UI string table, not a control table

The qwords at `0x1_1CC3_0100..0x1_1CC3_017F` are pointers to UI event/error strings:

| Table slot | String VA | Content |
|---|---|---|
| `0x1CC3_00F8` | `0x1DEF_A308` | `UIEventOtherUSBSetting_Right` |
| `0x1CC3_0100` | `0x1DEF_A1F8` | `UIEventOtherMenu.c` |
| `0x1CC3_0120` | `0x1DEF_A238` | `%s::%s(%d) : fail : ucUSBPowerAssist = 0x%X, mARROW_POS = 0x%X(M_SET_USB=0x%X, M_SET_USB_POWERASSIST=0x%X).` |
| `0x1CC3_0128` | `0x1DEF_A2A8` | `%s::%s(%d) : fail : ucUSBHost = 0x%X, mARROW_POS = 0x%X(M_SET_USB=0x%X, M_SET_USB_HOST=0x%X).` |
| `0x1CC3_00F8` (Set) | `0x1DEF_A328` | `UIEventOtherUSBSetting_Set` |

`[PROVEN]`: these are **log/UI event names** tied to `UIEventOtherMenu.c`. They are not
a host-controller dispatch table, not a VBUS table, and not a mount table.

### 4.2 UI sender path

The event handler at **`0x1_1CBE_1840`** does:

```
w19 = menu value
... UI helpers ...
*(u32*)0x1_0FA3_A04C = w19
x2 = 0x1_0F9F_BB18
w0 = 0x10AB
bl 0x1CCD_49B0          ; post M_SET_USB_HOST
```

and `0x1_1CBE_1980` does the analogous `0x10AE` post `[PROVEN]`.
This confirms the message IDs are generated by a **UI/menu event**, not by a hardware
interrupt or a USB class driver.

### 4.3 Handler behavior

- `0x1CF6_45C0` = three instructions plus two capability calls: `STR 3` to `10FC`,
  `0x1CB9_0650(0x2D3)`, `0x1CB8_FEB0(0x2D3)`. The two callees are UI/status
  notification helpers (both also used from UI state code); neither touches MMIO
  `[PROVEN]`.
- `0x1CF6_4600` = `STR 0` to `10FC` + the same two calls `[PROVEN]`.
- `0x1D08_6930` (`M_SET_USB_POWERASSIST`) manipulates the USB **device/charger** state
  (`0x1_160B_8850`, `0x1_160B_884C`) and `0x1_1608_CBE0+0x1CB0/0x1CAF`; it never starts
  host mode `[PROVEN]`.

**Classification:** `M_SET_USB_HOST` / `M_SET_USB_POWERASSIST` are a **UI/state layer**.
They are real handlers (not stubs), but they only move an RTOS state variable that the
`evm_UsbHost_ctrl` FSM consumes. They do not perform a physical host-role/VBUS switch.

---

## 5. Linux Rootfs and Host Stack (S5 II)

### 5.1 Recovered init scripts (S5 II, from the live rootfs dump)

The decoded rootfs1 fragment `/tmp/rootfs1_frag7_dec.bin` contains contiguous
script text. Exact script bodies:

**`/etc/init.d/usbhostinit`** (180 B, decoded offset 113186):

```sh
#!/bin/sh
# usb-host init script
echo "### modprobe usbcore"
modprobe usbcore
echo "### modprobe uhadev"
modprobe uhadev
cd /usr/pvc/bin
# activate "usbh_agent" process
./uha&
```

**`/etc/init.d/usbhoststart`** (458 B, decoded offset 113366):

```sh
#!/bin/sh
# usb-host start script
export LD_LIBRARY_PATH=/usr/pvc/lib
export PATH=/bin:/sbin:/usr/bin:/usr/sbin:/usr/pvc/bin
echo "054c:0cfe:u" > /sys/module/usb_storage/parameters/quirks
modprobe xhci-plat-hcd
RET=$?
if test 0 -ne $RET; then
    echo "xhci-plat-hcd : modprobe failed($RET)"
    exit 255
fi
modprobe dwc3-milbeaut hostmode=1
RET=$?
if test 0 -ne $RET; then
    modprobe -r xhci-plat-hcd
    echo "dwc3-milbeaut : modprobe failed($RET)"
    exit 255
fi
```

**`/etc/init.d/usbhoststop`** (292 B, decoded offset 113824): unloads
`dwc3-milbeaut`, then `xhci-plat-hcd`, then clears the quirk `[PROVEN]`.

Key facts:

- The script **does not mount anything** `[PROVEN]`.
- The `echo ... > /sys/module/usb_storage/parameters/quirks` line proves the vendor
  expects the kernel `usb_storage` module/built-in to exist. `usb_storage.ko` is **not**
  in the 1,528-file module list, so it is **built into the kernel** `[INFERRED, very
  strong]`.
- `054c:0cfe:u` is a usb-storage quirk (vendor `0x054c`, product `0x0cfe`, flag `u` =
  ignore UAS / use bulk-only). This is a concrete sign that a real USB mass-storage
  device was tested with this stack `[PROVEN for the line; INFERRED for the device]`.
- `usbhoststart` loads `xhci-plat-hcd` **before** `dwc3-milbeaut hostmode=1`, the standard
  order for a DWC3 host-mode switch `[PROVEN]`.

This is the real **generic host-start path** (vendor terms `usbhoststart` / `uha` /
`USB_StartHost`), and it is proven present. It is not an SSD file service: it starts the
controller and leaves enumeration to the generic kernel stack. The S5 IIX-only SSD
feature requires a *file-service* volume on top, which the S5 II `dfs` does not have
(§5.4).

### 5.2 `uha` — USB Host Agent

`/usr/pvc/bin/uha` (10,328 B, stripped ELF, `extracted/rfs2/uha`):

- `CPU_Icc_Open(0xFFFF_C003)` at `0x4013EC` → ICC channel **`0xC003`** `[PROVEN]`.
- Main loop reads 128-byte ICC messages and switches on `buf[1]`:
  - `1` → `fork()` + `system("/etc/init.d/usbhoststart")`
  - `2` → `fork()` + `system("/etc/init.d/usbhoststop")`
  - reply writes `buf[2] = 0x62` (`'b'`) on success `[PROVEN]`.
- A pthread at `0x401300` reads `/dev/uhadev` and forwards bytes to ICC `[PROVEN]`.
- It imports only `CPU_Icc_*`, `open/read/write/close`, `system`, `fork/waitpid`,
  `pthread_*`; it has **no** `mount`, `ioctl`, `scsi`, or `libusb` import `[PROVEN]`.

So `uha` is a thin **request/response agent**: RTOS → ICC `0xC003` → shell script;
`/dev/uhadev` → ICC. Any block/SCSI work would have to live in `uhadev.ko`, not in `uha`.

### 5.3 `uhadev.ko` — present but unreadable

- Rootfs2 file list: `/lib/modules/4.19.124/kernel/drivers/char/uha/uhadev.ko`,
  **16,352 B** `[PROVEN]`.
- In the sparse rootfs2 image `/tmp/rootfs2-menu.sqsh`, the file is stored in
  fragment 12 at `start_block = 0x5926C7`, compressed span `0x8450`, fragment offset
  81,768. That fragment is a **hole** (all zero bytes); LZO decompression returns `-4`
  `[PROVEN]`.
- Therefore **the implementation of `uhadev.ko` is `[UNKNOWN]`**. It is the only
  candidate for a raw USB block/SCSI bridge that would not need a filesystem mount.

### 5.4 Decisive negative: `dfs` is SD-only (no USB-SSD sink)

`s5ii_dfs.elf` is the S5 II Linux file service that serves the recorder's DFS requests
(477,648 B, stripped, reconstructed from the live rootfs). Its complete device/path
string set is:

| File offset | String | Meaning |
|---|---|---|
| `0x6CB28` | `modprobe sdd debug_log_addr=%lld debug_log_size=%d` | SD device driver load |
| `0x6CB60` | `/dev/sdd0` | SD slot 0 |
| `0x6CE88` | `/dev/sdd1` | SD slot 1 |
| `0x6CDC0`..`0x6CE10` | `FAT12`, `FAT16`, `FAT32`, `EXFAT` | filesystem parsers for the SD volumes |

It contains **no** `/dev/sda`, `/dev/sdb`, `/dev/uhadev`, `/mnt/usb`,
`usb-storage`, `usb_storage`, `uas`, or meaningful `SSD` string `[PROVEN]`. (The only
`SSD` byte sequence is inside high-entropy data at `0x7139C`, not a C string.) It has no
USB device path, no SCSI pass-through, and no mount helper `[PROVEN]`.

**Logical closure (the decisive chain):**

1. The recorder writes MOV/ProRes files through the RTOS DFS API
   (`DFS_Open/Write/Close`), which proxies to this Linux `dfs` `[PROVEN]`
   (`s5ii_dfs_opcode_table.md`, `dfs` audit).
2. `dfs` exposes only two volumes, both opened as `/dev/sdd0` and `/dev/sdd1`
   `[PROVEN]`; the SD identity of those devices is `[PROVEN]` from the live
   `sdd.ko` (`modinfo`, symbols, no USB/SCSI/UAS), the static `c 80,0`/`c 80,1`
   nodes, `/dev/sda` being the separate `b 8,0` block device, and the
   `sdhci-milbeaut.ko` SD host controller.
3. There is no third USB-backed volume, no `/dev/sda` path, and no hotplug/mount
   consumer `[PROVEN for the audited binaries]`.
4. Therefore stock S5 II has **no file-service sink to which a video file can be
   written over USB-C** `[PROVEN]`.

Boot-chain note: rootfs1 remains root; rootfs2 is mounted only at `/mnt/rfs2`
by `netstart`, with no `pivot_root`/`switch_root`/`chroot`. The rootfs2 file list
contains no `dfs`; `/usr/pvc/bin/dfs` in rootfs1 is the only copy and is a
regular file, so the audited binary is the runtime file service.

The native-FAT fallback (`0x1_0FA4_B26C != 0`, which bypasses the Linux proxy) does not
rescue this: its storage device is the `sdd` interface (SD character driver,
`[PROVEN]` from `sdd.ko`), and `uhadev` is a char device, not a block volume. There is no USB block
device in either the proxy or native path `[PROVEN]`.

This is the structural reason the feature is S5 IIX-only. It is stronger than the
earlier "no trigger found" statement: even if the generic host stack started and the
SSD enumerated as `/dev/sda`, `dfs` would have no way to address it. The real generic
host stack (`usbhoststart`, `uha`, `USB_StartHost`, `evm_UsbHost_ctrl`, `evm_usbif`)
remains present and proven; it is simply not an SSD recording backend.

**Counterfactual required state (for the record):** (1) generic host start,
(2) SSD enumeration, (3) `+0x6BF5 == 1` so the media selector returns mode 3, and
(4) a **USB-capable DFS volume**. Stock S5 II can in principle reach (1)–(2) through the
generic host stack and (3) is a writable RTOS byte, but (4) is absent from its `dfs`.
No combination of stock S5 II states can therefore produce a recorded SSD file.

Supplementary observations:

- The DFS volume table at `0x1_15D4_8A38` is 3 × 0x18 bytes. Live dump: entry 0
  populated (`A=0x7F85_A68FC0`, `dev=0`), entries 1 and 2 empty (`dev=0xFFFF_FFFF`)
  `[PROVEN]`. The third slot exists, but the `dfs` binary has no USB device string to
  populate it; it is not a USB-SSD volume.
- `ua` / `ua_p2` are USB **gadget** mass-storage agents (`/dev/g_ms`, `/dev/scullp0`,
  SCSI target strings), not host storage `[PROVEN]`.
- `usbd` is the FunctionFS/PTP bridge; no mount/SCSI host strings `[PROVEN]`.

### 5.5 Mount / hotplug audit

- `usbhoststart` has no `mount` `[PROVEN]`.
- The recovered rootfs list contains **no** `mdev.conf`, `udev` daemon, `hotplug`
  script, `usbmount`, or `autofs` `[PROVEN]`.
- The live `/etc/fstab` was recovered from the rootfs1 dump. It contains only
  `tmpfs` and `devpts` mounts and **no USB entry** `[PROVEN]`. `mount -a` runs at
  boot only, not on hotplug.
- The live `/dev` nodes distinguish the paths: `/dev/sda` is `b 8,0` (USB/SCSI
  block name), while `/dev/sdd0` and `/dev/sdd1` are `c 80,0`/`c 80,1` (Panasonic
  `sdd` character devices) `[PROVEN]`.
- No audited daemon (`uha`, `dfs`, `usbd`, `ua`, `nws`, `picm`, `ptpip`) contains a
  mount or `/dev/sd[a-z]` path `[PROVEN for audited binaries]`.
- **New service-command audit (2026-11-28):** the 170-entry service table in
  `SVCWIN.BIN` contains no handler that calls `USB_StartHost` (`0x1D087FE0`) or
  the host state machine `0x1CF63D00`. `sethosttrue`/`sethostfalse` are
  sub-micon diagnostic flags (`sub_micon_ctrl_util.c`), not USB host. `mov_test`
  is a movie test CLI, `rd`/`wr` only use already-mounted DFS volumes, and
  `dfs` is a disabled stub. No service command starts host or mounts an SSD
  `[PROVEN static]`.

**Conclusion:** on the audited S5 II rootfs, an SSD could be *enumerated* by
`usb_storage` (built-in), but the **file service `dfs` has no USB volume**. This is a
`PROVEN` structural negative: no mount, no `/dev/sda` path, no `/mnt/usb`, no
`usb-storage`/UAS string in `dfs` (§5.4). The generic host stack is real and remains
present; it is not an SSD recording sink. `uhadev.ko` is the only theoretical bypass,
but it is a char status/event device used by `uha`, and no audited code uses it for
file I/O; the `dfs` negative is decisive for the recorder's file path.

### 5.6 What the S5 II kernel does contain

From `s5ii_rootfs1_files.txt` + `s5ii_rootfs2_files.txt`:

- `xhci-plat-hcd.ko` (19,448 B), `dwc3.ko` (240,920 B), `dwc3-milbeaut.ko`
  (14,912 B), `usbmon.ko`, `usbserial.ko`, `ipheth.ko`, `rndis_host.ko`,
  `uhadev.ko` (16,352 B).
- **Correction:** the trimmed file list does not show the `.ko` files, but a full
  `modules.dep`/`modules.alias` block recovered from `s5ii_rfs1_frag18.bin` lists
  `usb-storage.ko`, `uas.ko`, `scsi_mod.ko`, `sd_mod.ko`, and `exfat.ko`. They may be
  built-in or their files were not captured. This means the kernel **can** enumerate
  a USB SSD; it does not create a DFS USB volume.
- The same block shows `extra/sdd.ko: extra/pvc_dfs_lock.ko`; `sdd.ko` does not
  depend on `scsi_mod`, `sd_mod`, `usb-storage`, or `uas`. Strong evidence it is the
  SD device driver (character driver).
- `ipheth`/`rndis_host` prove host mode is also used for **USB tethering**, which is a
  plausible non-SSD reason for the entire host stack to exist in the S5 II.

---

## 6. Full Firmware Images — S5 II vs S5 IIX

### 6.1 Container structure

Both `.UPD` files are 179,207,168 B, magic `UPD\0`, 512-byte blocks, 58 partition
entries at `0x2DC` (92 B each), data area at `0x08000` `[PROVEN]`.

- `S5m2_V37.bin` header model: `MC8223`, version `0x0374`.
- `S5m2XV27.bin` header model: `MC8223X`, version `0x0274`.
- Partition table entries carry a per-partition **plaintext SHA-256** at `+0x2C..+0x4B`
  and a 12-byte nonce at `+0x4C..+0x57`; `flags=3` partitions are AES-CTR encrypted
  (prior `lumix-fullframe-reverse` analysis; entropy 8.00) `[PROVEN]`.

### 6.2 Digest comparison (S5 II V3.7 vs S5 IIX V2.7)

48 of 58 partitions have **identical size and identical plaintext SHA-256**. The 10 that
differ are:

| Partition | S5 II V3.7 size | IIX V2.7 size | Digest |
|---|---|---|---|
| `program` | 46,923,776 | 46,923,776 | **DIFF** |
| `compress_pr` | 16,777,216 | 16,777,216 | **DIFF** |
| `postboot1_r` (group 1) | 6,553,600 | 6,553,600 | **DIFF** |
| `postboot3_r` (group 1) | 8,257,536 | 8,257,536 | **DIFF** |
| `postboot5_r` (group 1) | 1,835,008 | 1,835,008 | **DIFF** |
| `postboot1_r` (group 2) | 6,160,384 | 6,160,384 | **DIFF** |
| `postboot3_r` (group 2) | 13,893,632 | 13,893,632 | **DIFF** |
| `postboot5_r` (group 2) | 1,703,936 | 1,703,936 | **DIFF** |
| `eep_fix` | 131,072 | 131,072 | **DIFF** |
| `osdover` | 16,252,928 | 16,252,928 | **DIFF** |

All host-related partitions are **identical**: `usbcharge`, `hm_c_ddr`, `hm_d_ddr`,
`hr_c_prog`, `hr_d_prog`, `hr_c_ddr`, all `hm_d_nw_*`, `osddata`, `music`, `menu_save`
`[PROVEN]`.

**Critical caveat:** the two images are **different firmware versions** (3.7 vs 2.7).
The 10 differing partitions are consistent with a model delta, a version delta, or both.
They cannot be attributed to the IIX SSD feature from this comparison alone.

### 6.3 Rootfs extraction status

- Neither `.UPD` contains a plaintext SquashFS (`hsqs` magic count = 0) or an
  extractable gzip kernel `[PROVEN]`.
- The Linux rootfs is **not a named partition** in either image (unlike the old S5
  `MC801`, which lists `zimage`/`rootfs1`/`rootfs2`). It is embedded in one of the
  encrypted/compressed partitions (`compress_pr`/`program`/`postboot*`) `[INFERRED]`.
- The S5 II rootfs used in this report came from a **live RAM dump**, not from the
  `.UPD`; it is S5 II-only. No S5 IIX rootfs was dumped.
- Therefore **a direct S5 II vs IIX comparison of `usbhoststart`, `uha`, `dfs`, or
  `uhadev.ko` is impossible with the available artifacts** `[PROVEN negative]`.

### 6.4 What the IIX would need to differ in

Because neither menu XML contains a `usb`/`ssd` string (`grep -ic usb` = 0 on both
`MC8223_allmenu.xml` and `MC8223X_allmenu.xml`), IIX SSD support is **not a visible menu
item in either model** `[PROVEN]`. Because the S5 II `dfs` is SD-only (§5.4), the IIX must
differ in at least one of:

1. a **USB-capable `dfs`** (or equivalent file-service volume) in the IIX rootfs — the
   necessary sink; or
2. an automatic trigger in `program`/`postboot` (RTOS) that starts host mode **and** a
   USB file service; or
3. a different `osdover` UI resource (e.g. an SSD media indicator), which is cosmetic.

The digest table shows `program`, `compress_pr`, `postboot*` and `osdover` differ, but the
FW 3.7 vs 2.7 confound prevents attributing any one of them to the IIX SSD feature. The
`dfs` sink is the structural requirement; without a USB-capable `dfs`, no trigger can
make the S5 II write video to an SSD.

---

## 7. Classification

| Layer | Status | Evidence |
|---|---|---|
| **USB-C / DWC3 hardware** | **Present** `[PROVEN]` | DTB `snps,dwc3` @ `0x1988_0000`; USB-C 10 Gbps; same body class as IIX. |
| **Generic Linux host controller stack** | **Present** `[PROVEN]` | `xhci-plat-hcd.ko` + `dwc3-milbeaut.ko hostmode=1` in `usbhoststart`; module files exist; also used for tethering. |
| **Linux USB mass storage (enumeration)** | **Present (module/built-in)** `[PROVEN metadata; INFERRED runtime]` | `usb_storage` sysfs quirk write in `usbhoststart`; full `modules.dep` lists `usb-storage.ko`/`uas.ko`/`scsi_mod.ko`/`sd_mod.ko`/`exfat.ko`. |
| **Linux file service (`dfs`) USB volume** | **Absent — `PROVEN`** | `dfs` contains only `/dev/sdd0`, `/dev/sdd1`, `modprobe sdd`, FAT12/16/32/EXFAT at `0x6CB28`/`0x6CB60`/`0x6CE88`/`0x6CDC0..0x6CE10`; no `/dev/sda`, `/dev/uhadev`, `/mnt/usb`, `usb-storage`, or UAS string. |
| **`uhadev.ko` raw block/SCSI bridge** | **Unknown / not a file service** `[UNKNOWN]` | File present (16,352 B), bytes missing (fragment hole); `uha` uses it as a char request/response device, not a mounted file volume. |
| **RTOS USB host state machine** | **Present and real** `[PROVEN]` | `0x1CF6_3D00`, states 0..7, single caller in TSK4302, real evm_usbif consumers. |
| **RTOS USB-SSD media selector** | **Present and real** `[PROVEN]` | `0x1D08_81E0` returns mode 3 iff `+0x6BF5 == 1`; called by media manager `0x1D04_0348`. |
| **RTOS host-start trigger to Linux** | **Message post, not ICC; no stock host trigger proven** `[PROVEN for 0x10AB; UNKNOWN consumer]` | FSM calls `0x1FCE10C0`; `0x1FCE12F0` posts `0x10AB` (`M_SET_USB_HOST`), not ICC. SVCWIN's USB storage code is MSC target/gadget. This is generic host mode only and does **not** affect the SSD-sink conclusion. |
| **Model-ID gate in USB modules** | **No direct reference** `[PROVEN negative]` | `evm_usbif`/`evm_UsbHost_ctrl` have no pointer to `0x1_0F93_601C`; all model-ID readers are elsewhere. |
| **Menu gate** | **No visible item in either model** `[PROVEN]` | 0 `usb`/`ssd` strings in both menu XMLs; UI event names exist but no stock XML node. |
| **Hardware absent** | **False** `[PROVEN]` | DWC3/xHCI/USB-C present. |
| **Stub backend** | **False** `[PROVEN]` | Real FSM, real media selector, real media-manager consumers. |
| **Stock S5 II USB-SSD recording sink** | **Absent — `PROVEN`** | `dfs` opens only `/dev/sdd0`/`/dev/sdd1` (§5.4); `sdd.ko` is the V11 SD device driver; the recorder has no file-service volume backed by USB. |

**Best-fit label:** *hardware-capable and host-stack-present, but **stock S5 II lacks the
USB file-service sink***. The `dfs` path set is a structural negative,
proven; not a missing trigger: even if the generic host stack enumerated an SSD, `dfs` could not
address it. The feature is S5 IIX-only; the S5 II's generic host stack is for
tethering/service, not SSD recording. It is **not** a stub and **not** hardware-absent.

---

## 8. No Write Is Proposed

The `dfs` path set is a structural negative and closes the question at the file-service
layer. A write experiment that forced `+0x6BF5`, `0x1_15D7_10FC`, or the
media selector would only exercise the generic USB host stack; it could not create a DFS
USB volume, because the missing volume is in the Linux `dfs` binary, not in a writable
RTOS state word. Such a write would therefore be **non-probative** for SSD recording and
is **not proposed**. Any such experiment is withdrawn; no write should be attempted.

Residual unknowns — the `0x1FCE` message-consumer chain, the unreadable
`uhadev.ko`, and un-dumped task entries — affect *how* the generic host stack is
triggered, not *whether* a file-service USB sink exists. The old “un-dumped
0x1FCE” gap is closed: SVCWIN covers it and shows a message poster plus MSC
target/gadget, not a host mount. The latter is settled for the audited `dfs` paths;
`sdd.ko` is byte-verified as the SD driver (§5.4). Only read-only follow-ups remain (§9).

## 9. Read-Only Follow-Ups (they do not change the S5 II conclusion)

These close residual *implementation* questions; the stock S5 II sink question is
settled for the audited `dfs` paths (`sdd.ko` byte-verified, §5.4).

1. **Trace the `0x10AB` message consumer** using the now-available SVCWIN
   disassembly. `0x1FCE12F0` posts `M_SET_USB_HOST`, not ICC; determine whether a
   later consumer invokes `uha`. This explains tethering/service, not an SSD file
   sink.
2. **Recover `uhadev.ko`** (rootfs2 fragment 12, 16,352 B) from a full rootfs2 image or a
   live read. Determine whether it is a raw block/SCSI bridge or only a status/event
   device. Even a raw bridge would not be used by the audited `dfs`, which has no USB
   device path.
3. **Dump the S5 IIX rootfs2** (and `program` if possible) and diff `uha`, `dfs`,
   `uhadev.ko`, `usbhoststart`, and the `+0x6BF5` writers. That is the only way to see
   how the IIX implements the USB-SSD volume that the S5 II `dfs` lacks.
4. **Live read-only observation** on a stock S5 II with an SSD attached: read `+0x6BF5`,
   `10FC`, `10F8`, the DFS volume table `0x1_15D4_8A38`, and check whether `/dev/sda`
   appears in Linux (if a Linux shell is available). No write is required or proposed.

---

## 10. Certainty / Limit Verdict

The S5 II (MC8223, FW 3.7) is hardware-capable and contains a **real generic USB host
stack** — DWC3 + `xhci-plat-hcd.ko` + `dwc3-milbeaut.ko hostmode=1`,
`usb-storage`/`uas`/SCSI/exFAT support in the full module dependency set,
`uha`/`uhadev.ko`, the RTOS `evm_UsbHost_ctrl.c` state machine (`0x1_1CF6_3D00`), and
the `evm_usbif.c` media selector (`0x1_1D08_81E0`, mode 3 iff `+0x6BF5 == 1`) — but the
S5 II Linux recorder file service `dfs` has only `/dev/sdd0`/`/dev/sdd1`, `modprobe sdd`,
and FAT12/16/32/EXFAT at file offsets `0x6CB28`, `0x6CB60`, `0x6CE88`, and
`0x6CDC0..0x6CE10`, with **no** `/dev/sda`, `/dev/uhadev`, `/mnt/usb`, `usb-storage`, or
UAS string. Because the recorder writes MOV/ProRes files through DFS, no USB-backed DFS
volume means no USB-SSD write sink.

The `dfs` path set and the two `open()` sites are `[PROVEN]`. The `/dev/sdd0/1`
identity is also `[PROVEN]`: `sdd.ko` was recovered from the live rootfs1 dump,
`modinfo` reports **“V11 SD device driver”**, and it has no USB/SCSI/UAS imports or
strings. It is the SD character/block interface, not USB storage. The full evidence
is in `research/evidence/rootfs1_live_2026-11-28/`, SHA-256
`ac8ed5fe3862b98f96a9884776cbeecb3c75a33b9354f7f178a23d5922f03fe8` for `sdd.ko`.
**Certainty: `PROVEN` for the audited `dfs`/`sdd.ko` path; `STRONGLY INFERRED` that no alternate stock sink exists.** The
self-contained verification handout is
`neon_handoff_usbhost/05_SSD_LIMIT_VERIFICATION.md`.

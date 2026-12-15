# S5 II Key-Dump Module Boundary & Input-Path Audit

Read-only static audit of `s5ii_key_prev_4k.dis`, `s5ii_key_16k.dis`, `s5ii_key_next_4k.dis`, `s5ii_key_helpers.dis`, `s5ii_key_impl.dis`, `s5ii_tasks.bin`, and `s5ii_dtb.dts`.

## 1. Key Finding: Why the M5 Input Probes Were Negative / Unsafe

The `0x11D528000..0x11D52DFFF` window surrounding the T-Kernel `KEY` task entry (`0x11D529340`) contains **five separate link-adjacent compilation units**. The `KEY` task itself is only **268 bytes long** (`0x11D529340..0x11D52944C`) and does **not** call either `0x11D3C75D0` (`0x17172000`) or the `0x11D5DF200` (`0x7B..0x7E`) GPIO driver:

| VA Range | Dump File(s) | Compilation Unit / Role | Hardware / Globals Touched | Relation to Camera Buttons |
| :--- | :--- | :--- | :--- | :--- |
| `0x11D528000..0x11D52869C` | `s5ii_key_prev_4k.dis` | 3-unit × 4-channel driver (`w20 <= 2`, `w19 <= 3`) | `0x1178AF4A0`, `0x1178AF740`, `0x1178AF838` | Unrelated (preceding module) |
| `0x11D5286A0..0x11D529330` | `s5ii_key_prev_4k.dis`, `s5ii_key_16k.dis` | Thin API wrappers calling `0x11D3C57F0..0x11D3C5A20` (`s5ii_key_helpers.dis` -> `s5ii_key_impl.dis`) | MMIO `0x17172000..0x171721B0`; DMA pointer `*(0x1172D5BA8)` | **Not a key controller.** `0x11D3C75D0` reads result count `*(0x17172024) - *(0x17172028)` and unpacks up to 63 big-endian (`rev`) 3-word DMA records (`ubfx #14,#12`, `ubfx #2,#12`) into a `0x500`-byte result array (20 B/entry) — a hardware vision/detection/DMA engine. Explains why `AF ON` never changed `0x17172020` or the `0x500`-byte table. |
| **`0x11D529340..0x11D52947F`** | `s5ii_key_16k.dis` (`s5ii_tasks.bin +0x3340`) | **T-Kernel `KEY` task** (`prio=51`, `stk=0x400`) | `0x0DFFB000` (`socionext,milbeaut-m20v-pmc-pinctrl` in `s5ii_dtb.dts`), `0x0D151018` (`socionext,misctop-m20v`), `0x10FAB21C0` (debug flag) | **Only a 2-bit PMC pin watcher** (268 B code + 48 B literals). Sleeps 100 ms (`bl 0x11CA37064(0x64)`), polls `*(0x0DFFB000)` bit 8 (toggles bit 13 of `*(0x0D151018)`) and bit 9 (logs `0x11EB933F8` via `0x11CA36A4C`). **No OSAL `DTQ`/`FLG` sink and no button-state RAM buffer.** |
| `0x11D529480..0x11D52ACDF` | `s5ii_key_16k.dis` | Separate 2-channel (`0..1`) GPIO-IRQ state machine | `0x10FA70380` (`stride 0x30`), `0x10FA703E0`, `0x10FA70410`, `0x0D1520C8` (`misc_top`), GPIO pins `0x7B`/`0x7C` (ch 0) & `0x7D`/`0x7E` (ch 1) via `0x11D5DF110`/`0x11D5DF200`/`0x11D5DF260` | **Separate module after `KEY`.** Not called by `0x11D529340`. Explains why `+0x20` callbacks at `0x10FA70380` were NULL and why calling `0x11D5DF200` on `0x7B..0x7E` caused a USB disconnect. |
| `0x11D52ACE0..0x11D52CFFF` | `s5ii_key_16k.dis` | ~90 debug-log stub functions | `0x11EB93410..0x11EB94AD0` strings; calls `0x11D5782D0` + `0x11D5661D0` and returns `0` | Unrelated logging stubs |
| `0x11D52D000..0x11D52DFFF` | `s5ii_key_next_4k.dis` | Subsequent driver module | `0x10FA9D218`, `0x1178AFB60`, `0x1178AFE44`; calls `0x11D576xxx..0x11D578xxx` | Unrelated |

---

## 2. Control-Flow Trace of the Actual T-Kernel `KEY` Task (`0x11D529340`)

Verified from `s5ii_tasks.bin` (`+0x3340`: `name="KEY"`, `PC=0x11D529340`, `prio=51`, `stk=0x400`) and `s5ii_key_16k.dis`:

1. **Startup debug check (`0x11D529350..0x11D529360`, `0x11D529434..0x11D52944C`):** reads bit 3 of `*(uint16_t *)(*(uint64_t *)0x10FAB21C0)`; if set, calls `fn = 0x11CA36A4C()` and `fn(0x11EB933C0)`.
2. **Main 100 ms poll loop (`0x11D529380..0x11D529430`):**
   - `bl 0x11CA37064(w0 = 0x64)` (`0x11D529384`).
   - Reads `w0 = *(uint32_t *)0x0DFFB000` (`0x0DC00000 + 0x3F8000 + 0x3000`, `pinctrl@dffb000`):
     - If bit 8 (`0x100`) is set (`0x11D529394 -> 0x11D5293E8`): optionally logs `0x11EB933E0`, then reads `*(uint32_t *)0x0D151018` (`misc_top@d150000 + 0x1018`) and writes `0x20000000` (if bit 13 was set) or `0x20002000` (if bit 13 was clear).
     - Re-reads `*(uint32_t *)0x0DFFB000` (`0x11D5293A0`): if bit 9 (`0x200`) is set and debug bit 3 is set, logs `0x11EB933F8`, sleeps another `100 ms` (`0x11D5293D0`), and re-checks bit 8.
3. **Conclusion:** `s5ii_tasks.bin` holds the 128 low-level Socionext/Milbeaut SDK tasks (`AUD_*`, `UART_RX`, `SEN_*`, `SRO*`, `B2B*`, `B2R*`, `R2Y*`, `IPU*`, `RSZ*`, `LTM*`, `TDNR*`, `JPEG`, `IPCUS0..23`, `IPCUR0..23`, `IDLE0..1`, `KEY`). None of the Panasonic application button/dial tasks are in `s5ii_tasks.bin` — they live in the **311-task OSAL application layer** (`s5ii_osal_names.bin` / `s5ii_osal_tasks.bin`).

---

## 3. Highest-Value Read-Only Targets to Locate Real Button & Display Paths

1. **Real button / dial input producer (`TSK4302` literal pool, 512 B read-only dump):**
   - `TSK4302` (`0x11D0AB800`) dispatches messages from **12 OSAL sender tasks** loaded via pointers at **`0x11D0AC170..0x11D0AC1C8`** (just past `s5ii_tsk4302_2k.bin`, which ends at `0x11D0ABFFF`), plus immediate senders `#0x3006` and `#0x3007`.
   - Dumping `0x11D0AC100` (512 bytes) and resolving those 12 pointers through `s5ii_app_taskids.bin` (`0x11E7D12C0`) + `s5ii_osal_names.bin` (`0x10FABD7C0`) identifies every Core 2 event producer feeding `TSK4302` (including the real key/SysCon/UI input task) without guessing.
2. **Downstream `TSK4302` event forwarder (`0x11CCD3600`, 4–8 KB read-only dump):**
   - Covers `0x11CCD3670(w0, x1, 0)` (called by `TSK4302` for `0x0F010000..0x0F01000B` and all `event_type=1` pass-through events).
3. **Display / OSD plane addresses (offline pointer check):**
   - `s5ii_iefw_strings.bin` confirms `IM_RSZ_Osd_Ctrl` / `gInFrame[%d][type[%d]] : hw_addr=0x%llx` and `R2Y YCFBEF` on the RTOS ISP/RSZ pipeline (`RSZMAIN` `0x11D4AD0E0`, `RSZOUT` `0x11D4ADC40`, `RSZBLE` `0x11D4AEA60` in `s5ii_tasks.bin`). Dumping the `RSZ` / display-plane descriptor tables or `0x11D4AD000` is a direct read-only alternative to blind heap scanning.

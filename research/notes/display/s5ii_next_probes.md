# S5 II Bounded Read-Only Next Probes (Display Translation & Slot 11)

**Constraints:** Maximum 5 probes, strictly read-only (`op 0x48` / `op 0x75`), each ≤256 bytes, all inside already-verified mapped RTOS RAM (`0x1_0FA6_0000..0x1_17D3_47F0`). **Zero** `0x4_5...` dereferences and **zero** writes.

---

| Priority | Address (VA) | Length | Purpose | Why Safe / Mapped | What Confirms or Refutes |
| :---: | :--- | :---: | :--- | :--- | :--- |
| **1** | `0x1_1787_1A28` | `256 B` | Read Slot 11's `0x2D0`-byte container header (`0x1_1786FB38 + 11 * 0x2D0`) | Inside the already-probed live container table at `0x1_1786FB38` (RTOS BSS `0x1_1464_E280..0x1_17D3_47F0`, Slots 0..11 already read live). | Exposes Slot 11's `comp_id`, `in_format`/`out_format` (resolving YUV420 vs. 10-bit vs. compressed), `unit`/`target`, and linked neighbor slots (`+0x5A/+0x5C` per `s5ii_addr_helpers_8k.dis:0x11D40D694`), proving whether Slot 11 feeds DISP/LCD and whether compression is active. |
| **2** | `0x1_0FAB_D4B0` | `256 B` | Read entries `0..31` of the `iefw:[addrconv]` `master_id` handler table (`s5ii_tk_kernel_128k.dis:0x10F954684`) | Inside mapped RTOS BSS (`0x1_0FA6_0000..0x1_0FAC_FFFF`, 784 B below already-dumped `s5ii_osal_names.bin` at `0x1_0FAB_D7C0`). | Each 8-byte entry points directly to one of the already-disassembled handlers (`0x10F9520A0` identity, `0x10F9520C0` 32-bit mask, `0x10F9520E0` `+0x4_0000_0000`, or `0x10F9521F0+` NoC bridge `0x16640000`), directly proving the exact `fw_addr <-> hw_addr` formula for `master_id 0..31`. |
| **3** | `0x1_0FAB_D5B0` | `256 B` | Read entries `32..63` of the `iefw:[addrconv]` `master_id` handler table (`0x10FABD4B0 + 0x100`) | Contiguous with Probe #2 in mapped RTOS BSS (`0x1_0FAB_D5B0..0x1_0FAB_D6AF`, still below `s5ii_osal_names.bin` at `0x1_0FAB_D7C0`). | Completes the `master_id` handler map through `0x3F` (covering `0x36`/`0x38` observed in `s5ii_tk_kernel_128k.dis:0x10F952AEC..0x10F952AFC` and ISP/RSZ/Disp masters). |
| **4** | `0x1_0FAB_D0F0` | `256 B` | Read `addrconv` NoC region/bridge configuration structs (`0x10FABD0F0..0x10FABD1D8`, referenced at `s5ii_tk_kernel_128k.dis:0x10F950F00..0x10F952098`) | Directly precedes Probe #2 in the same mapped RTOS BSS page (`0x1_0FAB_D0F0..0x1_0FAB_D1EF`). | Reveals live active NoC bridge region descriptors and compression-window masks (`and w5, w3, #0xffffc00f` @ `0x10F951F0C`), showing whether `0x4_543D2000..0x4_58CDEE00` falls inside an active NoC remap window or is an unremapped physical DRAM address. |
| **5** | `0x1_1774_AF10` | `256 B` | Read full Slot 11 descriptor (`+0x00..+0xFF`) in one bounded pass | Exact VA already read live three times (RTOS BSS `0x1_1774_AF10`). | Captures all fields between `+0x18` and `+0x8F` and after `+0x98`, proving whether `+0x08/+0x10` and `+0x90/+0x98` are twin sub-descriptors (`stride 0x88`) or ring entries, and revealing any pixel-format/compression/stride fields needed before touching a scanout buffer. |

---

## Execution & Safety Notes for the Live Agent

- Issue probes sequentially with pacing/retries; do not exceed 256 bytes per burst.
- **Stop condition:** Do not attempt any read or write to `0x4_543D2000..0x4_58CDEE00` (or `0x1_543D2000..0x1_58CDEE00`) until Probes #1–#4 are analyzed offline and confirm (a) the exact `fw_addr <-> hw_addr` handler for Slot 11's `master_id`, and (b) that the resulting physical DRAM address is populated and non-compressed.

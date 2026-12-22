/*
 * DC-S9 (MC8259, FW 2.1) RAM-to-SD dumper entry stub.
 *
 * Loaded into unused RAM slack at 0x1_1E5A_A400 and invoked cleanly via the
 * stock diagnostic callback pointer (0x1_1F60_B908 -> avio_lut_read_test).
 * Returns 0 on success or negative error status to the stock caller.
 */

.section .text.entry, "ax"
.global _start
_start:
    b    s9_ram_dump_main

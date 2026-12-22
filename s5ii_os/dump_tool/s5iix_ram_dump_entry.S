/*
 * DC-S5 IIX (MC8223X, FW 2.7) one-shot whole-RAM-to-SD dumper entry stub.
 *
 * Loaded into the unused zero cave at 0x1_1FC1_6400 (postboot5 PLT page)
 * and entered via a single one-shot branch at the op 0x66 handler
 * (0x1_1FCE_FD50, stock instruction 0xAA0003E4 = mov x4, x0).
 *
 * First restores the stock op 0x66 handler instruction and synchronizes caches,
 * then calls s5iix_ram_dump_main(), restores all registers, executes the
 * displaced mov x4, x0, and resumes the stock handler at 0x1_1FCE_FD54.
 */

.section .text.entry, "ax"
.global _start
_start:
    /* Restore stock op 0x66 handler word immediately through uncached alias. */
    ldr  x11, .L_handler_unc
    ldr  w12, .L_handler_stock
    str  w12, [x11]
    dsb  sy
    ldr  x13, .L_handler_cached
    dc   ivac, x13
    dsb  sy
    ic   iallu
    dsb  sy
    isb

    /* Preserve incoming x0 (command buffer pointer) and link register.
     * s5iix_ram_dump_main follows AAPCS64 and preserves x19..x29 itself. */
    stp  x29, x30, [sp, #-32]!
    str  x0,  [sp, #16]

    bl   s5iix_ram_dump_main

    ldr  x0,  [sp, #16]
    ldp  x29, x30, [sp], #32

    mov  x4,  x0
    ldr  x11, .L_resume_pc
    br   x11

.balign 8
.L_handler_unc:    .quad 0x41FCEFD50
.L_handler_cached: .quad 0x11FCEFD50
.L_resume_pc:      .quad 0x11FCEFD54
.L_handler_stock:  .word 0xAA0003E4

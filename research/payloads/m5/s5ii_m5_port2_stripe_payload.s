/*
 * Fast port-2 visual stripe test.
 *
 * Fills 16 KiB at +0x60000 in the three port-2 buffers with 0xF800, refreshes
 * every ~50 ms for 10 s, then restores 0xFA. One-shot: entry is the op 0x66
 * handler branch at 0x1_1FCF02D0; the original handler is restored first.
 *
 *   0x4_23BFE000  (0x4_23B9E000 + 0x60000)
 *   0x4_23D2E000  (0x4_23CCE000 + 0x60000)
 *   0x4_23E5E000  (0x4_23DFE000 + 0x60000)
 */

.macro MOV64 reg, val
    movz \reg, #((\val) & 0xffff)
    movk \reg, #(((\val) >> 16) & 0xffff), lsl #16
    movk \reg, #(((\val) >> 32) & 0xffff), lsl #32
    movk \reg, #(((\val) >> 48) & 0xffff), lsl #48
.endm

.section .text
.global payload
payload:
    /* restore the op 0x66 handler and invalidate the instruction cache */
    movz x11, #0x02D0
    movk x11, #0x1FCF, lsl #16
    movk x11, #0x4, lsl #32
    movz w12, #0x03E4
    movk w12, #0xAA00, lsl #16
    str  w12, [x11]
    dsb  sy
    ic   iallu
    dsb  sy
    isb

    /* x9 = uncached cave base */
    movz x9, #0x0000
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    str  x0, [x9, #0x2A0]
    str  x30, [x9, #0x2A8]

    /* flags bit 0 = restore-only (used by the host restore path) */
    ldr  w10, [x9, #0x1C8]
    tbnz w10, #0, resume_handler

    /* deadline = CNTVCT + 10 s at 27 MHz (270,000,000 ticks) */
    mrs  x3, cntvct_el0
    MOV64 x4, 0x1017DF80
    add  x3, x3, x4

stripe_loop:
    MOV64 x0, 0x423BFE000
    mov  w1, #0xF800
    mov  x2, #0x2000
    bl   fill
    add  x0, x0, #0x12C000
    mov  x2, #0x2000
    bl   fill
    add  x0, x0, #0x12C000
    mov  x2, #0x2000
    bl   fill

    /* ~50 ms refresh delay at 27 MHz (1,350,000 ticks) */
    mrs  x4, cntvct_el0
    MOV64 x5, 0x149970
    add  x4, x4, x5
refresh_wait:
    mrs  x5, cntvct_el0
    cmp  x5, x4
    b.lo refresh_wait

    mrs  x5, cntvct_el0
    cmp  x5, x3
    b.lo stripe_loop

    /* restore 0xFA */
    MOV64 x0, 0x423BFE000
    mov  w1, #0xFA
    mov  x2, #0x2000
    bl   fill
    add  x0, x0, #0x12C000
    mov  x2, #0x2000
    bl   fill
    add  x0, x0, #0x12C000
    mov  x2, #0x2000
    bl   fill

    /* re-arm the handler branch for the next trigger */
    movz w12, #0xFF4C
    movk w12, #0x17FF, lsl #16
    str  w12, [x11]
    dsb  sy
    ic   iallu
    dsb  sy
    isb

resume_handler:
    ldr  x0, [x9, #0x2A0]
    ldr  x30, [x9, #0x2A8]
    mov  x4, x0
    movz x11, #0x02D4
    movk x11, #0x1FCF, lsl #16
    movk x11, #0x1, lsl #32
    br   x11

fill:
    strh w1, [x0], #2
    subs x2, x2, #1
    b.ne fill
    ret

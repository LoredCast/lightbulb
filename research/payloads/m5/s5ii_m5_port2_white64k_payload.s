/*
 * Port-2 64 KiB solid white block test.
 *
 * Fills 64 KiB at +0x60000 in all three port-2 buffers with 0xFFFF, refreshes
 * every ~500 ms for 6 s, then restores 0xFA. One-shot; entry is the op 0x66
 * handler branch at 0x1_1FCF02D0.
 */

.macro MOV64 reg, val
    movz \reg, #((\val) & 0xffff)
    movk \reg, #(((\val) >> 16) & 0xffff), lsl #16
    movk \reg, #(((\val) >> 32) & 0xffff), lsl #32
    movk \reg, #(((\val) >> 48) & 0xffff), lsl #48
.endm

.macro MARK val, off
    movz w10, #((\val) & 0xffff)
    movk w10, #(((\val) >> 16) & 0xffff), lsl #16
    str  w10, [x9, #\off]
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

    /* flags bit 0 = restore-only (host restore path) */
    ldr  w10, [x9, #0x1C8]
    tbnz w10, #0, resume_handler

    MARK 0x11111111, 0x2B0

    /* deadline = CNTVCT + 6 s at 27 MHz */
    mrs  x3, cntvct_el0
    MOV64 x4, 0x9A7EC80
    add  x3, x3, x4

    bl   paint
    MARK 0x22222222, 0x2B4

refresh_loop:
    /* ~500 ms refresh delay at 27 MHz */
    mrs  x4, cntvct_el0
    MOV64 x5, 0xCDFE60
    add  x4, x4, x5
refresh_wait:
    mrs  x5, cntvct_el0
    cmp  x5, x4
    b.lo refresh_wait

    mrs  x5, cntvct_el0
    cmp  x5, x3
    b.hs hold_done
    bl   paint
    b    refresh_loop

hold_done:
    MARK 0x33333333, 0x2B8
    bl   restore_fa
    MARK 0x44444444, 0x2BC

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

/* paint 64 KiB of 0xFFFF into each of the three buffers */
paint:
    mov  x14, x30
    mov  x6, #3
    MOV64 x7, 0x423BFE000
paint_buffer:
    mov  x0, x7
    mov  w1, #0xFFFF
    mov  x2, #0x8000
    bl   fill
    add  x7, x7, #0x130000
    subs x6, x6, #1
    b.ne paint_buffer
    mov  x30, x14
    ret

/* restore 0xFA over each 64 KiB window */
restore_fa:
    mov  x14, x30
    mov  x6, #3
    MOV64 x7, 0x423BFE000
restore_buffer:
    mov  x0, x7
    mov  w1, #0xFA
    mov  x2, #0x8000
    bl   fill
    add  x7, x7, #0x130000
    subs x6, x6, #1
    b.ne restore_buffer
    mov  x30, x14
    ret

fill:
    strh w1, [x0], #2
    subs x2, x2, #1
    b.ne fill
    ret

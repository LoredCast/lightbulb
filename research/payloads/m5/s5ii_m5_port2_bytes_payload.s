/*
 * Port-2 solid-byte palette test.
 *
 * 64 KiB at +0x60000 in each buffer: four 16 KiB bars of repeated bytes
 * 0xF8, 0xE0, 0x07, 0xFF. 32-bit `str` stores (no `stp`/NEON), refresh
 * every ~50 ms for 4 s, then restore 0xFA.
 *
 * If the display is 8bpp indexed, the bars are yellow / green / grey / white.
 * If it is 16bpp RGB565, they are pink / orange / green / white.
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

    movz x9, #0x0000
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    str  x0, [x9, #0x2A0]
    str  x30, [x9, #0x2A8]

    ldr  w10, [x9, #0x1C8]
    tbnz w10, #0, resume_handler

    MARK 0x11111111, 0x2B0

    mrs  x3, cntvct_el0
    MOV64 x4, 0x66FF300
    add  x3, x3, x4

    bl   paint
    MARK 0x22222222, 0x2B4

refresh_loop:
    mrs  x4, cntvct_el0
    MOV64 x5, 0x149970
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
    bl   restore_fa
    MARK 0x44444444, 0x2BC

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

paint:
    mov  x14, x30
    mov  x6, #3
    MOV64 x7, 0x423BFE000
paint_buffer:
    movz x13, #0x01D0
    movk x13, #0x1FCF, lsl #16
    movk x13, #0x1, lsl #32
    mov  x8, #4
paint_bar:
    ldr  w1, [x13], #4
    mov  x0, x7
    mov  x2, #0x1000
    bl   fill32
    add  x7, x7, #0x4000
    subs x8, x8, #1
    b.ne paint_bar
    add  x7, x7, #0x120000
    subs x6, x6, #1
    b.ne paint_buffer
    mov  x30, x14
    ret

restore_fa:
    mov  x14, x30
    mov  x6, #3
    MOV64 x7, 0x423BFE000
restore_buffer:
    mov  x0, x7
    mov  w1, #0xFAFA
    movk w1, #0xFAFA, lsl #16
    mov  x2, #0x4000
    bl   fill32
    add  x7, x7, #0x130000
    subs x6, x6, #1
    b.ne restore_buffer
    mov  x30, x14
    ret

fill32:
    str  w1, [x0], #4
    subs x2, x2, #1
    b.ne fill32
    ret

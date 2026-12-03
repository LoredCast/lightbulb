/*
 * Port-2 stride test (CLUT8).
 *
 * Draws three 16-byte-wide, 100-row columns at +0x60000 in each buffer:
 *   stride 960  (x=100) color 0xFF
 *   stride 1024 (x=200) color 0xF8
 *   stride 1280 (x=300) color 0x07
 * Whichever colored column is straight is the true row pitch.
 *
 * Table at 0x4_1FCF01D0: {u32 offset, u32 stride, u32 color} x 3.
 * 32-bit stores; 4 s per pass (run three times), then restore 0xFA over 128 KiB.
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

    mrs  x3, cntvct_el0
    MOV64 x4, 0x66FF300
    add  x3, x3, x4

    bl   paint
    MARK 0x22222222, 0x2B4

refresh_loop:
    mrs  x4, cntvct_el0
    MOV64 x5, 0x2932E0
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
    movk x13, #0x4, lsl #32
    mov  x15, #1
column_loop:
    ldr  w0, [x13], #4
    ldr  w2, [x13], #4
    ldr  w1, [x13], #4
    add  x0, x7, x0
    mov  x8, #100
row_loop:
    str  w1, [x0]
    str  w1, [x0, #4]
    str  w1, [x0, #8]
    str  w1, [x0, #12]
    add  x0, x0, x2
    subs x8, x8, #1
    b.ne row_loop
    subs x15, x15, #1
    b.ne column_loop
    add  x7, x7, #0x130000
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
    mov  x2, #0x8000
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

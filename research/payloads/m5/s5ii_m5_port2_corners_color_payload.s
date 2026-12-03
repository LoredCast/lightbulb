/*
 * Port-2 corner-marker calibration.
 *
 * Four 32×32 markers (index 0xFF) at the surface corners of the 1280×960
 * plane:
 *   TL (0,0), TR (1248,0), BL (0,928), BR (1248,928)
 * in all three buffers A=0x4_23B9E000, B=0x4_23CCE000, C=0x4_23DFE000.
 *
 * Repaint every ~100 ms for 4 s. Cave marker 0x2C0 = 0x44444444.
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
    str  x19, [x9, #0x280]

    mrs  x19, cntvct_el0
    MOV64 x4, 0x66FF300
    add  x19, x19, x4

paint_loop:
    MOV64 x22, 0x423B9E000
    mov  x5, #3
paint_buf:
    mov  w1, #0x4D
    mov  x0, x22
    bl   fill_marker
    mov  w1, #0xF8
    add  x0, x22, #0x4E0
    bl   fill_marker
    mov  w1, #0x8D
    add  x0, x22, #0x122000
    bl   fill_marker
    mov  w1, #0x8F
    add  x0, x22, #0x122000
    add  x0, x0, #0x4E0
    bl   fill_marker
    add  x22, x22, #0x130000
    subs x5, x5, #1
    b.ne paint_buf

    mrs  x10, cntvct_el0
    MOV64 x11, 0x2932E0
    add  x10, x10, x11
delay_wait:
    mrs  x11, cntvct_el0
    cmp  x11, x10
    b.lo delay_wait

    mrs  x10, cntvct_el0
    cmp  x10, x19
    b.lo paint_loop

    movz w10, #0x4444
    movk w10, #0x4444, lsl #16
    str  w10, [x9, #0x2C0]

    ldr  x19, [x9, #0x280]
    ldr  x0, [x9, #0x2A0]
    ldr  x30, [x9, #0x2A8]
    mov  x4, x0
    MOV64 x11, 0x11FCF02D4
    br   x11

/* 32×32 marker at x0; row stride 1280 */
fill_marker:
    mov  x14, x30
    mov  x6, #32
row_loop:
    mov  x2, #8
    mov  x3, x0
store_loop:
    str  w1, [x3], #4
    subs x2, x2, #1
    b.ne store_loop
    add  x0, x0, #1280
    subs x6, x6, #1
    b.ne row_loop
    mov  x30, x14
    ret

/*
 * Fill the whole 720×480 port-2 window with the 320×200 title.
 *
 * Source: 0x1_C4400000 (decoded TITLEPIC, 320×200 camera indices).
 * Dest:   cached A/B/C window base (surface 0,0), stride 1280.
 * Scale:  2.25× H (pattern 2,2,2,3 per 4 source pixels)
 *         2.4×  V (pattern 2,2,3,2,3 per 5 source rows)
 * So 320×200 -> 720×480 exactly, filling the proven window.
 *
 * Cached stores + dc cvac; repaint until 4 s.
 * Cave marker 0x2C0 = 0x44444444.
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
    str  x21, [x9, #0x260]
    str  x22, [x9, #0x268]
    str  x19, [x9, #0x280]

    mrs  x19, cntvct_el0
    MOV64 x4, 0x66FF300
    add  x19, x19, x4

paint_loop:
    MOV64 x22, 0x123B9E000
    mov  x5, #3
paint_buf:
    bl   draw_full
    bl   clean_full
    add  x22, x22, #0x130000
    subs x5, x5, #1
    b.ne paint_buf

    mrs  x10, cntvct_el0
    cmp  x10, x19
    b.lo paint_loop

    MOV64 x9, 0x41FCF0000
    movz w10, #0x4444
    movk w10, #0x4444, lsl #16
    str  w10, [x9, #0x2C0]

    ldr  x21, [x9, #0x260]
    ldr  x22, [x9, #0x268]
    ldr  x19, [x9, #0x280]
    ldr  x0, [x9, #0x2A0]
    ldr  x30, [x9, #0x2A8]
    mov  x4, x0
    MOV64 x11, 0x11FCF02D4
    br   x11

/* 320×200 -> 720×480; x22 = cached dest window base */
draw_full:
    mov  x14, x30
    MOV64 x21, 0x1C35E0000
    mov  x7, x22
    adr  x8, vpat
    mov  w10, #0
    mov  x6, #200
row_loop:
    ldrb w9, [x8, x10]
    add  w10, w10, #1
    cmp  w10, #5
    b.ne vnowrap
    mov  w10, #0
vnowrap:
dup_row:
    mov  x15, x7
    mov  x1, x21
    mov  x2, #80
grp:
    ldrb w3, [x1], #1
    ldrb w4, [x1], #1
    orr  w3, w3, w3, lsl #8
    orr  w4, w4, w4, lsl #8
    orr  w3, w3, w4, lsl #16
    ldrb w4, [x1], #1
    ldrb w11, [x1], #1
    orr  w4, w4, w4, lsl #8
    orr  w11, w11, w11, lsl #8
    orr  w4, w4, w11, lsl #16
    str  w3, [x15], #4
    str  w4, [x15], #4
    strb w11, [x15], #1
    subs x2, x2, #1
    b.ne grp
    add  x7, x7, #1280
    subs x9, x9, #1
    b.ne dup_row
    add  x21, x21, #320
    subs x6, x6, #1
    b.ne row_loop
    mov  x30, x14
    ret

vpat:
    .byte 2, 2, 3, 2, 3
.balign 4

/* clean the 720×480 drawn region (12 lines per 1280-byte row) */
clean_full:
    mov  x14, x30
    mov  x6, #480
    mov  x7, x22
c_row:
    mov  x3, x7
    mov  x2, #12
c_line:
    dc   cvac, x3
    add  x3, x3, #64
    subs x2, x2, #1
    b.ne c_line
    add  x7, x7, #1280
    subs x6, x6, #1
    b.ne c_row
    dsb  sy
    mov  x30, x14
    ret

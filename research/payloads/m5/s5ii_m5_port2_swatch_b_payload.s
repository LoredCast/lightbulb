/*
 * 16×16 CLUT8 swatch grid, live buffer B only.
 *
 * Grid: 16×16 cells, each 16×16 pixels = 256×256 pixels, centered at
 * x=512 in the +0x60000 row window (stride 1280, bottom-up).
 * Cell value = row*16 + col (0x00..0xFF).
 *
 * Cached alias B = 0x1_23D2E200.  Repaints every ~100 ms for 4 s; the RTOS
 * 0xFA clear restores the plane afterward.
 *
 * Cave marker (uncached 0x4_1FCF0000): 0x2B4 = 0x44444444.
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

    mrs  x3, cntvct_el0
    MOV64 x4, 0x66FF300
    add  x3, x3, x4

paint_loop:
    MOV64 x4, 0x123BFE200
    mov  x5, #3
paint_buf:
    mov  x0, x4
    bl   draw_grid
    mov  x0, x4
    bl   clean_grid
    add  x4, x4, #0x130000
    subs x5, x5, #1
    b.ne paint_buf
    dsb  sy

    mrs  x10, cntvct_el0
    MOV64 x11, 0x2932E0
    add  x10, x10, x11
delay_wait:
    mrs  x11, cntvct_el0
    cmp  x11, x10
    b.lo delay_wait

    mrs  x11, cntvct_el0
    cmp  x11, x3
    b.lo paint_loop

    MARK 0x44444444, 0x2B4

    ldr  x0, [x9, #0x2A0]
    ldr  x30, [x9, #0x2A8]
    mov  x4, x0
    MOV64 x11, 0x11FCF02D4
    br   x11

/* draw the 16×16 swatch grid at x0 */
draw_grid:
    mov  x14, x30
    mov  x6, #16
    mov  w12, #0
row_block:
    mov  x8, #16
    mov  x7, x0
pixel_row:
    mov  w13, #0
    mov  x15, x7
cell_loop:
    add  w1, w12, w13
    orr  w1, w1, w1, lsl #8
    orr  w1, w1, w1, lsl #16
    orr  x1, x1, x1, lsl #32
    stp  x1, x1, [x15], #16
    add  w13, w13, #1
    cmp  w13, #16
    b.ne cell_loop
    add  x7, x7, #1280
    subs x8, x8, #1
    b.ne pixel_row
    add  w12, w12, #16
    add  x0, x0, #0x5000
    subs x6, x6, #1
    b.ne row_block
    mov  x30, x14
    ret

/* clean the 256×256 grid region at x0 */
clean_grid:
    mov  x14, x30
    mov  x6, #256
    mov  x7, x0
clean_row:
    dc   cvac, x7
    add  x8, x7, #64
    dc   cvac, x8
    add  x8, x7, #128
    dc   cvac, x8
    add  x8, x7, #192
    dc   cvac, x8
    add  x7, x7, #1280
    subs x6, x6, #1
    b.ne clean_row
    mov  x30, x14
    ret

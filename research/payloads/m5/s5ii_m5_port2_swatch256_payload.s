/*
 * Port-2 full 256-entry CLUT swatch grid.
 *
 * Fills the proven 720×480 visible window (surface 0,0) with a 16×16 grid
 * of 45×30 cells, cell i = row*16 + col filled with byte i.
 * Cached stores + dc cvac, repainted until 4 s.
 *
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
    bl   draw_grid
    bl   clean_grid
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

/* 16×16 cells of 45×30; x22 = window base of the current buffer */
draw_grid:
    mov  x14, x30
    mov  x8, x22
    mov  w15, #0
    mov  x12, #37680
    mov  x6, #16
dg_row:
    mov  x7, #16
dg_col:
    mov  w9, w15
    bl   fill_cell
    add  x8, x8, #45
    add  w15, w15, #1
    subs x7, x7, #1
    b.ne dg_col
    add  x8, x8, x12
    subs x6, x6, #1
    b.ne dg_row
    mov  x30, x14
    ret

/* fill a 45×30 cell at x8 with byte w9; stride 1280; x8 preserved */
fill_cell:
    mov  x11, x30
    and  w10, w9, #0xff
    orr  w10, w10, w10, lsl #8
    orr  w10, w10, w10, lsl #16
    mov  x13, #30
    mov  x3, x8
fc_row:
    mov  x0, x3
    mov  x2, #11
fc_store:
    str  w10, [x0], #4
    subs x2, x2, #1
    b.ne fc_store
    strb w10, [x0]
    add  x3, x3, #1280
    subs x13, x13, #1
    b.ne fc_row
    mov  x30, x11
    ret

/* clean the 720×480 grid region (12 lines per 1280-byte row) */
clean_grid:
    mov  x14, x30
    mov  x6, #480
    mov  x7, x22
cg_row:
    mov  x3, x7
    mov  x2, #12
cg_line:
    dc   cvac, x3
    add  x3, x3, #64
    subs x2, x2, #1
    b.ne cg_line
    add  x7, x7, #1280
    subs x6, x6, #1
    b.ne cg_row
    dsb  sy
    mov  x30, x14
    ret

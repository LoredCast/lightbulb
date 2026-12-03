/*
 * 16×16 CLUT8 swatch grid on port 2.
 *
 * Grid: 16×16 cells, each 16×16 pixels = 256×256 pixels, centered at
 * x=512 in the +0x60000 row window (stride 1280, bottom-up surface).
 * Cell value = row*16 + col (0x00..0xFF).
 *
 * Draws all three ring buffers through the cached aliases
 * (A=0x1_23BFE200, B=0x1_23D2E200, C=0x1_23E5E200), dc cvac per 64-byte
 * line, repaints every ~100 ms for 4 s, then restores 0xFA.
 *
 * Cave markers (uncached 0x4_1FCF0000):
 *   0x2B0 0x22222222  first full draw done
 *   0x2B4 0x44444444  restore done
 *   0x2C8 u64         first draw+clean time (CNTVCT)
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

    /* deadline = CNTVCT + 4 s at 27 MHz */
    mrs  x3, cntvct_el0
    MOV64 x4, 0x66FF300
    add  x3, x3, x4

    mrs  x10, cntvct_el0
    bl   paint_all
    mrs  x11, cntvct_el0
    sub  x12, x11, x10
    str  x12, [x9, #0x2C8]
    MARK 0x22222222, 0x2B4

refresh_loop:
    mrs  x10, cntvct_el0
    MOV64 x11, 0x2932E0
    add  x10, x10, x11
refresh_wait:
    mrs  x11, cntvct_el0
    cmp  x11, x10
    b.lo refresh_wait

    mrs  x11, cntvct_el0
    cmp  x11, x3
    b.hs hold_done
    bl   paint_all
    b    refresh_loop

hold_done:
    bl   restore_all
    MARK 0x44444444, 0x2B4

    ldr  x0, [x9, #0x2A0]
    ldr  x30, [x9, #0x2A8]
    mov  x4, x0
    MOV64 x11, 0x11FCF02D4
    br   x11

paint_all:
    mov  x5, x30
    MOV64 x4, 0x123BFE200
    mov  x0, x4
    bl   draw_grid
    bl   clean_grid
    add  x4, x4, #0x130000
    mov  x0, x4
    bl   draw_grid
    bl   clean_grid
    add  x4, x4, #0x130000
    mov  x0, x4
    bl   draw_grid
    bl   clean_grid
    dsb  sy
    mov  x30, x5
    ret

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
    str  w1, [x15], #4
    str  w1, [x15], #4
    str  w1, [x15], #4
    str  w1, [x15], #4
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

restore_all:
    mov  x5, x30
    MOV64 x4, 0x123BFE200
    mov  x0, x4
    bl   fill_fa
    bl   clean_grid
    add  x4, x4, #0x130000
    mov  x0, x4
    bl   fill_fa
    bl   clean_grid
    add  x4, x4, #0x130000
    mov  x0, x4
    bl   fill_fa
    bl   clean_grid
    dsb  sy
    mov  x30, x5
    ret

/* fill the 256×256 grid region at x0 with 0xFA */
fill_fa:
    mov  x14, x30
    MOV64 x1, 0xFAFAFAFAFAFAFAFA
    mov  x7, x0
    mov  x6, #256
fill_row:
    mov  x8, #16
    mov  x0, x7
fill_store:
    stp  x1, x1, [x0], #16
    subs x8, x8, #1
    b.ne fill_store
    add  x7, x7, #1280
    subs x6, x6, #1
    b.ne fill_row
    mov  x30, x14
    ret

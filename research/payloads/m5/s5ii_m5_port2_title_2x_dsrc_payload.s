/*
 * Fast cached 2× title render on port 2.
 *
 * Source: 0x1_C2800000 (320×200 camera-index bytes, cached ring alias).
 * Dest:   cached A/B/C + 0xC828, 2× scale = 640×400 at surface (40,40)
 *         inside the proven 720×480 visible window.
 * No vertical flip (proven correct: source row 0 is the top).
 *
 * Stores go through the cached alias, then dc cvac cleans the 640×400
 * region so the DISP engine sees the pixels. Repaint until 4 s.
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
    MOV64 x22, 0x123BAA828
    mov  x5, #3
paint_buf:
    bl   draw_title
    bl   clean_title
    add  x22, x22, #0x130000
    subs x5, x5, #1
    b.ne paint_buf

    mrs  x10, cntvct_el0
    cmp  x10, x19
    b.lo paint_loop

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

/* 2× 320×200 source row loop; x22 = cached dest base of the title */
draw_title:
    mov  x14, x30
    mov  x6, #200
    mov  x7, x22
    MOV64 x8, 0x123F2E000
src_row:
    mov  x15, #2
dup_row:
    mov  x2, #160
    mov  x0, x7
    mov  x1, x8
copy_pair:
    ldrb w3, [x1], #1
    ldrb w4, [x1], #1
    orr  w3, w3, w3, lsl #8
    orr  w4, w4, w4, lsl #8
    lsl  w4, w4, #16
    orr  w3, w3, w4
    str  w3, [x0], #4
    subs x2, x2, #1
    b.ne copy_pair
    add  x7, x7, #1280
    subs x15, x15, #1
    b.ne dup_row
    add  x8, x8, #320
    subs x6, x6, #1
    b.ne src_row
    mov  x30, x14
    ret

/* Clean the 640×400 drawn region from the data cache to PoC. */
clean_title:
    mov  x14, x30
    mov  x6, #400
    mov  x7, x22
cl_row:
    mov  x3, x7
    mov  x2, #10
cl_line:
    dc   cvac, x3
    add  x3, x3, #64
    subs x2, x2, #1
    b.ne cl_line
    add  x7, x7, #1280
    subs x6, x6, #1
    b.ne cl_row
    dsb  sy
    mov  x30, x14
    ret

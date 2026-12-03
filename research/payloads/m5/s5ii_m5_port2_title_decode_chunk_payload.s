/*
 * Parameterized TITLEPIC column decoder.
 *
 * Params (host-written):
 *   0x220  u32 column count
 *   0x224  u32 destination byte offset
 *
 * Source: 0x1_C27E0000 (chunk starting at a column boundary; 2-byte
 *         header + 200 pixels, 209 bytes per column).
 * LUT:    0x1_C2A00000 (256 bytes, Doom→camera index).
 * Dest:   0x1_C2900000 + dest_offset.
 *
 * Cached source/LUT/dest; dc cvac over 64,000 bytes from dest.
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

    /* invalidate the 4 LUT cache lines */
    MOV64 x10, 0x1C2A00000
    dc   ivac, x10
    add  x10, x10, #64
    dc   ivac, x10
    add  x10, x10, #64
    dc   ivac, x10
    add  x10, x10, #64
    dc   ivac, x10
    dsb  sy

    movz x19, #0x0000
    movk x19, #0x1FCF, lsl #16
    movk x19, #0x1, lsl #32
    movz x20, #0x0000
    movk x20, #0x1FCF, lsl #16
    movk x20, #0x4, lsl #32

    /* invalidate the 64 KiB chunk page (DMA wrote it externally) */
    MOV64 x10, 0x1C27E0000
    mov  x6, #1024
iv_page:
    dc   ivac, x10
    add  x10, x10, #64
    subs x6, x6, #1
    b.ne iv_page
    dsb  sy

    MOV64 x21, 0x1C27E0000
    MOV64 x22, 0x1C2900000
    ldr  w10, [x20, #0x224]
    add  x22, x22, x10
    MOV64 x9, 0x1C2A00000

    ldr  w6, [x20, #0x220]
    mov  x1, x21
    mov  x0, x22
col_loop:
    add  x4, x1, #2
    mov  x5, x0
    mov  x2, #200
row_loop:
    ldrb w3, [x4], #1
    ldrb w3, [x9, x3]
    strb w3, [x5]
    add  x5, x5, #320
    subs x2, x2, #1
    b.ne row_loop
    add  x1, x1, #209
    add  x0, x0, #1
    subs x6, x6, #1
    b.ne col_loop

    /* clean 64,000 bytes = 1000 cache lines from the destination */
    mov  x6, #1000
    mov  x3, x22
cl_loop:
    dc   cvac, x3
    add  x3, x3, #64
    subs x6, x6, #1
    b.ne cl_loop
    dsb  sy

    MOV64 x9, 0x41FCF0000
    movz w10, #0x4444
    movk w10, #0x4444, lsl #16
    str  w10, [x9, #0x2C0]

    ldr  x21, [x9, #0x260]
    ldr  x22, [x9, #0x268]
    ldr  x0, [x9, #0x2A0]
    ldr  x30, [x9, #0x2A8]
    mov  x4, x0
    MOV64 x11, 0x11FCF02D4
    br   x11

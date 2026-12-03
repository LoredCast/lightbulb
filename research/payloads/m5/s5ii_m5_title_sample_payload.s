/*
 * Diagnostic: sample TITLEPIC source bytes and LUT[0xB9].
 * Cave results (via uncached cave 0x4_1FCF0000):
 *   0x2B0  LUT[0xB9]
 *   0x2C4  source col0 pixels 0..3   (0x1_C3508562)
 *   0x2C8  source col1 pixels 0..3   (+209)
 *   0x2CC  source col2 pixels 0..3   (+418)
 * Marker 0x2C0 = 0x44444444.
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

    /* LUT[0xB9] */
    MOV64 x21, 0x4C27E0000
    ldrb w10, [x21, #0xB9]
    str  w10, [x9, #0x2B0]

    /* TITLEPIC column pixels */
    MOV64 x21, 0x4C3518562
    ldr  w10, [x21]
    str  w10, [x9, #0x2C4]
    add  x21, x21, #209
    ldr  w10, [x21]
    str  w10, [x9, #0x2C8]
    add  x21, x21, #209
    ldr  w10, [x21]
    str  w10, [x9, #0x2CC]

    movz w10, #0x4444
    movk w10, #0x4444, lsl #16
    str  w10, [x9, #0x2C0]

    ldr  x21, [x9, #0x260]
    ldr  x0, [x9, #0x2A0]
    ldr  x30, [x9, #0x2A8]
    mov  x4, x0
    MOV64 x11, 0x11FCF02D4
    br   x11

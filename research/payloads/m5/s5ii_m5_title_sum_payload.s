/*
 * Checksum the decoded 320×200 title at 0x1_C4400000 without USB ring access.
 * Writes first u32 to cave 0x2C8 and the byte sum to cave 0x2C4.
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

    MOV64 x21, 0x4C35E0000
    ldr  w10, [x21]
    str  w10, [x9, #0x2C8]

    mov  x1, x21
    mov  x2, #64000
    mov  w3, #0
t_sum:
    ldrb w4, [x1], #1
    add  w3, w3, w4
    subs x2, x2, #1
    b.ne t_sum
    str  w3, [x9, #0x2C4]

    movz w10, #0x4444
    movk w10, #0x4444, lsl #16
    str  w10, [x9, #0x2C0]

    ldr  x21, [x9, #0x260]
    ldr  x0, [x9, #0x2A0]
    ldr  x30, [x9, #0x2A8]
    mov  x4, x0
    MOV64 x11, 0x11FCF02D4
    br   x11

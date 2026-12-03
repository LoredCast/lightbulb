/* Copy 18,589-byte EVTSCAN log from 0x4_C8C00000 to 0x4_23F30000. */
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
    str  x0,  [x9, #0x2A0]
    str  x30, [x9, #0x2A8]
    str  x19, [x9, #0x260]
    str  x20, [x9, #0x268]
    str  x21, [x9, #0x270]
    MOV64 x19, 0x4C8C00000
    MOV64 x20, 0x423F30000
    mov  x21, #18588
1:
    ldr  w10, [x19], #4
    str  w10, [x20], #4
    subs x21, x21, #4
    b.ne 1b
    ldrb w10, [x19]
    strb w10, [x20]
    movz w10, #0x4444
    movk w10, #0x4444, lsl #16
    str  w10, [x9, #0x2C0]
    ldr  x19, [x9, #0x260]
    ldr  x20, [x9, #0x268]
    ldr  x21, [x9, #0x270]
    ldr  x0,  [x9, #0x2A0]
    ldr  x30, [x9, #0x2A8]
    mov  x4, x0
    MOV64 x11, 0x11FCF02D4
    br   x11

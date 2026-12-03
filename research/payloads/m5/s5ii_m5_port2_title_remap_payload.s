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
    movz x8, #0x0000
    movk x8, #0x1FCF, lsl #16
    movk x8, #0x4, lsl #32
    str  x0, [x8, #0x2A0]
    str  x30, [x8, #0x2A8]
    MOV64 x9, 0x4C27E0000
    MOV64 x10, 0x4C27F0000
    MOV64 x11, 0x4C2800000
    mov  x12, #64000
remap_loop:
    ldrb w13, [x9], #1
    ldrb w13, [x10, x13]
    strb w13, [x11], #1
    subs x12, x12, #1
    b.ne remap_loop
    movz w10, #0x4444
    movk w10, #0x4444, lsl #16
    str  w10, [x8, #0x2C0]
    ldr  x0, [x8, #0x2A0]
    ldr  x30, [x8, #0x2A8]
    mov  x4, x0
    MOV64 x11, 0x11FCF02D4
    br   x11

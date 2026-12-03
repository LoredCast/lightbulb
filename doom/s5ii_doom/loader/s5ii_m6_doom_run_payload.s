/*
 * M6 Stage-1 Run-Only Stub: skips DFS load and jumps directly into
 * already-loaded DOOM.TXT at 0x1_C440_0000 on the 4 MiB stack (0x1_C4BFFFF0).
 *
 * Cave params/status:
 *   0x200  host param0 (u64: low16=sec, bit16=warp E1M1)
 *   0x2C0  done marker (0x44444444)
 *   0x2C4  doom_ret    (u32)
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
    str  x0,  [x9, #0x2A0]
    str  x30, [x9, #0x2A8]
    str  x20, [x9, #0x298]
    str  x29, [x9, #0x258]
    mov  x10, sp
    str  x10, [x9, #0x260]
    mov  x20, x9

    MOV64 x10, 0x1C4BFFFF0
    mov  sp, x10

    mov  x0, #0
    ldr  x1, [x20, #0x200]
    MOV64 x16, 0x1C4400000
    blr  x16
    str  w0, [x20, #0x2C4]

    ldr  x10, [x20, #0x260]
    mov  sp, x10

    movz w10, #0x4444
    movk w10, #0x4444, lsl #16
    str  w10, [x20, #0x2C0]

    ldr  x29, [x20, #0x258]
    ldr  x0,  [x20, #0x2A0]
    ldr  x30, [x20, #0x2A8]
    ldr  x20, [x20, #0x298]
    mov  x4, x0
    MOV64 x11, 0x11FCF02D4
    br   x11

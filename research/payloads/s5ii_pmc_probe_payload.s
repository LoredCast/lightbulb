/*
 * PMC-only button probe (read-only).
 *
 * Polls 0x0DFFB000 and 0x0DFFB004 every 5 ms for [cave+0x230] ms (default 30000),
 * logging up to 128 edges to 0x4_23F30000:
 *   0x000  u32 count
 *   0x008  entries[count]: {u32 ms, u32 pmc0, u32 pmc1, u32 pad}
 *
 * Cave: 0x230 duration_ms, 0x260..0x280 saved x19..x23, 0x2A0/0x2A8 x0/x30,
 *       0x2C0 marker 0x44444444.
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
    str  x19, [x9, #0x260]
    str  x20, [x9, #0x268]
    str  x21, [x9, #0x270]
    str  x22, [x9, #0x278]
    str  x23, [x9, #0x280]

    mrs  x19, cntvct_el0
    ldr  w10, [x9, #0x230]
    cbnz w10, have_dur
    mov  w10, #30000
have_dur:
    mov  w11, #27000
    mul  x10, x10, x11
    add  x21, x19, x10

    MOV64 x20, 0x423F30000
    str  wzr, [x20]

    MOV64 x22, 0x0DFFB000
    ldr  w3, [x22]
    ldr  w4, [x22, #4]
    dsb  ld
    mov  w23, #0

loop:
    ldr  w5, [x22]
    ldr  w6, [x22, #4]
    dsb  ld
    eor  w7, w5, w3
    eor  w8, w6, w4
    orr  w7, w7, w8
    cbz  w7, noedge

    add  x10, x20, #8
    add  x10, x10, x23, lsl #4
    mrs  x11, cntvct_el0
    sub  x12, x11, x19
    mov  x13, #27000
    udiv x12, x12, x13
    str  w12, [x10]
    str  w5,  [x10, #4]
    str  w6,  [x10, #8]
    mov  w3, w5
    mov  w4, w6
    add  w23, w23, #1
    str  w23, [x20]
    cmp  w23, #128
    b.hs done

noedge:
    mrs  x11, cntvct_el0
    MOV64 x13, 135000
    add  x11, x11, x13
wait5:
    mrs  x12, cntvct_el0
    cmp  x12, x11
    b.lo wait5
    mrs  x12, cntvct_el0
    cmp  x12, x21
    b.lo loop

done:
    movz w10, #0x4444
    movk w10, #0x4444, lsl #16
    str  w10, [x9, #0x2C0]

    ldr  x23, [x9, #0x280]
    ldr  x22, [x9, #0x278]
    ldr  x21, [x9, #0x270]
    ldr  x20, [x9, #0x268]
    ldr  x19, [x9, #0x260]
    ldr  x0,  [x9, #0x2A0]
    ldr  x30, [x9, #0x2A8]
    mov  x4, x0
    MOV64 x11, 0x11FCF02D4
    br   x11

/*
 * Debounced PMC button probe (read-only).
 *
 * Masks PMC0 to bit 5 (0x20) and PMC1 to bits 0/2 (0x05), ignoring the
 * chattering PMC0 bit 12. A new value must be stable for 4 polls (20 ms)
 * before it is logged.
 *
 * Polls every 5 ms for [cave+0x230] ms (default 30000), logging up to 64
 * edges to 0x4_23F30000:
 *   0x000  u32 count
 *   0x008  entries[count]: {u32 ms, u32 pmc0_masked, u32 pmc1_masked, u32 pad}
 *
 * Cave: 0x230 duration_ms; 0x238..0x258 saved x24..x28;
 *       0x260..0x280 saved x19..x23; 0x2A0/0x2A8 x0/x30; 0x2C0 marker.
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
    str  x24, [x9, #0x238]
    str  x25, [x9, #0x240]
    str  x26, [x9, #0x248]
    str  x27, [x9, #0x250]
    str  x28, [x9, #0x258]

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
    ldr  w26, [x22]
    ldr  w27, [x22, #4]
    dsb  ld
    and  w26, w26, #0x20
    mov  w10, #5
    and  w27, w27, w10
    mov  w24, w26
    mov  w25, w27
    mov  w28, #0
    mov  w23, #0

loop:
    ldr  w5, [x22]
    ldr  w6, [x22, #4]
    dsb  ld
    and  w5, w5, #0x20
    mov  w10, #5
    and  w6, w6, w10

    cmp  w5, w24
    b.ne newcand
    cmp  w6, w25
    b.ne newcand
    add  w28, w28, #1
    b    checkstable
newcand:
    mov  w24, w5
    mov  w25, w6
    mov  w28, #1
checkstable:
    cmp  w28, #4
    b.lo noedge
    eor  w7, w24, w26
    eor  w8, w25, w27
    orr  w7, w7, w8
    cbz  w7, noedge

    add  x10, x20, #8
    add  x10, x10, x23, lsl #4
    mrs  x11, cntvct_el0
    sub  x12, x11, x19
    mov  x13, #27000
    udiv x12, x12, x13
    str  w12, [x10]
    str  w24, [x10, #4]
    str  w25, [x10, #8]
    mov  w26, w24
    mov  w27, w25
    mov  w28, #0
    add  w23, w23, #1
    str  w23, [x20]
    cmp  w23, #64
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

    ldr  x28, [x9, #0x258]
    ldr  x27, [x9, #0x250]
    ldr  x26, [x9, #0x248]
    ldr  x25, [x9, #0x240]
    ldr  x24, [x9, #0x238]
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

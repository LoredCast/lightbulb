/*
 * Tiny cached-alias write/coherency test.
 *
 * Writes 0xDEADBEEFCAFEBABE to the cached alias 0x1_23D2E000
 * (= buffer B 0x4_23CCE000 + 0x60000), executes dc cvac on the line,
 * and returns. Host reads the uncached 0x4_23D2E000.
 *
 * Cave markers (uncached 0x4_1FCF0000):
 *   0x2B0 0xC0DE5A5A  test completed
 *   0x2B8 written value
 *   0x2C0 cached read-back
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
    /* restore the op 0x66 handler and invalidate the instruction cache */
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

    /* cached alias of buffer B + 0x60000 */
    movz x8, #0xE000
    movk x8, #0x23D2, lsl #16
    movk x8, #0x1, lsl #32

    MOV64 x10, 0xDEADBEEFCAFEBABE
    str  x10, [x8]
    dc   cvac, x8
    dsb  sy

    str  x10, [x9, #0x2B8]
    ldr  x12, [x8]
    str  x12, [x9, #0x2C0]

    movz w10, #0x5A5A
    movk w10, #0xC0DE, lsl #16
    str  w10, [x9, #0x2B0]
    dsb  sy

    ldr  x0, [x9, #0x2A0]
    ldr  x30, [x9, #0x2A8]
    mov  x4, x0
    MOV64 x11, 0x11FCF02D4
    br   x11

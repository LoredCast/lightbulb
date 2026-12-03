/*
 * Read-only MOVZ-immediate scanner.
 *
 * Finds `movz w0/w1/w2, #imm16` sites in [start, end) and records their
 * addresses in the cave. Same cave layout and restore/flush discipline as the
 * other M5 scanners.
 *
 *   0x01B0  u64 start
 *   0x01B8  u64 end
 *   0x01C0  u64 immediate target (low 16 bits)
 *   0x01C8  u32 flags: bit 0 = restore-only
 *   0x01CC  u32 max hits (1..32)
 *   0x0200  32 x u32 hit VAs
 *   0x02C0  u32 hit count
 *   0x02CC  u32 success marker
 */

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

    /* x9 = uncached cave base */
    movz x9, #0x0000
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32

    str  x0, [x9, #0x1D0]
    str  x30, [x9, #0x1D8]

    ldr  w10, [x9, #0x1C8]
    tbnz w10, #0, resume_handler

    ldr  x10, [x9, #0x1B0]
    ldr  x11, [x9, #0x1B8]
    ldr  x12, [x9, #0x1C0]
    ldr  w5,  [x9, #0x1CC]
    mov  w4, #0
    add  x13, x9, #0x200

mov_loop:
    cmp  x10, x11
    b.hs done
    ldr  w0, [x10]
    and  w1, w0, #0x7F800000
    mov  w2, #0x52800000
    cmp  w1, w2
    b.ne mov_next
    ubfx w1, w0, #21, #2
    cbnz w1, mov_next
    ubfx w1, w0, #5, #16
    cmp  w1, w12
    b.ne mov_next
    and  w3, w0, #0x1F
    cmp  w3, #2
    b.hi mov_next
    str  w10, [x13], #4
    add  w4, w4, #1
    cmp  w4, w5
    b.hs done
mov_next:
    add  x10, x10, #4
    b    mov_loop

done:
    str  w4, [x9, #0x2C0]
    movz w10, #0x5A5A
    movk w10, #0xC0DE, lsl #16
    str  w10, [x9, #0x2CC]
    dsb  sy

    /* re-patch the handler branch, then flush the stale original line */
    movz x11, #0x02D0
    movk x11, #0x1FCF, lsl #16
    movk x11, #0x4, lsl #32
    movz w12, #0xFF4C
    movk w12, #0x17FF, lsl #16
    str  w12, [x11]
    dsb  sy
    ic   iallu
    dsb  sy
    isb

resume_handler:
    ldr  x0, [x9, #0x1D0]
    ldr  x30, [x9, #0x1D8]
    mov  x4, x0
    movz x11, #0x02D4
    movk x11, #0x1FCF, lsl #16
    movk x11, #0x1, lsl #32
    br   x11

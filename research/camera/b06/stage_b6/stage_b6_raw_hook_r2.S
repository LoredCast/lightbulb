/* Stage B6 R2 diagnostic: ISP_WriteRawData request + acceptance lifecycle ring.
 *
 * Cave: 0x1_1FCF0000..0x1_1FCF02CF (720 B)
 *   installer        0x000..0x13F
 *   entry trampoline 0x140..0x24F
 *   accept trampoline 0x250..0x2CF
 * Ring: 0x1_C8C1_0000 (cached) / 0x4_C8C1_0000 (uncached)
 *   header +0x00 magic, +0x04 marker/status
 *   per-CPU slot = ring + (MPIDR & 0xFF)*0x1000
 *     +0x00 write index
 *     +0x08 last record pointer
 *     +0x40 records, 0x60 bytes each, 32 per slot
 *
 * Site A: 0x1_1D2ED850 stock mov x0,x1 -> B 0x1_1FCF0140
 * Site B: 0x1_1D773FD0 stock mov x2,#0x300 -> B 0x1_1FCF0250
 */
.macro MOV64 reg, val
    movz \reg, #((\val) & 0xffff)
    movk \reg, #(((\val) >> 16) & 0xffff), lsl #16
    movk \reg, #(((\val) >> 32) & 0xffff), lsl #32
    movk \reg, #(((\val) >> 48) & 0xffff), lsl #48
.endm

.section .text
.global _start
_start:
    stp x0, x30, [sp, #-16]!
    /* restore stock op 0x66 handler */
    MOV64 x9, 0x11FCF02D0
    movz w10, #0x03E4
    movk w10, #0xAA00, lsl #16
    str w10, [x9]
    /* patch site A: 0x1D2ED850 mov x0,x1 -> B 0x1FCF0140 */
    MOV64 x9, 0x11D2ED850
    MOV64 x10, 0x14A80A3C
    str w10, [x9]
    dc cvac, x9
    /* patch site B: 0x1D773FD0 mov x2,#0x300 -> B 0x1FCF0250 */
    MOV64 x9, 0x11D773FD0
    MOV64 x10, 0x1495F0A0
    str w10, [x9]
    dc cvac, x9
    ic ialluis
    dsb sy
    isb
    /* success marker in ring header */
    MOV64 x9, 0x1C8C10000
    MOV64 x10, 0xC0DEB602
    str w10, [x9, #4]
    ldp x0, x30, [sp], #16
    mov x4, x0
    MOV64 x11, 0x11FCF02D4
    br x11

.org 0x140
entry:
    stp x9, x10, [sp, #-16]!
    stp x11, x12, [sp, #-16]!
    stp x13, x30, [sp, #-16]!
    mrs x13, nzcv
    stp x13, xzr, [sp, #-16]!
    mrs x10, mpidr_el1
    and w10, w10, #0xff
    lsl w10, w10, #12
    MOV64 x9, 0x1C8C10000
    add x9, x9, x10
    ldr w11, [x9]
    and w12, w11, #0x1f
    mov w13, #0x60
    madd x11, x12, x13, x9
    add x11, x11, #0x40
    str x11, [x9, #8]
    ldr w12, [x11]
    add w12, w12, #1
    str w12, [x11]
    mov w12, #1
    str w12, [x11, #4]
    mrs x13, cntvct_el0
    str x13, [x11, #8]
    str x1, [x11, #0x10]
    str x30, [x11, #0x18]
    ldr w12, [x1]
    str w12, [x11, #0x20]
    ldr w12, [x1, #4]
    str w12, [x11, #0x24]
    add x13, x1, #0x10
    ldr w12, [x13, #0]
    str w12, [x11, #0x28]
    ldr w12, [x13, #4]
    str w12, [x11, #0x2c]
    ldr w12, [x13, #8]
    str w12, [x11, #0x30]
    ldr w12, [x13, #0xc]
    str w12, [x11, #0x34]
    ldr x12, [x13, #0x10]
    str x12, [x11, #0x38]
    ldr w12, [x13, #0x158]
    str w12, [x11, #0x40]
    ldr w12, [x13, #0x15c]
    str w12, [x11, #0x44]
    ldr w12, [x13, #0x160]
    str w12, [x11, #0x48]
    str wzr, [x11, #0x4c]
    ldr w12, [x11]
    add w12, w12, #1
    str w12, [x11]
    dmb ish
    ldr w11, [x9]
    add w11, w11, #1
    str w11, [x9]
    ldp x13, xzr, [sp], #16
    msr nzcv, x13
    ldp x13, x30, [sp], #16
    ldp x11, x12, [sp], #16
    ldp x9, x10, [sp], #16
    mov x0, x1
    MOV64 x16, 0x11D2ED854
    br x16

.org 0x250
accept:
    stp x9, x10, [sp, #-16]!
    stp x11, x12, [sp, #-16]!
    stp x13, x30, [sp, #-16]!
    mrs x13, nzcv
    stp x13, xzr, [sp, #-16]!
    mrs x10, mpidr_el1
    and w10, w10, #0xff
    lsl w10, w10, #12
    MOV64 x9, 0x1C8C10000
    add x9, x9, x10
    ldr x11, [x9, #8]
    cbz x11, done
    ldr x12, [x11, #0x10]
    cmp x12, x19
    b.ne done
    mov w12, #2
    str w12, [x11, #4]
    mov w12, #1
    str w12, [x11, #0x4c]
    mrs x12, cntvct_el0
    str x12, [x11, #0x50]
    str x21, [x11, #0x58]
done:
    ldp x13, xzr, [sp], #16
    msr nzcv, x13
    ldp x13, x30, [sp], #16
    ldp x11, x12, [sp], #16
    ldp x9, x10, [sp], #16
    mov x2, #0x300
    .word 0x176A0F42   /* b 0x1_1D773FD4 from 0x1_1FCF02CC */

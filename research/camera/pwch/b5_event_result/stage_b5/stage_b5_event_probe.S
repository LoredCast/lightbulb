/*
 * Stage B5: event hook at ce_imgpipe_sen_pwch_process entry.
 *
 * Site: 0x1_1D4BA270  stock a9b553f3  stp x19,x20,[sp,#-0xb0]!
 * Hook: 0x1_1FCF0120
 *
 * Records in a seqlock snapshot at 0x4_1FCF0240:
 *   +0  seq
 *   +4  event count
 *   +8  last w0 (u16)
 *   +10 last w1 (u16)
 *   +12 last w2 (u32)
 *   +16 last x30 (caller)
 *   +24 last x3
 *
 * Freeze word at 0x4_1FCF0218.
 * Marker at 0x4_1FCF021C.
 */
.section .text
.global _start
_start:
    stp  x0, x30, [sp, #-16]!
    /* restore op 0x66 handler */
    movz x11, #0x02D0
    movk x11, #0x1FCF, lsl #16
    movk x11, #0x4, lsl #32
    movz w12, #0x03E4
    movk w12, #0xAA00, lsl #16
    str  w12, [x11]
    dsb  sy
    ic   ialluis
    dsb  sy
    isb
    /* verify handler site stock */
    movz x9, #0xA270
    movk x9, #0x1D4B, lsl #16
    movk x9, #0x1, lsl #32
    ldr  w10, [x9]
    movz w12, #0x53F3
    movk w12, #0xA9B5, lsl #16
    cmp  w10, w12
    b.ne fail
    /* clear 64-byte snapshot at 0x4_1FCF0240 */
    movz x9, #0x0240
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    mov  w10, #16
init_loop:
    str  wzr, [x9], #4
    subs w10, w10, #1
    b.ne init_loop
    /* clear freeze word */
    movz x9, #0x0218
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    str  wzr, [x9]
    /* patch site with B 0x14A0D7AC (preserve x30) */
    movz x9, #0xA270
    movk x9, #0x1D4B, lsl #16
    movk x9, #0x1, lsl #32
    movz w10, #0xD7AC
    movk w10, #0x14A0, lsl #16
    str  w10, [x9]
    dc   cvac, x9
    ic   ialluis
    dsb  sy
    isb
    /* marker */
    movz x9, #0x021C
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    movz w10, #0x5A5A
    movk w10, #0xC0DE, lsl #16
    str  w10, [x9]
    b    resume
fail:
    movz x9, #0x021C
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    movz w10, #0xBEEF
    movk w10, #0xDEAD, lsl #16
    str  w10, [x9]
    dsb  sy
resume:
    ldp  x0, x30, [sp], #16
    mov  x4, x0
    movz x11, #0x02D4
    movk x11, #0x1FCF, lsl #16
    movk x11, #0x1, lsl #32
    br   x11

.org 0x0120
tramp:
    stp  x0, x1, [sp, #-16]!
    stp  x2, x3, [sp, #-16]!
    stp  x4, x5, [sp, #-16]!
    stp  x30, xzr, [sp, #-16]!
    /* freeze check */
    movz x11, #0x0218
    movk x11, #0x1FCF, lsl #16
    movk x11, #0x4, lsl #32
    ldr  w11, [x11]
    and  w11, w11, #0xFFFF
    movz w12, #0x5A5A
    cmp  w11, w12
    b.eq orig
    /* snapshot base */
    movz x9, #0x0240
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    /* seq odd */
    ldr  w10, [x9]
    add  w10, w10, #1
    str  w10, [x9]
    /* events++ */
    ldr  w10, [x9, #4]
    add  w10, w10, #1
    str  w10, [x9, #4]
    strh w0, [x9, #8]
    strh w1, [x9, #10]
    str  w2, [x9, #12]
    str  x30, [x9, #16]
    str  x3, [x9, #24]
    /* seq even */
    ldr  w10, [x9]
    add  w10, w10, #1
    str  w10, [x9]
orig:
    ldp  x30, xzr, [sp], #16
    ldp  x4, x5, [sp], #16
    ldp  x2, x3, [sp], #16
    ldp  x0, x1, [sp], #16
    .word 0xA9B553F3
    movz x16, #0xA274
    movk x16, #0x1D4B, lsl #16
    movk x16, #0x1, lsl #32
    br   x16

.org 0x01D0
snapshot:
    .space 64

.org 0x0218
freeze:
    .word 0

.org 0x021C
marker:
    .word 0

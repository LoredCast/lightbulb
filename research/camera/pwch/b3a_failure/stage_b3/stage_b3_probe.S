/*
 * Stage B3: cumulative PWCH/PWF snapshot in the op-0x66 code cave.
 *
 * Hook at TSK4302 input BL. Every 8th call, samples all PWCH0..7:
 *   TRG, PWLSIZE, PWINTFLG, and (when active) PWBANKMONI/PWSAA0.
 * It keeps cumulative active_seen/pwf_seen/max_lsize and a seqlock sequence,
 * and writes a 60-byte snapshot at uncached 0x4_1FCF0264.
 *
 * Snapshot:
 *   +0 seq, +4 samples, +8 active_seen, +12 pwf_seen,
 *   +16 last_ch, +20 last_TRG, +24 last_LSIZE,
 *   +28 last_PWSAA0_lo, +32 last_PWSAA0_hi, +36 last_flags/bank,
 *   +40 max_lsize, +44 P2M_VW, +48 P2M_HW, +52 CNTVCT_lo, +56 reserved.
 */
.section .text
.global _start
_start:
    stp  x0, x30, [sp, #-16]!
    /* restore handler */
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
    /* site stock */
    movz x9, #0xBA10
    movk x9, #0x1D0A, lsl #16
    movk x9, #0x1, lsl #32
    ldr  w10, [x9]
    movz w12, #0xFCAC
    movk w12, #0x97FF, lsl #16
    cmp  w10, w12
    b.ne fail
    /* trampoline at 0x4_1FCF02B0 -> hook 0x1FCF0138 */
    movz x9, #0x02B0
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x1, lsl #32
    movz w10, #0x0050
    movk w10, #0x5800, lsl #16
    str  w10, [x9]
    movz w10, #0x0200
    movk w10, #0xD61F, lsl #16
    str  w10, [x9, #4]
    movz x10, #0x0134
    movk x10, #0x1FCF, lsl #16
    movk x10, #0x1, lsl #32
    str  x10, [x9, #8]
    dc   cvac, x9
    /* counter */
    movz x9, #0x02A0
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    str  wzr, [x9]
    /* snapshot init */
    movz x9, #0x0264
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    str  wzr, [x9]          /* seq */
    str  wzr, [x9, #4]      /* samples */
    str  wzr, [x9, #8]      /* active */
    str  wzr, [x9, #12]     /* pwf */
    movz w10, #0x00FF
    str  w10, [x9, #16]     /* last_ch */
    str  wzr, [x9, #40]     /* max */
    /* install site BL 0x94B11228 */
    movz x9, #0xBA10
    movk x9, #0x1D0A, lsl #16
    movk x9, #0x1, lsl #32
    movz w10, #0x1228
    movk w10, #0x94B1, lsl #16
    str  w10, [x9]
    dc   cvac, x9
    ic   ialluis
    dsb  sy
    isb
    /* marker */
    movz x9, #0x02C0
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    movz w10, #0x5A5A
    movk w10, #0xC0DE, lsl #16
    str  w10, [x9]
    b    resume
fail:
    movz x9, #0x02C0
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

.org 0x0134
hook:
    /* decimation: every 8th call */
    movz x9, #0x02A0
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    ldr  w10, [x9]
    add  w10, w10, #1
    str  w10, [x9]
    and  w10, w10, #7
    cbnz w10, original

    movz x9, #0x0264
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    /* seqlock odd */
    ldr  w10, [x9]
    add  w10, w10, #1
    str  w10, [x9]
    /* samples */
    ldr  w10, [x9, #4]
    add  w10, w10, #1
    str  w10, [x9, #4]
    /* cumulative fields */
    ldr  w14, [x9, #8]
    ldr  w15, [x9, #12]
    ldr  w16, [x9, #40]
    mov  w10, #0
    movz x11, #0x7000
    movk x11, #0x1600, lsl #16
loop:
    ldr  w12, [x11, #0x00]   /* TRG */
    ldr  w13, [x11, #0x80]   /* LSIZE */
    ldr  w17, [x11, #0x20]   /* INTFLG */
    tbz  w17, #0, no_pwf
    mov  w17, #1
    lsl  w17, w17, w10
    orr  w15, w15, w17       /* cumulative PWF */
no_pwf:
    cmp  w12, #2
    b.ne active
    cbnz w13, active
    b    next
active:
    mov  w17, #1
    lsl  w17, w17, w10
    orr  w14, w14, w17       /* cumulative active */
    cmp  w13, w16
    b.ls no_max
    mov  w16, w13
no_max:
    str  w10, [x9, #16]
    str  w12, [x9, #20]
    str  w13, [x9, #24]
    ldr  w17, [x11, #0x40]
    str  w17, [x9, #28]
    ldr  w17, [x11, #0x44]
    str  w17, [x9, #32]
    ldr  w17, [x11, #0x20]
    ldr  w12, [x11, #0x88]
    and  w17, w17, #0xF
    and  w12, w12, #0xF
    orr  w17, w17, w12, lsl #4
    str  w17, [x9, #36]
next:
    add  x11, x11, #0x100
    add  w10, w10, #1
    cmp  w10, #8
    b.lo loop
    str  w14, [x9, #8]
    str  w15, [x9, #12]
    str  w16, [x9, #40]
    movz x11, #0x6800
    movk x11, #0x1600, lsl #16
    ldr  w12, [x11, #0x58]
    str  w12, [x9, #44]
    ldr  w12, [x11, #0x5C]
    str  w12, [x9, #48]
    mrs  x17, cntvct_el0
    str  w17, [x9, #52]
    /* seqlock even */
    ldr  w10, [x9]
    add  w10, w10, #1
    str  w10, [x9]
    dsb  sy
original:
    movz x16, #0xACC0
    movk x16, #0x1D0A, lsl #16
    movk x16, #0x1, lsl #32
    br   x16

.org 0x02A0
counter:
    .word 0

.org 0x02B0
    .word 0x58000050
    .word 0xD61F0200
    .quad 0x1FCF0134

.org 0x02C0
marker:
    .word 0

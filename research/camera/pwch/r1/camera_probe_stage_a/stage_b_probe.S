/*
 * Stage B: read-only PWCH ring sampler.
 *
 * Same op-0x66/Task4302 hook as Stage A, but every 64th call it reads
 * PWCH0..7 TRG/PWINTFLG/PWBANKMONI/PWLSIZE/PWSAA0 and P2M0 VW/HW and stores
 * one 128-byte record in an uncached RAM ring at 0x4_C6400000.
 * No hardware register is written.
 *
 * Header (32 B):
 *   +0  magic 0x53544742
 *   +4  reserved
 *   +8  samples
 *   +12 index (0..63)
 *   +16 P2M0 VW
 *   +20 P2M0 HW
 * Record (128 B): 8 x 16 B:
 *   +0 TRG u8, +1 (PWINTFLG low4 | PWBANKMONI low4 <<4), +2 PWLSIZE u16,
 *   +4 PWSAA0 low u32, +8 PWSAA0 high u32, +12 reserved.
 */
.section .text
.global _start
_start:
    movz x9, #0x0280
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x1, lsl #32
    str  x0, [x9]
    str  x30, [x9, #8]

    /* Restore op 0x66 handler. */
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

    /* Verify TSK4302 site stock. */
    movz x9, #0xBA10
    movk x9, #0x1D0A, lsl #16
    movk x9, #0x1, lsl #32
    ldr  w10, [x9]
    movz w12, #0xFCAC
    movk w12, #0x97FF, lsl #16
    cmp  w10, w12
    b.ne fail

    /* Trampoline at 0x1_1FCF02B0 -> hook 0x1_1FCF0180. */
    movz x9, #0x02B0
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x1, lsl #32
    movz w10, #0x0050
    movk w10, #0x5800, lsl #16
    str  w10, [x9]
    movz w10, #0x0200
    movk w10, #0xD61F, lsl #16
    str  w10, [x9, #4]
    movz x10, #0x0180
    movk x10, #0x1FCF, lsl #16
    movk x10, #0x1, lsl #32
    str  x10, [x9, #8]
    dc   cvac, x9

    /* Clear the call counter at uncached 0x4_1FCF02A0. */
    movz x9, #0x02A0
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    str  wzr, [x9]

    /* Initialize ring header at uncached 0x4_C6400000. */
    movz x9, #0x0000
    movk x9, #0xC640, lsl #16
    movk x9, #0x4, lsl #32
    movz w10, #0x4742
    movk w10, #0x5354, lsl #16
    str  w10, [x9]
    str  wzr, [x9, #4]
    str  wzr, [x9, #8]
    str  wzr, [x9, #12]
    str  wzr, [x9, #16]
    str  wzr, [x9, #20]

    /* Install BL 0x94B11228 at TSK4302 site. */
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

    /* Success marker. */
    movz x9, #0x02C0
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    movz w10, #0x5A5A
    movk w10, #0xC0DE, lsl #16
    str  w10, [x9]
    dsb  sy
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
    movz x9, #0x0280
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x1, lsl #32
    ldr  x0, [x9]
    ldr  x30, [x9, #8]
    mov  x4, x0
    movz x11, #0x02D4
    movk x11, #0x1FCF, lsl #16
    movk x11, #0x1, lsl #32
    br   x11

/* Hook body: every 64th call samples the PWCH/P2M registers. */
.org 0x0180
hook:
    movz x9, #0x02A0
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    ldr  w10, [x9]
    add  w10, w10, #1
    str  w10, [x9]
    and  w10, w10, #0x3F
    cbnz w10, original

    /* ring base */
    movz x9, #0x0000
    movk x9, #0xC640, lsl #16
    movk x9, #0x4, lsl #32

    /* record pointer = ring + 0x20 + (index & 63) * 128 */
    ldr  w15, [x9, #12]
    and  w15, w15, #0x3F
    mov  w16, #128
    mul  w17, w15, w16
    add  x17, x9, x17
    add  x11, x17, #0x20

    mov  w10, #0
    movz x12, #0x7000
    movk x12, #0x1600, lsl #16
sample_loop:
    ldr  w13, [x12, #0x00]      /* TRG */
    strb w13, [x11, #0]
    ldr  w13, [x12, #0x20]      /* PWINTFLG */
    ldr  w14, [x12, #0x88]      /* PWBANKMONI */
    and  w13, w13, #0xF
    and  w14, w14, #0xF
    orr  w13, w13, w14, lsl #4
    strb w13, [x11, #1]
    ldr  w13, [x12, #0x80]      /* PWLSIZE */
    strh w13, [x11, #2]
    ldr  w13, [x12, #0x40]      /* PWSAA0 low */
    str  w13, [x11, #4]
    ldr  w13, [x12, #0x44]      /* PWSAA0 high */
    str  w13, [x11, #8]
    add  x11, x11, #16
    add  x12, x12, #0x100
    add  w10, w10, #1
    cmp  w10, #8
    b.lo sample_loop

    /* P2M0 geometry */
    movz x12, #0x6800
    movk x12, #0x1600, lsl #16
    ldr  w13, [x12, #0x58]
    str  w13, [x9, #16]
    ldr  w13, [x12, #0x5C]
    str  w13, [x9, #20]

    dsb  sy
    ldr  w15, [x9, #12]
    add  w15, w15, #1
    str  w15, [x9, #12]
    ldr  w13, [x9, #8]
    add  w13, w13, #1
    str  w13, [x9, #8]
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
    .quad 0x1FCF0180

.org 0x02C0
marker:
    .word 0

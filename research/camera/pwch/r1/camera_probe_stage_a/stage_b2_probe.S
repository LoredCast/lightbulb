/*
 * Stage B2: read-only PWCH first/last-active snapshot in the code cave.
 *
 * Hook at TSK4302 input BL, every 64th call:
 *   - samples PWCH0..7 TRG/PWLSIZE/PWSAA0/PWINTFLG/PWBANKMONI and P2M0 VW/HW
 *   - records the last active channel and the maximum PWLSIZE
 *   - writes a compact 60-byte snapshot at uncached 0x4_1FCF0264
 *
 * No hardware register is written; no external RAM page is used.
 *
 * Snapshot:
 *   +0 samples, +4 active mask, +8 last ch, +12 last TRG,
 *   +16 last LSIZE, +20 last PWSAA0 low, +24 last PWSAA0 high,
 *   +28 last flags/bank, +32 max LSIZE, +36 P2M VW, +40 P2M HW.
 */
.section .text
.global _start
_start:
    stp  x0, x30, [sp, #-16]!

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

    /* Trampoline at 0x1_1FCF02B0 -> hook 0x1_1FCF0160. */
    movz x9, #0x02B0
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x1, lsl #32
    movz w10, #0x0050
    movk w10, #0x5800, lsl #16
    str  w10, [x9]
    movz w10, #0x0200
    movk w10, #0xD61F, lsl #16
    str  w10, [x9, #4]
    movz x10, #0x0160
    movk x10, #0x1FCF, lsl #16
    movk x10, #0x1, lsl #32
    str  x10, [x9, #8]
    dc   cvac, x9

    /* Clear call counter at uncached 0x4_1FCF02A0. */
    movz x9, #0x02A0
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    str  wzr, [x9]

    /* Clear the snapshot counters, set last_ch = 0xFF at 0x4_1FCF0264. */
    movz x9, #0x0264
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    str  wzr, [x9]          /* samples */
    str  wzr, [x9, #4]      /* active mask */
    movz w10, #0x00FF
    str  w10, [x9, #8]      /* last channel */
    str  wzr, [x9, #32]     /* max lsize */
    str  wzr, [x9, #36]     /* p2m vw */
    str  wzr, [x9, #40]     /* p2m hw */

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
    ldp  x0, x30, [sp], #16
    mov  x4, x0
    movz x11, #0x02D4
    movk x11, #0x1FCF, lsl #16
    movk x11, #0x1, lsl #32
    br   x11

/* Hook body. */
.org 0x0160
hook:
    movz x9, #0x02A0
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    ldr  w10, [x9]
    add  w10, w10, #1
    str  w10, [x9]
    and  w10, w10, #0x3F
    cbnz w10, original

    /* snapshot base (uncached) */
    movz x9, #0x0264
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    ldr  w10, [x9]
    add  w10, w10, #1
    str  w10, [x9]           /* samples */
    mov  w14, #0            /* active mask */
    mov  w15, #0            /* max lsize */
    mov  w10, #0            /* channel */
    movz x11, #0x7000
    movk x11, #0x1600, lsl #16

sample_loop:
    ldr  w12, [x11, #0x00]   /* TRG */
    ldr  w13, [x11, #0x80]   /* LSIZE */
    cmp  w12, #2
    b.ne active
    cbnz w13, active
    b    next

active:
    mov  w16, #1
    lsl  w16, w16, w10
    orr  w14, w14, w16
    cmp  w13, w15
    b.ls no_max
    mov  w15, w13
no_max:
    str  w10, [x9, #8]       /* last channel */
    str  w12, [x9, #12]      /* last TRG */
    str  w13, [x9, #16]      /* last LSIZE */
    ldr  w16, [x11, #0x40]
    str  w16, [x9, #20]      /* SA low */
    ldr  w16, [x11, #0x44]
    str  w16, [x9, #24]      /* SA high */
    ldr  w16, [x11, #0x20]   /* INTFLG */
    ldr  w17, [x11, #0x88]   /* BANK */
    and  w16, w16, #0xF
    and  w17, w17, #0xF
    orr  w16, w16, w17, lsl #4
    str  w16, [x9, #28]      /* flags/bank */

next:
    add  x11, x11, #0x100
    add  w10, w10, #1
    cmp  w10, #8
    b.lo sample_loop

    str  w14, [x9, #4]       /* active mask */
    str  w15, [x9, #32]      /* max LSIZE */
    movz x11, #0x6800
    movk x11, #0x1600, lsl #16
    ldr  w12, [x11, #0x58]
    str  w12, [x9, #36]      /* P2M VW */
    ldr  w12, [x11, #0x5C]
    str  w12, [x9, #40]      /* P2M HW */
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
    .quad 0x1FCF0160

.org 0x02C0
marker:
    .word 0

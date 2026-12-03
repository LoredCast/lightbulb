/*
 * Stage B3e: high-rate cumulative PWCH sampler with a host-controlled freeze word.
 *
 * Hook at TSK4302 input BL. Every 8th call:
 *   - reads only PWCH0..7 TRG (+0x00) and PWLSIZE (+0x80)
 *   - accumulates active_mask, active_hits, max_lsize
 *   - records last active channel/TRG/LSIZE and first active channel/LSIZE
 *   - writes a 64-byte seqlock snapshot at uncached 0x4_1FCF0264
 *
 * Deliberately does NOT read PWINTFLG, PWBANKMONI, PWSAA0, P2M, or CNTVCT.
 *
 * Snapshot word +40 is a freeze control word. When the host writes 0x5A5A
 * there, the hook stops updating the snapshot; writing 0 resumes it. This
 * lets the host read a static snapshot without racing the writer.
 *
 * No hardware register is written; no external RAM page is used.
 *
 * Snapshot (15 words, 60 bytes):
 *   +0 seq, +4 samples, +8 active_mask, +12 active_hits,
 *   +16 last_ch, +20 last_trg, +24 last_lsize, +28 max_lsize,
 *   +32 first_ch, +36 first_lsize, +40..+56 unused zero.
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

    /* Trampoline at 0x1_1FCF02B0 -> hook 0x1_1FCF0138. */
    movz x9, #0x02B0
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x1, lsl #32
    movz w10, #0x0050
    movk w10, #0x5800, lsl #16
    str  w10, [x9]
    movz w10, #0x0200
    movk w10, #0xD61F, lsl #16
    str  w10, [x9, #4]
    movz x10, #0x0138
    movk x10, #0x1FCF, lsl #16
    movk x10, #0x1, lsl #32
    str  x10, [x9, #8]
    dc   cvac, x9

    /* Clear call counter at uncached 0x4_1FCF02A0. */
    movz x9, #0x02A0
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    str  wzr, [x9]

    /* Initialise the 60-byte snapshot at uncached 0x4_1FCF0264. */
    movz x9, #0x0264
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    mov  w10, #0x0F
init_loop:
    str  wzr, [x9], #4
    subs w10, w10, #1
    b.ne init_loop
    sub  x9, x9, #0x3C
    movz w10, #0x00FF
    str  w10, [x9, #16]      /* last_ch */
    str  w10, [x9, #32]      /* first_ch */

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

.org 0x0138
hook:
    /* Decimation: every 8th call. */
    movz x9, #0x02A0
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    ldr  w10, [x9]
    add  w10, w10, #1
    str  w10, [x9]
    and  w10, w10, #0x7
    cbnz w10, original

    movz x9, #0x0264
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32

    /* Freeze control: +40 == 0x5A5A stops snapshot updates. */
    ldr  w17, [x9, #40]
    and  w17, w17, #0xFFFF
    movz w15, #0x5A5A
    cmp  w17, w15
    b.eq original

    /* Seqlock odd. */
    ldr  w10, [x9]
    add  w10, w10, #1
    str  w10, [x9]

    /* samples++ */
    ldr  w10, [x9, #4]
    add  w10, w10, #1
    str  w10, [x9, #4]

    ldr  w14, [x9, #8]       /* cumulative active_mask */
    ldr  w16, [x9, #28]      /* cumulative max_lsize */
    mov  w10, #0            /* channel */
    movz x11, #0x7000
    movk x11, #0x1600, lsl #16
loop:
    ldr  w12, [x11, #0x00]   /* TRG */
    ldr  w13, [x11, #0x80]   /* PWLSIZE */
    cmp  w12, #2
    b.ne active
    cbnz w13, active
    b    next

active:
    mov  w17, #1
    lsl  w17, w17, w10
    orr  w14, w14, w17       /* cumulative active channel mask */

    ldr  w17, [x9, #12]
    add  w17, w17, #1
    str  w17, [x9, #12]      /* active_hits++ */

    cmp  w13, w16
    b.ls no_max
    mov  w16, w13
no_max:
    str  w10, [x9, #16]      /* last_ch */
    str  w12, [x9, #20]      /* last_trg */
    str  w13, [x9, #24]      /* last_lsize */

    ldr  w17, [x9, #32]      /* first_ch */
    cmp  w17, #0xFF
    b.ne next
    str  w10, [x9, #32]
    str  w13, [x9, #36]

next:
    add  x11, x11, #0x100
    add  w10, w10, #1
    cmp  w10, #8
    b.lo loop

    str  w14, [x9, #8]
    str  w16, [x9, #28]

    /* Seqlock even. */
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
    .quad 0x1FCF0138

.org 0x02C0
marker:
    .word 0

/*
 * Stage A: read-only TSK4302 heartbeat probe.
 *
 * Installed through the op 0x66 cave at 0x1_1FCF0000.
 * Replaces the stock TSK4302 input BL (0x1_1D0A_BA10 -> 0x1_1D0A_ACC0)
 * with a BL to a 16-byte trampoline at 0x1_1FCF0270.
 *
 * Hook: increment a 32-bit counter at uncached 0x4_1FCF0200, then tail-branch
 * to the original 0x1_1D0A_ACC0. It never writes a hardware register.
 *
 * The installer restores the op 0x66 handler and returns at handler+4.
 * The marker is 0xC0DE5A5A; failure is 0xDEADBEEF.
 */
.section .text
.global _start
_start:
    /* Save the dispatcher's x0/x30 before using scratch registers. */
    movz x9, #0x0280
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x1, lsl #32
    str  x0, [x9]
    str  x30, [x9, #8]

    /* Restore the op 0x66 handler through the uncached alias. */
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

    /* Verify the TSK4302 site is stock: 0x97FFFCAC (bl 0x1_1D0A_ACC0). */
    movz x9, #0xBA10
    movk x9, #0x1D0A, lsl #16
    movk x9, #0x1, lsl #32
    ldr  w10, [x9]
    movz w12, #0xFCAC
    movk w12, #0x97FF, lsl #16
    cmp  w10, w12
    b.ne fail

    /* Build trampoline at 0x1_1FCF0270:
     *   ldr x16, [pc, #8]
     *   br  x16
     *   .quad 0x1_1FCF0100
     */
    movz x9, #0x0270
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

    /* Clear the uncached counter. */
    movz x9, #0x0200
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    str  wzr, [x9]

    /* Write BL trampoline at TSK4302 site (0x94B11218). */
    movz x9, #0xBA10
    movk x9, #0x1D0A, lsl #16
    movk x9, #0x1, lsl #32
    movz w10, #0x1218
    movk w10, #0x94B1, lsl #16
    str  w10, [x9]
    dc   cvac, x9
    ic   ialluis
    dsb  sy
    isb

    /* Success marker at uncached 0x4_1FCF02C0. */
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
    /* Restore the dispatcher x0/x30 and continue at handler+4. */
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

/* Hook body. Keep x0 and x30 untouched; tail-call the original. */
.org 0x0180
hook:
    movz x9, #0x0200
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    ldr  w10, [x9]
    add  w10, w10, #1
    str  w10, [x9]
    dsb  sy
    movz x16, #0xACC0
    movk x16, #0x1D0A, lsl #16
    movk x16, #0x1, lsl #32
    br   x16

.org 0x0200
counter:
    .word 0

.org 0x0270
    .word 0x58000050
    .word 0xD61F0200
    .quad 0x1FCF0180

.org 0x0280
    .quad 0
    .quad 0

.org 0x02C0
marker:
    .word 0

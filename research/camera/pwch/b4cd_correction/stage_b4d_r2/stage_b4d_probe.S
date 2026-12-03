/*
 * Stage B4d: per-channel PWCH history plus last-nonzero PWSAA0 capture.
 *
 * Every 8th TSK4302 call, for PWCH0..7:
 *   - read TRG (+0x00) and PWLSIZE (+0x80)
 *   - update a per-channel record: hits, last_lsize, max_lsize
 *   - update global active_mask, total_hits, last_ch, last_trg
 *
 * Snapshot layout (60 bytes at 0x4_1FCF0264):
 *   +0  u32 seq
 *   +4  u16 samples
 *   +6  u8  active_mask
 *   +7  u8  total_hits
 *   +8  u8  last_ch
 *   +9  u8  last_trg
 *   +10 u8  pwf_mask (zero in B4a)
 *   +11 u8  pwf_hits (zero in B4a)
 *   +12 + ch*6:
 *        +0 u16 hits
 *        +2 u16 last_lsize
 *        +4 u16 max_lsize
 *
 * Fixed words:
 *   0x4_1FCF02A0  call counter
 *   0x1_1FCF02B0  trampoline -> hook
 *   0x4_1FCF02C0  success marker
 *   0x4_1FCF02C4  last-nonzero PWSAA0 (64-bit)
 *   +10           dma_ch (channel of that address)
 *   0x4_1FCF02CC  freeze word (host writes 0x5A5A)
 *
 * No hardware register is written; no external RAM page is used.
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
    /* site stock */
    movz x9, #0xBA10
    movk x9, #0x1D0A, lsl #16
    movk x9, #0x1, lsl #32
    ldr  w10, [x9]
    movz w12, #0xFCAC
    movk w12, #0x97FF, lsl #16
    cmp  w10, w12
    b.ne fail
    /* trampoline at 0x1_1FCF02B0 -> hook 0x1_1FCF0138 */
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
    /* counter */
    movz x9, #0x02A0
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    str  wzr, [x9]
    /* freeze word */
    movz x9, #0x02CC
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    str  wzr, [x9]
    /* clear 60-byte snapshot */
    movz x9, #0x0264
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    mov  w10, #15
init_loop:
    str  wzr, [x9], #4
    subs w10, w10, #1
    b.ne init_loop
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

.org 0x0138
hook:
    /* decimation: every 8th call */
    movz x9, #0x02A0
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    ldr  w10, [x9]
    add  w10, w10, #1
    str  w10, [x9]
    and  w10, w10, #0x7
    cbnz w10, original

    /* snapshot base */
    movz x9, #0x0264
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    /* freeze check */
    movz x15, #0x02CC
    movk x15, #0x1FCF, lsl #16
    movk x15, #0x4, lsl #32
    ldr  w17, [x15]
    and  w17, w17, #0xFFFF
    movz w15, #0x5A5A
    cmp  w17, w15
    b.eq original

    /* seqlock odd */
    ldr  w10, [x9]
    add  w10, w10, #1
    str  w10, [x9]
    /* samples */
    ldrh w10, [x9, #4]
    add  w10, w10, #1
    strh w10, [x9, #4]
    ldrb w14, [x9, #6]       /* active_mask */
    ldrb w16, [x9, #7]       /* total_hits */
    mov  w10, #0             /* channel */
    movz x11, #0x7000
    movk x11, #0x1600, lsl #16
loop:
    ldr  w12, [x11, #0x00]   /* TRG */
    ldr  w13, [x11, #0x80]   /* PWLSIZE */
    /* record pointer = snapshot +12 + ch*6 */
    add  x15, x9, #12
    add  w17, w10, w10, lsl #1   /* 3*ch */
    add  x15, x15, w17, uxtw #1  /* 6*ch */
    cmp  w12, #2
    b.ne active
    cbnz w13, active
    b    next
active:
    mov  w17, #1
    lsl  w17, w17, w10
    orr  w14, w14, w17
    add  w16, w16, #1
    ldrh w17, [x15, #0]      /* hits */
    add  w17, w17, #1
    strh w17, [x15, #0]
    strh w13, [x15, #2]      /* last_lsize */
    ldrh w17, [x15, #4]      /* max_lsize */
    cmp  w13, w17
    b.ls no_max
    strh w13, [x15, #4]
no_max:
    strb w10, [x9, #8]       /* last_ch */
    strb w12, [x9, #9]       /* last_trg */
    /* last-nonzero PWSAA0 (64-bit) at 0x4_1FCF02C4 */
    ldr  x15, [x11, #0x40]
    cbz  x15, no_dma
    movz x17, #0x02C4
    movk x17, #0x1FCF, lsl #16
    movk x17, #0x4, lsl #32
    str  x15, [x17]
    strb w10, [x9, #10]      /* dma_ch */
no_dma:
next:
    add  x11, x11, #0x100
    add  w10, w10, #1
    cmp  w10, #8
    b.lo loop
    strb w14, [x9, #6]
    strb w16, [x9, #7]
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
    .quad 0x1FCF0138

.org 0x02C0
marker:
    .word 0

.org 0x02C4
    .quad 0

.org 0x02CC
freeze:
    .word 0

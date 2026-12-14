/*
 * Lumix Lightbulb OS — Pure-Integer AArch64 6K->3K Bayer Downscaler & Fast Copy
 * (kernel/kern_down2x_asm.S)
 *
 * Strictly general-purpose AArch64 registers only:
 *  - ZERO FP/NEON instructions (safe inside non-FP RTOS tasks).
 *  - ZERO LSE atomics.
 *  - ZERO stack frame / callee-saved register pressure (x0..x17 only).
 *  - Bit-exact match with C mean_bayer_pair(..., pdaf=0, ...).
 *  - Scheduled for in-order Cortex-A53: 2x-unrolled (48 B / 16 out px) fast loop
 *    issuing one PRFM pair per 48 B (384 B ahead, strictly in-bounds, zero branch),
 *    with Pair 0+1 and Pair 2+3 interleaved to hide LUT ldrh load-use latency.
 */

    .section .text.down2x_a64, "ax"
    .balign 16

/*
 * Interleaved 2-pair (4 output pixel) reduction:
 *   Inputs:  a0, b0 (pair A, bits 0..47) and a1, b1 (pair B, bits 0..47)
 *            x11 = 0x0000000FFF000FFF
 *   Outputs: x12 = idx0e, x14 = idx0o, x13 = idx1e, x16 = idx1o (each 0..4095)
 *   Clobbers: x12..x17
 */
.macro REDUCE_TWO_PAIRS a0, b0, a1, b1
    and     x12, \a0, x11
    and     x13, \b0, x11
    and     x14, x11, \a0, lsr #12
    and     x15, x11, \b0, lsr #12
    add     x12, x12, x13
    add     x14, x14, x15
    and     x13, \a1, x11
    and     x15, \b1, x11
    and     x16, x11, \a1, lsr #12
    and     x17, x11, \b1, lsr #12
    add     x12, x12, x12, lsr #24
    add     x14, x14, x14, lsr #24
    add     x13, x13, x15
    add     x16, x16, x17
    add     x12, x12, #2
    add     x14, x14, #2
    add     x13, x13, x13, lsr #24
    add     x16, x16, x16, lsr #24
    ubfx    x12, x12, #2, #12
    ubfx    x14, x14, #2, #12
    add     x13, x13, #2
    add     x16, x16, #2
    ubfx    x13, x13, #2, #12
    ubfx    x16, x16, #2, #12
.endm

/*
 * Process one 24-byte input block (already loaded in x5..x7 = top, x8..x10 = bot)
 * into 16 bytes (8 output u16s) at [x2], advancing x2 by 16.
 */
.macro PROCESS_BLOCK24 mode
    /* Pair 0 (bits 0..47) + Pair 1 (bits 48..95) interleaved */
    and     x12, x5, x11
    and     x13, x8, x11
    and     x14, x11, x5, lsr #12
    and     x15, x11, x8, lsr #12
    extr    x5,  x6, x5, #48            /* a1 = Pair 1 top */
    extr    x8,  x9, x8, #48            /* b1 = Pair 1 bot */
    add     x12, x12, x13
    add     x14, x14, x15
    and     x13, x5, x11
    and     x15, x8, x11
    and     x16, x11, x5, lsr #12
    and     x17, x11, x8, lsr #12
    add     x12, x12, x12, lsr #24
    add     x14, x14, x14, lsr #24
    add     x13, x13, x15
    add     x16, x16, x17
    add     x12, x12, #2
    add     x14, x14, #2
    add     x13, x13, x13, lsr #24
    add     x16, x16, x16, lsr #24
    ubfx    x12, x12, #2, #12
    ubfx    x14, x14, #2, #12
    add     x13, x13, #2
    add     x16, x16, #2
    ubfx    x13, x13, #2, #12
    ubfx    x16, x16, #2, #12

.if \mode == 2
    ldrh    w12, [x4, x12, lsl #1]
    ldrh    w14, [x4, x14, lsl #1]
    ldrh    w13, [x4, x13, lsl #1]
    ldrh    w16, [x4, x16, lsl #1]
    extr    x5,  x7, x6, #32            /* a2 = Pair 2 top (hides ldrh latency) */
    extr    x8,  x10, x9, #32           /* b2 = Pair 2 bot */
    lsr     x6,  x7, #16                /* a3 = Pair 3 top */
    lsr     x9,  x10, #16               /* b3 = Pair 3 bot */
    orr     w12, w12, w14, lsl #16
    orr     w13, w13, w16, lsl #16
    stp     w12, w13, [x2], #8
.elseif \mode == 1
    lsl     w12, w12, #4
    lsl     w13, w13, #4
    extr    x5,  x7, x6, #32
    extr    x8,  x10, x9, #32
    orr     w12, w12, w14, lsl #20
    orr     w13, w13, w16, lsl #20
    lsr     x6,  x7, #16
    lsr     x9,  x10, #16
    stp     w12, w13, [x2], #8
.else
    extr    x5,  x7, x6, #32
    extr    x8,  x10, x9, #32
    orr     w12, w12, w14, lsl #16
    orr     w13, w13, w16, lsl #16
    lsr     x6,  x7, #16
    lsr     x9,  x10, #16
    stp     w12, w13, [x2], #8
.endif

    /* Pair 2 (a2=x5, b2=x8) + Pair 3 (a3=x6, b3=x9) interleaved */
    REDUCE_TWO_PAIRS x5, x8, x6, x9

.if \mode == 2
    ldrh    w12, [x4, x12, lsl #1]
    ldrh    w14, [x4, x14, lsl #1]
    ldrh    w13, [x4, x13, lsl #1]
    ldrh    w16, [x4, x16, lsl #1]
    orr     w12, w12, w14, lsl #16
    orr     w13, w13, w16, lsl #16
    stp     w12, w13, [x2], #8
.elseif \mode == 1
    lsl     w12, w12, #4
    lsl     w13, w13, #4
    orr     w12, w12, w14, lsl #20
    orr     w13, w13, w16, lsl #20
    stp     w12, w13, [x2], #8
.else
    orr     w12, w12, w14, lsl #16
    orr     w13, w13, w16, lsl #16
    stp     w12, w13, [x2], #8
.endif
.endm

.macro DEFINE_DOWN2X_FN name, mode
    .global \name
    .type \name, %function
    .balign 16
\name:
    cbz     w3, .Ldone_\name
    mov     x11, #0x0fff
    movk    x11, #0xff00, lsl #16
    movk    x11, #0x000f, lsl #32       /* x11 = 0x0000000FFF000FFF */

    /* Fast 2x-unrolled loop (48 B / iter) with 1 PRFM pair per 48 B, 384 B ahead.
     * Guard w3 >= 18 ensures >= 432 B remain, so [x0/x1 + #384] is always in-row. */
    cmp     w3, #18
    b.lo    .Ltail_\name
.Lfast_\name:
    prfm    pldl1keep, [x0, #384]
    prfm    pldl1keep, [x1, #384]
    ldp     x5, x6, [x0]
    ldr     x7, [x0, #16]
    ldp     x8, x9, [x1]
    ldr     x10, [x1, #16]
    PROCESS_BLOCK24 \mode

    ldp     x5, x6, [x0, #24]
    ldr     x7, [x0, #40]
    add     x0, x0, #48
    ldp     x8, x9, [x1, #24]
    ldr     x10, [x1, #40]
    add     x1, x1, #48
    PROCESS_BLOCK24 \mode

    sub     w3, w3, #2
    cmp     w3, #18
    b.hs    .Lfast_\name

.Ltail_\name:
    cbz     w3, .Ldone_\name
.Ltail_loop_\name:
    ldp     x5, x6, [x0]
    ldr     x7, [x0, #16]
    add     x0, x0, #24
    ldp     x8, x9, [x1]
    ldr     x10, [x1, #16]
    add     x1, x1, #24
    PROCESS_BLOCK24 \mode

    subs    w3, w3, #1
    b.ne    .Ltail_loop_\name
.Ldone_\name:
    ret
    .size \name, . - \name
.endm

/* void lb_down2x_pdaf0_codes_a64(const uint64_t *top, const uint64_t *bot, uint32_t *dst, uint32_t pairs2); */
DEFINE_DOWN2X_FN lb_down2x_pdaf0_codes_a64, 0

/* void lb_down2x_pdaf0_lin16_a64(const uint64_t *top, const uint64_t *bot, uint32_t *dst, uint32_t pairs2); */
DEFINE_DOWN2X_FN lb_down2x_pdaf0_lin16_a64, 1

/* void lb_down2x_pdaf0_lut12_a64(const uint64_t *top, const uint64_t *bot, uint32_t *dst, uint32_t pairs2, const uint16_t *lut12); */
DEFINE_DOWN2X_FN lb_down2x_pdaf0_lut12_a64, 2

/*
 * Fast pure-integer copy for 4-byte-aligned buffers (uses 64-byte LDP/STP bursts when 8-byte aligned,
 * or 32-byte LDP W/STP W bursts when 4-mod-8, strictly honoring -mstrict-align with zero FP/NEON).
 * Only prefetches when >= 320 B remain so small copies never over-prefetch.
 * void lb_fast_copy_w4_a64(void *dst, const void *src, size_t nbytes);
 */
    .global lb_fast_copy_w4_a64
    .type lb_fast_copy_w4_a64, %function
    .balign 16
lb_fast_copy_w4_a64:
    orr     x3, x0, x1
    tst     x3, #7
    b.ne    .Lcopy_w32
    cmp     x2, #320
    b.lo    .Lcopy_x64_tail
.Lcopy_x64_pf:
    prfm    pldl1strm, [x1, #256]
    ldp     x4, x5, [x1]
    ldp     x6, x7, [x1, #16]
    ldp     x8, x9, [x1, #32]
    ldp     x10, x11, [x1, #48]
    add     x1, x1, #64
    stp     x4, x5, [x0]
    stp     x6, x7, [x0, #16]
    stp     x8, x9, [x0, #32]
    stp     x10, x11, [x0, #48]
    add     x0, x0, #64
    sub     x2, x2, #64
    cmp     x2, #320
    b.hs    .Lcopy_x64_pf
.Lcopy_x64_tail:
    cmp     x2, #64
    b.lo    .Lcopy_x8_tail
.Lcopy_x64:
    ldp     x4, x5, [x1]
    ldp     x6, x7, [x1, #16]
    ldp     x8, x9, [x1, #32]
    ldp     x10, x11, [x1, #48]
    add     x1, x1, #64
    stp     x4, x5, [x0]
    stp     x6, x7, [x0, #16]
    stp     x8, x9, [x0, #32]
    stp     x10, x11, [x0, #48]
    add     x0, x0, #64
    sub     x2, x2, #64
    cmp     x2, #64
    b.hs    .Lcopy_x64
.Lcopy_x8_tail:
    cmp     x2, #8
    b.lo    .Lcopy_w4_tail
    ldr     x4, [x1], #8
    str     x4, [x0], #8
    sub     x2, x2, #8
    b       .Lcopy_x8_tail

.Lcopy_w32:
    /* At least 4-byte aligned (possibly 4 mod 8): 32 bytes/iter via LDP/STP W */
    cmp     x2, #32
    b.lo    .Lcopy_w4_tail
.Lcopy_w32_loop:
    ldp     w4, w5, [x1]
    ldp     w6, w7, [x1, #8]
    ldp     w8, w9, [x1, #16]
    ldp     w10, w11, [x1, #24]
    add     x1, x1, #32
    stp     w4, w5, [x0]
    stp     w6, w7, [x0, #8]
    stp     w8, w9, [x0, #16]
    stp     w10, w11, [x0, #24]
    add     x0, x0, #32
    sub     x2, x2, #32
    cmp     x2, #32
    b.hs    .Lcopy_w32_loop

.Lcopy_w4_tail:
    cmp     x2, #4
    b.lo    .Lcopy_b1_tail
    ldr     w4, [x1], #4
    str     w4, [x0], #4
    sub     x2, x2, #4
    b       .Lcopy_w4_tail

.Lcopy_b1_tail:
    cbz     x2, .Lcopy_done
    ldrb    w4, [x1], #1
    strb    w4, [x0], #1
    subs    x2, x2, #1
    b.ne    .Lcopy_b1_tail
.Lcopy_done:
    ret
    .size lb_fast_copy_w4_a64, . - lb_fast_copy_w4_a64

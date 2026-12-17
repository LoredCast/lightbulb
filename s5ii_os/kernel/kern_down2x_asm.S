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

/*
 * Aligned pure-integer copy (STP) for cold-DDR staging ring writes (HW12P).
 * Aligns dst to 8 B, then runs 64 B LDP/STP bursts for every source byte alignment
 * using EXTR shifts, including odd offsets from packed 12-bit crops.
 * Strictly aligned loads & stores, zero FP/NEON, zero LSE, x0..x13 only.
 * void lb_fast_copy_nt_a64(void *dst, const void *src, size_t nbytes);
 */
.macro NT_COPY_EXTR sh
    and     x13, x1, #~7
    ldr     x4, [x13]
    cmp     x2, #448
    b.lo    .Lnt_s\sh\()_tail
.Lnt_s\sh\()_pf:
    prfm    pldl1strm, [x13, #384]
    ldp     x5,  x6,  [x13, #8]
    ldp     x7,  x8,  [x13, #24]
    ldp     x9,  x10, [x13, #40]
    ldp     x11, x12, [x13, #56]
    add     x13, x13, #64
    extr    x4,  x5,  x4,  #\sh
    extr    x5,  x6,  x5,  #\sh
    extr    x6,  x7,  x6,  #\sh
    extr    x7,  x8,  x7,  #\sh
    extr    x8,  x9,  x8,  #\sh
    extr    x9,  x10, x9,  #\sh
    extr    x10, x11, x10, #\sh
    extr    x11, x12, x11, #\sh
    stp     x4,  x5,  [x0]
    stp     x6,  x7,  [x0, #16]
    stp     x8,  x9,  [x0, #32]
    stp     x10, x11, [x0, #48]
    add     x0,  x0,  #64
    add     x1,  x1,  #64
    mov     x4,  x12
    sub     x2,  x2,  #64
    cmp     x2,  #448
    b.hs    .Lnt_s\sh\()_pf
.Lnt_s\sh\()_tail:
    cmp     x2,  #72
    b.lo    .Lnt_rem_check2
.Lnt_s\sh\()_loop:
    ldp     x5,  x6,  [x13, #8]
    ldp     x7,  x8,  [x13, #24]
    ldp     x9,  x10, [x13, #40]
    ldp     x11, x12, [x13, #56]
    add     x13, x13, #64
    extr    x4,  x5,  x4,  #\sh
    extr    x5,  x6,  x5,  #\sh
    extr    x6,  x7,  x6,  #\sh
    extr    x7,  x8,  x7,  #\sh
    extr    x8,  x9,  x8,  #\sh
    extr    x9,  x10, x9,  #\sh
    extr    x10, x11, x10, #\sh
    extr    x11, x12, x11, #\sh
    stp     x4,  x5,  [x0]
    stp     x6,  x7,  [x0, #16]
    stp     x8,  x9,  [x0, #32]
    stp     x10, x11, [x0, #48]
    add     x0,  x0,  #64
    add     x1,  x1,  #64
    mov     x4,  x12
    sub     x2,  x2,  #64
    cmp     x2,  #72
    b.hs    .Lnt_s\sh\()_loop
    b       .Lnt_rem_check2
.endm

    .global lb_fast_copy_nt_a64
    .type lb_fast_copy_nt_a64, %function
    .balign 16
lb_fast_copy_nt_a64:
    cmp     x2, #80
    b.lo    .Lnt_rem_check2
    /* Peel 0..7 bytes so dst (x0) is strictly 8-byte aligned */
.Lnt_align_dst:
    tst     x0, #7
    b.eq    .Lnt_dst_ok
    ldrb    w4, [x1], #1
    strb    w4, [x0], #1
    sub     x2, x2, #1
    b       .Lnt_align_dst
.Lnt_dst_ok:
    and     x3, x1, #7
    cbz     x3, .Lnt_aligned
    cmp     x3, #4
    b.eq    .Lnt_shift32
    cmp     x3, #2
    b.eq    .Lnt_shift16
    cmp     x3, #6
    b.eq    .Lnt_shift48
    cmp     x3, #1
    b.eq    .Lnt_shift8
    cmp     x3, #3
    b.eq    .Lnt_shift24
    cmp     x3, #5
    b.eq    .Lnt_shift40
    NT_COPY_EXTR 56
.Lnt_shift8:
    NT_COPY_EXTR 8
.Lnt_shift24:
    NT_COPY_EXTR 24
.Lnt_shift40:
    NT_COPY_EXTR 40

.Lnt_shift16:
    NT_COPY_EXTR 16
.Lnt_shift32:
    NT_COPY_EXTR 32
.Lnt_shift48:
    NT_COPY_EXTR 48

.Lnt_aligned:
    cmp     x2, #384
    b.lo    .Lnt_x64_tail
.Lnt_x64_pf:
    prfm    pldl1strm, [x1, #384]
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
    cmp     x2, #384
    b.hs    .Lnt_x64_pf
.Lnt_x64_tail:
    cmp     x2, #64
    b.lo    .Lnt_x8_tail
.Lnt_x64:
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
    b.hs    .Lnt_x64
.Lnt_x8_tail:
    cmp     x2, #8
    b.lo    .Lnt_rem_check2
    ldr     x4, [x1], #8
    str     x4, [x0], #8
    sub     x2, x2, #8
    b       .Lnt_x8_tail

.Lnt_rem_check2:
    orr     x3, x0, x1
    tst     x3, #1
    b.ne    .Lnt_b1_tail
.Lnt_h1_tail:
    cmp     x2, #2
    b.lo    .Lnt_b1_tail
    ldrh    w4, [x1], #2
    strh    w4, [x0], #2
    sub     x2, x2, #2
    b       .Lnt_h1_tail

.Lnt_b1_tail:
    cbz     x2, .Lnt_done
    ldrb    w4, [x1], #1
    strb    w4, [x0], #1
    subs    x2, x2, #1
    b.ne    .Lnt_b1_tail
.Lnt_done:
    ret
    .size lb_fast_copy_nt_a64, . - lb_fast_copy_nt_a64

/* ============================================================================
 * Ultra-Light 24p Direct Fast-RAW Kernels (HW12P -> LOG8_RAW / LOG7_RAW / LOG6_RAW)
 *
 * Strictly general-purpose AArch64 registers only (x0..x15):
 *  - ZERO FP/NEON instructions, ZERO LSE atomics, ZERO stack frame.
 *  - Strictly aligned loads & stores (handles 4-byte and 2-byte aligned HW12P
 *    source pointers cleanly without unaligned accesses).
 *  - Signature:
 *      void lb_hw12p_to_log{8,7,6}_a64(const uint8_t *src, uint8_t *dst,
 *                                      uint32_t n8, const uint8_t *lut);
 *    Converts n8 * 8 packed 12-bit pixels (n8 * 12 input bytes) using the
 *    4 KiB L1-resident LUT into 8/7/6-bit LE packed output bytes.
 * ============================================================================ */

/* Load 12 bytes (8 packed 12-bit pixels) from [x0] into w5 (0..3), w6 (4..7), w7 (8..11) */
.macro LOAD_12B src_align
.if \src_align == 4
    ldp     w5, w6, [x0]
    ldr     w7, [x0, #8]
    add     x0, x0, #12
.else
    ldrh    w5, [x0]
    ldr     w6, [x0, #2]
    ldr     w7, [x0, #6]
    ldrh    w8, [x0, #10]
    add     x0, x0, #12
    orr     w5, w5, w6, lsl #16
    extr    w6, w7, w6, #16
    extr    w7, w8, w7, #16
.endif
.endm

/* Interleaved unpack + 4 KiB LUT lookup for Cortex-A53 dual-issue (ALU + Load) */
.macro UNPACK8_AND_LUT
    ubfx    w8,  w5, #0, #12
    ubfx    w9,  w5, #12, #12
    extr    w10, w6, w5, #24
    ubfx    w11, w6, #4, #12
    and     w10, w10, #0xfff
    ldrb    w8,  [x3, x8]
    ubfx    w12, w6, #16, #12
    ldrb    w9,  [x3, x9]
    extr    w13, w7, w6, #28
    ldrb    w10, [x3, x10]
    ubfx    w14, w7, #8, #12
    ldrb    w11, [x3, x11]
    and     w13, w13, #0xfff
    lsr     w15, w7, #20
    ldrb    w12, [x3, x12]
    ldrb    w13, [x3, x13]
    ldrb    w14, [x3, x14]
    ldrb    w15, [x3, x15]
.endm

/* Interleaved unpack + 4 KiB LUT8 + pack into w8 (px 0..3) and w12 (px 4..7) */
.macro UNPACK8_LOG8_PACK
    ubfx    w8,  w5, #0, #12
    ubfx    w9,  w5, #12, #12
    extr    w10, w6, w5, #24
    ubfx    w11, w6, #4, #12
    and     w10, w10, #0xfff
    ldrb    w8,  [x3, x8]
    ubfx    w12, w6, #16, #12
    ldrb    w9,  [x3, x9]
    extr    w13, w7, w6, #28
    ldrb    w10, [x3, x10]
    ubfx    w14, w7, #8, #12
    ldrb    w11, [x3, x11]
    and     w13, w13, #0xfff
    lsr     w15, w7, #20
    ldrb    w12, [x3, x12]
    orr     w8,  w8,  w9,  lsl #8
    ldrb    w13, [x3, x13]
    orr     w10, w10, w11, lsl #8
    ldrb    w14, [x3, x14]
    orr     w8,  w8,  w10, lsl #16
    ldrb    w15, [x3, x15]
    orr     w12, w12, w13, lsl #8
    orr     w14, w14, w15, lsl #8
    orr     w12, w12, w14, lsl #16
.endm

.macro STORE_LOG8_PACKED dst_align
.if \dst_align == 4
    stp     w8, w12, [x1], #8
.else
    strb    w8,  [x1]
    lsr     w9,  w8, #8
    strb    w9,  [x1, #1]
    lsr     w10, w8, #16
    strb    w10, [x1, #2]
    lsr     w11, w8, #24
    strb    w11, [x1, #3]
    strb    w12, [x1, #4]
    lsr     w13, w12, #8
    strb    w13, [x1, #5]
    lsr     w14, w12, #16
    strb    w14, [x1, #6]
    lsr     w15, w12, #24
    strb    w15, [x1, #7]
    add     x1,  x1, #8
.endif
.endm

.macro STORE_LOG7
    orr     x8,  x8,  x9,  lsl #7
    orr     x10, x10, x11, lsl #7
    orr     x12, x12, x13, lsl #7
    orr     x14, x14, x15, lsl #7
    orr     x8,  x8,  x10, lsl #14
    orr     x12, x12, x14, lsl #14
    orr     x8,  x8,  x12, lsl #28
    strb    w8,  [x1]
    lsr     x9,  x8, #8
    strb    w9,  [x1, #1]
    lsr     x10, x8, #16
    strb    w10, [x1, #2]
    lsr     x11, x8, #24
    strb    w11, [x1, #3]
    lsr     x12, x8, #32
    strb    w12, [x1, #4]
    lsr     x13, x8, #40
    strb    w13, [x1, #5]
    lsr     x14, x8, #48
    strb    w14, [x1, #6]
    add     x1,  x1, #7
.endm

.macro STORE_LOG6 dst_align
    orr     x8,  x8,  x9,  lsl #6
    orr     x10, x10, x11, lsl #6
    orr     x12, x12, x13, lsl #6
    orr     x14, x14, x15, lsl #6
    orr     x8,  x8,  x10, lsl #12
    orr     x12, x12, x14, lsl #12
    orr     x8,  x8,  x12, lsl #24
.if \dst_align == 2
    strh    w8,  [x1]
    lsr     x9,  x8, #16
    strh    w9,  [x1, #2]
    lsr     x10, x8, #32
    strh    w10, [x1, #4]
    add     x1,  x1, #6
.else
    strb    w8,  [x1]
    lsr     x9,  x8, #8
    strb    w9,  [x1, #1]
    lsr     x10, x8, #16
    strb    w10, [x1, #2]
    lsr     x11, x8, #24
    strb    w11, [x1, #3]
    lsr     x12, x8, #32
    strb    w12, [x1, #4]
    lsr     x13, x8, #40
    strb    w13, [x1, #5]
    add     x1,  x1, #6
.endif
.endm

/* Process 16 pixels (24 B aligned src -> 16 B 4B-aligned dst) via 64-bit loads + STP */
.macro STEP16_LOG8_S8_D4
    ldp     x5,  x6,  [x0]
    ldr     x7,  [x0, #16]
    add     x0,  x0,  #24
    /* Pixels 0..7 */
    ubfx    x8,  x5,  #0,  #12
    ubfx    x9,  x5,  #12, #12
    ubfx    x10, x5,  #24, #12
    ubfx    x11, x5,  #36, #12
    ldrb    w8,  [x3, x8]
    ubfx    x12, x5,  #48, #12
    ldrb    w9,  [x3, x9]
    extr    x13, x6,  x5,  #60
    ldrb    w10, [x3, x10]
    ubfx    x14, x6,  #8,  #12
    ldrb    w11, [x3, x11]
    and     x13, x13, #0xfff
    ubfx    x15, x6,  #20, #12
    ldrb    w12, [x3, x12]
    orr     w8,  w8,  w9,  lsl #8
    ldrb    w13, [x3, x13]
    orr     w10, w10, w11, lsl #8
    ldrb    w14, [x3, x14]
    orr     w8,  w8,  w10, lsl #16
    ldrb    w15, [x3, x15]
    orr     w12, w12, w13, lsl #8
    orr     w14, w14, w15, lsl #8
    orr     w12, w12, w14, lsl #16
    stp     w8,  w12, [x1], #8
    /* Pixels 8..15 */
    ubfx    x8,  x6,  #32, #12
    ubfx    x9,  x6,  #44, #12
    extr    x10, x7,  x6,  #56
    ubfx    x11, x7,  #4,  #12
    and     x10, x10, #0xfff
    ldrb    w8,  [x3, x8]
    ubfx    x12, x7,  #16, #12
    ldrb    w9,  [x3, x9]
    ubfx    x13, x7,  #28, #12
    ldrb    w10, [x3, x10]
    ubfx    x14, x7,  #40, #12
    ldrb    w11, [x3, x11]
    lsr     x15, x7,  #52
    ldrb    w12, [x3, x12]
    orr     w8,  w8,  w9,  lsl #8
    ldrb    w13, [x3, x13]
    orr     w10, w10, w11, lsl #8
    ldrb    w14, [x3, x14]
    orr     w8,  w8,  w10, lsl #16
    ldrb    w15, [x3, x15]
    orr     w12, w12, w13, lsl #8
    orr     w14, w14, w15, lsl #8
    orr     w12, w12, w14, lsl #16
    stp     w8,  w12, [x1], #8
.endm

    .global lb_hw12p_to_log8_a64
    .type lb_hw12p_to_log8_a64, %function
    .balign 16
lb_hw12p_to_log8_a64:
    cbz     w2, .Ll8_done
    tst     x0, #3
    b.ne    .Ll8_s2
    tst     x1, #3
    b.ne    .Ll8_s4_d1
    /* If src is 4 mod 8, peel one 8-px group (12 B) so src becomes strictly 8-byte aligned! */
    tst     x0, #7
    b.eq    .Ll8_s8_d4
    LOAD_12B 4
    UNPACK8_LOG8_PACK
    stp     w8, w12, [x1], #8
    subs    w2, w2, #1
    b.eq    .Ll8_done
.Ll8_s8_d4:
    cmp     w2, #34
    b.lo    .Ll8_s8_d4_pair
.Ll8_s8_d4_pf:
    prfm    pldl1strm, [x0, #384]
    STEP16_LOG8_S8_D4
    sub     w2, w2, #2
    cmp     w2, #34
    b.hs    .Ll8_s8_d4_pf
.Ll8_s8_d4_pair:
    cmp     w2, #2
    b.lo    .Ll8_s4_d4_tail
.Ll8_s8_d4_ploop:
    STEP16_LOG8_S8_D4
    sub     w2, w2, #2
    cmp     w2, #2
    b.hs    .Ll8_s8_d4_ploop
.Ll8_s4_d4_tail:
    cbz     w2, .Ll8_done
.Ll8_s4_d4_loop:
    LOAD_12B 4
    UNPACK8_LOG8_PACK
    STORE_LOG8_PACKED 4
    subs    w2, w2, #1
    b.ne    .Ll8_s4_d4_loop
    ret
.Ll8_s4_d1:
    LOAD_12B 4
    UNPACK8_LOG8_PACK
    STORE_LOG8_PACKED 1
    subs    w2, w2, #1
    b.ne    .Ll8_s4_d1
    ret
.Ll8_s2:
    tst     x1, #3
    b.ne    .Ll8_s2_d1
    cmp     w2, #34
    b.lo    .Ll8_s2_d4_tail
.Ll8_s2_d4_pf:
    prfm    pldl1strm, [x0, #384]
    LOAD_12B 2
    UNPACK8_LOG8_PACK
    stp     w8, w12, [x1], #8
    LOAD_12B 2
    UNPACK8_LOG8_PACK
    stp     w8, w12, [x1], #8
    sub     w2, w2, #2
    cmp     w2, #34
    b.hs    .Ll8_s2_d4_pf
.Ll8_s2_d4_tail:
    cbz     w2, .Ll8_done
.Ll8_s2_d4:
    LOAD_12B 2
    UNPACK8_LOG8_PACK
    STORE_LOG8_PACKED 4
    subs    w2, w2, #1
    b.ne    .Ll8_s2_d4
    ret
.Ll8_s2_d1:
    LOAD_12B 2
    UNPACK8_LOG8_PACK
    STORE_LOG8_PACKED 1
    subs    w2, w2, #1
    b.ne    .Ll8_s2_d1
.Ll8_done:
    ret
    .size lb_hw12p_to_log8_a64, . - lb_hw12p_to_log8_a64

    .global lb_hw12p_to_log7_a64
    .type lb_hw12p_to_log7_a64, %function
    .balign 16
lb_hw12p_to_log7_a64:
    cbz     w2, .Ll7_done
    tst     x0, #3
    b.ne    .Ll7_s2
    cmp     w2, #32
    b.lo    .Ll7_s4_tail
.Ll7_s4_pf:
    prfm    pldl1strm, [x0, #384]
    LOAD_12B 4
    UNPACK8_AND_LUT
    STORE_LOG7
    LOAD_12B 4
    UNPACK8_AND_LUT
    STORE_LOG7
    sub     w2, w2, #2
    cmp     w2, #32
    b.hs    .Ll7_s4_pf
.Ll7_s4_tail:
    cbz     w2, .Ll7_done
.Ll7_s4_loop:
    LOAD_12B 4
    UNPACK8_AND_LUT
    STORE_LOG7
    subs    w2, w2, #1
    b.ne    .Ll7_s4_loop
    ret
.Ll7_s2:
    cmp     w2, #32
    b.lo    .Ll7_s2_tail
.Ll7_s2_pf:
    prfm    pldl1strm, [x0, #384]
    LOAD_12B 2
    UNPACK8_AND_LUT
    STORE_LOG7
    LOAD_12B 2
    UNPACK8_AND_LUT
    STORE_LOG7
    sub     w2, w2, #2
    cmp     w2, #32
    b.hs    .Ll7_s2_pf
.Ll7_s2_tail:
    cbz     w2, .Ll7_done
.Ll7_s2_loop:
    LOAD_12B 2
    UNPACK8_AND_LUT
    STORE_LOG7
    subs    w2, w2, #1
    b.ne    .Ll7_s2_loop
.Ll7_done:
    ret
    .size lb_hw12p_to_log7_a64, . - lb_hw12p_to_log7_a64

    .global lb_hw12p_to_log6_a64
    .type lb_hw12p_to_log6_a64, %function
    .balign 16
lb_hw12p_to_log6_a64:
    cbz     w2, .Ll6_done
    tst     x0, #3
    b.ne    .Ll6_s2
    tst     x1, #1
    b.ne    .Ll6_s4_d1
    cmp     w2, #32
    b.lo    .Ll6_s4_d2_tail
.Ll6_s4_d2_pf:
    prfm    pldl1strm, [x0, #384]
    LOAD_12B 4
    UNPACK8_AND_LUT
    STORE_LOG6 2
    LOAD_12B 4
    UNPACK8_AND_LUT
    STORE_LOG6 2
    sub     w2, w2, #2
    cmp     w2, #32
    b.hs    .Ll6_s4_d2_pf
.Ll6_s4_d2_tail:
    cbz     w2, .Ll6_done
.Ll6_s4_d2_loop:
    LOAD_12B 4
    UNPACK8_AND_LUT
    STORE_LOG6 2
    subs    w2, w2, #1
    b.ne    .Ll6_s4_d2_loop
    ret
.Ll6_s4_d1:
    LOAD_12B 4
    UNPACK8_AND_LUT
    STORE_LOG6 1
    subs    w2, w2, #1
    b.ne    .Ll6_s4_d1
    ret
.Ll6_s2:
    tst     x1, #1
    b.ne    .Ll6_s2_d1
.Ll6_s2_d2:
    LOAD_12B 2
    UNPACK8_AND_LUT
    STORE_LOG6 2
    subs    w2, w2, #1
    b.ne    .Ll6_s2_d2
    ret
.Ll6_s2_d1:
    LOAD_12B 2
    UNPACK8_AND_LUT
    STORE_LOG6 1
    subs    w2, w2, #1
    b.ne    .Ll6_s2_d1
.Ll6_done:
    ret
    .size lb_hw12p_to_log6_a64, . - lb_hw12p_to_log6_a64

/* ============================================================================
 * ARRI-grade 10-Bit Non-Linear Log-RAW Kernel (HW12P -> LOG10_RAW)
 *   void lb_hw12p_to_log10_a64(const uint8_t *src, uint8_t *dst,
 *                              uint32_t n8, const uint16_t *lut10);
 *   Converts n8 * 8 packed 12-bit pixels (n8 * 12 B) via 8 KiB L1 LUT [x3]
 *   into 10-bit LE packed output (n8 * 10 B: 4 px -> 5 B).
 *   Zero FP/NEON, zero LSE, x0..x17 only, strictly aligned loads & STNP stores.
 * ============================================================================ */

/* Interleaved unpack + 8 KiB LUT10 + pack into x8 (px 0..3, 40b) and x12 (px 4..7, 40b) */
.macro UNPACK8_LOG10_PACK
    ubfx    w8,  w5, #0, #12
    ubfx    w9,  w5, #12, #12
    extr    w10, w6, w5, #24
    ubfx    w11, w6, #4, #12
    and     w10, w10, #0xfff
    ldrh    w8,  [x3, x8, lsl #1]
    ubfx    w12, w6, #16, #12
    ldrh    w9,  [x3, x9, lsl #1]
    extr    w13, w7, w6, #28
    ldrh    w10, [x3, x10, lsl #1]
    ubfx    w14, w7, #8, #12
    ldrh    w11, [x3, x11, lsl #1]
    and     w13, w13, #0xfff
    lsr     w15, w7, #20
    ldrh    w12, [x3, x12, lsl #1]
    orr     x8,  x8,  x9,  lsl #10
    ldrh    w13, [x3, x13, lsl #1]
    orr     x10, x10, x11, lsl #10
    ldrh    w14, [x3, x14, lsl #1]
    orr     x8,  x8,  x10, lsl #20
    ldrh    w15, [x3, x15, lsl #1]
    orr     x12, x12, x13, lsl #10
    orr     x14, x14, x15, lsl #10
    orr     x12, x12, x14, lsl #20
.endm

/* Process 16 pixels (24 B in -> 20 B out) to 4-byte aligned [x1] using STNP */
.macro STEP16_LOG10_D4 src_align
    LOAD_12B \src_align
    UNPACK8_LOG10_PACK
    orr     x16, x8, x12, lsl #40
    lsr     x17, x12, #24
    LOAD_12B \src_align
    UNPACK8_LOG10_PACK
    lsr     x9,  x16, #32
    orr     w17, w17, w8, lsl #16
    lsr     x14, x8,  #16
    orr     x14, x14, x12, lsl #24
    lsr     x15, x14, #32
    stp     w16, w9,  [x1]
    stp     w17, w14, [x1, #8]
    str     w15, [x1, #16]
    add     x1,  x1, #20
.endm

.macro STORE_LOG10_10B dst_align
    orr     x16, x8, x12, lsl #40
    lsr     x17, x12, #24
.if \dst_align == 4
    lsr     x9,  x16, #32
    stp     w16, w9, [x1]
    strh    w17, [x1, #8]
    add     x1,  x1, #10
.elseif \dst_align == 2
    strh    w16, [x1]
    lsr     x9,  x16, #16
    strh    w9,  [x1, #2]
    lsr     x10, x16, #32
    strh    w10, [x1, #4]
    lsr     x11, x16, #48
    strh    w11, [x1, #6]
    strh    w17, [x1, #8]
    add     x1,  x1, #10
.else
    strb    w16, [x1]
    lsr     x9,  x16, #8
    strb    w9,  [x1, #1]
    lsr     x10, x16, #16
    strb    w10, [x1, #2]
    lsr     x11, x16, #24
    strb    w11, [x1, #3]
    lsr     x13, x16, #32
    strb    w13, [x1, #4]
    lsr     x14, x16, #40
    strb    w14, [x1, #5]
    lsr     x15, x16, #48
    strb    w15, [x1, #6]
    lsr     x9,  x16, #56
    strb    w9,  [x1, #7]
    strb    w17, [x1, #8]
    lsr     x10, x17, #8
    strb    w10, [x1, #9]
    add     x1,  x1, #10
.endif
.endm

    .global lb_hw12p_to_log10_a64
    .type lb_hw12p_to_log10_a64, %function
    .balign 16
lb_hw12p_to_log10_a64:
    cbz     w2, .Ll10_done
    tst     x0, #3
    b.ne    .Ll10_s2
    tst     x1, #3
    b.ne    .Ll10_s4_dchk2
    cmp     w2, #34
    b.lo    .Ll10_s4_d4_pair
.Ll10_s4_d4_pf:
    prfm    pldl1strm, [x0, #384]
    STEP16_LOG10_D4 4
    sub     w2, w2, #2
    cmp     w2, #34
    b.hs    .Ll10_s4_d4_pf
.Ll10_s4_d4_pair:
    cmp     w2, #2
    b.lo    .Ll10_s4_d4_odd
.Ll10_s4_d4_ploop:
    STEP16_LOG10_D4 4
    sub     w2, w2, #2
    cmp     w2, #2
    b.hs    .Ll10_s4_d4_ploop
.Ll10_s4_d4_odd:
    cbz     w2, .Ll10_done
    LOAD_12B 4
    UNPACK8_LOG10_PACK
    STORE_LOG10_10B 4
    ret

.Ll10_s4_dchk2:
    tst     x1, #1
    b.ne    .Ll10_s4_d1
.Ll10_s4_d2:
    LOAD_12B 4
    UNPACK8_LOG10_PACK
    STORE_LOG10_10B 2
    subs    w2, w2, #1
    b.ne    .Ll10_s4_d2
    ret
.Ll10_s4_d1:
    LOAD_12B 4
    UNPACK8_LOG10_PACK
    STORE_LOG10_10B 1
    subs    w2, w2, #1
    b.ne    .Ll10_s4_d1
    ret

.Ll10_s2:
    tst     x1, #3
    b.ne    .Ll10_s2_dchk2
    cmp     w2, #34
    b.lo    .Ll10_s2_d4_pair
.Ll10_s2_d4_pf:
    prfm    pldl1strm, [x0, #384]
    STEP16_LOG10_D4 2
    sub     w2, w2, #2
    cmp     w2, #34
    b.hs    .Ll10_s2_d4_pf
.Ll10_s2_d4_pair:
    cmp     w2, #2
    b.lo    .Ll10_s2_d4_odd
.Ll10_s2_d4_ploop:
    STEP16_LOG10_D4 2
    sub     w2, w2, #2
    cmp     w2, #2
    b.hs    .Ll10_s2_d4_ploop
.Ll10_s2_d4_odd:
    cbz     w2, .Ll10_done
    LOAD_12B 2
    UNPACK8_LOG10_PACK
    STORE_LOG10_10B 4
    ret

.Ll10_s2_dchk2:
    tst     x1, #1
    b.ne    .Ll10_s2_d1
.Ll10_s2_d2:
    LOAD_12B 2
    UNPACK8_LOG10_PACK
    STORE_LOG10_10B 2
    subs    w2, w2, #1
    b.ne    .Ll10_s2_d2
    ret
.Ll10_s2_d1:
    LOAD_12B 2
    UNPACK8_LOG10_PACK
    STORE_LOG10_10B 1
    subs    w2, w2, #1
    b.ne    .Ll10_s2_d1
.Ll10_done:
    ret
    .size lb_hw12p_to_log10_a64, . - lb_hw12p_to_log10_a64

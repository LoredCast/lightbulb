/*
 * Read-only xref scanner for a target VA in RTOS code/data.
 *
 * Cave layout (uncached alias 0x4_1FCF0000):
 *   0x0000..0x01AF  payload
 *   0x01B0          u64 scan start (8-byte aligned)
 *   0x01B8          u64 scan end (exclusive)
 *   0x01C0          u64 target VA
 *   0x01C8          u32 flags: bit 0 = restore-only
 *   0x01CC          u32 max hits (1..32)
 *   0x01D0          saved handler x0
 *   0x01D8          saved handler x30
 *   0x0200..0x027F  32 x u32 hit VAs (low 32 bits)
 *   0x02C0          u32 hit count
 *   0x02CC          u32 success marker 0xC0DE5A5A
 *
 * Pass 1 scans 8-byte literals equal to the target. Pass 2 decodes
 * ADRP + ADD immediate pairs that compute the target. Hit addresses are
 * published in the cave; nothing outside the cave is written.
 *
 * Entry and exit use the same restore/flush and re-patch/flush pattern as
 * the previous M5 payloads, so the handler branch stays cache-coherent.
 */

.section .text
.global payload
payload:
    /* restore the op 0x66 handler and invalidate the instruction cache */
    movz x11, #0x02D0
    movk x11, #0x1FCF, lsl #16
    movk x11, #0x4, lsl #32
    movz w12, #0x03E4
    movk w12, #0xAA00, lsl #16
    str  w12, [x11]
    dsb  sy
    ic   iallu
    dsb  sy
    isb

    /* x9 = uncached cave base */
    movz x9, #0x0000
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32

    /* save handler x0/x30 */
    str  x0, [x9, #0x1D0]
    str  x30, [x9, #0x1D8]

    /* restore-only mode? */
    ldr  w10, [x9, #0x1C8]
    tbnz w10, #0, resume_handler

    /* load parameters */
    ldr  x10, [x9, #0x1B0]      /* start */
    ldr  x11, [x9, #0x1B8]      /* end */
    ldr  x12, [x9, #0x1C0]      /* target */
    ldr  w5,  [x9, #0x1CC]      /* max hits */
    mov  w4, #0                 /* hit count */
    add  x13, x9, #0x200        /* hit table */
    mov  x6, x10                /* save start for pass 2 */

    /* pass 1: exact 8-byte literals */
lit_loop:
    cmp  x10, x11
    b.hs adrp_init
    ldr  x0, [x10]
    cmp  x0, x12
    b.ne lit_next
    str  w10, [x13], #4
    add  w4, w4, #1
    cmp  w4, w5
    b.hs done
lit_next:
    add  x10, x10, #8
    b    lit_loop

    /* pass 2: ADRP + ADD immediate pairs */
adrp_init:
    mov  x10, x6
adrp_loop:
    cmp  x10, x11
    b.hs done
    ldr  w0, [x10]
    /* ADRP: bit31=1, bits28..24=10000 */
    tbz  w0, #31, adrp_next
    and  w1, w0, #0x1F000000
    mov  w2, #0x10000000
    cmp  w1, w2
    b.ne adrp_next

    /* immlo/immlhi -> signed 21-bit page offset */
    ubfx w1, w0, #29, #2
    ubfx w2, w0, #5, #19
    lsl  w2, w2, #2
    orr  w1, w1, w2
    lsl  x1, x1, #43
    asr  x1, x1, #43
    lsr  x2, x10, #12
    lsl  x2, x2, #12
    add  x2, x2, x1, lsl #12
    and  w3, w0, #0x1F          /* Rd */

    /* following ADD Xd, Xd, #imm12 (shift 0) */
    ldr  w0, [x10, #4]
    lsr  w1, w0, #24
    cmp  w1, #0x91
    b.ne adrp_next
    ubfx w1, w0, #22, #2
    cbnz w1, adrp_next
    ubfx w1, w0, #5, #5
    cmp  w1, w3
    b.ne adrp_next
    ubfx w1, w0, #10, #12
    add  x2, x2, x1
    cmp  x2, x12
    b.ne adrp_next

    str  w10, [x13], #4
    add  w4, w4, #1
    cmp  w4, w5
    b.hs done
adrp_next:
    add  x10, x10, #4
    b    adrp_loop

done:
    /* publish results */
    str  w4, [x9, #0x2C0]
    movz w10, #0x5A5A
    movk w10, #0xC0DE, lsl #16
    str  w10, [x9, #0x2CC]
    dsb  sy

    /* re-patch the handler branch, then flush the stale original line */
    movz x11, #0x02D0
    movk x11, #0x1FCF, lsl #16
    movk x11, #0x4, lsl #32
    movz w12, #0xFF4C
    movk w12, #0x17FF, lsl #16
    str  w12, [x11]
    dsb  sy
    ic   iallu
    dsb  sy
    isb

resume_handler:
    /* restore handler x0/x30 */
    ldr  x0, [x9, #0x1D0]
    ldr  x30, [x9, #0x1D8]

    /* reproduce the handler's first instruction, continue at +4 */
    mov  x4, x0
    movz x11, #0x02D4
    movk x11, #0x1FCF, lsl #16
    movk x11, #0x1, lsl #32
    br   x11

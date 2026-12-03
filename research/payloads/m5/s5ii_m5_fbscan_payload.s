/*
 * Parameterized read-only framebuffer-change scanner.
 *
 * Cave layout (uncached alias 0x4_1FCF0000):
 *   0x0000..0x01AF  this payload (must stay below 0x01B0)
 *   0x01B0          u64 scan start VA
 *   0x01B8          u64 block size (multiple of 16)
 *   0x01C0          u32 block count (1..48)
 *   0x01C4          u32 flags: bit 0 = restore-only, no scan
 *   0x01D0          saved handler x0
 *   0x01D8          saved handler x30
 *   0x0200..0x02BF  48 x u32 pass-1 hashes
 *   0x02C0          u64 changed-block bitmap
 *   0x02C8          u32 changed-block count
 *   0x02CC          u32 success marker 0xC0DE5A5A
 *
 * Entry always restores the handler and executes ic iallu first. This is
 * byte-identical to the earlier M5 payload prefixes, so a stale I-cache
 * entry from the previous payload cannot derail the transition.
 *
 * Scan mode re-patches the handler branch and executes ic iallu before
 * returning to handler +4, so repeated triggers fetch the branch from
 * memory rather than a stale original instruction.
 *
 * No stack, no callee-saved registers, no external calls.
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
    ldr  w10, [x9, #0x1C4]
    tbnz w10, #0, resume_handler

    /* load parameters */
    ldr  x10, [x9, #0x1B0]      /* scan start */
    ldr  x11, [x9, #0x1B8]      /* block size */
    ldr  w12, [x9, #0x1C0]      /* block count */

    /* pass 1: hash each block into the cave table */
    add  x13, x9, #0x0200
pass1_block:
    cbz  x12, pass1_done
    mov  x0, x10
    add  x1, x10, x11
    mov  w2, #0
pass1_word:
    ldr  w4, [x0]
    add  w2, w2, w4
    ror  w2, w2, #7
    add  x0, x0, #16
    cmp  x0, x1
    b.lo pass1_word
    str  w2, [x13], #4
    add  x10, x10, x11
    sub  x12, x12, #1
    b    pass1_block
pass1_done:

    /* ~50 ms delay at the nominal 27 MHz generic counter */
    mrs  x8, cntvct_el0
    movz x0, #0xA9C0
    movk x0, #0x0014, lsl #16
    add  x8, x8, x0
delay_loop:
    mrs  x0, cntvct_el0
    cmp  x0, x8
    b.lo delay_loop

    /* reload parameters for pass 2 */
    ldr  x10, [x9, #0x1B0]
    ldr  x11, [x9, #0x1B8]
    ldr  w12, [x9, #0x1C0]
    add  x13, x9, #0x0200
    mov  x14, #0               /* changed bitmap */
    mov  x5, #0                /* changed count */
    mov  x6, #0                /* block index */

pass2_block:
    cbz  x12, pass2_done
    mov  x0, x10
    add  x1, x10, x11
    mov  w2, #0
pass2_word:
    ldr  w4, [x0]
    add  w2, w2, w4
    ror  w2, w2, #7
    add  x0, x0, #16
    cmp  x0, x1
    b.lo pass2_word
    ldr  w3, [x13], #4
    cmp  w2, w3
    b.eq pass2_next
    mov  x15, #1
    lsl  x15, x15, x6
    orr  x14, x14, x15
    add  x5, x5, #1
pass2_next:
    add  x10, x10, x11
    add  x6, x6, #1
    sub  x12, x12, #1
    b    pass2_block
pass2_done:

    /* publish results */
    str  x14, [x9, #0x2C0]
    str  w5, [x9, #0x2C8]
    movz w10, #0x5A5A
    movk w10, #0xC0DE, lsl #16
    str  w10, [x9, #0x2CC]
    dsb  sy

    /* re-patch the handler branch, then flush the stale original line */
    movz x11, #0x02D0
    movk x11, #0x1FCF, lsl #16
    movk x11, #0x4, lsl #32
    /* b 0x1_1FCF0000 from 0x1_1FCF02D0: offset -0x2D0 */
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

/*
 * addrconv post-hook logger.
 *
 * Installed at the cave (0x1_1FCF0000) and pointed to by the dispatcher's
 * hook slot 0x1_17D23500. It counts every call, filters master_id == 0x2E,
 * and records x0..x6 + [x3] + [x6+0xC] for the DISP call.
 *
 * Log layout (uncached 0x4_1FCF0000):
 *   0x0200 x0 master_id
 *   0x0208 x1 port
 *   0x0210 x2 fw_addr
 *   0x0218 x3 hw_addr_out pointer
 *   0x0220 x4 dir
 *   0x0228 x5 flag
 *   0x0230 x6 comp pointer
 *   0x0238 [x3] hw_addr value
 *   0x0240 [x6+0xC] comp mode
 *   0x02C0 success marker 0xC0DE5A5A (set on match)
 *   0x02C4 total hook call count
 *   0x02C8 matched (0x2E) call count
 *
 * The prefix matches the other M5 payloads so a stale I-cache entry from a
 * previous cave payload executes the same handler-restore/flush sequence.
 */

.section .text
.global payload
payload:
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

    movz x10, #0x0000
    movk x10, #0x1FCF, lsl #16
    movk x10, #0x4, lsl #32

    /* count every hook call */
    ldr  w13, [x10, #0x2C4]
    add  w13, w13, #1
    str  w13, [x10, #0x2C4]

    cmp  x0, #0x2E
    b.ne ret_only

    /* count and record the DISP call */
    ldr  w13, [x10, #0x2C8]
    add  w13, w13, #1
    str  w13, [x10, #0x2C8]

    str  x0, [x10, #0x200]
    str  x1, [x10, #0x208]
    str  x2, [x10, #0x210]
    str  x3, [x10, #0x218]
    str  x4, [x10, #0x220]
    str  x5, [x10, #0x228]
    str  x6, [x10, #0x230]

    cbz  x3, skip_hw
    ldr  x9, [x3]
    str  x9, [x10, #0x238]
skip_hw:
    cbz  x6, skip_mode
    ldr  w9, [x6, #0xC]
    str  w9, [x10, #0x240]
skip_mode:
    movz w9, #0x5A5A
    movk w9, #0xC0DE, lsl #16
    str  w9, [x10, #0x2C0]
    dsb  sy

ret_only:
    ret

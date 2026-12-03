/*
 * addrconv per-port post-hook logger.
 *
 * master_id == 0x2E (DISP) records are indexed by port & 7.
 *
 * Cave layout (uncached 0x4_1FCF0000):
 *   0x0200 + port*0x18:
 *       +0x00 u32 count
 *       +0x04 u32 comp (low 32 bits; 0 = NULL)
 *       +0x08 u64 last fw_addr
 *       +0x10 u64 last [hw_addr_out]
 *   0x02C0 u32 total hook calls
 *   0x02C4 u32 DISP (0x2E) calls
 *   0x02C8 u32 success marker
 *
 * Same prefix/restore discipline as the other cave payloads.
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

    /* total calls */
    ldr  w13, [x10, #0x2C0]
    add  w13, w13, #1
    str  w13, [x10, #0x2C0]

    cmp  x0, #0x2E
    b.ne ret_only

    /* DISP calls */
    ldr  w13, [x10, #0x2C4]
    add  w13, w13, #1
    str  w13, [x10, #0x2C4]

    /* record = cave + 0x200 + (port & 7) * 0x18 */
    and  w12, w1, #7
    mov  w13, #0x18
    madd x11, x12, x13, x10
    add  x11, x11, #0x200

    ldr  w13, [x11]
    add  w13, w13, #1
    str  w13, [x11]

    str  w6, [x11, #0x4]
    stp  x2, xzr, [x11, #0x8]

    cbz  x3, hw_done
    ldr  x9, [x3]
    str  x9, [x11, #0x10]
hw_done:
    movz w9, #0x5A5A
    movk w9, #0xC0DE, lsl #16
    str  w9, [x10, #0x2C8]
    dsb  sy

ret_only:
    ret

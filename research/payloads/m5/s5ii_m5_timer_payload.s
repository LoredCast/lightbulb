.section .text
.global payload
payload:
    /* restore the op 0x66 handler */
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

    /* stage 1: payload entered */
    movz x9, #0x02C0
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    movz w10, #0x1111
    movk w10, #0x1111, lsl #16
    str  w10, [x9]

    /* save handler x0/x30 */
    movz x9, #0x0220
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    str  x0, [x9]
    str  x30, [x9, #8]

    /* read timer frequency and start counter */
    mrs  x1, cntfrq_el0
    mrs  x2, cntvct_el0
    movz x9, #0x0200
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    str  x1, [x9]
    str  x2, [x9, #8]

    /* busy loop: 20,000,000 iterations */
    movz x9, #0x2D00
    movk x9, #0x131, lsl #16
1:
    subs x9, x9, #1
    b.ne 1b

    /* read end counter and delta */
    mrs  x3, cntvct_el0
    sub  x4, x3, x2
    movz x9, #0x0200
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    str  x3, [x9, #0x10]
    str  x4, [x9, #0x18]

    /* stage 2: timer values stored */
    movz x9, #0x02C4
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    movz w10, #0x2222
    movk w10, #0x2222, lsl #16
    str  w10, [x9]

    /* restore handler x0/x30 */
    movz x9, #0x0220
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    ldr  x0, [x9]
    ldr  x30, [x9, #8]

    /* stage 3 and success */
    movz x9, #0x02C8
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    movz w10, #0x3333
    movk w10, #0x3333, lsl #16
    str  w10, [x9]
    movz x9, #0x02CC
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    movz w10, #0x5A5A
    movk w10, #0xC0DE, lsl #16
    str  w10, [x9]
    dsb  sy

    /* reproduce the handler's first instruction, continue at +4 */
    mov  x4, x0
    movz x11, #0x02D4
    movk x11, #0x1FCF, lsl #16
    movk x11, #0x1, lsl #32
    br   x11

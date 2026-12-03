.section .text
.global payload
payload:
    /* restore the op 0x66 handler before doing anything else */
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

    /* save handler x0/x30 in the free cave scratch, no stack use */
    movz x9, #0x0210
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    str  x0, [x9]
    str  x30, [x9, #8]

    /* memcpy(dest=0x4_1FCF0200, src=test_data, n=4) via the RTOS veneer */
    movz x0, #0x0200
    movk x0, #0x1FCF, lsl #16
    movk x0, #0x4, lsl #32
    adr  x1, test_data
    mov  x2, #4
    movz x11, #0x7044
    movk x11, #0x1CA3, lsl #16
    movk x11, #0x1, lsl #32
    blr  x11

    /* verify the copied value */
    movz x9, #0x0200
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    ldr  w9, [x9]
    movz w10, #0x5678
    movk w10, #0x1234, lsl #16
    cmp  w9, w10
    b.ne fail

    /* success marker */
    movz x9, #0x02C4
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    movz w10, #0x5A5A
    movk w10, #0xC0DE, lsl #16
    str  w10, [x9]
    b    done

fail:
    movz x9, #0x02C4
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    movz w10, #0x0001
    movk w10, #0xDEAD, lsl #16
    str  w10, [x9]

done:
    /* stage 3: about to resume the handler */
    movz x9, #0x02C8
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    movz w10, #0x3333
    movk w10, #0x3333, lsl #16
    str  w10, [x9]
    dsb  sy

    /* restore handler x0/x30 */
    movz x9, #0x0210
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    ldr  x0, [x9]
    ldr  x30, [x9, #8]

    /* reproduce the handler's first instruction, then continue at +4 */
    mov  x4, x0
    movz x11, #0x02D4
    movk x11, #0x1FCF, lsl #16
    movk x11, #0x1, lsl #32
    br   x11

test_data:
    .word 0x12345678

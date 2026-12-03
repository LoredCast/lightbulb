/*
 * Atomic addrconv hook installer/remover.
 *
 * Placed at 0x1FCF0100 and entered through the op 0x66 handler branch.
 * It writes the 8-byte hook pointer at 0x1_17D23500 with one `str x`
 * (flag=1 -> 0x1_1FCF0000, flag=0 -> 0), restores the op 0x66 handler,
 * and resumes at handler+4. No partial pointer is ever visible.
 *
 * Cave scratch:
 *   0x1E0 saved handler x0
 *   0x1E8 saved handler x30
 *   0x1F0 u32 flag (1=install, 0=remove)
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

    movz x9, #0x0000
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    str  x0, [x9, #0x1E0]
    str  x30, [x9, #0x1E8]

    /* installer-ran marker */
    movz w12, #0x5A5A
    movk w12, #0xC0DE, lsl #16
    str  w12, [x9, #0x1F8]

    ldr  w10, [x9, #0x1F0]
    cbz  w10, write_zero
    movz x0, #0x0000
    movk x0, #0x1FCF, lsl #16
    movk x0, #0x1, lsl #32
    b    write_slot
write_zero:
    mov  x0, #0
write_slot:
    movz x1, #0x3500
    movk x1, #0x17D2, lsl #16
    movk x1, #0x1, lsl #32
    str  x0, [x1]
    dsb  sy

    ldr  x0, [x9, #0x1E0]
    ldr  x30, [x9, #0x1E8]
    mov  x4, x0
    movz x11, #0x02D4
    movk x11, #0x1FCF, lsl #16
    movk x11, #0x1, lsl #32
    br   x11

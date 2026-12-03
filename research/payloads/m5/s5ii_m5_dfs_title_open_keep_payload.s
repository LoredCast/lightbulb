/*
 * Persistent DFS open: TITLE.TXT.
 *
 * Opens \TITLE.TXT read-only and stores the u64 file handle at cave 0x1E0.
 * Does NOT close; the handle stays valid for the read-chunk payload.
 * One-shot; entry is the op 0x66 handler branch.
 *
 * Cave: 0x1D0 path, 0x1E0 handle, 0x200 open-out, 0x2B0 open status,
 *       0x2C0 done marker.
 */

.macro MOV64 reg, val
    movz \reg, #((\val) & 0xffff)
    movk \reg, #(((\val) >> 16) & 0xffff), lsl #16
    movk \reg, #(((\val) >> 32) & 0xffff), lsl #32
    movk \reg, #(((\val) >> 48) & 0xffff), lsl #48
.endm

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
    str  x0, [x9, #0x2A0]
    str  x30, [x9, #0x2A8]
    str  x19, [x9, #0x290]
    str  x20, [x9, #0x298]

    movz x19, #0x0000
    movk x19, #0x1FCF, lsl #16
    movk x19, #0x1, lsl #32
    movz x20, #0x0000
    movk x20, #0x1FCF, lsl #16
    movk x20, #0x4, lsl #32

    /* path "\\TITLE.TXT" at 0x1D0 */
    movz w10, #0x545C
    movk w10, #0x5449, lsl #16
    str  w10, [x19, #0x1D0]
    movz w10, #0x454C
    movk w10, #0x542E, lsl #16
    str  w10, [x19, #0x1D4]
    mov  w10, #0x5458
    str  w10, [x19, #0x1D8]

    /* DFS_Open(volume_A, &fh, path, 0, 2, NULL) */
    MOV64 x10, 0x115D48A38
    ldr  x0, [x10]
    add  x1, x19, #0x200
    add  x2, x19, #0x1D0
    mov  w3, #0
    mov  w4, #2
    mov  x5, #0
    MOV64 x16, 0x11CF325D0
    blr  x16
    strh w0, [x20, #0x2B0]
    cbnz w0, done

    /* persist the file handle for the read-chunk payload */
    ldr  x10, [x19, #0x200]
    str  x10, [x19, #0x1E0]

done:
    movz w10, #0x4444
    movk w10, #0x4444, lsl #16
    str  w10, [x20, #0x2C0]

    ldr  x0, [x20, #0x2A0]
    ldr  x30, [x20, #0x2A8]
    ldr  x19, [x20, #0x290]
    ldr  x20, [x20, #0x298]
    mov  x4, x0
    MOV64 x11, 0x11FCF02D4
    br   x11

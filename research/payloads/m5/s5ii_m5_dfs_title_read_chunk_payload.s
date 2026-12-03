/*
 * Persistent DFS read chunk: TITLE.TXT.
 *
 * Loads the u64 handle at cave 0x1E0, seeks to the u64 offset at 0x1E8,
 * reads the u32 length at 0x1F0 into cave+0x400+offset, and returns.
 * Does NOT open or close; the handle from the open payload stays valid.
 *
 * Cave: 0x1E0 handle, 0x1E8 offset, 0x1F0 length, 0x200 bytes_read out,
 *       0x2B4 seek status, 0x2B8 read status, 0x2BC bytes read,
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
    str  x21, [x9, #0x260]
    str  x22, [x9, #0x268]
    str  x23, [x9, #0x270]

    movz x19, #0x0000
    movk x19, #0x1FCF, lsl #16
    movk x19, #0x1, lsl #32
    movz x20, #0x0000
    movk x20, #0x1FCF, lsl #16
    movk x20, #0x4, lsl #32

    ldr  x21, [x20, #0x1E0]   /* file handle */
    ldr  x22, [x20, #0x1E8]   /* file offset / buffer offset */
    ldr  w23, [x20, #0x1F0]   /* read length */

    /* DFS_Seek(fh, offset, SEEK_SET, 0, NULL) */
    mov  x0, x21
    mov  x1, x22
    mov  w2, #0
    mov  w3, #0
    mov  x4, #0
    MOV64 x16, 0x11CF32C10
    blr  x16
    strh w0, [x20, #0x2B4]
    cbnz w0, done

    /* DFS_Read(fh, cave+0x400+offset, length, &bytes_read, 0, NULL) */
    mov  x0, x21
    add  x1, x19, #0x400
    add  x1, x1, x22
    mov  w2, w23
    add  x3, x19, #0x208
    mov  w4, #0
    mov  x5, #0
    MOV64 x16, 0x11CF32880
    blr  x16
    strh w0, [x20, #0x2B8]
    ldr  w10, [x19, #0x208]
    str  w10, [x20, #0x2BC]

done:
    ldr  x21, [x20, #0x260]
    ldr  x22, [x20, #0x268]
    ldr  x23, [x20, #0x270]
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

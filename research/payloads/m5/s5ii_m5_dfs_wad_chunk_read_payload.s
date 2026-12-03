/*
 * Parameterized M5 DFS WAD range read into the ring page 0x1_C27E0000.
 *
 * Params written by the host:
 *   0x220  u64 seek offset
 *   0x228  u32 byte count   (must stay < 64 KiB and inside the page)
 * Path string at 0x230.
 *
 *   DFS_Open(volume_A, &fh, "\\FREEDOOM.WAD", 0, 2, NULL)
 *   DFS_Seek(fh, [0x220], 0, 0, 0, NULL)
 *   DFS_Read(fh, 0x1_C27E0000, [0x228], &bytes, 0, NULL)
 *   DFS_Close(fh, NULL)
 *
 * Cave status layout:
 *   0x200 fh | 0x208 bytes | 0x290 x19 | 0x298 x20
 *   0x2A0 x0 | 0x2A8 x30 | 0x2B0 open | 0x2B4 read
 *   0x2B8 close | 0x2BC bytes | 0x2C0 marker | 0x2C4 seek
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

    /* path "\\FREEDOOM.WAD" at 0x230 */
    movz w10, #0x465C
    movk w10, #0x4552, lsl #16
    str  w10, [x19, #0x230]
    movz w10, #0x4445
    movk w10, #0x4F4F, lsl #16
    str  w10, [x19, #0x234]
    movz w10, #0x2E4D
    movk w10, #0x4157, lsl #16
    str  w10, [x19, #0x238]
    mov  w10, #0x44
    str  w10, [x19, #0x23C]

    str  xzr, [x19, #0x200]
    str  wzr, [x19, #0x208]

    /* DFS_Open */
    MOV64 x10, 0x115D48A38
    ldr  x0, [x10]
    add  x1, x19, #0x200
    add  x2, x19, #0x230
    mov  w3, #0
    mov  w4, #2
    mov  x5, #0
    MOV64 x16, 0x11CF325D0
    blr  x16
    strh w0, [x20, #0x2B0]
    cbnz w0, done

    /* DFS_Seek(param offset) */
    ldr  x0, [x19, #0x200]
    ldr  x1, [x20, #0x220]
    mov  w2, #0
    mov  w3, #0
    mov  x4, #0
    MOV64 x16, 0x11CF32C10
    blr  x16
    strh w0, [x20, #0x2C4]
    cbnz w0, done

    /* DFS_Read(param count) into ring + offset */
    ldr  x0, [x19, #0x200]
    ldr  x1, [x20, #0x220]
    MOV64 x10, 0x1C27E0000
    add  x1, x10, x1
    ldr  w2, [x20, #0x228]
    add  x3, x19, #0x208
    mov  w4, #0
    mov  x5, #0
    MOV64 x16, 0x11CF32880
    blr  x16
    strh w0, [x20, #0x2B4]

    /* DFS_Close */
    ldr  x0, [x19, #0x200]
    mov  x1, #0
    MOV64 x16, 0x11CF32750
    blr  x16
    strh w0, [x20, #0x2B8]
    ldr  w10, [x19, #0x208]
    str  w10, [x20, #0x2BC]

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

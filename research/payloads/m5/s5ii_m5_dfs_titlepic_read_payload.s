/*
 * M5 DFS FREEDOOM.WAD TITLEPIC read.
 *
 *   DFS_Open(volume_A, &fh, "\\FREEDOOM.WAD", 0, 2, NULL)
 *   DFS_Seek(fh, 0xD38058, 0, 0, 0, NULL)     ; TITLEPIC lump
 *   DFS_Read(fh, 0x1_C27E0000, 0x10A48, &bytes, 0, NULL)
 *   DFS_Close(fh, NULL)
 *
 * Cave layout:
 *   0x1D0  path string
 *   0x200  u64 fh
 *   0x208  u32 bytes read
 *   0x210  u64 ring buffer address
 *   0x290  saved x19
 *   0x298  saved x20
 *   0x2A0  saved x0
 *   0x2A8  saved x30
 *   0x2B0  open status
 *   0x2B4  read status
 *   0x2B8  close status
 *   0x2BC  bytes read
 *   0x2C0  done marker 0x44444444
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

    /* ring buffer for the 68,168-byte lump */
    MOV64 x10, 0x1C27E0000
    str  x10, [x19, #0x210]

    /* path "\\FREEDOOM.WAD" at 0x1D0 */
    movz w10, #0x465C
    movk w10, #0x4552, lsl #16
    str  w10, [x19, #0x1D0]
    movz w10, #0x4445
    movk w10, #0x4F4F, lsl #16
    str  w10, [x19, #0x1D4]
    movz w10, #0x2E4D
    movk w10, #0x4157, lsl #16
    str  w10, [x19, #0x1D8]
    mov  w10, #0x44
    str  w10, [x19, #0x1DC]

    str  xzr, [x19, #0x200]
    str  wzr, [x19, #0x208]

    /* DFS_Open */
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

    /* DFS_Seek to TITLEPIC */
    ldr  x0, [x19, #0x200]
    MOV64 x1, 0xD38058
    mov  w2, #0
    mov  w3, #0
    mov  x4, #0
    MOV64 x16, 0x11CF32C10
    blr  x16
    strh w0, [x20, #0x2C4]
    cbnz w0, done

    /* DFS_Read 68,168 bytes */
    ldr  x0, [x19, #0x200]
    ldr  x1, [x19, #0x210]
    mov  w2, #0xA48
    movk w2, #0x1, lsl #16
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

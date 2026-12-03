/*
 * M5 DFS TITLE.TXT 2 KB chunked read test.
 *
 * One-shot payload entered from the op 0x66 handler branch. Restores the
 * handler, then:
 *   DFS_Open(volume_A, &fh, "\\TITLE.RAW", 0, 2, NULL)
 *   DFS_Read(fh, buf, 64000, &bytes_read, 0, NULL)
 *   DFS_Close(fh, NULL)
 *
 * Cave layout:
 *   0x1D0  path string (cached)
 *   0x200  u64 file handle out
 *   0x208  u32 bytes read out
 *   0x400  64,000-byte read buffer (cached)
 *   0x290  saved x19
 *   0x298  saved x20
 *   0x2A0  saved x0
 *   0x2A8  saved x30
 *   0x2B0  open status (u16)
 *   0x2B4  read status (u16)
 *   0x2B8  close status (u16)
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

    /* x9 = uncached cave scratch; save handler x0/x30 and callee-saved x19/x20 */
    movz x9, #0x0000
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32
    str  x0, [x9, #0x2A0]
    str  x30, [x9, #0x2A8]
    str  x19, [x9, #0x290]
    str  x20, [x9, #0x298]
    str  x21, [x9, #0x260]
    str  x22, [x9, #0x268]

    /* x19 = cached cave, x20 = uncached cave */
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

    /* 31 x 2 KB chunks + final 512 B, sequential */
    MOV64 x21, 0x11FCF0400
    mov  x22, #31
chunk_loop:
    ldr  x0, [x19, #0x200]
    mov  x1, x21
    mov  w2, #0x800
    add  x3, x19, #0x208
    mov  w4, #0
    mov  x5, #0
    MOV64 x16, 0x11CF32880
    blr  x16
    strh w0, [x20, #0x2B4]
    cbnz w0, done
    add  x21, x21, #0x800
    subs x22, x22, #1
    b.ne chunk_loop

    /* final 512 B */
    ldr  x0, [x19, #0x200]
    mov  x1, x21
    mov  w2, #0x200
    add  x3, x19, #0x208
    mov  w4, #0
    mov  x5, #0
    MOV64 x16, 0x11CF32880
    blr  x16
    strh w0, [x20, #0x2B4]

    /* DFS_Close(fh, NULL) */
    ldr  x0, [x19, #0x200]
    mov  x1, #0
    MOV64 x16, 0x11CF32750
    blr  x16
    strh w0, [x20, #0x2B8]
    ldr  w10, [x19, #0x208]
    str  w10, [x20, #0x2BC]

done:
    ldr  x21, [x20, #0x260]
    ldr  x22, [x20, #0x268]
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

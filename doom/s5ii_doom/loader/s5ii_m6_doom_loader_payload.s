/*
 * M6 Stage-1 Cave Loader (compact literal pool, <= 448 B, str-only on uncached 0x4_).
 * Loads \DOOM.TXT from SD via DFS into 0x1_C440_0000, invalidates D-cache +
 * I-cache, switches to 4 MiB stack at 0x1_C4BFFFF0, calls s5ii_main(size, param0),
 * and returns cleanly to op 0x66.
 *
 * Cave layout (all strictly inside 0x1_1FCF0000..0x1_1FCF02CF):
 *   0x000..0x1EF  loader code + literal pool (496 B, asserted <= 512 B)
 *   0x200..0x207  host param0 (uncached u64: low16=sec, bit16=warp E1M1)
 *   0x210..0x21F  path "\\DOOM.TXT\0" (cached)
 *   0x220..0x227  fh out (cached u64)
 *   0x228..0x22B  bytes_read out (cached u32)
 *   0x240..0x267  saved x21, x22, x23, x29, sp
 *   0x290..0x2AF  saved x19, x20, x0, x30
 *   0x2B0         open_status  (u16)
 *   0x2B4         read_status  (u16)
 *   0x2B8         close_status (u16)
 *   0x2BC         total_bytes  (u32)
 *   0x2C0         done marker  (0x44444444)
 *   0x2C4         doom_ret     (u32)
 */

.section .text
.global payload
payload:
    /* Restore op 0x66 handler and flush I-cache */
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

    /* x9 = uncached cave (0x4_1FCF0000); save regs with single 64-bit str (no stp) */
    sub  x9, x11, #0x2D0
    str  x0,  [x9, #0x2A0]
    str  x30, [x9, #0x2A8]
    str  x19, [x9, #0x290]
    str  x20, [x9, #0x298]
    str  x21, [x9, #0x240]
    str  x22, [x9, #0x248]
    str  x23, [x9, #0x250]
    str  x29, [x9, #0x258]

    /* x20 = uncached cave, x19 = cached cave */
    mov  x20, x9
    ldr  x19, .L_cave_cached

    /* Clear status words */
    str  xzr, [x20, #0x2B0]
    str  xzr, [x20, #0x2B8]
    str  xzr, [x20, #0x2C0]

    /* Write path "\\DOOM.TXT\0" at cached 0x210 */
    ldr  x10, .L_path_lo
    str  x10, [x19, #0x210]
    mov  w10, #0x54
    str  w10, [x19, #0x218]

    str  xzr, [x19, #0x220]
    str  wzr, [x19, #0x228]

    /* DFS_Open(volume_A, &fh, "\\DOOM.TXT", 0, 2, NULL) */
    ldr  x10, .L_vol_tbl
    ldr  x0,  [x10]
    add  x1,  x19, #0x220
    add  x2,  x19, #0x210
    mov  w3,  #0
    mov  w4,  #2
    mov  x5,  #0
    ldr  x16, .L_dfs_open
    blr  x16
    strh w0,  [x20, #0x2B0]
    cbnz w0,  done

    /* Read in <=512 KiB chunks into 0x1_C440_0000 until true EOF (got == 0) or 3 MiB cap */
    ldr  x21, .L_bin_base
    mov  x22, #0
    movz x23, #0x0030, lsl #16
read_loop:
    ldr  x0,  [x19, #0x220]
    mov  x1,  x21
    movz x2,  #0x0008, lsl #16   /* 512 KiB */
    sub  x11, x23, x22           /* remaining bytes to 3 MiB cap */
    cmp  x11, x2
    csel w2,  w11, w2, lo        /* req = min(512 KiB, remaining) */
    add  x3,  x19, #0x228
    mov  w4,  #0
    mov  x5,  #0
    ldr  x16, .L_dfs_read
    blr  x16
    strh w0,  [x20, #0x2B4]
    cbnz w0,  close_file
    ldr  w10, [x19, #0x228]
    cbz  w10, close_file
    add  x21, x21, x10
    add  x22, x22, x10
    cmp  x22, x23
    b.lo read_loop

close_file:
    ldr  x0,  [x19, #0x220]
    mov  x1,  #0
    ldr  x16, .L_dfs_close
    blr  x16
    strh w0,  [x20, #0x2B8]
    str  w22, [x20, #0x2BC]
    cbz  x22, done

    /* Invalidate D-cache over [0x1_C440_0000 .. +total_bytes] + flush I-cache */
    ldr  x10, .L_bin_base
    add  x11, x10, x22
iv_loop:
    dc   ivac, x10
    add  x10, x10, #64
    cmp  x10, x11
    b.lo iv_loop
    dsb  sy
    ic   iallu
    dsb  sy
    isb

    /* Switch to 4 MiB dedicated Doom stack and call 0x1_C440_0000(size, param0) */
    mov  x10, sp
    str  x10, [x20, #0x260]
    ldr  x10, .L_stack_top
    mov  sp,  x10

    mov  x0,  x22
    ldr  x1,  [x20, #0x200]
    ldr  x16, .L_bin_base
    blr  x16
    str  w0,  [x20, #0x2C4]

    /* Restore stock RTOS stack */
    ldr  x10, [x20, #0x260]
    mov  sp,  x10

done:
    movz w10, #0x4444
    movk w10, #0x4444, lsl #16
    str  w10, [x20, #0x2C0]

    ldr  x29, [x20, #0x258]
    ldr  x23, [x20, #0x250]
    ldr  x22, [x20, #0x248]
    ldr  x21, [x20, #0x240]
    ldr  x19, [x20, #0x290]
    ldr  x0,  [x20, #0x2A0]
    ldr  x30, [x20, #0x2A8]
    ldr  x20, [x20, #0x298]
    mov  x4,  x0
    ldr  x11, .L_resume_pc
    br   x11

.balign 8
.L_cave_cached: .quad 0x11FCF0000
.L_path_lo:     .ascii "\\DOOM.TX"
.L_vol_tbl:     .quad 0x115D48A38
.L_dfs_open:    .quad 0x11CF325D0
.L_dfs_read:    .quad 0x11CF32880
.L_dfs_close:   .quad 0x11CF32750
.L_bin_base:    .quad 0x1C4400000
.L_stack_top:   .quad 0x1C4BFFFF0
.L_resume_pc:   .quad 0x11FCF02D4

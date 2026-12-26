/*
 * Lumix Lightbulb OS v0.2 — Stage-1 Cave Loader (<= 512 B, str-only on uncached 0x4_).
 * Loads \BULB.TXT from SD via DFS into 0x1_F000_0000 (up to 3 MiB), invalidates
 * D-cache + I-cache, switches to 4 MiB stack at 0x1_F07F_FFF0, calls
 * lantern_main(loaded_bytes, param0), and returns cleanly to op 0x66.
 */

.section .text
.global payload
payload:
    /* Restore op 0x66 handler and flush I-cache */
#ifdef LB_TARGET_S5IIX
    movz x11, #0xFD50
    movk x11, #0x1FCE, lsl #16
    movk x11, #0x4, lsl #32
#else
    movz x11, #0x02D0
    movk x11, #0x1FCF, lsl #16
    movk x11, #0x4, lsl #32
#endif
    movz w12, #0x03E4
    movk w12, #0xAA00, lsl #16
    str  w12, [x11]
    dsb  sy
    ic   ialluis
    dsb  sy
    isb

    /* x9 = uncached cave; save regs with single 64-bit str (no stp) */
#ifdef LB_TARGET_S5IIX
    movz x9,  #0x6400
    movk x9,  #0x1FC1, lsl #16
    movk x9,  #0x4, lsl #32
#else
    sub  x9, x11, #0x2D0
#endif
    str  x0,  [x9, #0x2A0]
    str  x30, [x9, #0x2A8]
    str  x19, [x9, #0x290]
    str  x20, [x9, #0x298]
    str  x21, [x9, #0x240]
    str  x22, [x9, #0x248]
    str  x23, [x9, #0x250]
    str  x29, [x9, #0x258]

    mov  x20, x9
    ldr  x19, .L_cave_cached

    str  xzr, [x20, #0x2B0]
    str  xzr, [x20, #0x2B8]
    str  xzr, [x20, #0x2C0]

    /* Write path "\\BULB.TXT\0" (S5 II) or "\\BULBX.TXT\0" (S5 IIX) at cached 0x210..0x21B */
    ldr  x10, .L_path_lo
    str  x10, [x19, #0x210]
#ifdef LB_TARGET_S5IIX
    mov  w10, #0x5458
#else
    mov  w10, #0x54
#endif
    str  w10, [x19, #0x218]

    str  xzr, [x19, #0x220]
    str  wzr, [x19, #0x228]

    /* DFS_Open(volume_A, &fh, "\\BULB.TXT", 0, 2, NULL) */
    ldr  x10, .L_vol_tbl
    ldr  x0,  [x10]
    cbz  x0,  done
    add  x1,  x19, #0x220
    add  x2,  x19, #0x210
    mov  w3,  #0
    mov  w4,  #2
    mov  x5,  #0
    ldr  x16, .L_dfs_open
    blr  x16
    strh w0,  [x20, #0x2B0]
    cbnz w0,  done

    /* Read in <=1 MiB chunks into 0x1_F000_0000 until EOF (got == 0) or 3 MiB cap */
    ldr  x21, .L_bin_base
    mov  x22, #0
    movz x23, #0x0030, lsl #16
read_loop:
    ldr  x0,  [x19, #0x220]
    mov  x1,  x21
    movz x2,  #0x0010, lsl #16   /* 1 MiB single-shot read for fast boot */
    sub  x11, x23, x22
    cmp  x11, x2
    csel w2,  w11, w2, lo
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

    /* Invalidate D-cache over [0x1_F000_0000 .. +total_bytes] + flush I-cache */
    ldr  x10, .L_bin_base
    add  x11, x10, x22
iv_loop:
    dc   ivac, x10
    add  x10, x10, #64
    cmp  x10, x11
    b.lo iv_loop
    dsb  sy
    ic   ialluis
    dsb  sy
    isb

    /* Switch to 4 MiB dedicated stack and call 0x1_F000_0000(size, param0) */
    mov  x10, sp
    str  x10, [x20, #0x260]
    ldr  x10, .L_stack_top
    mov  sp,  x10

    mov  x0,  x22
    ldr  x1,  [x20, #0x200]
    ldr  x16, .L_bin_base
    blr  x16
    str  w0,  [x20, #0x2C4]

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
#ifdef LB_TARGET_S5IIX
.L_cave_cached: .quad 0x11FC16400
.L_path_lo:     .ascii "\\BULBX.T"
.L_vol_tbl:     .quad 0x115D48B78
.L_dfs_open:    .quad 0x11CF35F90
.L_dfs_read:    .quad 0x11CF36240
.L_dfs_close:   .quad 0x11CF36110
.L_bin_base:    .quad 0x1F0000000
.L_stack_top:   .quad 0x1F07FFFF0
.L_resume_pc:   .quad 0x11FCEFD54
#else
.L_cave_cached: .quad 0x11FCF0000
.L_path_lo:     .ascii "\\BULB.TX"
.L_vol_tbl:     .quad 0x115D48A38
.L_dfs_open:    .quad 0x11CF325D0
.L_dfs_read:    .quad 0x11CF32880
.L_dfs_close:   .quad 0x11CF32750
.L_bin_base:    .quad 0x1F0000000
.L_stack_top:   .quad 0x1F07FFFF0
.L_resume_pc:   .quad 0x11FCF02D4
#endif

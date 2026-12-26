/*
 * Lumix Lightbulb OS v1.3 — Volatile On-Demand AF-ON+DISP SD Boot Stub
 * (loader/lantern_btn_boot_stub.s)
 *
 * Installed at cave base 0x1_1FCF_0000 (<= 512 B, strictly < 0x200, 100%
 * OUTSIDE the 180 MiB video ring [0x1_C27E_0000 .. 0x1_CDBE_0000]!).
 *
 * v1.3 Fixes:
 *   - Checks (p[0] | p[1]) bit 6 (DISP held|press) AND (p[8] | p[9]) bit 22
 *     (AF-ON held|press) -> triggers cleanly in ANY press order!
 *   - Live diagnostic breadcrumbs @ 0x1_1FCF_0284..0298 (dc cvac'd so host
 *     USB reads at 0x4_1FCF_0284..0298 see armed magic, k19_hits, trig_cnt,
 *     open_rc, read_bytes, and main_rc!).
 *
 * Strict guardrails: 100% volatile RAM, 0 FP/NEON, 0 LSE, <= 512 B.
 */

.section .text
.global btn_boot_stub
.L_btn_base:
btn_boot_stub:
    cbz  x0, .L_orig
    ldp  w1, w2, [x0, #4]
    cmp  w1, #0x13
    b.ne .L_orig
    movz w3, #0xF001
    movk w3, #0x0011, lsl #16
    cmp  w2, w3
    b.ne .L_orig

    ldr  x1, [x0, #16]
    cbz  x1, .L_orig
    tst  x1, #3
    b.ne .L_orig

    /* Increment k19_hits diagnostic counter @ 0x1_1FCF_0288 */
    adr  x9, .L_btn_base        /* x9 = 0x1_1FCF_0000 */
    ldr  w2, [x9, #0x288]
    add  w2, w2, #1
    str  w2, [x9, #0x288]

    /* DISP: (p[0] | p[1]) bit 6, AND AF-ON: (p[8] | p[9]) bit 22 */
    ldp  w2, w3, [x1, #0]
    orr  w2, w2, w3
    tbz  w2, #6, .L_orig
    ldp  w2, w3, [x1, #32]
    orr  w2, w2, w3
    tbz  w2, #22, .L_orig

    /* Re-entrancy guard @ 0x1_1FCF_0280 + trig_flag=1 @ 0x28C */
    ldr  w2, [x9, #0x280]
    cbnz w2, .L_orig
    mov  w2, #1
    str  w2, [x9, #0x280]
    str  w2, [x9, #0x28C]

    stp  x29, x30, [sp, #-48]!
    stp  x19, x21, [sp, #16]
    stp  x22, x23, [sp, #32]
    mov  x19, x9                /* x19 = 0x1_1FCF_0000 */
    mov  x29, x0                /* save msg ptr in x29 */

    /* Restore TSK4302 siteA (orig + 0xD50) = 0x97FFFCAC & clear cave[0x270..0x27F] */
    ldr  x10, .L_tsk4302_orig
    add  x10, x10, #0xD50
    movz w11, #0xFCAC
    movk w11, #0x97FF, lsl #16
    str  w11, [x10]
    dc   cvac, x10
    add  x11, x19, #0x270
    stp  xzr, xzr, [x11]
    dc   cvac, x11
    dsb  ish
    ic   ialluis
    dsb  ish
    isb

    /* Write "\\BULB.TXT\0" (S5 II) or "\\BULBX.TXT\0" (S5 IIX) to cave 0x210..0x21B */
    ldr  x10, .L_path_lo
    str  x10, [x19, #0x210]
#ifdef LB_TARGET_S5IIX
    mov  x10, #0x5458
#else
    mov  x10, #0x54
#endif
    str  x10, [x19, #0x218]
    str  xzr, [x19, #0x220]

    /* DFS_Open(vol_A, &fh, "\\BULB.TXT", 0, 2, NULL) */
    ldr  x23, .L_dfs_open
    ldr  x10, .L_vol_tbl
    ldr  x0,  [x10]
    add  x1,  x19, #0x220
    add  x2,  x19, #0x210
    mov  w3,  #0
    mov  w4,  #2
    mov  x5,  #0
    blr  x23
    str  w0,  [x19, #0x290]     /* open_rc */
    mov  w22, #0
    cbnz w0,  .L_exit

    /* Read in <=1 MiB chunks into 0x1_F000_0000 up to 3 MiB cap */
    movz x21, #0xF000, lsl #16
    movk x21, #0x0001, lsl #32
.L_read_loop:
    str  wzr, [x19, #0x228]
    ldr  x0,  [x19, #0x220]
    mov  x1,  x21
    movz w2,  #0x0010, lsl #16
    add  x3,  x19, #0x228
    mov  w4,  #0
    mov  x5,  #0
    add  x16, x23, #0x2B0       /* DFS_Read */
    blr  x16
    ldr  w10, [x19, #0x228]
    cbz  w10, .L_close
    add  x21, x21, x10
    add  x22, x22, x10
    cbnz w0,  .L_close
    cmp  w22, #0x300, lsl #12
    b.lo .L_read_loop

.L_close:
    str  w22, [x19, #0x294]     /* read_bytes */
    ldr  x0,  [x19, #0x220]
    mov  x1,  #0
    add  x16, x23, #0x180       /* DFS_Close */
    blr  x16
    cbz  w22, .L_exit

    /* Invalidate D-cache over [0x1_F000_0000 .. +total] + SMP I-cache flush */
    sub  x16, x21, x22          /* x16 = 0x1_F000_0000 */
    mov  x10, x16
    mov  x11, x21
.L_iv_loop:
    dc   ivac, x10
    add  x10, x10, #64
    cmp  x10, x11
    b.lo .L_iv_loop
    dsb  sy
    ic   ialluis
    dsb  sy
    isb

    /* Switch sp to 0x1_F07F_FFF0, call lantern_main(total, 0x00650000) */
    mov  x21, sp
    add  x10, x16, #0x800, lsl #12
    sub  x10, x10, #16
    mov  sp,  x10
    mov  x0,  x22
    movz x1,  #0x0065, lsl #16
    blr  x16
    mov  sp,  x21
    str  w0,  [x19, #0x298]     /* main_rc */

.L_exit:
    str  wzr, [x19, #0x280]     /* clear busy flag */
    add  x10, x19, #0x280
    dc   cvac, x10              /* publish diag [0x280..0x298] to DRAM */
    dsb  sy
    mov  w10, w22
    mov  x0,  x29
    ldp  x22, x23, [sp, #32]
    ldp  x19, x21, [sp, #16]
    ldp  x29, x30, [sp], #48
    cbz  w10, .L_orig
    mov  w0,  #1
    ret

.L_orig:
    ldr  x16, .L_tsk4302_orig
    br   x16

.balign 8
#ifdef LB_TARGET_S5IIX
.L_tsk4302_orig:  .quad 0x11D0B9E00
.L_path_lo:       .ascii "\\BULBX.T"
.L_vol_tbl:       .quad 0x115D48B78
.L_dfs_open:      .quad 0x11CF35F90
#else
.L_tsk4302_orig:  .quad 0x11D0AACC0
.L_path_lo:       .ascii "\\BULB.TX"
.L_vol_tbl:       .quad 0x115D48A38
.L_dfs_open:      .quad 0x11CF325D0
#endif

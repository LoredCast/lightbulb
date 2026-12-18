/*
 * Lumix Lightbulb OS v1.9 — Volatile Warm-Resume Stage-1 Auto-Start Stub
 * (loader/lantern_warm_boot_stub.s)
 *
 * Installed into the verified zero cave 0x1_0F93_7600..0x1_0F93_7BFF inside the
 * first 785,408 B of stage-1 (0x4_0F92_6000..0x4_0F9E_1BFF) that S5 II loader1
 * retains across warm power-switch resumes. Hooked via one instruction at the
 * end of usermain() (0x1_0F93_8538: stock bl 0x10f93cdf0 -> bl 0x10f937600).
 *
 * Key warm-resume invariant (proven on S5 II hardware):
 *   On warm resume, DRAM self-refresh retains BOTH stage-1 AND .app (including
 *   any TSK4302 / DPROBE / PLANE hooks installed in the previous session), while
 *   T-Kernel restarts fresh (so LBGOS no longer exists). Therefore this stub:
 *     1. Accepts TSK4302 siteA as either stock (0x97FFFCAC) or our retained
 *        trampoline branch (0x94B11218).
 *     2. Unconditionally restores all retained .app hooks (TSK4302, 4 DPROBE
 *        display commit sites, 2 PLANE hide sites, and both 16 B trampolines)
 *        to stock and drains 250 ms BEFORE checking PLAY or loading \BULB.TXT.
 *        If PLAY is held or \BULB.TXT is absent, the camera runs 100% stock
 *        with zero dangling hooks and zero battery pull required.
 *     3. Arms a one-shot TSK4302 OSAL loader that loads \BULB.TXT cleanly into
 *        0x1_F000_0000 and spawns a fresh LBGOS task (hidden, ready dot + AF-ON).
 *
 * Safety invariants:
 *   - 100% volatile RAM only; battery pull (>= 5 s) restores stock firmware.
 *   - Local labels only for ADR (zero ELF relocations verified at build time).
 *   - Strict guardrails: 0 FP/NEON, 0 LSE, <= 1488 B (status word at +0x5F0).
 */

.section .text
.global warm_boot_entry
.L_warm_base:
warm_boot_entry:
    stp  x29, x30, [sp, #-80]!
    stp  x19, x20, [sp, #16]
    stp  x21, x22, [sp, #32]
    stp  x23, x24, [sp, #48]
    stp  x25, x26, [sp, #64]

    /* Clear status word in our cave (+0x5F0): 0=pending, 1=ok, 2=skip, 3=retry */
    adr  x19, .L_warm_base
    str  wzr, [x19, #0x5F0]
    add  x10, x19, #0x5F0
    dc   cvac, x10

    /* Unconditional settle wait (6 x 250 ms = 1.5 s) so app + Linux dfs init */
    ldr  x20, .L_tk_slp_tsk
    mov  w21, #6
.L_settle:
    mov  w0, #250
    blr  x20
    subs w21, w21, #1
    b.ne .L_settle

    /* Poll up to 24 x 250 ms (6.0 s) for app anchors + DFS volume handle.
     * Accept TSK4302 siteA as stock (0x97FFFCAC) OR retained hook (0x94B11218). */
    mov  w21, #24
    ldr  x22, .L_op66_va
    ldr  x23, .L_sitea_va
    ldr  x24, .L_vol_tbl
.L_wait_ready:
    ldr  w0, [x22]
    ldr  w1, .L_op66_stock
    cmp  w0, w1
    b.ne .L_wait_next
    ldr  w0, [x23]
    ldr  w1, .L_sitea_stock
    cmp  w0, w1
    b.eq .L_sitea_ok
    ldr  w1, .L_bl_tramp
    cmp  w0, w1
    b.ne .L_wait_next
.L_sitea_ok:
    ldr  x0, [x24]
    cbnz x0, .L_clean_retained
.L_wait_next:
    mov  w0, #250
    blr  x20
    subs w21, w21, #1
    b.ne .L_wait_ready
    b    .L_sleep_forever

    /* Unconditionally restore all retained .app hooks from any prior session so
     * no stale TSK4302 / DPROBE / PLANE hook points into 0x1_F000_0000 while we
     * reload \BULB.TXT (or if the user skips via PLAY / removed the SD card). */
.L_clean_retained:
    /* 1. TSK4302 siteA -> stock */
    ldr  w11, .L_sitea_stock
    str  w11, [x23]
    dc   cvac, x23

    /* 2. DPROBE 4 display commit sites -> stock */
    ldr  x10, .L_dp_site0
    ldr  w11, .L_dp_stock0
    str  w11, [x10]
    dc   cvac, x10

    ldr  x10, .L_dp_site1
    ldr  w11, .L_dp_stock1
    str  w11, [x10]
    dc   cvac, x10

    ldr  x10, .L_dp_site2
    ldr  w11, .L_dp_stock2
    str  w11, [x10]
    dc   cvac, x10

    ldr  x10, .L_dp_site3
    ldr  w11, .L_dp_stock3
    str  w11, [x10]
    dc   cvac, x10

    /* 3. PLANE 2 hide sites -> stock (only if currently patched to 0x321E0262) */
    ldr  w12, .L_pl_patch
    ldr  w11, .L_pl_stock
    ldr  x10, .L_pl_site0
    ldr  w0,  [x10]
    cmp  w0,  w12
    b.ne .L_pl_chk1
    str  w11, [x10]
    dc   cvac, x10
.L_pl_chk1:
    ldr  x10, .L_pl_site1
    ldr  w0,  [x10]
    cmp  w0,  w12
    b.ne .L_clean_flush
    str  w11, [x10]
    dc   cvac, x10

.L_clean_flush:
    dsb  ish
    ic   ialluis
    dsb  ish
    isb

    /* Wait 250 ms for any in-flight TSK4302 / DPROBE call to finish cleanly,
     * then zero both 16-byte cave trampolines (0x1_1FCF_0270 & 0x1_1FCF_0230). */
    mov  w0, #250
    blr  x20

    ldr  x10, .L_tramp_va
    stp  xzr, xzr, [x10]
    dc   cvac, x10
    ldr  x10, .L_dp_tramp_va
    stp  xzr, xzr, [x10]
    dc   cvac, x10
    dsb  ish
    ic   ialluis
    dsb  ish
    isb

    /* One more 250 ms post-mount settle before arming one-shot TSK4302 */
    mov  w0, #250
    blr  x20

    /* Arm one-shot TSK4302 OSAL loader (up to 8 attempts, 1.5 s apart) */
.L_try_loop:
    mov  w21, #8
.L_attempt:
    /* Re-verify siteA is still stock before touching it */
    ldr  w0, [x23]
    ldr  w1, .L_sitea_stock
    cmp  w0, w1
    b.ne .L_sleep_forever

    str  wzr, [x19, #0x5F0]

    /* Write 16-byte trampoline at 0x1_1FCF_0270 -> .L_warm_osal */
    ldr  x10, .L_tramp_va
    ldr  w11, .L_ldr_x16
    ldr  w12, .L_br_x16
    adr  x13, .L_warm_osal
    stp  w11, w12, [x10]
    str  x13, [x10, #8]
    dc   cvac, x10
    dsb  ish

    /* Patch TSK4302 siteA (0x1_1D0A_BA10) -> bl 0x1_1FCF_0270 (0x94B11218) */
    ldr  w11, .L_bl_tramp
    str  w11, [x23]
    dc   cvac, x23
    dsb  ish
    ic   ialluis
    dsb  ish
    isb

    /* Wait 1500 ms (6 x 250 ms) for TSK4302 to fire one-shot loader */
    mov  w25, #6
.L_wait_fire:
    mov  w0, #250
    blr  x20
    ldr  w0, [x19, #0x5F0]
    cbnz w0, .L_check_res
    subs w25, w25, #1
    b.ne .L_wait_fire
    /* Timed out waiting for TSK4302: disarm before next attempt / exit */
    ldr  w11, .L_sitea_stock
    str  w11, [x23]
    dc   cvac, x23
    ldr  x10, .L_tramp_va
    stp  xzr, xzr, [x10]
    dc   cvac, x10
    dsb  ish
    ic   ialluis
    dsb  ish
    isb
    b    .L_attempt_next

.L_check_res:
    cmp  w0, #1                 /* 1 = loaded OK */
    b.eq .L_sleep_forever
    cmp  w0, #2                 /* 2 = skipped by PLAY escape hatch */
    b.eq .L_sleep_forever
.L_attempt_next:
    subs w21, w21, #1
    b.ne .L_attempt

.L_sleep_forever:
    ldp  x25, x26, [sp, #64]
    ldp  x23, x24, [sp, #48]
    ldp  x21, x22, [sp, #32]
    ldp  x19, x20, [sp, #16]
    ldp  x29, x30, [sp], #80
    mov  w0, #-1
    ldr  x16, .L_osal_slp_tsk
    br   x16

/* ============================================================================
 * One-shot OSAL loader called from TSK4302 (0x1_1D0A_BA10) via 0x1_1FCF_0270.
 * Restores 0x1_1D0A_BA10 to stock immediately on entry, loads \BULB.TXT into
 * 0x1_F000_0000, and invokes lantern_main(bytes, 0x08650000) (BG + hidden).
 * ============================================================================ */
.balign 8
.global warm_osal_entry
.L_warm_osal:
warm_osal_entry:
    stp  x29, x30, [sp, #-64]!
    stp  x19, x20, [sp, #16]
    stp  x21, x22, [sp, #32]
    stp  x23, x24, [sp, #48]
    mov  x24, x0                /* save TSK4302 msg ptr */
    adr  x20, .L_warm_base

    /* Immediately restore TSK4302 siteA = 0x97FFFCAC & clear 0x1_1FCF_0270 */
    ldr  x10, .L_sitea_va
    ldr  w11, .L_sitea_stock
    str  w11, [x10]
    dc   cvac, x10
    ldr  x11, .L_tramp_va
    stp  xzr, xzr, [x11]
    dc   cvac, x11
    dsb  ish
    ic   ialluis
    dsb  ish
    isb

    /* Escape hatch: if this is a k19 packet with PLAY (bit 5) held, skip load */
    cbz  x24, .L_do_load
    ldp  w1, w2, [x24, #4]
    cmp  w1, #0x13
    b.ne .L_do_load
    movz w3, #0xF001
    movk w3, #0x0011, lsl #16
    cmp  w2, w3
    b.ne .L_do_load
    ldr  x1, [x24, #16]
    cbz  x1, .L_do_load
    tst  x1, #3
    b.ne .L_do_load
    ldp  w2, w3, [x1, #0]
    orr  w2, w2, w3
    tbnz w2, #5, .L_skip_load

.L_do_load:
    /* Use cave 0x1_1FCF_0210..0x22F for "\\BULB.TXT\0", fh, and bytes-read */
    ldr  x19, .L_cave_va
    ldr  x10, .L_path_lo
    str  x10, [x19, #0x210]
    mov  x10, #0x54
    str  x10, [x19, #0x218]
    str  xzr, [x19, #0x220]

    /* DFS_Open(vol_A, &fh, "\\BULB.TXT", 0, 2, NULL) */
    ldr  x23, .L_dfs_open
    ldr  x10, .L_vol_tbl
    ldr  x0,  [x10]
    cbz  x0,  .L_retry_load
    add  x1,  x19, #0x220
    add  x2,  x19, #0x210
    mov  w3,  #0
    mov  w4,  #2
    mov  x5,  #0
    blr  x23
    cbnz w0,  .L_retry_load

    /* Read in <=1 MiB chunks into 0x1_F000_0000 (3 MiB cap) */
    movz x21, #0xF000, lsl #16
    movk x21, #0x0001, lsl #32
    mov  w22, #0
.L_rd_loop:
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
    cbz  w10, .L_rd_close
    add  x21, x21, x10
    add  w22, w22, w10
    cbnz w0,  .L_rd_close
    cmp  w22, #0x300, lsl #12
    b.lo .L_rd_loop

.L_rd_close:
    ldr  x0,  [x19, #0x220]
    mov  x1,  #0
    add  x16, x23, #0x180       /* DFS_Close */
    blr  x16
    cbz  w22, .L_retry_load

    /* Invalidate D-cache over [0x1_F000_0000 .. +total] + SMP I-cache flush */
    sub  x16, x21, x22
    mov  x10, x16
    mov  x11, x21
.L_wiv_loop:
    dc   ivac, x10
    add  x10, x10, #64
    cmp  x10, x11
    b.lo .L_wiv_loop
    dsb  sy
    ic   ialluis
    dsb  sy
    isb

    /* Switch sp to 0x1_F07F_FFF0 and call lantern_main(total, 0x08650000) */
    mov  x21, sp
    add  x10, x16, #0x800, lsl #12
    sub  x10, x10, #16
    mov  sp,  x10
    mov  x0,  x22
    movz x1,  #0x0865, lsl #16
    blr  x16
    mov  sp,  x21

    mov  w10, #1                /* status = 1 (OK) */
    str  w10, [x20, #0x5F0]
    b    .L_osal_ret

.L_skip_load:
    mov  w10, #2                /* status = 2 (SKIP) */
    str  w10, [x20, #0x5F0]
    b    .L_osal_ret

.L_retry_load:
    mov  w10, #3                /* status = 3 (RETRY) */
    str  w10, [x20, #0x5F0]

.L_osal_ret:
    add  x10, x20, #0x5F0
    dc   cvac, x10
    dsb  sy
    mov  x0,  x24
    ldp  x23, x24, [sp, #48]
    ldp  x21, x22, [sp, #32]
    ldp  x19, x20, [sp, #16]
    ldp  x29, x30, [sp], #64
    ldr  x16, .L_tsk4302_orig
    br   x16

.balign 8
.L_tk_slp_tsk:    .quad 0x10F959CE0
.L_osal_slp_tsk:  .quad 0x10F93CDF0
.L_op66_va:       .quad 0x11FCF02D0
.L_sitea_va:      .quad 0x11D0ABA10
.L_tramp_va:      .quad 0x11FCF0270
.L_dp_tramp_va:   .quad 0x11FCF0230
.L_cave_va:       .quad 0x11FCF0000
.L_vol_tbl:       .quad 0x115D48A38
.L_dfs_open:      .quad 0x11CF325D0
.L_tsk4302_orig:  .quad 0x11D0AACC0
.L_dp_site0:      .quad 0x11DA3B7D0
.L_dp_site1:      .quad 0x11DA4E950
.L_dp_site2:      .quad 0x11DA3B7B4
.L_dp_site3:      .quad 0x11DA4E964
.L_pl_site0:      .quad 0x11F051174
.L_pl_site1:      .quad 0x11EF386EC
.L_path_lo:       .ascii "\\BULB.TX"
.L_op66_stock:    .word 0xAA0003E4
.L_sitea_stock:   .word 0x97FFFCAC
.L_bl_tramp:      .word 0x94B11218
.L_ldr_x16:       .word 0x58000050
.L_br_x16:        .word 0xD61F0200
.L_dp_stock0:     .word 0x940014A8
.L_dp_stock1:     .word 0x97FFC848
.L_dp_stock2:     .word 0x94001503
.L_dp_stock3:     .word 0x97FFC897
.L_pl_stock:      .word 0x2A1303E2
.L_pl_patch:      .word 0x321E0262

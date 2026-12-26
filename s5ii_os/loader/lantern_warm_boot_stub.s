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
 *   any TSK4302 / DPROBE / PLANE / FWERR / DMOV / VOTE / op66 hooks installed
 *   in the previous session), while T-Kernel restarts fresh (so LBGOS / LBMOV
 *   no longer exist). Therefore this stub:
 *     1. Immediately polls .app anchors (0 ms first check — no pre-cleanup
 *        sleep!) accepting op66 as stock (0xAA0003E4) or armed (0x17FFFF4C)
 *        and TSK4302 siteA as stock (0x97FFFCAC) or retained hook (0x94B11218).
 *     2. Unconditionally restores all retained .app hooks (op66, TSK4302, 4
 *        DPROBE commit sites, FWERR, 2 PLANE hide sites, legacy VOTE probe,
 *        and any active DMOV DFS hooks listed in the S5II_DMOV_DESC_VA table)
 *        to stock, drains 250 ms, and zeroes all cave trampolines/tails BEFORE
 *        checking lockout, USB, PLAY, or loading \BULB.TXT.
 *     3. Waits for app/DFS/USB settle while polling evm_usbif, then arms a
 *        one-shot TSK4302 OSAL loader that loads \BULB.TXT cleanly into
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

    /* Retained status at +0x5F0 (read by Studio/rigd):
     *   6 = preparing, 4 = callback owns load, 7 = waiting for shell,
     *   1 = healthy, 2 = skipped, 3 = retry open, 5 = failed startup lockout.
     * Always clean retained .app hooks even when skipping or locked out. */
    adr  x19, .L_warm_base
    ldr  w26, [x19, #0x5F0]
    cmp  w26, #4
    ccmp w26, #7, #4, ne
    mov  w10, #5
    csel w26, w10, w26, eq
    mov  w0, #6
    bl   .L_pub_st

    /* Common bases: x25=0x1_0000_0000 (until wait_fire), x20=tk_slp_tsk,
     * x22=cave(0x11FCF0000), x23=siteA, x24=vol_tbl */
    movz x25, #1, lsl #32
    ldr  w9,  .L_tk_slp_lo
    orr  x20, x25, x9
    ldr  w9,  .L_cave_lo
    orr  x22, x25, x9
    ldr  w9,  .L_sitea_lo
    orr  x23, x25, x9
    ldr  w9,  .L_vol_lo
    orr  x24, x25, x9

    /* Poll .app anchors immediately (0 ms first check, then up to 24 x 250 ms)
     * so retained hooks are cleaned BEFORE .app tasks can jump into stale
     * 0x1_F000_0000. Accept op66 as stock or armed, siteA as stock or hooked. */
    mov  w21, #25
.L_wait_ready:
    ldr  w9, .L_op66_lo
    orr  x10, x25, x9
    ldr  w0, [x10]
    ldr  w1, .L_op66_stock
    ldr  w2, .L_op66_armed
    cmp  w0, w1
    ccmp w0, w2, #4, ne
    b.ne .L_wait_next
    ldr  w0, [x23]
    ldr  w1, .L_sitea_stock
    ldr  w2, .L_bl_tramp
    cmp  w0, w1
    ccmp w0, w2, #4, ne
    b.eq .L_clean_retained
.L_wait_next:
    subs w21, w21, #1
    b.eq .L_park
    bl   .L_slp250
    b    .L_wait_ready

    /* Restore ALL retained .app hooks immediately:
     *   1. Unconditional 7-site table: op66, TSK4302, 4 DPROBE sites, FWERR
     *   2. Conditional 3-site table: 2 PLANE sites + legacy VOTE probe
     *   3. Active DMOV DFS hook descriptor at S5II_DMOV_CAVE_VA + 0x140 */
.L_clean_retained:
    adr  x10, .L_restore_tbl
    mov  w8, #7
    bl   .L_rest_pairs

    /* 2. Conditional 3-site table: (addr_lo, expected_patch, stock_word) */
    adr  x10, .L_cond_tbl
    mov  w8, #3
.L_cond_loop:
    ldp  w9, w12, [x10], #8
    ldr  w11, [x10], #4
    orr  x13, x25, x9
    ldr  w0, [x13]
    cmp  w0, w12
    b.ne .L_cond_next
    str  w11, [x13]
    dc   cvac, x13
.L_cond_next:
    subs w8, w8, #1
    b.ne .L_cond_loop

    /* 3. DMOV DFS hooks (descriptor written by kern_movie.c at +0x140):
     *    u32 magic ("DMOV"=0x564F4D44), u32 count (1..20), pairs (addr_lo, stock). */
    ldr  w9, .L_dmov_cave_lo
    orr  x10, x25, x9
    add  x10, x10, #0x140
    ldp  w0, w8, [x10], #8
    ldr  w1, .L_dmov_magic
    cmp  w0, w1
    b.ne .L_clean_flush
    sub  w1, w8, #1
    cmp  w1, #20
    b.hs .L_clean_flush
    bl   .L_rest_pairs

.L_clean_flush:
    bl   .L_ic_flush

    /* Drain 250 ms for any in-flight hook call to finish, then wipe all cave
     * trampolines/tails (TSK4302, DPROBE, FWERR +4..+12, VOTE cave, DMOV). */
    bl   .L_slp250

    add  x10, x22, #0x270       /* TSK4302 tramp */
    bl   .L_z16
    add  x10, x22, #0x230       /* DPROBE tramp */
    bl   .L_z16
    ldr  w9,  .L_fwerr_lo
    orr  x10, x25, x9
    str  wzr, [x10, #4]
    str  xzr, [x10, #8]
    dc   cvac, x10
    ldr  w9,  .L_dmov_cave_lo
    orr  x10, x25, x9
    add  x10, x10, #0xE00       /* VOTE cave (0x11CB2B200) */
    bl   .L_z16
    sub  x10, x10, #0xE00       /* DMOV cave (0x11CB2A400) */
    mov  w8, #32                /* 512 B: 20 DMOV tramps (320 B) + descriptor (168 B) */
.L_dmov_wipe:
    bl   .L_z16
    add  x10, x10, #16
    subs w8, w8, #1
    b.ne .L_dmov_wipe
    bl   .L_ic_flush

    /* Locked-out prior crash: all hooks are clean stock, park immediately. */
    cmp  w26, #5
    b.eq .L_park

    /* Settle (6 x 250 ms = 1.5 s) then wait up to 24 x 250 ms for vol_A != 0.
     * Do NOT sample evm_usbif (0x1160B8850) before settle + vol_A != 0: on warm
     * resume right after Service Mode, 0x1160B8850 can still hold stale 2 from
     * LPDDR4 self-refresh until app_start clears .bss! USB is checked in .L_attempt
     * right before touching TSK4302 and again inside .L_warm_osal & lantern_main. */
    mov  w21, #30
.L_settle_vol:
    bl   .L_slp250
    cmp  w21, #24
    b.hi .L_sv_next
    ldr  x0, [x24]
    cbnz x0, .L_ready
.L_sv_next:
    subs w21, w21, #1
    b.ne .L_settle_vol
    b    .L_park

.L_ready:
    mov  w21, #8
.L_attempt:
    bl   .L_usb_busy
    cbnz w0, .L_park
    ldr  w0, [x23]
    ldr  w1, .L_sitea_stock
    cmp  w0, w1
    b.ne .L_park
    mov  w0, #6
    str  w0, [x19, #0x5F0]

    /* Write 16-byte trampoline at 0x1_1FCF_0270 -> .L_warm_osal */
    add  x10, x22, #0x270
    ldr  x11, .L_tramp_head
    adr  x13, .L_warm_osal
    stp  x11, x13, [x10]
    dc   cvac, x10
    dsb  ish

    /* Patch TSK4302 siteA (0x1_1D0A_BA10) -> bl 0x1_1FCF_0270 (0x94B11218) */
    ldr  w11, .L_bl_tramp
    str  w11, [x23]
    dc   cvac, x23
    bl   .L_ic_flush

    /* Wait 1500 ms (6 x 250 ms) for TSK4302 to fire one-shot loader */
    mov  w25, #6
.L_wait_fire:
    bl   .L_slp250
    ldr  w0, [x19, #0x5F0]
    cmp  w0, #6
    b.ne .L_check_res
    subs w25, w25, #1
    b.ne .L_wait_fire
    /* Cancel ONLY an unclaimed callback. Never clear a live hook. */
    mov  w0, #3
    bl   .L_claim
    cbnz w0, .L_sleep_forever
    ldr  w11, .L_sitea_stock
    str  w11, [x23]
    dc   cvac, x23
    bl   .L_ic_flush
    bl   .L_slp250
    add  x10, x22, #0x270
    bl   .L_z16
    dsb  ish
    b    .L_park

.L_check_res:
    cmp  w0, #3
    b.ne .L_sleep_forever
    subs w21, w21, #1
    b.eq .L_park
    bl   .L_slp250
    b    .L_attempt

.L_park:
    cmp  w26, #5
    mov  w0, #2
    csel w0, w26, w0, eq
    bl   .L_pub_st
.L_sleep_forever:
    ldp  x25, x26, [sp, #64]
    ldp  x23, x24, [sp, #48]
    ldp  x21, x22, [sp, #32]
    ldp  x19, x20, [sp, #16]
    ldp  x29, x30, [sp], #80
    mov  w0, #-1
    ldr  x16, .L_osal_slp_tsk
    br   x16

/* Restore w8 pairs of (u32 addr_lo, u32 stock_word) at [x10] with x25=0x1_0000_0000. */
.L_rest_pairs:
    ldp  w9, w11, [x10], #8
    orr  x12, x25, x9
    str  w11, [x12]
    dc   cvac, x12
    subs w8, w8, #1
    b.ne .L_rest_pairs
    ret

.L_z16:
    stp  xzr, xzr, [x10]
    dc   cvac, x10
    ret

.L_slp250:
    mov  w0, #250
    br   x20

.L_ic_flush:
    dsb  ish
    ic   ialluis
    dsb  ish
    isb
    ret

/* Publish w0 into [x19 + 0x5F0] and clean to PoC. Preserves x19..x26. */
.L_pub_st:
    str  w0, [x19, #0x5F0]
    add  x10, x19, #0x5F0
    dc   cvac, x10
    dsb  sy
    ret

/* Atomically transition pending (6) -> w0. Return zero only to the winner. */
.L_claim:
    adr  x9, .L_warm_base
    add  x9, x9, #0x5F0
1:  ldaxr w10, [x9]
    cmp  w10, #6
    b.ne 2f
    stlxr w11, w0, [x9]
    cbnz w11, 1b
    dc   cvac, x9
    dsb  sy
    mov  w0, #0
    ret
2:  clrex
    mov  w0, #1
    ret

/* FW 3.7 evm_usbif session state (0x1160B8850) and flag (0x1160B8846).
 * Record last seen (session | (flag << 16)) at [x19 + 0x5F4] for LBLOG/SVCPRB. */
.L_usb_busy:
    ldr  x9, .L_usb_session
    ldr  w0, [x9]
    ldurb w10, [x9, #-10]
    orr  w0, w0, w10, lsl #16
    str  w0, [x19, #0x5F4]
    ret

/* ============================================================================
 * One-shot OSAL loader called from TSK4302 (0x1_1D0A_BA10) via 0x1_1FCF_0270.
 * Restores 0x1_1D0A_BA10 to stock immediately on entry, loads \BULB.TXT into
 * 0x1_F000_0000, and invokes lantern_main(bytes, 0x08650000) (BG + hidden).
 * ============================================================================ */
.global warm_osal_entry
.L_warm_osal:
warm_osal_entry:
    stp  x29, x30, [sp, #-64]!
    stp  x19, x20, [sp, #16]
    stp  x21, x22, [sp, #32]
    stp  x23, x24, [sp, #48]
    mov  x24, x0                /* save TSK4302 msg ptr */
    adr  x19, .L_warm_base      /* x19 = .L_warm_base (for .L_pub_st) */

    mov  w0, #4
    bl   .L_claim
    cbnz w0, .L_return_msg

    /* Immediately restore TSK4302 siteA = 0x97FFFCAC & clear 0x1_1FCF_0270 */
    movz x14, #1, lsl #32
    ldr  w9,  .L_sitea_lo
    orr  x10, x14, x9
    ldr  w11, .L_sitea_stock
    str  w11, [x10]
    dc   cvac, x10
    ldr  w9,  .L_cave_lo
    orr  x20, x14, x9           /* x20 = 0x1_1FCF_0000 (cached cave) */
    add  x10, x20, #0x270
    bl   .L_z16
    bl   .L_ic_flush

    /* Escape hatch: if this is a k19 packet with PLAY (bit 5) held, skip load */
    cbz  x24, .L_do_load
    ldp  w1, w2, [x24, #4]
    movz w3, #0xF001
    movk w3, #0x0011, lsl #16
    cmp  w1, #0x13
    ccmp w2, w3, #0, eq
    b.ne .L_do_load
    ldr  x1, [x24, #16]
    cbz  x1, .L_do_load
    tst  x1, #3
    b.ne .L_do_load
    ldp  w2, w3, [x1, #0]
    orr  w2, w2, w3
    tbnz w2, #5, .L_skip_load

.L_do_load:
    bl   .L_usb_busy
    cbnz w0, .L_skip_load
    /* Use cave +0x210..0x22F for "\\BULB.TXT\0" / "\\BULBX.TXT\0", fh, and bytes-read */
    ldr  x10, .L_path_lo
    str  x10, [x20, #0x210]
#ifdef LB_TARGET_S5IIX
    mov  x10, #0x5458
#else
    mov  x10, #0x54
#endif
    str  x10, [x20, #0x218]
    str  xzr, [x20, #0x220]

    /* DFS_Open(vol_A, &fh, "\\BULB.TXT", 0, 2, NULL) */
    ldr  x23, .L_dfs_open
    ldr  w9,  .L_vol_lo
    orr  x10, x14, x9
    ldr  x0,  [x10]
    cbz  x0,  .L_retry_load
    add  x1,  x20, #0x220
    add  x2,  x20, #0x210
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
    str  wzr, [x20, #0x228]
    ldr  x0,  [x20, #0x220]
    mov  x1,  x21
    movz w2, #0x0010, lsl #16
    movz w10, #0x0030, lsl #16
    sub  w10, w10, w22
    cmp  w10, w2
    csel w2, w10, w2, lo
    add  x3,  x20, #0x228
    mov  w4,  #0
    mov  x5,  #0
    add  x16, x23, #0x2B0       /* DFS_Read */
    blr  x16
    movz w11, #0xA407           /* DFS_EOF: normal end-of-file (may include final bytes) */
    cmp  w0, #0
    ccmp w0, w11, #4, ne
    b.ne .L_rd_fail
    ldr  w10, [x20, #0x228]
    add  x21, x21, x10
    add  w22, w22, w10
    cbnz w0, .L_rd_close
    cbz  w10, .L_rd_close
    bl   .L_usb_busy
    cbnz w0, .L_rd_fail
    cmp  w22, #0x300, lsl #12
    b.lo .L_rd_loop
    b    .L_rd_close
.L_rd_fail:
    mov  w22, #0

.L_rd_close:
    ldr  x0,  [x20, #0x220]
    mov  x1,  #0
    add  x16, x23, #0x180       /* DFS_Close */
    blr  x16
    cbnz w0, .L_skip_load
    cmp  w22, #128
    b.lo .L_skip_load
    bl   .L_usb_busy
    cbnz w0, .L_skip_load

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
    bl   .L_ic_flush

    /* Switch sp to 0x1_F07F_FFF0 and call lantern_main(total, 0x08650000) */
    mov  x21, sp
    add  x10, x16, #0x800, lsl #12
    sub  x10, x10, #16
    mov  sp,  x10
    mov  x0,  x22
    movz x1,  #0x0865, lsl #16
    blr  x16
    mov  sp,  x21

    /* Classify lantern_main() / crt0.S return code:
     *   0xE002 (already running) / 0xE003 (USB busy) -> status 2 (clean skip)
     *   positive int32_t (T-Kernel 2.0 SMP task ID,
     *     e.g. 0x010001FD with domid=1 in [31:24])   -> status 7 (wait shell)
     *   0 / 0xB0AD10AD / negative T-Kernel error     -> status 5 (failed) */
    bic  w10, w0, #1
    movz w11, #0xE002
    cmp  w10, w11
    b.eq .L_skip_load
    cmp  w0, #0
    b.le .L_fail_load
    mov  w0, #7
    b    .L_osal_pub

.L_fail_load:
    mov  w0, #5
    b    .L_osal_pub

.L_skip_load:
    mov  w0, #2
    b    .L_osal_pub

.L_retry_load:
    mov  w0, #3

.L_osal_pub:
    bl   .L_pub_st
.L_return_msg:
    mov  x0,  x24
    ldp  x23, x24, [sp, #48]
    ldp  x21, x22, [sp, #32]
    ldp  x19, x20, [sp, #16]
    ldp  x29, x30, [sp], #64
    ldr  x16, .L_tsk4302_orig
    br   x16

.balign 8
#ifdef LB_TARGET_S5IIX
.L_usb_session:   .quad 0x1160BE5E0
.L_osal_slp_tsk:  .quad 0x10F93CDF0
.L_dfs_open:      .quad 0x11CF35F90
.L_tsk4302_orig:  .quad 0x11D0B9E00
.L_tramp_head:    .word 0x58000050, 0xD61F0200
.L_path_lo:       .ascii "\\BULBX.T"
.L_tk_slp_lo:     .word 0x0F959CE0
.L_cave_lo:       .word 0x1FC16400
.L_vol_lo:        .word 0x15D48B78
.L_dmov_cave_lo:  .word 0x1CB2A400
.L_dmov_magic:    .word 0x564F4D44
.L_op66_armed:    .word 0x17FC99AC
.L_bl_tramp:      .word 0x94AD6EC8
.L_cond_tbl:
    .word 0x1F04DC24, 0x321E0262, 0x2A1303E2  /* PLANE site 0 */
    .word 0x1EF37C6C, 0x321E0262, 0x2A1303E2  /* PLANE site 1 */
    .word 0x1CE36C60, 0x17F3D168, 0xA9BD53F3  /* legacy VOTE probe */
.L_restore_tbl:
.L_op66_lo:       .word 0x1FCEFD50
.L_op66_stock:    .word 0xAA0003E4  /* op66 */
.L_sitea_lo:      .word 0x1D0BAB50
.L_sitea_stock:   .word 0x97FFFCAC  /* TSK4302 siteA */
    .word 0x1DA5A1F0, 0x940014A8    /* DPROBE site 0 */
    .word 0x1DA6D370, 0x97FFC848    /* DPROBE site 1 */
    .word 0x1DA5A1D4, 0x94001503    /* DPROBE site 2 */
    .word 0x1DA6D384, 0x97FFC897    /* DPROBE site 3 */
.L_fwerr_lo:      .word 0x1D3C1440
    .word 0xD65F03C0                /* FWERR ret */
#else
.L_usb_session:   .quad 0x1160B8850
.L_osal_slp_tsk:  .quad 0x10F93CDF0
.L_dfs_open:      .quad 0x11CF325D0
.L_tsk4302_orig:  .quad 0x11D0AACC0
.L_tramp_head:    .word 0x58000050, 0xD61F0200
.L_path_lo:       .ascii "\\BULB.TX"
.L_tk_slp_lo:     .word 0x0F959CE0
.L_cave_lo:       .word 0x1FCF0000
.L_vol_lo:        .word 0x15D48A38
.L_dmov_cave_lo:  .word 0x1CB2A400
.L_dmov_magic:    .word 0x564F4D44
.L_op66_armed:    .word 0x17FFFF4C
.L_bl_tramp:      .word 0x94B11218
.L_cond_tbl:
    .word 0x1F051174, 0x321E0262, 0x2A1303E2  /* PLANE site 0 */
    .word 0x1EF386EC, 0x321E0262, 0x2A1303E2  /* PLANE site 1 */
    .word 0x1CE2F6C0, 0x17F3EED0, 0xA9BD53F3  /* legacy VOTE probe */
.L_restore_tbl:
.L_op66_lo:       .word 0x1FCF02D0
.L_op66_stock:    .word 0xAA0003E4  /* op66 */
.L_sitea_lo:      .word 0x1D0ABA10
.L_sitea_stock:   .word 0x97FFFCAC  /* TSK4302 siteA */
    .word 0x1DA3B7D0, 0x940014A8    /* DPROBE site 0 */
    .word 0x1DA4E950, 0x97FFC848    /* DPROBE site 1 */
    .word 0x1DA3B7B4, 0x94001503    /* DPROBE site 2 */
    .word 0x1DA4E964, 0x97FFC897    /* DPROBE site 3 */
.L_fwerr_lo:      .word 0x1D3B3A20
    .word 0xD65F03C0                /* FWERR ret */
#endif

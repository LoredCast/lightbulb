/*
 * Tail-jumping AArch64 hook wrappers for TSK4302 (0x1_1D0A_B800, Core 2).
 *
 * Called via 16-byte trampolines in cave 0x1_1FCF_0270 / 0x1_1FCF_0280 from:
 *   - Site A: 0x1_1D0A_BA10 (stock: 0x97FFFCAC = bl 0x1_1D0A_ACC0)
 *   - Site B: 0x1_1D0A_BB80 (stock: 0x97F09EBC = bl 0x1_1CCD_3670)
 *
 * Saves x0..x7, x29, x30 (never touches FP/NEON), calls <100 ns lock-free C
 * recorder, restores all registers including original LR (0x1_1D0A_BA14 /
 * 0x1_1D0A_BB84), and tail-jumps directly into the stock firmware target so
 * stock code returns straight to TSK4302 with zero return path in 0x1_C440_xxxx.
 */

.section .text

.global s5ii_hook_tsk4302_in_asm
s5ii_hook_tsk4302_in_asm:
    stp x29, x30, [sp, #-0x50]!
    stp x0,  x1,  [sp, #0x10]
    stp x2,  x3,  [sp, #0x20]
    stp x4,  x5,  [sp, #0x30]
    stp x6,  x7,  [sp, #0x40]
    bl  s5ii_evt_record_in
    ldp x6,  x7,  [sp, #0x40]
    ldp x4,  x5,  [sp, #0x30]
    ldp x2,  x3,  [sp, #0x20]
    ldp x0,  x1,  [sp, #0x10]
    ldp x29, x30, [sp], #0x50
    ldr x16, .L_orig_in
    br  x16

.global s5ii_hook_tsk4302_out_asm
s5ii_hook_tsk4302_out_asm:
    stp x29, x30, [sp, #-0x50]!
    stp x0,  x1,  [sp, #0x10]
    stp x2,  x3,  [sp, #0x20]
    stp x4,  x5,  [sp, #0x30]
    stp x6,  x7,  [sp, #0x40]
    bl  s5ii_evt_record_out
    ldp x6,  x7,  [sp, #0x40]
    ldp x4,  x5,  [sp, #0x30]
    ldp x2,  x3,  [sp, #0x20]
    ldp x0,  x1,  [sp, #0x10]
    ldp x29, x30, [sp], #0x50
    ldr x16, .L_orig_out
    br  x16

.balign 8
.L_orig_in:  .quad 0x11D0AACC0
.L_orig_out: .quad 0x11CCD3670

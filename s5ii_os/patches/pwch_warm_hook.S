/*
 * Warm-switch PWCH sampler hook.
 *
 * Installed in Service Mode via the op-0x66 cave.  Patches the two proven
 * TSK4302 call sites to branch into a small sampler that records PWCH0 /
 * P2M0 state into a ring page at 0x1_C8C0_E000.  No sensor/PWCH writes.
 *
 * Cave layout:
 *   0x000 installer (this payload, entered by op 0x66)
 *   0x130 hook entry + common body (installed in place)
 *   0x2A0 saved x0/x30
 *   0x2C0 installer marker
 */

.macro MOV64 reg, val
    movz \reg, #((\val) & 0xffff)
    movk \reg, #(((\val) >> 16) & 0xffff), lsl #16
    movk \reg, #(((\val) >> 32) & 0xffff), lsl #32
    movk \reg, #(((\val) >> 48) & 0xffff), lsl #48
.endm

.macro MOV32 reg, val
    movz \reg, #((\val) & 0xffff)
    movk \reg, #(((\val) >> 16) & 0xffff), lsl #16
.endm

.section .text
.global payload
payload:
    /* Restore the stock op 0x66 handler. */
    MOV64 x9, 0x11FCF02D0
    movz w10, #0x03E4
    movk w10, #0xAA00, lsl #16
    str  w10, [x9]
    dc   cvac, x9
    dsb  sy
    ic   iallu
    dsb  sy
    isb

    /* Save handler x0/x30 in the cave. */
    MOV64 x9, 0x41FCF0000
    str  x0, [x9, #0x2A0]
    str  x30, [x9, #0x2A8]

    /* Patch TSK4302 site A: bl 0x1FCF0130. */
    MOV64 x10, 0x11D0ABA10
    MOV64 x11, 0x94B111C8
    str  w11, [x10]
    dc   cvac, x10

    /* Patch TSK4302 site B: bl 0x1FCF0130. */
    MOV64 x10, 0x11D0ABB80
    MOV64 x11, 0x94B1116C
    str  w11, [x10]
    dc   cvac, x10

    /* Make the hook visible. */
    MOV64 x10, 0x11FCF0130
    dc   cvac, x10
    dsb  sy
    ic   iallu
    dsb  sy
    isb

    /* Marker. */
    MOV64 x9, 0x41FCF0000
    MOV64 x10, 0x50574152
    str  w10, [x9, #0x2C0]

    /* Return through the stock handler tail. */
    ldr  x4, [x9, #0x2A0]
    ldr  x30, [x9, #0x2A8]
    MOV64 x11, 0x11FCF02D4
    br   x11

/* ------------------------------------------------------------------ */
/* Hook blob, installed at 0x1FCF0130.                                 */
/* ------------------------------------------------------------------ */
.org 0x130
.global hook_blob
hook_blob:
    /* x30 is the return address: 0x1D0ABA14 (site A) or 0x1D0ABB84 (B). */
    MOV64 x16, 0x11D0AACC0
    MOV64 x17, 0x11D0ABB84
    cmp  x30, x17
    b.ne hook_body
    MOV64 x16, 0x11CCD3670

hook_body:
    stp  x29, x30, [sp, #-0x60]!
    stp  x0,  x1,  [sp, #0x10]
    stp  x2,  x3,  [sp, #0x20]
    stp  x4,  x5,  [sp, #0x30]
    stp  x6,  x7,  [sp, #0x40]
    stp  x16, x17, [sp, #0x50]

    /* PWCH0 */
    MOV32 w4, 0x16007000
    ldr  w5, [x4]          /* TRG */
    ldr  w6, [x4, #0x40]   /* PWSAA0 low */
    ldr  w7, [x4, #0x44]   /* PWSAA0 high */
    ldr  w8, [x4, #0x80]   /* PWLSIZE */

    /* P2M0 */
    MOV32 w9, 0x16006800
    ldr  w10, [x9, #0x58]  /* PTRMVW */
    ldr  w11, [x9, #0x5C]  /* PTRMHW */

    /* Ring page at 0x1_C8C0_F800: [0]=index, entries at +0x10. */
    MOV64 x12, 0x1C8C0F800
    ldr  w13, [x12]
    and  w14, w13, #0x3F
    add  x15, x12, #0x10
    add  x15, x15, x14, lsl #5
    stp  w5, w6, [x15]
    stp  w7, w8, [x15, #8]
    stp  w10, w11, [x15, #16]
    str  w13, [x15, #24]
    add  w13, w13, #1
    str  w13, [x12]
    dc   cvac, x15

    ldp  x16, x17, [sp, #0x50]
    ldp  x6,  x7,  [sp, #0x40]
    ldp  x4,  x5,  [sp, #0x30]
    ldp  x2,  x3,  [sp, #0x20]
    ldp  x0,  x1,  [sp, #0x10]
    ldp  x29, x30, [sp], #0x60
    br   x16

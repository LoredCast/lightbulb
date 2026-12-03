/*
 * Bare-metal AArch64 entry & helpers for S5 II DRAM-resident binary (0x1_C440_0000).
 * Compiled with -mgeneral-regs-only (zero FP/NEON register touches).
 */

.section .text.boot, "ax"
.global _start
_start:
    stp  x29, x30, [sp, #-32]!
    mov  x29, sp
    stp  x0, x1, [sp, #16]

    /* Zero .bss completely so every re-run starts clean */
    adrp x2, __bss_start
    add  x2, x2, :lo12:__bss_start
    adrp x3, __bss_end
    add  x3, x3, :lo12:__bss_end
1:
    cmp  x2, x3
    b.hs 2f
    str  xzr, [x2], #8
    b    1b
2:
    ldp  x0, x1, [sp, #16]
    bl   s5ii_main

    ldp  x29, x30, [sp], #32
    ret

.section .text, "ax"

/* uint64_t s5ii_cntvct(void) */
.global s5ii_cntvct
s5ii_cntvct:
    mrs  x0, cntvct_el0
    ret

/* void s5ii_dc_ivac_range(uintptr_t addr, size_t len) */
.global s5ii_dc_ivac_range
s5ii_dc_ivac_range:
    cbz  x1, 2f
    add  x2, x0, x1
    bic  x0, x0, #63
1:
    dc   ivac, x0
    add  x0, x0, #64
    cmp  x0, x2
    b.lo 1b
    dsb  sy
2:
    ret

/* void s5ii_dc_cvac_range(uintptr_t addr, size_t len) */
.global s5ii_dc_cvac_range
s5ii_dc_cvac_range:
    cbz  x1, 2f
    add  x2, x0, x1
    bic  x0, x0, #63
1:
    dc   cvac, x0
    add  x0, x0, #64
    cmp  x0, x2
    b.lo 1b
    dsb  sy
2:
    ret

/* int s5ii_setjmp(s5ii_jmp_buf env) */
.global s5ii_setjmp
s5ii_setjmp:
    stp  x19, x20, [x0, #0]
    stp  x21, x22, [x0, #16]
    stp  x23, x24, [x0, #32]
    stp  x25, x26, [x0, #48]
    stp  x27, x28, [x0, #64]
    stp  x29, x30, [x0, #80]
    mov  x1, sp
    str  x1, [x0, #96]
    mov  w0, #0
    ret

/* void s5ii_longjmp(s5ii_jmp_buf env, int val) */
.global s5ii_longjmp
s5ii_longjmp:
    ldp  x19, x20, [x0, #0]
    ldp  x21, x22, [x0, #16]
    ldp  x23, x24, [x0, #32]
    ldp  x25, x26, [x0, #48]
    ldp  x27, x28, [x0, #64]
    ldp  x29, x30, [x0, #80]
    ldr  x2, [x0, #96]
    mov  sp, x2
    cmp  w1, #0
    csinc w0, w1, wzr, ne
    ret

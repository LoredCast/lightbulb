/*
 * One-shot SD dump payload (<= 624 B) for the op 0x66 cave at 0x1_1FCF_0000.
 * Copies one memory range to one new file on the SD card, then returns to the
 * stock handler. Loads nothing from the card, installs no hooks, and writes no
 * memory outside the cave and its own stack frame.
 *
 * Before copying it checks, with the CPU's own address translation (AT S1E1R),
 * that every 4 KiB page of the range is mapped as normal memory. Unmapped pages
 * and device registers are refused without being touched.
 *
 * Cave layout (the host writes parameters through the uncached 0x4_ view):
 *   0x000..0x26F  code
 *   0x270 u64 source address       0x278 u32 length (1 .. 16 MiB)
 *   0x27C u32 magic 'SDMP'         0x280..0x29F path, zero-terminated
 *   0x2C0 u32 done marker 0x44444444   0x2C4 u32 status = step<<16 | rc
 *   0x2C8 u32 bytes written            0x2CC u32 FNV-1a of the data
 * Status steps: 0 ok, 1 open, 2 write, 3 close, 4 page not normal memory,
 *               5 bad parameters.
 *
 * Stack frame (cached normal memory): saved registers, path copy, file handle,
 * write counter.  x29/x30 and x19-x24 are preserved; x1-x18 are free, as in
 * the loader payload.
 */
.section .text
.global payload
payload:
    /* Put the stock op 0x66 instruction back first. */
    ldr  x11, .L_handler_unc
    ldr  w12, .L_handler_word
    str  w12, [x11]
    dsb  sy
    ldr  x13, .L_handler_cached
    dc   ivac, x13               /* drop any stale cached copy of the branch */
    dsb  sy
    ic   iallu
    dsb  sy
    isb

    stp  x29, x30, [sp, #-128]!
    stp  x19, x20, [sp, #16]
    stp  x21, x22, [sp, #32]
    stp  x23, x24, [sp, #48]
    str  x0,  [sp, #64]
    sub  x20, x11, #0x2D0        /* x20 = uncached cave */
    mov  w24, #0                 /* bytes written */
    ldr  w23, .L_fnv_init

    mov  w8, #5
    ldr  w10, [x20, #0x27C]
    ldr  w11, .L_magic
    cmp  w10, w11
    b.ne fail
    ldr  x21, [x20, #0x270]
    ldr  w22, [x20, #0x278]
    sub  w10, w22, #1
    lsr  w10, w10, #24           /* 0 only for 1 .. 16 MiB */
    lsr  x11, x21, #32
    add  x13, x21, x22           /* x13 = end */
    sub  x14, x13, #1
    lsr  x14, x14, #32
    cbnz w10, fail
    cmp  x11, #1
    b.ne fail
    cmp  x14, #1
    b.ne fail

    mov  w8, #4
    and  x9, x21, #~0xFFF
page_loop:
    at   s1e1r, x9
    isb
    mrs  x10, par_el1
    tbnz x10, #0, fail           /* no mapping */
    lsr  x10, x10, #56
    tst  x10, #0xF0              /* device memory */
    b.eq fail
    add  x9, x9, #0x1000
    cmp  x9, x13
    b.lo page_loop

    /* Path copy + zeroed DFS outputs on the stack */
    ldr  x10, [x20, #0x280]      /* single loads only on the uncached view */
    ldr  x11, [x20, #0x288]
    ldr  x12, [x20, #0x290]
    ldr  x14, [x20, #0x298]
    stp  x10, x11, [sp, #72]
    stp  x12, x14, [sp, #88]
    stp  xzr, xzr, [sp, #104]    /* file handle, bytes-written word */

    /* DFS_Open(volume_A, &fh, path, 1, 3, NULL) = create for writing */
    ldr  x10, .L_vol_tbl
    ldr  x0,  [x10]
    add  x1,  sp, #104
    add  x2,  sp, #72
    mov  w3,  #1
    mov  w4,  #3
    mov  x5,  #0
    ldr  x16, .L_dfs_open
    blr  x16
    mov  w8,  #1
    ands w9,  w0, #0xFFFF
    b.ne fail_rc

write_loop:
    sub  w10, w22, w24
    mov  w19, #0x10000           /* 64 KiB per DFS_Write, as in kern_broker.c */
    cmp  w10, w19
    csel w19, w10, w19, lo
    add  x1,  x21, x24
    /* checksum, then write cached lines back to DRAM before the card reads them */
    mov  x9,  x1
    add  x11, x1, x19
    ldr  w12, .L_fnv_prime
1:  ldrb w10, [x9], #1
    eor  w23, w23, w10
    mul  w23, w23, w12
    cmp  x9,  x11
    b.lo 1b
    bic  x9,  x1, #63
2:  dc   cvac, x9
    add  x9,  x9, #64
    cmp  x9,  x11
    b.lo 2b
    dsb  sy
    ldr  x0,  [sp, #104]
    mov  w2,  w19
    add  x3,  sp, #112
    mov  w4,  #0
    mov  x5,  #0
    ldr  x16, .L_dfs_write
    blr  x16
    mov  w8,  #2
    ands w9,  w0, #0xFFFF
    b.ne close_fail
    ldr  w10, [sp, #112]
    mov  w9,  #0xFFFF            /* short write */
    cmp  w10, w19
    b.ne close_fail
    add  w24, w24, w10
    cmp  w24, w22
    b.lo write_loop

    mov  w19, #0                 /* status 0 unless close fails */
    b    close
close_fail:
    orr  w19, w9, w8, lsl #16
close:
    ldr  x0,  [sp, #104]
    mov  x1,  #0
    ldr  x16, .L_dfs_close
    blr  x16
    cbnz w19, store
    ands w9,  w0, #0xFFFF
    b.eq store
    mov  w8,  #3
    orr  w19, w9, w8, lsl #16
    b    store

fail:
    mov  w9, #0
fail_rc:
    orr  w19, w9, w8, lsl #16
store:
    str  w19, [x20, #0x2C4]
    str  w24, [x20, #0x2C8]
    str  w23, [x20, #0x2CC]
    movz w10, #0x4444
    movk w10, #0x4444, lsl #16
    str  w10, [x20, #0x2C0]
    dsb  sy

    ldr  x0,  [sp, #64]
    ldp  x19, x20, [sp, #16]
    ldp  x21, x22, [sp, #32]
    ldp  x23, x24, [sp, #48]
    ldp  x29, x30, [sp], #128
    mov  x4,  x0
    ldr  x11, .L_resume_pc
    br   x11

.balign 8
.L_handler_unc: .quad 0x41FCF02D0
.L_handler_cached: .quad 0x11FCF02D0
.L_vol_tbl:     .quad 0x115D48A38
.L_dfs_open:    .quad 0x11CF325D0
.L_dfs_write:   .quad 0x11CF32A40
.L_dfs_close:   .quad 0x11CF32750
.L_resume_pc:   .quad 0x11FCF02D4
.L_handler_word:.word 0xAA0003E4
.L_fnv_init:    .word 0x811C9DC5
.L_fnv_prime:   .word 0x01000193
.L_magic:       .word 0x504D4453

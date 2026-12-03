/*
 * One-shot port-2 addrconv caller-LR hook.
 *
 * Called via *(void **)0x1_17D23500 from addrconv_dispatch (0x1_0F9546D4)
 * with sp unchanged. On the first master == 0x2E && port == 2 call:
 *   - caller_lr = [sp + 0x40]  (return VA into the DISP port-2 caller)
 *   - x29 (caller frame pointer)
 *   - x2 (fw_addr), [x3] (hw_addr), x3 (outptr)
 *   - master/port, marker
 * then writes 0 to 0x1_17D23500 (self-disarm) and returns.
 *
 * Capture at uncached cave 0x4_1FCF0200:
 *   +0x00 caller_lr
 *   +0x08 x29
 *   +0x10 x2 (fw_addr)
 *   +0x18 [x3] (hw_addr)
 *   +0x20 x3 (outptr)
 *   +0x28 reserved
 *   +0x30 marker 0xC0DE5A5A
 *   +0x38 master/port (u32/u32)
 */

.section .text
.global payload
payload:
    cmp  w0, #0x2E
    b.ne ret_only
    cmp  w1, #2
    b.ne ret_only

    movz x9, #0x0000
    movk x9, #0x1FCF, lsl #16
    movk x9, #0x4, lsl #32

    ldr  x12, [sp, #0x40]
    str  x12, [x9, #0x200]
    str  x29, [x9, #0x208]
    str  x2,  [x9, #0x210]
    cbz  x3, no_hw
    ldr  x13, [x3]
    str  x13, [x9, #0x218]
no_hw:
    str  x3, [x9, #0x220]
    str  w0, [x9, #0x238]
    str  w1, [x9, #0x23C]

    movz w10, #0x5A5A
    movk w10, #0xC0DE, lsl #16
    str  w10, [x9, #0x230]
    dsb  sy

    /* self-disarm */
    movz x11, #0x3500
    movk x11, #0x17D2, lsl #16
    movk x11, #0x1, lsl #32
    str  xzr, [x11]
    dsb  sy

ret_only:
    ret

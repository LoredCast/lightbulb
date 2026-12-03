/*
 * B12 T1e — FHD RAW with master f2=4 (readout class + encoder geometry).
 *
 * Adds one code word to the T1b payload: the 600 Mbps SD speed-class branch
 * at 0x1_1CF8546C is redirected to the "speed gate passed" continuation
 * 0x1_1CF8532C, bypassing the V90 (>89) requirement for this short buffer
 * test.  The card is V30; this is a deliberate safety-gate override and is
 * not a sustained 600 Mbps validation.
 *
 * Everything is volatile DRAM.  Battery pull clears it.
 */

.macro MOV64 reg, val
    movz \reg, #((\val) & 0xffff)
    movk \reg, #(((\val) >> 16) & 0xffff), lsl #16
    movk \reg, #(((\val) >> 32) & 0xffff), lsl #32
    movk \reg, #(((\val) >> 48) & 0xffff), lsl #48
.endm

.section .text
.global payload
payload:
    /* Restore the stock op 0x66 handler before doing anything else. */
    MOV64 x9, 0x11FCF02D0
    movz w10, #0x03E4
    movk w10, #0xAA00, lsl #16
    str  w10, [x9]
    dc   cvac, x9
    dsb  sy
    ic   iallu
    dsb  sy
    isb

    /* Save the handler's x0/x30 in the uncached cave. */
    MOV64 x9, 0x41FCF0000
    str  x0, [x9, #0x2A0]
    str  x30, [x9, #0x2A8]

    /* four-ID reject predicate: 0x243 -> 0x241 (remove 0x0158). */
    MOV64 x10, 0x11D063FCC
    MOV64 x11, 0xD2804821
    str  w11, [x10]
    dc   cvac, x10

    /* P001 sentinel: 0x0000FFFF -> 0xFFFF0158. */
    MOV64 x10, 0x11E75722C
    MOV64 x11, 0xFFFF0158
    str  w11, [x10]
    dc   cvac, x10

    /* UI hidden alternate: 0x81EF/1/1 -> 0x0158/1/1. */
    MOV64 x10, 0x10FA016D8
    MOV64 x11, 0x01010158
    str  w11, [x10]
    dc   cvac, x10

    /* Format buffer slot 0: fmt 0x000B -> 0x0009, vis 4. */
    MOV64 x10, 0x10F9FEF48
    MOV64 x11, 0x00040009
    str  w11, [x10]
    dc   cvac, x10

    /* master 0x0158 f2: 0x0A (5.7K readout class) -> 4 (FHD class). */
    MOV64 x10, 0x10FA52140
    mov  w11, #4
    str  w11, [x10]
    dc   cvac, x10

    /* master 0x0158 w5: 2215 -> 600 Mbps (clears the >799 USB-SSD gate). */
    MOV64 x10, 0x10FA5214C
    mov  w11, #600
    str  w11, [x10]
    dc   cvac, x10

    /* descriptor 0x3B1 bps: 0x840637C0 -> 600,000,000. */
    MOV64 x10, 0x11E6CA8F0
    MOV64 x11, 0x23C34600
    str  w11, [x10]
    dc   cvac, x10

    /* mode row 0x1DC3D1A0: 5728x3024 -> 1920x1080, bps 600M.
     * f3c stays 9 (ProRes RAW); this isolates raster from codec. */
    MOV64 x10, 0x11DC3D1CC
    mov  w11, #1920
    str  w11, [x10]
    dc   cvac, x10
    MOV64 x10, 0x11DC3D1D0
    mov  w11, #1080
    str  w11, [x10]
    dc   cvac, x10
    MOV64 x10, 0x11DC3D1F4
    MOV64 x11, 0x23C34600
    str  w11, [x10]
    dc   cvac, x10

    /* 600M SD speed-class gate: adrp -> b 0x1CF8532C (skip V90 check). */
    MOV64 x10, 0x11CF8546C
    MOV64 x11, 0x17FFFFB0
    str  w11, [x10]
    dc   cvac, x10

    /* Card speed-class struct: report 90/90 so the same gate also passes
     * through the data path if the code patch is not visible to its core. */
    MOV64 x10, 0x115D71B18
    MOV64 x11, 0x005A005A
    str  w11, [x10]
    dc   cvac, x10

    /* Make the patched instruction visible to the instruction fetcher. */
    dsb  sy
    ic   iallu
    dsb  sy
    isb

    /* Completion marker. */
    MOV64 x10, 0x50524150
    str  w10, [x9, #0x2C0]

    /* Return through the stock handler tail: x4 = saved x0. */
    ldr  x4, [x9, #0x2A0]
    ldr  x30, [x9, #0x2A8]
    MOV64 x11, 0x11FCF02D4
    br   x11

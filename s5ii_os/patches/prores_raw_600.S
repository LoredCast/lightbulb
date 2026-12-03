/*
 * B12 T1b — volatile 5.7K ProRes RAW at 600 Mbps (op 0x66 cave payload).
 *
 * T1a exposed stock quality 0x0158, but the recorder's normal-media gate
 * 0x1D064EE0 reads the master record w5 and returns true when Mbps > 799.
 * Its callers require the USB-SSD flag [+0x6BF5] == 1; on this body it is 0,
 * so the SD slots are cleared and the record button does nothing.  T1b lowers
 * the three coherent bitrate fields to 600 Mbps so the gate returns false:
 *
 *   master 0x0158 w5       0x1_0FA5214C  2215 -> 600
 *   descriptor 0x3B1 bps   0x1_1E6CA8F0  2215.0M -> 600,000,000
 *   mode row 0x1DC3D1A0    0x1_1DC3D1F4  2214.9M -> 600,000,000
 *
 * Geometry (5728x3024), f3c=9 (ProRes RAW), and profile 0x42 are unchanged.
 * The four exposure words are re-applied idempotently.
 *
 * All writes are volatile DRAM.  A normal power switch preserves DRAM; a
 * battery pull clears it.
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

    /* mode row 0x1DC3D1A0 bps: 0x840533EB -> 600,000,000. */
    MOV64 x10, 0x11DC3D1F4
    MOV64 x11, 0x23C34600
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

/*
 * B12 T1a — volatile RAW-quality exposure payload (op 0x66 cave), NO
 * bitrate/raster changes.
 *
 * B12 found that descriptors/quality rows 0x0158..0x0162 are the full 5.7K
 * ProRes family, not ten RAW tiers:
 *
 *   profile 0x42 / master f8=3 f9=2 -> mode f3c=9  -> ProRes RAW   (0x0158, 0x015D, 0x0160)
 *   profile 0x43 / master f8=2 f9=1 -> mode f3c=8  -> ProRes 422 HQ
 *   profile 0x44 / master f8=1 f9=1 -> mode f3c=7  -> ProRes 422
 *
 * The authoritative encoder row for quality 0x0158 is the 0x60-byte record at
 * 0x1_1DC3D1A0: 5728x3024, f3c=9, 2214.933 Mbps.  Master and descriptor
 * bitrates are metadata; the mode row is what the encoder consumes.
 *
 * Therefore the old seven-word patch (master f2 0x0A->4, bitrate 2215->250)
 * did NOT create an FHD/250 Mbps mode: it left the mode row at 5728x3024 /
 * 2215 Mbps.  This payload only exposes stock quality 0x0158 in the ProRes
 * menu and leaves every numeric field stock, so the first test is a coherent
 * 5.7K ProRes RAW encoder-boot proof.
 *
 * Four volatile DRAM changes:
 *   0x1_1D063FCC  four-ID reject predicate: mov x1,#0x243 -> #0x241
 *   0x1_1E75722C  P001 sentinel: 0x0000FFFF -> 0xFFFF0158
 *   0x1_0FA016D8  UI hidden alternate: 0x81EF/1/1 -> 0x0158/1/1
 *   0x1_0F9F_EF48 format buffer: 0b 00 04 00 -> 09 00 04 00 (ProRes menu)
 *
 * No master bitrate, descriptor bitrate, mode-row width/height, or profile is
 * changed.  A normal power cycle clears the patch.  A failed RAW codec boot can
 * hang; battery pull is the recovery.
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

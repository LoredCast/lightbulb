/*
 * T1 volatile ProRes RAW table patch — op 0x66 cave payload.
 *
 * Applies the six RAM changes from INTERNAL_RAW_SD_BUILD_PLAN.md:
 *
 *   0x1_0FA52140  master 0x0158 f2: 0xA -> 4 (FHD)
 *   0x1_0FA5214C  master 0x0158 bitrate: 2215 -> 250 Mbps
 *   0x1_1E6CA8F0  descriptor 0x3B1 bitrate: 0x840637C0 -> 0x0EE6B280
 *   0x1_1D063FCC  four-ID reject predicate: mov x1,#0x243 -> #0x241
 *   0x1_1E75722C  P001 sentinel: 0x0000FFFF -> 0xFFFF0158
 *   0x1_0FA016D8  UI hidden alternate: 0x81EF/1/1 -> 0x0158/1/1
 *   0x1_0F9F_EF48  format buffer: 0b 00 04 00 -> 09 00 04 00
 *
 * All writes are volatile DRAM. The code write needs I-cache invalidation;
 * this payload does it after the stores. The stock op 0x66 handler is restored
 * before the patch, and control returns through 0x1_1FCF02D4 as usual.
 *
 * Cave layout:
 *   0x2A0  saved x0
 *   0x2A8  saved x30
 *   0x2C0  completion marker 0x50524150 ("PARP")
 *
 * Build:
 *   clang --target=aarch64-none-elf -c prores_raw_patch.S -o prores_raw_patch.o
 *   llvm-objcopy -O binary prores_raw_patch.o prores_raw_patch.bin
 *
 * This is a T1 experiment, not a persistent patch. A bad boot of the RAW
 * codec can hang; battery pull is the recovery. Do not run it until the
 * preflight tool reports PASS and the user has approved the run.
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

    /* master 0x0158: raster f2 = 4 (FHD). */
    MOV64 x10, 0x10FA52140
    mov  w11, #4
    str  w11, [x10]
    dc   cvac, x10

    /* master 0x0158: target bitrate = 250 Mbps. */
    MOV64 x10, 0x10FA5214C
    mov  w11, #250
    str  w11, [x10]
    dc   cvac, x10

    /* descriptor 0x3B1: target bitrate = 250,000,000 bps. */
    MOV64 x10, 0x11E6CA8F0
    MOV64 x11, 0x0EE6B280
    str  w11, [x10]
    dc   cvac, x10

    /* P001 sentinel: 0x0000FFFF -> 0xFFFF0158 (low ID + sentinel). */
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

    /* four-ID reject predicate: 0x243 -> 0x241 (remove 0x0158). */
    MOV64 x10, 0x11D063FCC
    MOV64 x11, 0xD2804821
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

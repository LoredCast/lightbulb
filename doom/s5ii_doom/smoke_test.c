/*
 * Tiny (~2 KiB) bare-metal AArch64 C smoke test for the Stage-1 DRAM loader.
 * Linked at 0x1_C440_0000 with crt0.S + linker.ld (same as DOOM.TXT).
 *
 * Verifies:
 *   1. DFS load into 0x1_C440_0000 + dc ivac + ic iallu + 4 MiB stack switch
 *   2. .bss zeroing in crt0.S
 *   3. IWAD header verification at 0x1_C27E_0000
 *   4. 2-second animated CLUT8 test bars on port-2 (720x480), then clean 0xFA restore
 *   5. Uncached telemetry at 0x4_C8C0_F000 (magic=0x50000002) + clean return to op 0x66
 */

#include <stdint.h>
#include <stddef.h>
#include "s5ii_runtime.h"

static uint32_t g_bss_canary[64];

static void fill_bar(uint8_t *base, int y0, int y1, uint8_t color)
{
    for (int y = y0; y < y1; y++) {
        uint8_t *row = base + (size_t)y * S5II_PORT2_PITCH;
        for (int x = 0; x < S5II_PORT2_WIN_W; x++)
            row[x] = color;
        s5ii_dc_cvac_range((uintptr_t)row, S5II_PORT2_WIN_W);
    }
}

uint32_t s5ii_main(uint64_t loaded_bytes, uint64_t param0)
{
    volatile s5ii_telemetry_t *t = (volatile s5ii_telemetry_t *)S5II_TELEMETRY_UNCACHED;
    t->magic       = 0x50000001U;
    t->stage       = 1;
    t->loaded_size = (uint32_t)loaded_bytes;
    t->param0      = (uint32_t)param0;

    /* Verify .bss was zeroed */
    uint32_t bss_sum = 0;
    for (int i = 0; i < 64; i++) bss_sum |= g_bss_canary[i];
    if (bss_sum != 0) {
        t->magic = 0x5000EEEEU;
        t->exit_code = 1;
        return 0xE001U;
    }

    /* Check IWAD header at 0x1_C27E_0000 */
    s5ii_dc_ivac_range(S5II_WAD_BASE, 64);
    const uint8_t *w = (const uint8_t *)S5II_WAD_BASE;
    uint32_t hdr = (uint32_t)w[0] | ((uint32_t)w[1] << 8) |
                   ((uint32_t)w[2] << 16) | ((uint32_t)w[3] << 24);
    uint32_t lumps = (uint32_t)w[4] | ((uint32_t)w[5] << 8) |
                     ((uint32_t)w[6] << 16) | ((uint32_t)w[7] << 24);
    t->wad_size  = hdr;   /* 0x44415749 if IWAD is resident */
    t->num_lumps = lumps;
    t->stage     = 2;

    /* 2-second animated solid-color bars (red 0xFB, green 0x07, yellow 0xF8, white 0xFF) */
    static const uint8_t colors[4] = { 0xFB, 0x07, 0xF8, 0xFF };
    uint64_t start = s5ii_cntvct();
    uint64_t end   = start + 2ULL * S5II_CNTVCT_HZ;
    uint32_t frames = 0;

    while (s5ii_cntvct() < end) {
        uint32_t shift = (frames >> 2) & 3U;
        for (int b = 0; b < S5II_PORT2_NUM_BUFS; b++) {
            uint8_t *base = (uint8_t *)(S5II_PORT2_BASE_A + (uintptr_t)b * S5II_PORT2_BUF_STRIDE);
            fill_bar(base,   0, 120, colors[(0 + shift) & 3U]);
            fill_bar(base, 120, 240, colors[(1 + shift) & 3U]);
            fill_bar(base, 240, 360, colors[(2 + shift) & 3U]);
            fill_bar(base, 360, 480, colors[(3 + shift) & 3U]);
        }
        frames++;
    }

    /* Restore transparent 0xFA */
    for (int b = 0; b < S5II_PORT2_NUM_BUFS; b++) {
        uint8_t *base = (uint8_t *)(S5II_PORT2_BASE_A + (uintptr_t)b * S5II_PORT2_BUF_STRIDE);
        fill_bar(base, 0, S5II_PORT2_WIN_H, S5II_PORT2_TRANSPARENT);
    }

    t->frames     = frames;
    t->elapsed_ms = (uint32_t)((s5ii_cntvct() - start) / S5II_TICKS_PER_MS);
    t->exit_code  = 0;
    t->stage      = 5;
    t->magic      = 0x50000002U;
    return frames;
}

/*
 * Read-only M20V hardware button & rotary-dial scanner (INPUTSCAN.TXT).
 * Linked at 0x1_C440_0000 with crt0.S + linker.ld (drop on SD as \DOOM.TXT).
 *
 * Polls strictly read-only MMIO registers for 8 s (or param0[15:0] seconds):
 *   - 26 Main GPIO PDRs:  0x0D151000..0x0D151064 (proven from pvc_pci_power.ko)
 *   -  8 PMC  GPIO PDRs:  0x0DFFB000..0x0DFFB01C (proven from KEY task)
 *   -  6 Up/Down rotary counters: 0x0E004000 + ch*0x20 (opt-in: param0 bit 0)
 *
 * Output:
 *   - Live color feedback bar at top of port-2 LCD whenever any bit flips
 *   - Full ASCII report + timestamped edge events at 0x4_C8C0_0000 (--peek75 0x1c8c00000 2048)
 *   - Telemetry at 0x4_C8C0_F000 (magic=0x11000002, frames=total_edges)
 */

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "s5ii_runtime.h"

#define MAX_REGS  40
#define MAX_EDGES 48

static const char g_main_ports[S5II_GPIO_MAIN_PORTS] = "0123456789ABCDEFGHJKLMNPRT";

static uint32_t rd32_mmio(uintptr_t addr)
{
    uint32_t v = *(volatile uint32_t *)addr;
    __asm__ volatile("dsb ld" ::: "memory");
    return v;
}

static void draw_top_bar(uint8_t color)
{
    uint8_t rowbuf[S5II_PORT2_WIN_W];
    memset(rowbuf, color, sizeof(rowbuf));
    for (int b = 0; b < S5II_PORT2_NUM_BUFS; b++) {
        uint8_t *base = (uint8_t *)(S5II_PORT2_BASE_A + (uintptr_t)b * S5II_PORT2_BUF_STRIDE);
        for (int y = 0; y < 40; y++) {
            uint8_t *row = base + (size_t)y * S5II_PORT2_PITCH;
            memcpy(row, rowbuf, S5II_PORT2_WIN_W);
            s5ii_dc_cvac_range((uintptr_t)row, S5II_PORT2_WIN_W);
        }
    }
}

uint32_t s5ii_main(uint64_t loaded_bytes, uint64_t param0)
{
    s5ii_libc_init(S5II_HEAP_BASE, S5II_HEAP_SIZE, S5II_LOG_UNCACHED, S5II_LOG_SIZE);
    volatile s5ii_telemetry_t *t = (volatile s5ii_telemetry_t *)S5II_TELEMETRY_UNCACHED;
    t->magic       = 0x11000001U;
    t->stage       = 1;
    t->loaded_size = (uint32_t)loaded_bytes;
    t->param0      = (uint32_t)param0;

    uint32_t dur_sec = (uint32_t)((param0 >> 8) & 0xFFU);
    if (dur_sec == 0) dur_sec = 8;
    if (dur_sec > 30) dur_sec = 30;
    int scan_updown = (int)(param0 & 1U);

    uintptr_t addrs[MAX_REGS];
    uint32_t  base_val[MAX_REGS];
    uint32_t  prev_val[MAX_REGS];
    uint32_t  ever_xor[MAX_REGS];
    int nregs = 0;

    for (int i = 0; i < S5II_GPIO_MAIN_PORTS; i++)
        addrs[nregs++] = S5II_GPIO_MAIN_PDR + (uintptr_t)i * 4U;
    for (int i = 0; i < S5II_GPIO_PMC_PORTS; i++)
        addrs[nregs++] = S5II_GPIO_PMC_PDR + (uintptr_t)i * 4U;
    if (scan_updown) {
        for (int i = 0; i < S5II_UPDOWN_CHANNELS; i++)
            addrs[nregs++] = S5II_UPDOWN_BASE + (uintptr_t)i * 0x20U;
    }

    for (int i = 0; i < nregs; i++) {
        uint32_t v = rd32_mmio(addrs[i]);
        base_val[i] = v;
        prev_val[i] = v;
        ever_xor[i] = 0;
    }

    printf("S5II INPUTSCAN: %d regs, dur=%us, updown=%d\n", nregs, (unsigned)dur_sec, scan_updown);
    draw_top_bar(0x07); /* green = scanning active, press buttons now */

    uint64_t start = s5ii_cntvct();
    uint64_t end   = start + (uint64_t)dur_sec * S5II_CNTVCT_HZ;
    uint32_t edges = 0;

    while (s5ii_cntvct() < end) {
        uint64_t now = s5ii_cntvct();
        uint32_t ms  = (uint32_t)((now - start) / S5II_TICKS_PER_MS);
        int any_change = 0;

        for (int i = 0; i < nregs; i++) {
            uint32_t cur = rd32_mmio(addrs[i]);
            uint32_t diff = cur ^ prev_val[i];
            if (diff != 0) {
                ever_xor[i] |= cur ^ base_val[i];
                if (edges < MAX_EDGES) {
                    printf("  [%4ums] 0x%08x: 0x%08x -> 0x%08x (diff=0x%08x)\n",
                           (unsigned)ms, (unsigned)addrs[i],
                           (unsigned)prev_val[i], (unsigned)cur, (unsigned)diff);
                }
                prev_val[i] = cur;
                edges++;
                any_change = 1;
            }
        }
        if (any_change)
            draw_top_bar((edges & 1U) ? 0xF8 : 0xFB); /* flash yellow/red on change */

        /* 5 ms poll spacing */
        uint64_t next = now + 5ULL * S5II_TICKS_PER_MS;
        while (s5ii_cntvct() < next) {}
    }

    printf("=== SUMMARY (changed regs) ===\n");
    for (int i = 0; i < nregs; i++) {
        if (ever_xor[i] != 0) {
            if (i < S5II_GPIO_MAIN_PORTS) {
                printf("  MAIN P%c (0x%08x): base=0x%08x changed_bits=0x%08x\n",
                       g_main_ports[i], (unsigned)addrs[i],
                       (unsigned)base_val[i], (unsigned)ever_xor[i]);
            } else if (i < S5II_GPIO_MAIN_PORTS + S5II_GPIO_PMC_PORTS) {
                printf("  PMC[%d]  (0x%08x): base=0x%08x changed_bits=0x%08x\n",
                       i - S5II_GPIO_MAIN_PORTS, (unsigned)addrs[i],
                       (unsigned)base_val[i], (unsigned)ever_xor[i]);
            } else {
                printf("  UDCNT%d  (0x%08x): base=0x%08x changed_bits=0x%08x\n",
                       i - S5II_GPIO_MAIN_PORTS - S5II_GPIO_PMC_PORTS,
                       (unsigned)addrs[i], (unsigned)base_val[i], (unsigned)ever_xor[i]);
            }
        }
    }
    printf("TOTAL_EDGES=%u\n", (unsigned)edges);

    draw_top_bar(S5II_PORT2_TRANSPARENT);
    t->frames     = edges;
    t->elapsed_ms = (uint32_t)((s5ii_cntvct() - start) / S5II_TICKS_PER_MS);
    t->log_len    = s5ii_log_length();
    t->exit_code  = 0;
    t->stage      = 5;
    t->magic      = 0x11000002U;
    return edges;
}

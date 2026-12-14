/*
 * Lumix Lightbulb OS — Bare-Metal RTOS USB 3.1 DWC3 + Polling xHCI Host Driver
 * (kernel/kern_usb_xhci.c)
 *
 * Implements Path R (USB-C SSD recording directly from RTOS without needing
 * a Linux helper process). Hardware init and teardown sequences match S5 II
 * FW 3.7 (rtdump.elf 0x11da2e690..0x11da2e858 and 0x11da2e430..0x11da2e4a4)
 * and dwc3-milbeaut.ko bit-for-bit.
 *
 * Safety rules:
 *  - Pure integer AArch64 (zero FP/NEON, zero LSE atomics).
 *  - Controls 5V USB-C VBUS strictly via Milbeaut M20V GPIO8A (gpio234) in
 *    pinctrl@0x0d151000 (exact Linux /etc/init.d/usbvbus_on & usbvbus_off
 *    pin/direction/data sequence), saving and restoring GPIO89/GPIO8A on stop.
 *  - Uses only [LANTERN_IPC_UNCACHED + 0x1000 .. +0x3A000) for DMA rings and
 *    bounce buffers (disjoint from lb_ssd_mailbox_t at +0x0000).
 *  - Polling only (IMAN.IE = 0): never interferes with RTOS GIC interrupts.
 *  - Any init/enumeration failure turns VBUS OFF and tears DWC3/xHCI down cleanly.
 */

#include "lantern_internal.h"
#include "lb_ssd.h"
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>

/* ===================== Milbeaut M20V USB 3.1 Hardware Map ===================== */
#define M20V_CCU_BASE           0x0D150000UL
#define M20V_CCU_CLK20AC        (M20V_CCU_BASE + 0x20ACUL)
#define M20V_CCU_CLK20CC        (M20V_CCU_BASE + 0x20CCUL)

/* Milbeaut M20V pinctrl@0x0d151000 Bank 4 ('8', read-only diagnostic snapshot;
 * GPIO8A is already 1 at boot on S5 II and /etc/init.d/usbvbus_on is an unused EVB script). */
#define M20V_GPIO8_PDR          0x0D151020UL
#define M20V_GPIO8_DDR          0x0D151120UL
#define M20V_GPIO8_EPCR         0x0D151220UL
#define M20V_GPIO8A_BIT         (1U << 10)

/* Stock S5 II FW 3.7 Sub-Micon USB-C Host/VBUS role switch (sub_micon_ctrl_util.c):
 *  - 0x11D3571C0(1) = stock `sethosttrue`: sends cmd 0x0E (stop USB sink/charge)
 *                     then cmd 0x4F(1) (Sub-Micon USB Host / 5V VBUS source ON)
 *  - 0x11D3571C0(0) = stock `sethostfalse`: sends cmd 0x4F(0) (restore Device/Sink)
 * Strictly guarded by 5-instruction anchor verification before ever calling. */
#define S5II_SUBMICON_SETHOST_VA   0x11D3571C0UL
#define S5II_SUBMICON_HOST_FLAG_VA 0x1172B4DEFUL
#define S5II_SUBMICON_ANC0         0xA9BF7BF3U /* stp x19, x30, [sp, #-0x10]! */
#define S5II_SUBMICON_ANC1         0x72001C13U /* ands w19, w0, #0xff */
#define S5II_SUBMICON_ANC3         0x52800040U /* mov w0, #0x2 */
#define S5II_SUBMICON_ANC4         0x97FFF678U /* bl 0x11d354bb0 */
#define S5II_SUBMICON_ANC7         0x17FFFFD5U /* b 0x11d357130 */

#define M20V_USB31_GLUE_BASE    0x1BA00000UL
#define M20V_USB31_RST64        (M20V_USB31_GLUE_BASE + 0x0020UL)
#define M20V_USB31_RST32        (M20V_USB31_GLUE_BASE + 0x0600UL)
#define M20V_USB31_CTL32        (M20V_USB31_GLUE_BASE + 0x0604UL)

#define M20V_USB31_SUBSYS_BASE  0x1BA60000UL
#define M20V_SUBSYS_R10         (M20V_USB31_SUBSYS_BASE + 0x0010UL) /* FW: 0x1ba01028+0x5c000+0x2fe8 */
#define M20V_SUBSYS_R18         (M20V_USB31_SUBSYS_BASE + 0x0018UL) /* FW: +0x2ff0 */
#define M20V_SUBSYS_R20         (M20V_USB31_SUBSYS_BASE + 0x0020UL) /* FW: +0x2ff8 */
#define M20V_SUBSYS_R28         (M20V_USB31_SUBSYS_BASE + 0x0028UL) /* FW: +0x3000 */
#define M20V_SUBSYS_R38         (M20V_USB31_SUBSYS_BASE + 0x0038UL) /* FW: +0x3010 */

#define M20V_XHCI_BASE          0x19880000UL
#define M20V_DWC3_GCTL          (M20V_XHCI_BASE + 0xC110UL)
#define M20V_DWC3_GSTS          (M20V_XHCI_BASE + 0xC118UL)
#define M20V_DWC3_GUSB2PHYCFG   (M20V_XHCI_BASE + 0xC200UL)
#define M20V_DWC3_GUSB3PIPECTL  (M20V_XHCI_BASE + 0xC2C0UL)
#define M20V_DWC3_DCTL          (M20V_XHCI_BASE + 0xC704UL)
#define M20V_DWC3_DSTS          (M20V_XHCI_BASE + 0xC70CUL)

/* ===================== xHCI 1.1 Definitions ===================== */
#define XHCI_TRB_NORMAL         1U
#define XHCI_TRB_SETUP          2U
#define XHCI_TRB_DATA           3U
#define XHCI_TRB_STATUS         4U
#define XHCI_TRB_LINK           6U
#define XHCI_TRB_ENABLE_SLOT    9U
#define XHCI_TRB_DISABLE_SLOT   10U
#define XHCI_TRB_ADDRESS_DEV    11U
#define XHCI_TRB_CONFIG_EP      12U
#define XHCI_TRB_RESET_EP       14U
#define XHCI_TRB_SET_TR_DEQ     16U
#define XHCI_TRB_TRANSFER_EV    32U
#define XHCI_TRB_CMD_COMP_EV    33U
#define XHCI_TRB_PORT_CHG_EV    34U

#define XHCI_CC_SUCCESS         1U
#define XHCI_CC_SHORT_PKT       13U

static unsigned last_bulk_cc;
unsigned kern_xhci_bulk_cc(void) { return last_bulk_cc; }

#define XHCI_RING_TRBS          256U /* 255 usable + 1 Link TRB = 4096 B */

typedef struct __attribute__((packed, aligned(16))) {
    uint64_t param;
    uint32_t status;
    uint32_t ctrl;
} xhci_trb_t;

typedef struct __attribute__((packed, aligned(16))) {
    uint64_t base;
    uint32_t size;
    uint32_t rsvd;
} xhci_erst_entry_t;

/* Fixed DMA pool inside LANTERN_IPC_UNCACHED (+0x1000 .. +0x3A000 = 232 KiB) */
#define XHCI_DMA_OFF_DCBAA      0x01000UL /* 2 KiB */
#define XHCI_DMA_OFF_ERST       0x01800UL /* 1 KiB */
#define XHCI_DMA_OFF_SP_ARR     0x01C00UL /* 1 KiB (up to 128 ptrs) */
#define XHCI_DMA_OFF_CMD_RING   0x02000UL /* 4 KiB */
#define XHCI_DMA_OFF_EV_RING    0x03000UL /* 4 KiB */
#define XHCI_DMA_OFF_IN_CTX     0x04000UL /* 4 KiB */
#define XHCI_DMA_OFF_DEV_CTX    0x05000UL /* 4 KiB */
#define XHCI_DMA_OFF_EP0_RING   0x06000UL /* 4 KiB */
#define XHCI_DMA_OFF_BOUT_RING  0x07000UL /* 4 KiB */
#define XHCI_DMA_OFF_BIN_RING   0x08000UL /* 4 KiB */
#define XHCI_DMA_OFF_CTRL_BUF   0x09000UL /* 4 KiB */
#define XHCI_DMA_OFF_SP_PAGES   0x0A000UL /* 128 KiB (up to 32 x 4 KiB scratchpads) */
#define XHCI_DMA_OFF_BOUNCE     0x2A000UL /* 64 KiB exFAT/sector bounce buffer */
#define XHCI_DMA_BOUNCE_SIZE    0x10000UL
#define XHCI_DMA_END            (XHCI_DMA_OFF_BOUNCE + XHCI_DMA_BOUNCE_SIZE)

_Static_assert(XHCI_DMA_END <= LANTERN_IPC_SIZE, "xHCI DMA layout exceeds LANTERN_IPC_SIZE");

typedef struct {
    volatile xhci_trb_t *trbs;
    uint64_t             pa;
    uint32_t             enq;
    uint8_t              cycle;
    bool                 chained;
} xhci_ring_t;

#ifndef LANTERN_HOST_TEST

static struct {
    bool        hw_up;
    bool        vbus_on;
    bool        submicon_host_set;
    bool        had_clock;  /* USB31 clock was already ON before we mounted (e.g. Service Mode) */
    uintptr_t   cap_base;
    uintptr_t   op_base;
    uintptr_t   rt_base;
    uintptr_t   db_base;
    uint32_t    ctx_sz;     /* 32 or 64 bytes */
    uint8_t     nports;
    uint8_t     slot_id;
    uint8_t     bulk_in_dci;
    uint8_t     bulk_out_dci;
    uint16_t    bulk_in_mps;
    uint16_t    bulk_out_mps;
    xhci_ring_t cmd;
    xhci_ring_t ep0;
    xhci_ring_t bout;
    xhci_ring_t bin;
    volatile xhci_trb_t *ev_trbs;
    uint64_t    ev_pa;
    uint32_t    ev_deq;
    uint8_t     ev_cycle;
} g_xhci;

static inline uint32_t mmio_r32(uintptr_t addr)
{
    uint32_t v = *(volatile uint32_t *)addr;
    __asm__ volatile("dsb ld" ::: "memory");
    return v;
}

static inline void mmio_w32(uintptr_t addr, uint32_t val)
{
    __asm__ volatile("dsb st" ::: "memory");
    *(volatile uint32_t *)addr = val;
    __asm__ volatile("dsb st" ::: "memory");
}

static inline uint64_t mmio_r64(uintptr_t addr)
{
    uint64_t v = *(volatile uint64_t *)addr;
    __asm__ volatile("dsb ld" ::: "memory");
    return v;
}

static inline void mmio_w64(uintptr_t addr, uint64_t val)
{
    __asm__ volatile("dsb st" ::: "memory");
    *(volatile uint64_t *)addr = val;
    __asm__ volatile("dsb st" ::: "memory");
}

static inline void mmio_w64_lo_hi(uintptr_t addr, uint64_t val)
{
    mmio_w32(addr, (uint32_t)(val & 0xFFFFFFFFULL));
    mmio_w32(addr + 4UL, (uint32_t)(val >> 32));
}

static inline uintptr_t dma_va(size_t off)
{
    return (uintptr_t)(LANTERN_IPC_UNCACHED + off);
}

static inline uint64_t dma_pa(size_t off)
{
    /* LANTERN_IPC_UNCACHED = 0x4C8C10000 is identity-mapped to physical RAM PA! */
    return (uint64_t)(LANTERN_IPC_UNCACHED + off);
}

static inline uint64_t buf_to_dma_pa(const void *buf, bool *needs_cache_ops)
{
    uintptr_t va = (uintptr_t)buf;
    if (va >= LANTERN_RING_START && va < LANTERN_RING_END) {
        if (needs_cache_ops) *needs_cache_ops = true;
        return (uint64_t)va + LANTERN_UNCACHED_DELTA;
    }
    /* Already in uncached alias [0x4C27E0000 .. 0x4CDBE0000) */
    if (needs_cache_ops) *needs_cache_ops = false;
    return (uint64_t)va;
}

static void memzero_uncached(uintptr_t addr, size_t len)
{
    volatile uint8_t *p = (volatile uint8_t *)addr;
    for (size_t i = 0; i < len; i++) p[i] = 0U;
    __asm__ volatile("dsb sy" ::: "memory");
}

static void ring_init(xhci_ring_t *r, size_t off)
{
    memzero_uncached(dma_va(off), XHCI_RING_TRBS * sizeof(xhci_trb_t));
    r->trbs  = (volatile xhci_trb_t *)dma_va(off);
    r->pa    = dma_pa(off);
    r->enq   = 0U;
    r->cycle = 1U;
    r->chained = false;
}

static uint64_t ring_push(xhci_ring_t *r, uint64_t param, uint32_t status, uint32_t ctrl_no_cycle)
{
    if (r->enq >= XHCI_RING_TRBS - 1U) {
        /* Write Link TRB at slot 255 wrapping back to slot 0 and toggling cycle bit */
        volatile xhci_trb_t *lnk = &r->trbs[XHCI_RING_TRBS - 1U];
        lnk->param  = r->pa;
        lnk->status = 0U;
        __asm__ volatile("dsb st" ::: "memory");
        /* USB bulk data can span slot 254 and slot 0. Carry CH over
         * the link only for a TD continuing from the preceding slot. */
        lnk->ctrl   = (XHCI_TRB_LINK << 10) | (1U << 1) |
                      (r->chained ? 1U << 4 : 0U) | (uint32_t)r->cycle;
        __asm__ volatile("dsb sy" ::: "memory");
        r->enq    = 0U;
        r->cycle ^= 1U;
    }
    r->chained = (ctrl_no_cycle & (1U << 4)) != 0;
    uint32_t idx = r->enq++;
    volatile xhci_trb_t *t = &r->trbs[idx];
    t->param  = param;
    t->status = status;
    __asm__ volatile("dsb st" ::: "memory");
    t->ctrl   = (ctrl_no_cycle & ~1U) | (uint32_t)r->cycle;
    __asm__ volatile("dsb sy" ::: "memory");
    return r->pa + (uint64_t)idx * sizeof(xhci_trb_t);
}

static void ring_doorbell(uint32_t slot, uint32_t target)
{
    mmio_w32(g_xhci.db_base + (uintptr_t)slot * 4UL, target);
}

static bool poll_event(uint32_t want_type, uint64_t want_trb_pa, uint32_t want_slot, uint32_t want_dci,
                       size_t bulk_bytes, bool sensor_dma, uint32_t timeout_ms, uint32_t *cc_out, uint32_t *rem_out, uint32_t *slot_out)
{
    uint64_t now      = lantern_cntvct();
    uint64_t deadline = now + (uint64_t)timeout_ms * S5II_TICKS_PER_MS;
    /* A 31-byte CBW (~7 us) and 13-byte CSW (~35-275 us) bracket each data transfer.
     * LBSSD runs at pri 117 (above pri-118 encoders) so CBWs & doorbells fire in ~7 us.
     * On USB 3 SS/SSP large bulk transfers (>= 256 KiB, ~1.14 ms on wire), yield 1 tick
     * immediately so all 3 encoder cores and stock tasks run uninterrupted during DMA
     * (locking 5K 2.39:1 HW12P, 4K DCI HW12P, 4K 2.39:1 HW12P & 6K->3K at 24.0 fps
     * with ~488 MB/s sustained SSD throughput and zero CPU starvation). */
    bool ss_link    = (g_xhci.bulk_out_mps >= 1024U);
    bool short_bulk = bulk_bytes && bulk_bytes <= 31U;
    bool hs_large   = (bulk_bytes >= 65536U && !ss_link);
    bool ss_large   = (bulk_bytes >= 262144U && ss_link);
    uint64_t first_sleep_at = now + ((hs_large || ss_large) ? 0ULL :
                                     ((ss_link && short_bulk) ? (6ULL * S5II_TICKS_PER_MS) / 10ULL :
                                     ((ss_link && bulk_bytes >= 65536U) ? (4ULL * S5II_TICKS_PER_MS) / 10ULL :
                                                 S5II_TICKS_PER_MS / (short_bulk ? 4ULL : 12ULL))));
    uint64_t stall_sleep_at = now + (hs_large ? 0ULL :
                                     (ss_large ? (16ULL * S5II_TICKS_PER_MS) / 10ULL :
                                     ((ss_link && short_bulk) ? (6ULL * S5II_TICKS_PER_MS) / 10ULL :
                                                 (12ULL * S5II_TICKS_PER_MS) / 10ULL)));
    /* The native sensor path has no encoder threads. On this path only,
     * allow a 1 MiB transfer (~1.18 ms on the tested drive) to complete
     * within a tick pair. Keep yielding on a delayed or stalled drive. */
    if (sensor_dma && ss_large)
        first_sleep_at = stall_sleep_at = now + 1600ULL * S5II_TICKS_PER_US;
    bool     did_first_sleep = false;
    while (lantern_cntvct() < deadline) {
        volatile xhci_trb_t *ev = &g_xhci.ev_trbs[g_xhci.ev_deq];
        uint32_t ctrl = ev->ctrl;
        __asm__ volatile("dsb ld" ::: "memory");
        if ((ctrl & 1U) == (uint32_t)g_xhci.ev_cycle) {
            uint64_t param  = ev->param;
            uint32_t status = ev->status;
            uint32_t type   = (ctrl >> 10) & 0x3FU;
            uint32_t cc     = (status >> 24) & 0xFFU;
            uint32_t rem    = status & 0xFFFFFFU;
            uint32_t slot   = (ctrl >> 24) & 0xFFU;
            uint32_t ep_id  = (ctrl >> 16) & 0x1FU;

            g_xhci.ev_deq++;
            if (g_xhci.ev_deq >= XHCI_RING_TRBS) {
                g_xhci.ev_deq    = 0U;
                g_xhci.ev_cycle ^= 1U;
            }
            uint64_t erdp = g_xhci.ev_pa + (uint64_t)g_xhci.ev_deq * sizeof(xhci_trb_t);
            mmio_w64_lo_hi(g_xhci.rt_base + 0x38UL, erdp | (1ULL << 3)); /* EHB=1 */

            bool match = (type == want_type);
            if (match && want_trb_pa != 0ULL && param != want_trb_pa) match = false;
            if (match && want_slot != 0U && slot != want_slot) match = false;
            if (match && want_dci != 0U && ep_id != want_dci) match = false;
            if (match) {
                if (cc_out)   *cc_out   = cc;
                if (rem_out)  *rem_out  = rem;
                if (slot_out) *slot_out = slot;
                return true;
            }
            continue;
        }
        uint64_t t = lantern_cntvct();
        if (!did_first_sleep && t >= first_sleep_at) {
            did_first_sleep = true;
            kern_sleep_ms(1);
        } else if (t >= stall_sleep_at) {
            kern_sleep_ms(1);
        } else {
            __asm__ volatile("yield" ::: "memory");
        }
    }
    return false;
}

static int run_cmd(uint64_t param, uint32_t status, uint32_t ctrl_no_cycle,
                   uint32_t *slot_out, uint32_t *cc_out)
{
    uint64_t trb_pa = ring_push(&g_xhci.cmd, param, status, ctrl_no_cycle);
    ring_doorbell(0U, 0U);
    uint32_t cc = 0U, slot = 0U;
    if (!poll_event(XHCI_TRB_CMD_COMP_EV, trb_pa, 0U, 0U, 0, false, 1000U, &cc, NULL, &slot))
        return -110;
    if (slot_out) *slot_out = slot;
    if (cc_out)   *cc_out   = cc;
    return (cc == XHCI_CC_SUCCESS) ? 0 : -5;
}

/* Exact FW 3.7 (0x11da2e690..0x11da2e858) Milbeaut M20V DWC3 + xHCI Host bring-up */
static int dwc3_m20v_hw_init(void)
{
    uint32_t v;
    /* If DWC3 is already clocked and out of reset in Device mode, halt Device DMA
     * cleanly before asserting controller resets so no pending DMA aborts.
     * Note: on M20V CCU 0x0D1520AC, bit 15 is write-enable (reads back 0) and
     * bit 14 is clock-stop status (0 = running, 1 = stopped). */
    uint32_t pre_clk = mmio_r32(M20V_CCU_CLK20AC);
    uint32_t pre_rst = mmio_r32(M20V_USB31_RST32);
    if (((pre_clk & 0x4000U) == 0U) && ((pre_rst & 7U) == 7U)) {
        uint32_t gsts = mmio_r32(M20V_DWC3_GSTS);
        if ((gsts & 3U) == 0U) {
            uint32_t dctl = mmio_r32(M20V_DWC3_DCTL);
            if (dctl & (1U << 31)) {
                mmio_w32(M20V_DWC3_DCTL, dctl & ~(1U << 31));
                for (int i = 0; i < 50; i++) {
                    if (mmio_r32(M20V_DWC3_DSTS) & (1U << 22)) break;
                    kern_sleep_ms(1);
                }
                kern_sleep_ms(5);
            }
        }
    }

    /* 1. CCU clock enable (0x0d1520cc bits [25:24] = 2) */
    v = mmio_r32(M20V_CCU_CLK20CC);
    v = (v & ~(3U << 24)) | (2U << 24);
    mmio_w32(M20V_CCU_CLK20CC, v);

    /* 2. Assert USB31 resets */
    uint64_t r64 = mmio_r64(M20V_USB31_RST64);
    mmio_w64(M20V_USB31_RST64, r64 & ~1ULL);
    v = mmio_r32(M20V_USB31_RST32);
    mmio_w32(M20V_USB31_RST32, v & ~4U);
    v = mmio_r32(M20V_USB31_RST32);
    mmio_w32(M20V_USB31_RST32, v & ~2U);
    v = mmio_r32(M20V_USB31_RST32);
    mmio_w32(M20V_USB31_RST32, v & ~1U);

    /* 3. Glue control clocks/enable (matches FW 3.7 0x11da2e6f0..0x11da2e71c;
     *    bit 17 is latched in step 9 after HCRST). */
    v = mmio_r32(M20V_USB31_CTL32);
    mmio_w32(M20V_USB31_CTL32, v | 0x02000000U);
    v = mmio_r32(M20V_USB31_CTL32);
    mmio_w32(M20V_USB31_CTL32, v | 0x01000000U);
    v = mmio_r32(M20V_USB31_CTL32);
    mmio_w32(M20V_USB31_CTL32, v | 2U);
    v = mmio_r32(M20V_USB31_CTL32);
    mmio_w32(M20V_USB31_CTL32, v | 1U);

    /* 4. CCU clock enable (0x0d1520ac bits [15:14] = 2) */
    v = mmio_r32(M20V_CCU_CLK20AC);
    v = (v & ~(3U << 14)) | (2U << 14);
    mmio_w32(M20V_CCU_CLK20AC, v);

    /* 5. reg-subsys (0x1ba60000) PHY & Host-mode configuration */
    v = mmio_r32(M20V_SUBSYS_R20);
    v = (v & ~(0xFFFFU << 15)) | (0x1FU << 15);
    mmio_w32(M20V_SUBSYS_R20, v);

    v = mmio_r32(M20V_SUBSYS_R28);
    v = (v & ~(0xFFU << 9)) | (0x34U << 9);
    mmio_w32(M20V_SUBSYS_R28, v);

    v = mmio_r32(M20V_SUBSYS_R38);
    v = (v & ~(0x1FU << 18)) | (0x11U << 18);
    mmio_w32(M20V_SUBSYS_R38, v);
    v = mmio_r32(M20V_SUBSYS_R38);
    mmio_w32(M20V_SUBSYS_R38, v & ~0x08000000U);

    v = mmio_r32(M20V_SUBSYS_R18);
    mmio_w32(M20V_SUBSYS_R18, v | 0x400U);

    v = mmio_r32(M20V_SUBSYS_R10);
    mmio_w32(M20V_SUBSYS_R10, v | 0x3C000U); /* HOST MODE */

    /* 6. Deassert USB31 resets */
    v = mmio_r32(M20V_USB31_RST32);
    mmio_w32(M20V_USB31_RST32, v | 4U);
    v = mmio_r32(M20V_USB31_RST32);
    mmio_w32(M20V_USB31_RST32, v | 2U);
    v = mmio_r32(M20V_USB31_RST32);
    mmio_w32(M20V_USB31_RST32, v | 1U);
    r64 = mmio_r64(M20V_USB31_RST64);
    mmio_w64(M20V_USB31_RST64, r64 | 1ULL);

    /* 7. DWC3 CoreSoftReset + PHY active + PRTCAPDIR = HOST (1) */
    v = mmio_r32(M20V_DWC3_GCTL);
    mmio_w32(M20V_DWC3_GCTL, v | 0x800U);
    kern_sleep_ms(10);
    v = mmio_r32(M20V_DWC3_GCTL);
    mmio_w32(M20V_DWC3_GCTL, v & ~0x800U);
    kern_sleep_ms(2);

    v = mmio_r32(M20V_DWC3_GUSB2PHYCFG);
    mmio_w32(M20V_DWC3_GUSB2PHYCFG, v & ~(1U << 6)); /* clear SUSPHY */
    v = mmio_r32(M20V_DWC3_GUSB3PIPECTL);
    mmio_w32(M20V_DWC3_GUSB3PIPECTL, v & ~(1U << 17)); /* clear SUSPENDENABLE */

    v = mmio_r32(M20V_DWC3_GCTL);
    v = (v & ~(3U << 12)) | (1U << 12); /* PRTCAPDIR = 1 (Host) */
    mmio_w32(M20V_DWC3_GCTL, v);

    /* 8. xHCI Host Controller Reset (HCRST) */
    uint32_t cap0 = mmio_r32(M20V_XHCI_BASE + 0x00UL);
    uint32_t caplen = cap0 & 0xFFU;
    if (caplen < 0x20U || caplen > 0x80U) return -19;
    uintptr_t op = M20V_XHCI_BASE + (uintptr_t)caplen;

    v = mmio_r32(op + 0x00UL);
    if (v & 1U) {
        mmio_w32(op + 0x00UL, v & ~1U);
        for (int i = 0; i < 50; i++) {
            if (mmio_r32(op + 0x04UL) & 1U) break;
            kern_sleep_ms(1);
        }
    }
    mmio_w32(op + 0x00UL, mmio_r32(op + 0x00UL) | 2U); /* HCRST */
    bool rst_ok = false;
    for (int i = 0; i < 200; i++) {
        if ((mmio_r32(op + 0x00UL) & 2U) == 0U && (mmio_r32(op + 0x04UL) & (1U << 11)) == 0U) {
            rst_ok = true;
            break;
        }
        kern_sleep_ms(1);
    }
    if (!rst_ok) return -110;

    /* 9. Post-reset glue latch (0x1ba00604 bit 17) */
    v = mmio_r32(M20V_USB31_CTL32);
    if ((v & 0x20000U) == 0U) mmio_w32(M20V_USB31_CTL32, v | 0x20000U);
    return 0;
}

static bool submicon_sethost_anchor_ok(void)
{
    const volatile uint32_t *p = (const volatile uint32_t *)(uintptr_t)S5II_SUBMICON_SETHOST_VA;
    return p[0] == S5II_SUBMICON_ANC0 &&
           p[1] == S5II_SUBMICON_ANC1 &&
           p[3] == S5II_SUBMICON_ANC3 &&
           p[4] == S5II_SUBMICON_ANC4 &&
           p[7] == S5II_SUBMICON_ANC7;
}

/* Switch USB-C Host / 5V VBUS via Panasonic's stock Sub-Micon API (0x11D3571C0),
 * strictly anchor-verified and always restored to Device/Sink on unmount/error. */
static void dwc3_m20v_vbus_set(bool on, lb_usb_dev_info_t *info)
{
    typedef void (*submicon_sethost_fn_t)(uint8_t enable);
    if (on) {
        bool anc = submicon_sethost_anchor_ok();
        uint8_t pre_host = anc ? *(const volatile uint8_t *)(uintptr_t)S5II_SUBMICON_HOST_FLAG_VA : 0U;
        if (info) {
            info->vbus_pdr_pre       = mmio_r32(M20V_GPIO8_PDR);
            info->vbus_ddr           = mmio_r32(M20V_GPIO8_DDR);
            info->vbus_epcr          = mmio_r32(M20V_GPIO8_EPCR);
            info->submicon_anchor_ok = anc ? 1U : 0U;
            info->submicon_host_pre  = pre_host;
        }
        if (anc) {
            ((submicon_sethost_fn_t)(uintptr_t)S5II_SUBMICON_SETHOST_VA)(1U);
            g_xhci.submicon_host_set = true;
            g_xhci.vbus_on           = true;
            kern_sleep_ms(350); /* Allow Sub-Micon UART 0x0E + 0x4F(1) & 5V VBUS rail to settle */
        }
        if (info) {
            info->vbus_pdr_post      = mmio_r32(M20V_GPIO8_PDR);
            info->submicon_host_post = anc ? *(const volatile uint8_t *)(uintptr_t)S5II_SUBMICON_HOST_FLAG_VA : 0U;
        }
    } else if (g_xhci.submicon_host_set || g_xhci.vbus_on) {
        if (g_xhci.submicon_host_set && submicon_sethost_anchor_ok()) {
            ((submicon_sethost_fn_t)(uintptr_t)S5II_SUBMICON_SETHOST_VA)(0U);
        }
        g_xhci.submicon_host_set = false;
        g_xhci.vbus_on           = false;
    }
}

/* Exact FW 3.7 (0x11da2e430..0x11da2e4a4) DWC3/xHCI clean teardown */
static void dwc3_m20v_hw_teardown(void)
{
    /* Stop host DMA while the controller is still owned and clocked.
     * Returning the port to the stock USB task can change its power state. */
    if (g_xhci.op_base) {
        uint32_t cmd = mmio_r32(g_xhci.op_base + 0x00UL);
        if (cmd & 1U) {
            mmio_w32(g_xhci.op_base + 0x00UL, cmd & ~1U);
            for (int i = 0; i < 50; i++) {
                if (mmio_r32(g_xhci.op_base + 0x04UL) & 1U) break;
                kern_sleep_ms(1);
            }
        }
    }
    if (g_xhci.had_clock) {
        /* Stock USB already had the USB31 clock ON before mount (e.g. Service Mode
         * session after unplugging the PC). Never clock-gate CLK20AC or hold DWC3
         * in reset while a stock USB task may still poll it — instead return DWC3
         * to Device mode cleanly and hand the USB-C port back to the Sub-Micon. */
        uint32_t gctl = mmio_r32(M20V_DWC3_GCTL);
        gctl = (gctl & ~(3U << 12)) | (2U << 12); /* PRTCAPDIR = 2 (Device) */
        mmio_w32(M20V_DWC3_GCTL, gctl);
        uint32_t sub = mmio_r32(M20V_SUBSYS_R10);
        mmio_w32(M20V_SUBSYS_R10, sub & ~0x3C000U);
    } else {
        uint32_t v;
        v = mmio_r32(M20V_USB31_CTL32); mmio_w32(M20V_USB31_CTL32, v & ~0x02000000U);
        v = mmio_r32(M20V_USB31_CTL32); mmio_w32(M20V_USB31_CTL32, v & ~0x01000000U);
        v = mmio_r32(M20V_USB31_CTL32); mmio_w32(M20V_USB31_CTL32, v & ~2U);
        v = mmio_r32(M20V_USB31_CTL32); mmio_w32(M20V_USB31_CTL32, v & ~1U);

        v = mmio_r32(M20V_USB31_RST32); mmio_w32(M20V_USB31_RST32, v & ~1U);
        v = mmio_r32(M20V_USB31_RST32); mmio_w32(M20V_USB31_RST32, v & ~2U);
        v = mmio_r32(M20V_USB31_RST32); mmio_w32(M20V_USB31_RST32, v & ~4U);

        v = mmio_r32(M20V_CCU_CLK20AC);
        mmio_w32(M20V_CCU_CLK20AC, v | 0xC000U);
    }
    /* Last operation. Do not access any controller register after handoff. */
    dwc3_m20v_vbus_set(false, NULL);
}

void kern_xhci_stop(void)
{
    if (g_xhci.hw_up) {
        dwc3_m20v_hw_teardown();
    }
    memset(&g_xhci, 0, sizeof(g_xhci));
}

bool kern_xhci_is_up(void)
{
    return g_xhci.hw_up;
}

void *kern_xhci_bounce_buf(size_t *cap_out)
{
    if (cap_out) *cap_out = XHCI_DMA_BOUNCE_SIZE;
    return (void *)dma_va(XHCI_DMA_OFF_BOUNCE);
}

int kern_xhci_control_xfer(uint8_t bmReqType, uint8_t bReq, uint16_t wVal, uint16_t wIdx,
                           void *buf, uint16_t wLen, bool dir_in)
{
    if (!g_xhci.hw_up || g_xhci.slot_id == 0U || wLen > 4096U) return -22;

    volatile uint8_t *cbuf = (volatile uint8_t *)dma_va(XHCI_DMA_OFF_CTRL_BUF);
    uint64_t cbuf_pa = dma_pa(XHCI_DMA_OFF_CTRL_BUF);
    if (!dir_in && buf && wLen > 0U) {
        const uint8_t *src = (const uint8_t *)buf;
        for (uint16_t i = 0; i < wLen; i++) cbuf[i] = src[i];
        __asm__ volatile("dsb sy" ::: "memory");
    }

    uint64_t setup_pkt = (uint64_t)bmReqType
                       | ((uint64_t)bReq << 8)
                       | ((uint64_t)wVal << 16)
                       | ((uint64_t)wIdx << 32)
                       | ((uint64_t)wLen << 48);
    uint32_t trt = (wLen == 0U) ? 0U : (dir_in ? 3U : 2U);
    ring_push(&g_xhci.ep0, setup_pkt, 8U,
              (XHCI_TRB_SETUP << 10) | (1U << 6) /* IDT */ | (trt << 16));

    if (wLen > 0U) {
        ring_push(&g_xhci.ep0, cbuf_pa, (uint32_t)wLen,
                  (XHCI_TRB_DATA << 10) | (dir_in ? (1U << 16) : 0U));
    }

    uint32_t stat_dir = (wLen > 0U && dir_in) ? 0U : (1U << 16);
    uint64_t stat_pa = ring_push(&g_xhci.ep0, 0ULL, 0U,
                                 (XHCI_TRB_STATUS << 10) | (1U << 5) /* IOC */ | stat_dir);
    ring_doorbell(g_xhci.slot_id, 1U); /* DCI 1 = EP0 */

    uint32_t cc = 0U;
    if (!poll_event(XHCI_TRB_TRANSFER_EV, stat_pa, g_xhci.slot_id, 1U, 0, false, 1500U, &cc, NULL, NULL))
        return -110;
    if (cc != XHCI_CC_SUCCESS && cc != XHCI_CC_SHORT_PKT)
        return -5;

    if (dir_in && buf && wLen > 0U) {
        __asm__ volatile("dsb ld" ::: "memory");
        uint8_t *dst = (uint8_t *)buf;
        for (uint16_t i = 0; i < wLen; i++) dst[i] = cbuf[i];
    }
    return 0;
}

int kern_xhci_bulk_xfer(bool dir_in, void *buf, size_t len, size_t *actual_out, uint32_t timeout_ms)
{
    last_bulk_cc = 0;
    if (actual_out) *actual_out = 0U;
    if (!g_xhci.hw_up || g_xhci.slot_id == 0U || !buf || len == 0U) return -22;

    /* Foreign cached buffers (outside our video ring and outside the 0x4_xxxx_xxxx
     * physical DRAM alias, e.g. stock RTOS stack/heap in 0x11xxxx_xxxx passed via a
     * DFS_Write/DFS_Read hook) must bounce through uncached DMA RAM so xHCI always
     * receives a real physical address and never sees stale cache lines. */
    uintptr_t bva = (uintptr_t)buf;
    bool in_ring = (bva >= LANTERN_RING_START && bva + len <= LANTERN_RING_END && bva + len >= bva);
    bool in_phys = (bva >= 0x400000000UL && bva + len <= 0x500000000UL && bva + len >= bva);
    if (!in_ring && !in_phys) {
        uint8_t *bounce = (uint8_t *)dma_va(XHCI_DMA_OFF_BOUNCE);
        uint8_t *usr = (uint8_t *)buf;
        size_t total = 0U;
        while (total < len) {
            size_t part = len - total;
            if (part > XHCI_DMA_BOUNCE_SIZE) part = XHCI_DMA_BOUNCE_SIZE;
            if (!dir_in) {
                memcpy(bounce, usr + total, part);
                __asm__ volatile("dsb st" ::: "memory");
            }
            size_t got = 0U;
            int brc = kern_xhci_bulk_xfer(dir_in, bounce, part, &got, timeout_ms);
            if (brc != 0) {
                if (actual_out) *actual_out = total + got;
                return brc;
            }
            if (dir_in && got > 0U) {
                __asm__ volatile("dsb ld" ::: "memory");
                memcpy(usr + total, bounce, got);
            }
            total += got;
            if (got < part) break;
        }
        if (actual_out) *actual_out = total;
        return 0;
    }

    xhci_ring_t *r  = dir_in ? &g_xhci.bin : &g_xhci.bout;
    uint8_t     dci = dir_in ? g_xhci.bulk_in_dci : g_xhci.bulk_out_dci;
    uint32_t    mps = dir_in ? g_xhci.bulk_in_mps : g_xhci.bulk_out_mps;
    if (dci == 0U || mps == 0U) return -19;

    const uintptr_t sensor_base = LANTERN_FRAME_POOL_BASE + LANTERN_UNCACHED_DELTA;
    const bool sensor_dma = !dir_in && in_phys && bva >= sensor_base &&
                            bva + len <= sensor_base + LANTERN_FRAME_POOL_SIZE;
    bool cache_ops = false;
    uint64_t pa = buf_to_dma_pa(buf, &cache_ops);
    if (cache_ops) {
        if (dir_in) {
            lantern_dc_cvac_range((uintptr_t)buf, len);
            lantern_dc_ivac_range((uintptr_t)buf, len);
        } else {
            lantern_dc_cvac_range((uintptr_t)buf, len);
        }
        __asm__ volatile("dsb sy" ::: "memory");
    }

    /* Split at 64 KiB physical boundaries per xHCI 1.1 §4.11.1 */
    size_t done = 0U;
    while (done < len) {
        /* Cap each TD to 128 TRBs (~8 MiB max, well within 255-slot ring) */
        size_t chunk = len - done;
        if (chunk > (size_t)4U * 1048576U) chunk = (size_t)4U * 1048576U;

        uint64_t cpa = pa + (uint64_t)done;
        size_t   rem = chunk;
        uint64_t last_trb_pa = 0ULL;
        while (rem > 0U) {
            size_t to_64k = (size_t)(0x10000ULL - (cpa & 0xFFFFULL));
            size_t seg    = (rem < to_64k) ? rem : to_64k;
            size_t after  = rem - seg;
            uint32_t td_pkts = after ? (uint32_t)((after + mps - 1U) / mps) : 0U;
            if (td_pkts > 31U) td_pkts = 31U;
            uint32_t status = (uint32_t)seg | (td_pkts << 17);
            uint32_t ctrl   = (XHCI_TRB_NORMAL << 10)
                            | (after ? (1U << 4) /* CH */ : (1U << 5) /* IOC */)
                            | (dir_in ? (1U << 2) /* ISP */ : 0U);
            last_trb_pa = ring_push(r, cpa, status, ctrl);
            cpa += (uint64_t)seg;
            rem -= seg;
        }
        ring_doorbell(g_xhci.slot_id, dci);

        uint32_t cc = 0U, xfer_rem = 0U;
        if (!poll_event(XHCI_TRB_TRANSFER_EV, 0ULL, g_xhci.slot_id, dci, chunk, sensor_dma,
                        timeout_ms ? timeout_ms : 5000U, &cc, &xfer_rem, NULL)) {
            return -110;
        }
        last_bulk_cc = cc;
        (void)last_trb_pa;
        if (cc != XHCI_CC_SUCCESS && cc != XHCI_CC_SHORT_PKT) {
            return -5;
        }
        size_t got = (xfer_rem <= chunk) ? (chunk - (size_t)xfer_rem) : 0U;
        if (!got || (cc == XHCI_CC_SUCCESS && got != chunk)) return -5;
        done += got;
        if (cc == XHCI_CC_SHORT_PKT) break;
    }

    if (cache_ops && dir_in) {
        lantern_dc_ivac_range((uintptr_t)buf, len);
        __asm__ volatile("dsb sy" ::: "memory");
    }
    if (actual_out) *actual_out = done;
    return 0;
}

int kern_xhci_reset_endpoint(bool dir_in)
{
    if (!g_xhci.hw_up || g_xhci.slot_id == 0U) return -22;
    xhci_ring_t *r  = dir_in ? &g_xhci.bin : &g_xhci.bout;
    uint8_t     dci = dir_in ? g_xhci.bulk_in_dci : g_xhci.bulk_out_dci;
    if (dci == 0U) return -19;

    uint32_t cc = 0U;
    int rc = run_cmd(0ULL, 0U,
                     (XHCI_TRB_RESET_EP << 10) | ((uint32_t)dci << 16) | ((uint32_t)g_xhci.slot_id << 24),
                     NULL, &cc);
    if (rc != 0) return rc;

    uint64_t deq = (r->pa + (uint64_t)r->enq * sizeof(xhci_trb_t)) | (uint64_t)r->cycle;
    return run_cmd(deq, 0U,
                   (XHCI_TRB_SET_TR_DEQ << 10) | ((uint32_t)dci << 16) | ((uint32_t)g_xhci.slot_id << 24),
                   NULL, &cc);
}

static uint32_t ep0_default_mps(uint8_t speed)
{
    if (speed >= 4U) return 512U; /* SuperSpeed / SSP */
    if (speed == 3U) return 64U;  /* High-Speed */
    return 8U;                    /* Full / Low-Speed */
}

static bool parse_msc_config(const uint8_t *cfg, size_t len, lb_usb_dev_info_t *info)
{
    if (len < 9U) return false;
    info->config_val = cfg[5];
    bool in_msc = false;
    uint8_t cur_if = 0U;
    uint8_t last_bulk_dir = 0U; /* 1=IN, 2=OUT */
    size_t pos = 0U;
    while (pos + 2U <= len) {
        uint8_t blen  = cfg[pos];
        uint8_t btype = cfg[pos + 1U];
        if (blen < 2U || pos + blen > len) break;
        if (btype == 4U && blen >= 9U) {
            /* If we already found a complete MSC BOT interface, stop before another interface overwrites it */
            if (in_msc && info->bulk_in_ep && info->bulk_out_ep) return true;
            /* Interface Descriptor: Mass Storage (0x08), SCSI Transparent (0x06), BOT (0x50) */
            in_msc = (cfg[pos + 5U] == 0x08U && cfg[pos + 6U] == 0x06U && cfg[pos + 7U] == 0x50U);
            cur_if = cfg[pos + 2U];
            last_bulk_dir = 0U;
            if (in_msc) {
                info->iface_num      = cur_if;
                info->bulk_in_ep     = 0U;
                info->bulk_out_ep    = 0U;
                info->bulk_in_mps    = 0U;
                info->bulk_out_mps   = 0U;
                info->bulk_in_burst  = 0U;
                info->bulk_out_burst = 0U;
            }
        } else if (in_msc && btype == 5U && blen >= 7U) {
            /* Endpoint Descriptor: Bulk (attr & 3 == 2) */
            uint8_t ep_addr = cfg[pos + 2U];
            uint8_t bm_attr = cfg[pos + 3U];
            uint16_t mps    = (uint16_t)cfg[pos + 4U] | ((uint16_t)cfg[pos + 5U] << 8);
            last_bulk_dir = 0U;
            if ((bm_attr & 3U) == 2U && (ep_addr & 0x0FU) != 0U) {
                if (ep_addr & 0x80U) {
                    if (!info->bulk_in_ep) {
                        info->bulk_in_ep  = ep_addr & 0x0FU;
                        info->bulk_in_mps = mps ? mps : 512U;
                        last_bulk_dir     = 1U;
                    }
                } else {
                    if (!info->bulk_out_ep) {
                        info->bulk_out_ep  = ep_addr & 0x0FU;
                        info->bulk_out_mps = mps ? mps : 512U;
                        last_bulk_dir      = 2U;
                    }
                }
            }
        } else if (in_msc && btype == 0x30U && blen >= 6U && last_bulk_dir != 0U) {
            /* USB 3.0 SuperSpeed Endpoint Companion Descriptor (USB 3.2 §9.6.7):
             * bMaxBurst (byte +2) is 0..15 (1..16 packets per burst). */
            uint8_t burst = cfg[pos + 2U];
            if (burst > 15U) burst = 15U;
            if (last_bulk_dir == 1U) info->bulk_in_burst  = burst;
            else                     info->bulk_out_burst = burst;
            last_bulk_dir = 0U;
        }
        pos += blen;
    }
    return (info->bulk_in_ep && info->bulk_out_ep);
}

int kern_xhci_start_and_enum(lb_usb_dev_info_t *info, char *err, size_t err_cap)
{
    lb_usb_dev_info_t local;
    memset(&local, 0, sizeof(local));
    if (g_xhci.hw_up) kern_xhci_stop();

    /* Step -1: Pre-flight safety check BEFORE touching Sub-Micon or DWC3!
     * If a PC host is currently connected (Service Mode, USB Storage, Tether, MTP)
     * or the stock USB session is active, refuse cleanly instead of driving 5V VBUS
     * against a PC host or resetting DWC3 underneath the stock USB gadget driver. */
    uint32_t usb_state = lantern_mmio_read32(S5II_USB_HOST_STATE_VA);
    uint32_t usb_role  = lantern_mmio_read32(S5II_USB_HOST_ROLE_VA);
    uint32_t link_mask = (lantern_mmio_read32(S5II_USB_LINK_MASK_VA & ~3UL) >>
                          (8U * (S5II_USB_LINK_MASK_VA & 3U))) & 0xFFU;
    uint32_t clk20ac   = mmio_r32(M20V_CCU_CLK20AC);
    uint32_t rst32     = mmio_r32(M20V_USB31_RST32);
    /* M20V CCU 0x0D1520AC: bit 15 is write-enable strobe (reads 0); bit 14 is
     * clock-stop status (0 = USB31 clock running, 1 = stopped). */
    bool clk_on        = ((clk20ac & 0x4000U) == 0U);
    bool out_rst       = ((rst32 & 7U) == 7U);
    uint32_t pre_gsts  = 0U, pre_dctl = 0U, pre_dsts = 0U;
    if (clk_on && out_rst) {
        pre_gsts = mmio_r32(M20V_DWC3_GSTS);
        pre_dctl = mmio_r32(M20V_DWC3_DCTL);
        pre_dsts = mmio_r32(M20V_DWC3_DSTS);
    }
    lantern_log_printf("USBSSD: pre st=%u role=%u lm=%u clk=0x%x rst=0x%x gsts=0x%x dctl=0x%x dsts=0x%x\n",
                       (unsigned)usb_state, (unsigned)usb_role, (unsigned)link_mask,
                       (unsigned)clk20ac, (unsigned)rst32,
                       (unsigned)pre_gsts, (unsigned)pre_dctl, (unsigned)pre_dsts);
    kern_log_flush_sd(true);

    if (clk_on && out_rst && (pre_gsts & 3U) == 0U) {
        /* Stock USB Device controller is currently clocked and active (e.g. PC
         * connected or USB gadget left running after unplugging PC). Resetting
         * DWC3 underneath the stock gadget driver hangs the bus; refuse safely. */
        uint32_t lnkst = (pre_dsts >> 18) & 0xFU;
        local.gsts = pre_gsts;
        local.glue_rst32 = rst32;
        if ((pre_dctl & (1U << 31)) != 0U && lnkst <= 3U) {
            snprintf(err, err_cap, "PC CONNECTED (UNPLUG + REBOOT)");
        } else {
            snprintf(err, err_cap, "USB BUSY FROM PC (POWER CYCLE)");
        }
        lantern_log_printf("USBSSD: refuse active device mode (lnkst=%u dctl=0x%x)\n",
                           (unsigned)lnkst, (unsigned)pre_dctl);
        kern_log_flush_sd(true);
        if (info) *info = local;
        return -16;
    }
    if (usb_state != 0U || link_mask != 0U || usb_role < 3U) {
        local.gsts = pre_gsts;
        local.glue_rst32 = rst32;
        snprintf(err, err_cap, "USB BUSY (UNPLUG PC FIRST)");
        if (info) *info = local;
        return -16;
    }

    g_xhci.had_clock = clk_on;

    /* Step 0: Switch USB-C port to Host / 5V VBUS source via stock Sub-Micon API
     * BEFORE DWC3/xHCI bring-up so the external SSD powers up before PHY training. */
    dwc3_m20v_vbus_set(true, &local);
    lantern_log_printf("USBSSD: vbus on (sm=%u->%u anc=%u)\n",
                       (unsigned)local.submicon_host_pre, (unsigned)local.submicon_host_post,
                       (unsigned)local.submicon_anchor_ok);
    kern_log_flush_sd(true);

    int rc = dwc3_m20v_hw_init();
    lantern_log_printf("USBSSD: hw_init rc=%d\n", rc);
    kern_log_flush_sd(true);
    local.glue_rst64 = mmio_r64(M20V_USB31_RST64);
    local.glue_rst32 = mmio_r32(M20V_USB31_RST32);
    local.glue_ctl32 = mmio_r32(M20V_USB31_CTL32);
    if (rc != 0) {
        snprintf(err, err_cap, "DWC3/xHCI hw init failed (%d)", rc);
        dwc3_m20v_hw_teardown();
        if (info) *info = local;
        return rc;
    }
    g_xhci.hw_up = true;

    /* Read xHCI Capability Registers */
    g_xhci.cap_base = M20V_XHCI_BASE;
    uint32_t cap0   = mmio_r32(g_xhci.cap_base + 0x00UL);
    uint32_t hcs1   = mmio_r32(g_xhci.cap_base + 0x04UL);
    uint32_t hcs2   = mmio_r32(g_xhci.cap_base + 0x08UL);
    uint32_t hcc1   = mmio_r32(g_xhci.cap_base + 0x10UL);
    uint32_t dboff  = mmio_r32(g_xhci.cap_base + 0x14UL) & ~3U;
    uint32_t rtsoff = mmio_r32(g_xhci.cap_base + 0x18UL) & ~0x1FU;

    g_xhci.op_base = g_xhci.cap_base + (uintptr_t)(cap0 & 0xFFU);
    g_xhci.db_base = g_xhci.cap_base + (uintptr_t)dboff;
    g_xhci.rt_base = g_xhci.cap_base + (uintptr_t)rtsoff;
    g_xhci.ctx_sz  = (hcc1 & (1U << 2)) ? 64U : 32U;
    g_xhci.nports  = (uint8_t)((hcs1 >> 24) & 0xFFU);
    if (g_xhci.nports == 0U) g_xhci.nports = 2U;

    local.gctl       = mmio_r32(M20V_DWC3_GCTL);
    local.gsts       = mmio_r32(M20V_DWC3_GSTS);
    local.caplength  = cap0 & 0xFFU;
    local.hcsparams1 = hcs1;
    local.hccparams1 = hcc1;
    local.nports     = g_xhci.nports;

    /* Set MaxSlotsEn */
    uint32_t max_slots = hcs1 & 0xFFU;
    if (max_slots > 4U) max_slots = 4U;
    if (max_slots == 0U) max_slots = 1U;
    mmio_w32(g_xhci.op_base + 0x38UL, max_slots); /* CONFIG */

    /* Clear DCBAA & Scratchpad array */
    memzero_uncached(dma_va(XHCI_DMA_OFF_DCBAA), 0x1000U);
    volatile uint64_t *dcbaa = (volatile uint64_t *)dma_va(XHCI_DMA_OFF_DCBAA);

    /* Allocate scratchpad buffers if requested by HCSPARAMS2 */
    uint32_t sp_hi = (hcs2 >> 21) & 0x1FU;
    uint32_t sp_lo = (hcs2 >> 27) & 0x1FU;
    uint32_t nsp   = (sp_hi << 5) | sp_lo;
    if (nsp > 32U) nsp = 32U;
    if (nsp > 0U) {
        volatile uint64_t *sp_arr = (volatile uint64_t *)dma_va(XHCI_DMA_OFF_SP_ARR);
        for (uint32_t i = 0; i < nsp; i++) {
            size_t poff = XHCI_DMA_OFF_SP_PAGES + (size_t)i * 4096U;
            memzero_uncached(dma_va(poff), 4096U);
            sp_arr[i] = dma_pa(poff);
        }
        dcbaa[0] = dma_pa(XHCI_DMA_OFF_SP_ARR);
    }
    mmio_w64_lo_hi(g_xhci.op_base + 0x30UL, dma_pa(XHCI_DMA_OFF_DCBAA)); /* DCBAAP */

    /* Init Command Ring */
    ring_init(&g_xhci.cmd, XHCI_DMA_OFF_CMD_RING);
    mmio_w64_lo_hi(g_xhci.op_base + 0x18UL, g_xhci.cmd.pa | 1ULL); /* CRCR RCS=1 */

    /* Init Event Ring + ERST (Interrupter 0, polling mode IE=0) */
    memzero_uncached(dma_va(XHCI_DMA_OFF_EV_RING), XHCI_RING_TRBS * sizeof(xhci_trb_t));
    g_xhci.ev_trbs  = (volatile xhci_trb_t *)dma_va(XHCI_DMA_OFF_EV_RING);
    g_xhci.ev_pa    = dma_pa(XHCI_DMA_OFF_EV_RING);
    g_xhci.ev_deq   = 0U;
    g_xhci.ev_cycle = 1U;

    volatile xhci_erst_entry_t *erst = (volatile xhci_erst_entry_t *)dma_va(XHCI_DMA_OFF_ERST);
    erst[0].base = g_xhci.ev_pa;
    erst[0].size = XHCI_RING_TRBS;
    erst[0].rsvd = 0U;
    __asm__ volatile("dsb sy" ::: "memory");

    mmio_w32(g_xhci.rt_base + 0x20UL, 0U); /* IMAN: IE=0 (strictly polling!) */
    mmio_w32(g_xhci.rt_base + 0x28UL, 1U); /* ERSTSZ = 1 */
    mmio_w64_lo_hi(g_xhci.rt_base + 0x38UL, g_xhci.ev_pa); /* ERDP */
    mmio_w64_lo_hi(g_xhci.rt_base + 0x30UL, dma_pa(XHCI_DMA_OFF_ERST)); /* ERSTBA */

    /* Start xHCI (USBCMD.RS = 1, INTE = 0) */
    mmio_w32(g_xhci.op_base + 0x00UL, 1U);
    bool running = false;
    for (int i = 0; i < 100; i++) {
        if ((mmio_r32(g_xhci.op_base + 0x04UL) & 1U) == 0U) { running = true; break; }
        kern_sleep_ms(1);
    }
    local.usbcmd = mmio_r32(g_xhci.op_base + 0x00UL);
    local.usbsts = mmio_r32(g_xhci.op_base + 0x04UL);
    if (!running) {
        snprintf(err, err_cap, "xHCI did not start (USBSTS=0x%x)", (unsigned)local.usbsts);
        kern_xhci_stop();
        if (info) *info = local;
        return -110;
    }

    /* Power on all root ports, then poll up to 2000 ms for bus-powered NVMe USB-C SSD
     * bridges to finish booting and assert CCS=1. */
    uint8_t nscan = (g_xhci.nports > 4U) ? 4U : g_xhci.nports;
    for (uint8_t p = 0; p < nscan; p++) {
        uintptr_t psc_a = g_xhci.op_base + 0x400UL + (uintptr_t)p * 0x10UL;
        uint32_t psc = mmio_r32(psc_a);
        if ((psc & (1U << 9)) == 0U) {
            mmio_w32(psc_a, (psc & 0x0E01C3E0U) | (1U << 9)); /* PP=1 */
        }
    }

    uint8_t chosen_port = 0U, chosen_speed = 0U;
    int hs_seen_ms = -1;
    for (int ms = 0; ms < 2000; ms += 10) {
        for (uint8_t p = 0; p < nscan; p++) {
            uint32_t psc = mmio_r32(g_xhci.op_base + 0x400UL + (uintptr_t)p * 0x10UL);
            local.portsc[p] = psc;
            if (psc & 1U) { /* CCS=1 */
                uint8_t spd = (uint8_t)((psc >> 10) & 0xFU);
                if (chosen_port == 0U || spd > chosen_speed) {
                    chosen_port  = (uint8_t)(p + 1U);
                    chosen_speed = spd;
                }
            }
        }
        if (chosen_port != 0U && chosen_speed >= 4U) break; /* SS/SSP ready! */
        if (chosen_port != 0U && hs_seen_ms < 0) hs_seen_ms = ms;
        if (hs_seen_ms >= 0 && (ms - hs_seen_ms) >= 500) break; /* Stable HS/FS */
        kern_sleep_ms(10);
    }
    local.vbus_pdr_post = mmio_r32(M20V_GPIO8_PDR);
    local.glue_rst64    = mmio_r64(M20V_USB31_RST64);
    local.glue_ctl32    = mmio_r32(M20V_USB31_CTL32);
    if (local.submicon_anchor_ok) {
        local.submicon_host_post = *(const volatile uint8_t *)(uintptr_t)S5II_SUBMICON_HOST_FLAG_VA;
    }

    if (chosen_port == 0U) {
        snprintf(err, err_cap, "NO USB DEV (SM=%u->%u P1=0x%x P2=0x%x)",
                 (unsigned)local.submicon_host_pre, (unsigned)local.submicon_host_post,
                 (unsigned)local.portsc[0], (unsigned)local.portsc[1]);
        lantern_log_printf("USBSSD: no device (had_clock=%u), stopping host\n", (unsigned)g_xhci.had_clock);
        kern_log_flush_sd(true);
        kern_xhci_stop();
        if (info) *info = local;
        return -19;
    }

    /* Reset / enable chosen root port */
    uintptr_t psc_addr = g_xhci.op_base + 0x400UL + (uintptr_t)(chosen_port - 1U) * 0x10UL;
    uint32_t psc = mmio_r32(psc_addr);
    if ((psc & 2U) == 0U) { /* PED=0: issue Port Reset */
        mmio_w32(psc_addr, (psc & 0x0E01C3E0U) | (1U << 4)); /* PR=1 */
        for (int i = 0; i < 150; i++) {
            psc = mmio_r32(psc_addr);
            if ((psc & (1U << 4)) == 0U && (psc & 2U) != 0U) break;
            kern_sleep_ms(2);
        }
        /* Clear Port Reset Change (PRC = bit 21) & Connect Status Change (CSC = bit 17) */
        mmio_w32(psc_addr, (psc & 0x0E01C3E0U) | (1U << 21) | (1U << 17));
        psc = mmio_r32(psc_addr);
    }
    local.portsc[chosen_port - 1U] = psc;
    chosen_speed = (uint8_t)((psc >> 10) & 0xFU);
    if ((psc & 2U) == 0U || chosen_speed == 0U) {
        snprintf(err, err_cap, "Port %u reset failed (PORTSC=0x%x)", (unsigned)chosen_port, (unsigned)psc);
        kern_xhci_stop();
        if (info) *info = local;
        return -5;
    }
    local.port  = chosen_port;
    local.speed = chosen_speed;

    /* Enable Slot */
    uint32_t slot_id = 0U, cc = 0U;
    rc = run_cmd(0ULL, 0U, (XHCI_TRB_ENABLE_SLOT << 10), &slot_id, &cc);
    if (rc != 0 || slot_id == 0U) {
        snprintf(err, err_cap, "Enable Slot failed (rc=%d cc=%u)", rc, (unsigned)cc);
        kern_xhci_stop();
        if (info) *info = local;
        return rc ? rc : -5;
    }
    g_xhci.slot_id = (uint8_t)slot_id;
    local.slot_id  = (uint8_t)slot_id;

    /* Prepare Device Context & EP0 Transfer Ring */
    memzero_uncached(dma_va(XHCI_DMA_OFF_DEV_CTX), 0x1000U);
    memzero_uncached(dma_va(XHCI_DMA_OFF_IN_CTX), 0x1000U);
    dcbaa[slot_id] = dma_pa(XHCI_DMA_OFF_DEV_CTX);
    ring_init(&g_xhci.ep0, XHCI_DMA_OFF_EP0_RING);

    /* Input Context: [0]=ICC, [1]=Slot, [2]=EP0 */
    uint32_t cs = g_xhci.ctx_sz;
    volatile uint32_t *icc  = (volatile uint32_t *)(dma_va(XHCI_DMA_OFF_IN_CTX) + 0U * cs);
    volatile uint32_t *slot = (volatile uint32_t *)(dma_va(XHCI_DMA_OFF_IN_CTX) + 1U * cs);
    volatile uint32_t *ep0  = (volatile uint32_t *)(dma_va(XHCI_DMA_OFF_IN_CTX) + 2U * cs);
    icc[1]  = 0x00000003U; /* Add Slot (bit 0) + EP0 (bit 1) */
    slot[0] = (1U << 27) | ((uint32_t)chosen_speed << 20); /* ContextEntries=1, Speed */
    slot[1] = ((uint32_t)chosen_port << 16);               /* RootHubPortNumber */
    ep0[1]  = (3U << 1) | (4U << 3) | (ep0_default_mps(chosen_speed) << 16); /* CErr=3, Control, MPS */
    ep0[2]  = (uint32_t)((g_xhci.ep0.pa | 1ULL) & 0xFFFFFFFFULL);
    ep0[3]  = (uint32_t)(g_xhci.ep0.pa >> 32);
    ep0[4]  = 8U; /* Avg TRB Length */
    __asm__ volatile("dsb sy" ::: "memory");

    /* Address Device */
    rc = run_cmd(dma_pa(XHCI_DMA_OFF_IN_CTX), 0U,
                 (XHCI_TRB_ADDRESS_DEV << 10) | ((uint32_t)slot_id << 24), NULL, &cc);
    if (rc != 0) {
        snprintf(err, err_cap, "Address Device failed (rc=%d cc=%u)", rc, (unsigned)cc);
        kern_xhci_stop();
        if (info) *info = local;
        return rc;
    }

    /* GET_DESCRIPTOR (Device, 18 bytes) */
    uint8_t dev_desc[18];
    memset(dev_desc, 0, sizeof(dev_desc));
    rc = kern_xhci_control_xfer(0x80U, 6U, 0x0100U, 0U, dev_desc, sizeof(dev_desc), true);
    if (rc != 0) {
        snprintf(err, err_cap, "GET_DESCRIPTOR(Dev) failed (%d)", rc);
        kern_xhci_stop();
        if (info) *info = local;
        return rc;
    }
    local.vid = (uint16_t)dev_desc[8]  | ((uint16_t)dev_desc[9]  << 8);
    local.pid = (uint16_t)dev_desc[10] | ((uint16_t)dev_desc[11] << 8);

    /* GET_DESCRIPTOR (Configuration header 9 B, then full up to 512 B) */
    uint8_t cfg_buf[512];
    memset(cfg_buf, 0, sizeof(cfg_buf));
    rc = kern_xhci_control_xfer(0x80U, 6U, 0x0200U, 0U, cfg_buf, 9U, true);
    if (rc != 0) {
        snprintf(err, err_cap, "GET_DESCRIPTOR(Cfg9) failed (%d)", rc);
        kern_xhci_stop();
        if (info) *info = local;
        return rc;
    }
    uint16_t tot_len = (uint16_t)cfg_buf[2] | ((uint16_t)cfg_buf[3] << 8);
    if (tot_len < 9U) tot_len = 9U;
    if (tot_len > sizeof(cfg_buf)) tot_len = sizeof(cfg_buf);
    rc = kern_xhci_control_xfer(0x80U, 6U, 0x0200U, 0U, cfg_buf, tot_len, true);
    if (rc != 0) {
        snprintf(err, err_cap, "GET_DESCRIPTOR(Cfg) failed (%d)", rc);
        kern_xhci_stop();
        if (info) *info = local;
        return rc;
    }
    if (!parse_msc_config(cfg_buf, tot_len, &local)) {
        snprintf(err, err_cap, "No USB Mass Storage BOT iface (VID=%04x PID=%04x)",
                 (unsigned)local.vid, (unsigned)local.pid);
        kern_xhci_stop();
        if (info) *info = local;
        return -19;
    }

    /* SET_CONFIGURATION */
    rc = kern_xhci_control_xfer(0x00U, 9U, local.config_val, 0U, NULL, 0U, false);
    if (rc != 0) {
        snprintf(err, err_cap, "SET_CONFIGURATION(%u) failed (%d)", (unsigned)local.config_val, rc);
        kern_xhci_stop();
        if (info) *info = local;
        return rc;
    }

    /* Configure Bulk-OUT and Bulk-IN Endpoints */
    uint8_t dci_out = (uint8_t)(local.bulk_out_ep * 2U);
    uint8_t dci_in  = (uint8_t)(local.bulk_in_ep  * 2U + 1U);
    uint8_t max_dci = (dci_in > dci_out) ? dci_in : dci_out;
    g_xhci.bulk_out_dci = dci_out;
    g_xhci.bulk_in_dci  = dci_in;
    g_xhci.bulk_out_mps = local.bulk_out_mps;
    g_xhci.bulk_in_mps  = local.bulk_in_mps;

    ring_init(&g_xhci.bout, XHCI_DMA_OFF_BOUT_RING);
    ring_init(&g_xhci.bin,  XHCI_DMA_OFF_BIN_RING);
    memzero_uncached(dma_va(XHCI_DMA_OFF_IN_CTX), 0x1000U);

    icc  = (volatile uint32_t *)(dma_va(XHCI_DMA_OFF_IN_CTX) + 0U * cs);
    slot = (volatile uint32_t *)(dma_va(XHCI_DMA_OFF_IN_CTX) + 1U * cs);
    volatile uint32_t *ep_out = (volatile uint32_t *)(dma_va(XHCI_DMA_OFF_IN_CTX) + (size_t)(dci_out + 1U) * cs);
    volatile uint32_t *ep_in  = (volatile uint32_t *)(dma_va(XHCI_DMA_OFF_IN_CTX) + (size_t)(dci_in  + 1U) * cs);

    icc[1]  = 1U | (1U << dci_out) | (1U << dci_in);
    slot[0] = ((uint32_t)max_dci << 27) | ((uint32_t)chosen_speed << 20);
    slot[1] = ((uint32_t)chosen_port << 16);

    uint32_t burst_out = (chosen_speed >= 4U) ? (uint32_t)(local.bulk_out_burst & 0x0FU) : 0U;
    uint32_t burst_in  = (chosen_speed >= 4U) ? (uint32_t)(local.bulk_in_burst  & 0x0FU) : 0U;

    ep_out[1] = (3U << 1) | (2U << 3) | (burst_out << 8) | ((uint32_t)local.bulk_out_mps << 16); /* Bulk OUT */
    ep_out[2] = (uint32_t)((g_xhci.bout.pa | 1ULL) & 0xFFFFFFFFULL);
    ep_out[3] = (uint32_t)(g_xhci.bout.pa >> 32);
    ep_out[4] = 4096U;

    ep_in[1]  = (3U << 1) | (6U << 3) | (burst_in << 8)  | ((uint32_t)local.bulk_in_mps << 16);  /* Bulk IN */
    ep_in[2]  = (uint32_t)((g_xhci.bin.pa | 1ULL) & 0xFFFFFFFFULL);
    ep_in[3]  = (uint32_t)(g_xhci.bin.pa >> 32);
    ep_in[4]  = 4096U;
    __asm__ volatile("dsb sy" ::: "memory");

    rc = run_cmd(dma_pa(XHCI_DMA_OFF_IN_CTX), 0U,
                 (XHCI_TRB_CONFIG_EP << 10) | ((uint32_t)slot_id << 24), NULL, &cc);
    if (rc != 0) {
        snprintf(err, err_cap, "Configure EP failed (rc=%d cc=%u)", rc, (unsigned)cc);
        kern_xhci_stop();
        if (info) *info = local;
        return rc;
    }

    if (info) *info = local;
    return 0;
}

#else /* ==================== LANTERN_HOST_TEST Virtual USB MSC Device ==================== */

static uint8_t  g_host_bounce[XHCI_DMA_BOUNCE_SIZE] __attribute__((aligned(64)));
static uint8_t *g_host_disk        = NULL;
static uint64_t g_host_disk_secs   = 0ULL;
static uint32_t g_host_disk_bps    = 512U;
static bool     g_host_xhci_up     = false;
static bool     g_host_vbus_on     = false;
static bool     g_host_hs;
static bool     g_host_pc_busy;
static unsigned fail_write, max_rw_command;
void lb_ssd_host_fail_write(unsigned nth) { fail_write = nth; }
unsigned lb_ssd_host_max_command(void) { return max_rw_command; }
void lb_ssd_rtos_host_set_hs(bool hs) { g_host_hs = hs; }
void lb_ssd_rtos_host_set_pc_busy(bool busy) { g_host_pc_busy = busy; }

bool lb_ssd_rtos_host_vbus_is_on(void) { return g_host_vbus_on; }

/* Minimal Bulk-Only Transport (BOT) virtual SCSI target for end-to-end host tests */
static struct {
    bool     have_cbw;
    uint32_t tag;
    uint32_t data_len;
    uint32_t data_pos;
    uint8_t  dir_in;
    uint8_t  cdb[16];
    uint8_t  status;
    uint8_t  resp[64];
    uint32_t resp_len;
    uint64_t rw_lba;
    uint32_t rw_count;
    bool     is_rw;
} g_vmsc;

int lb_ssd_rtos_host_attach_disk(uint8_t *image, uint64_t sectors, uint32_t sector_bytes)
{
    if (!image || sectors < 64ULL || (sector_bytes != 512U && sector_bytes != 4096U)) return -22;
    fail_write = max_rw_command = 0;
    g_host_disk      = image;
    g_host_disk_secs = sectors;
    g_host_disk_bps  = sector_bytes;
    memset(&g_vmsc, 0, sizeof(g_vmsc));
    return 0;
}

void lb_ssd_rtos_host_detach_disk(void)
{
    g_host_disk      = NULL;
    g_host_disk_secs = 0ULL;
    g_host_xhci_up   = false;
    memset(&g_vmsc, 0, sizeof(g_vmsc));
}

void *kern_xhci_bounce_buf(size_t *cap_out)
{
    if (cap_out) *cap_out = sizeof(g_host_bounce);
    return g_host_bounce;
}

bool kern_xhci_is_up(void) { return g_host_xhci_up; }

void kern_xhci_stop(void)
{
    g_host_xhci_up = false;
    g_host_vbus_on = false;
    memset(&g_vmsc, 0, sizeof(g_vmsc));
}

int kern_xhci_start_and_enum(lb_usb_dev_info_t *info, char *err, size_t err_cap)
{
    lb_usb_dev_info_t local;
    memset(&local, 0, sizeof(local));
    if (g_host_pc_busy) {
        g_host_vbus_on = false;
        if (err && err_cap) snprintf(err, err_cap, "PC CONNECTED (UNPLUG USB FIRST)");
        if (info) *info = local;
        return -16;
    }
    if (!g_host_disk) {
        g_host_vbus_on = false;
        if (err && err_cap) snprintf(err, err_cap, "NO USB DEVICE (host disk not attached)");
        if (info) *info = local;
        return -19;
    }
    g_host_xhci_up      = true;
    g_host_vbus_on      = true;
    local.vbus_pdr_pre       = 0x00000000U;
    local.vbus_pdr_post      = M20V_GPIO8A_BIT;
    local.vbus_ddr           = M20V_GPIO8A_BIT;
    local.vbus_epcr          = 0x00000000U;
    local.submicon_anchor_ok = 1U;
    local.submicon_host_pre  = 0U;
    local.submicon_host_post = 1U;
    local.glue_rst32         = 0x00000007U;
    local.glue_ctl32         = 0x03020003U;
    local.glue_rst64         = 0x0000000100000001ULL;
    local.speed         = g_host_hs ? 3U : 4U;
    local.port        = 2U;
    local.slot_id     = 1U;
    local.config_val  = 1U;
    local.iface_num   = 0U;
    local.bulk_in_ep  = 1U;
    local.bulk_out_ep = 2U;
    local.bulk_in_mps = g_host_hs ? 512U : 1024U;
    local.bulk_out_mps = g_host_hs ? 512U : 1024U;
    local.bulk_in_burst = g_host_hs ? 0U : 15U;
    local.bulk_out_burst = g_host_hs ? 0U : 15U;
    local.nports      = 2U;
    local.vid         = 0x04E8U;
    local.pid         = 0x61F5U;
    local.portsc[1]   = 0x00001203U;
    if (info) *info = local;
    return 0;
}

int kern_xhci_control_xfer(uint8_t bmReqType, uint8_t bReq, uint16_t wVal, uint16_t wIdx,
                           void *buf, uint16_t wLen, bool dir_in)
{
    (void)bmReqType; (void)wVal; (void)wIdx; (void)dir_in;
    if (!g_host_xhci_up) return -19;
    if (bReq == 0xFEU && buf && wLen >= 1U) { /* GET_MAX_LUN */
        *(uint8_t *)buf = 0U;
    } else if (bReq == 0xFFU) { /* BOT Reset */
        memset(&g_vmsc, 0, sizeof(g_vmsc));
    }
    return 0;
}

int kern_xhci_reset_endpoint(bool dir_in)
{
    (void)dir_in;
    return g_host_xhci_up ? 0 : -19;
}

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}
static uint64_t be64(const uint8_t *p)
{
    return ((uint64_t)be32(p) << 32) | (uint64_t)be32(p + 4);
}
static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);  p[3] = (uint8_t)v;
}
static void put_be64(uint8_t *p, uint64_t v)
{
    put_be32(p, (uint32_t)(v >> 32));
    put_be32(p + 4, (uint32_t)v);
}

int kern_xhci_bulk_xfer(bool dir_in, void *buf, size_t len, size_t *actual_out, uint32_t timeout_ms)
{
    (void)timeout_ms;
    last_bulk_cc = 0;
    if (actual_out) *actual_out = 0U;
    if (!g_host_xhci_up || !g_host_disk || !buf || len == 0U) return -19;
    uint8_t *p = (uint8_t *)buf;

    if (!dir_in && !g_vmsc.have_cbw && len == 31U &&
        p[0] == 'U' && p[1] == 'S' && p[2] == 'B' && p[3] == 'C') {
        memset(&g_vmsc, 0, sizeof(g_vmsc));
        g_vmsc.have_cbw = true;
        g_vmsc.tag      = (uint32_t)p[4] | ((uint32_t)p[5] << 8) | ((uint32_t)p[6] << 16) | ((uint32_t)p[7] << 24);
        g_vmsc.data_len = (uint32_t)p[8] | ((uint32_t)p[9] << 8) | ((uint32_t)p[10] << 16) | ((uint32_t)p[11] << 24);
        g_vmsc.dir_in   = (p[12] & 0x80U) ? 1U : 0U;
        memcpy(g_vmsc.cdb, p + 15, 16);
        uint8_t op = g_vmsc.cdb[0];
        if (op == 0x12U) { /* INQUIRY */
            if ((g_vmsc.cdb[1] & 1U) && g_vmsc.cdb[2] == 0xB0U) {
                /* VPD Page 0xB0 (Block Limits): max transfer length = 4096 blocks */
                memset(g_vmsc.resp, 0, 64);
                g_vmsc.resp[1] = 0xB0U;
                g_vmsc.resp[3] = 0x3CU;
                put_be32(g_vmsc.resp + 8, 4096U);
                g_vmsc.resp_len = 64U;
            } else {
                memset(g_vmsc.resp, ' ', 36);
                g_vmsc.resp[0] = 0x00U; /* Direct Access Block Device */
                g_vmsc.resp[2] = 0x06U;
                g_vmsc.resp[4] = 31U;
                memcpy(g_vmsc.resp + 8,  "SAMSUNG ", 8);
                memcpy(g_vmsc.resp + 16, "PSSD T7 SHIELD  ", 16);
                memcpy(g_vmsc.resp + 32, "1.00", 4);
                g_vmsc.resp_len = 36U;
            }
        } else if (op == 0x00U || op == 0x35U) { /* TEST UNIT READY / SYNCHRONIZE CACHE(10) */
            g_vmsc.status = 0U;
        } else if (op == 0x25U) { /* READ CAPACITY(10) */
            uint64_t last = g_host_disk_secs - 1ULL;
            put_be32(g_vmsc.resp + 0, (last > 0xFFFFFFFFULL) ? 0xFFFFFFFFU : (uint32_t)last);
            put_be32(g_vmsc.resp + 4, g_host_disk_bps);
            g_vmsc.resp_len = 8U;
        } else if (op == 0x9EU && (g_vmsc.cdb[1] & 0x1FU) == 0x10U) { /* READ CAPACITY(16) */
            put_be64(g_vmsc.resp + 0, g_host_disk_secs - 1ULL);
            put_be32(g_vmsc.resp + 8, g_host_disk_bps);
            g_vmsc.resp_len = 32U;
        } else if (op == 0x28U || op == 0x2AU) { /* READ(10) / WRITE(10) */
            g_vmsc.rw_lba   = be32(g_vmsc.cdb + 2);
            g_vmsc.rw_count = ((uint32_t)g_vmsc.cdb[7] << 8) | g_vmsc.cdb[8];
            g_vmsc.is_rw    = true;
        } else if (op == 0x88U || op == 0x8AU) { /* READ(16) / WRITE(16) */
            g_vmsc.rw_lba   = be64(g_vmsc.cdb + 2);
            g_vmsc.rw_count = be32(g_vmsc.cdb + 10);
            g_vmsc.is_rw    = true;
        } else {
            g_vmsc.status = 1U;
        }
        if (actual_out) *actual_out = len;
        return 0;
    }

    if (!g_vmsc.have_cbw) return -22;

    /* Data stage */
    if (g_vmsc.data_pos < g_vmsc.data_len) {
        size_t want = g_vmsc.data_len - g_vmsc.data_pos;
        size_t take = (len < want) ? len : want;
        if (g_vmsc.is_rw) {
            if (g_vmsc.data_len > max_rw_command) max_rw_command = g_vmsc.data_len;
            if (!dir_in && g_vmsc.data_len > g_host_disk_bps && fail_write && !--fail_write) {
                /* Simulate a bridge accepting the data stage then failing its CSW. */
                g_vmsc.status = 1;
                g_vmsc.data_pos = g_vmsc.data_len;
                if (actual_out) *actual_out = take;
                return 0;
            }
            uint64_t byte_off = g_vmsc.rw_lba * (uint64_t)g_host_disk_bps + (uint64_t)g_vmsc.data_pos;
            uint64_t cap      = g_host_disk_secs * (uint64_t)g_host_disk_bps;
            if (byte_off + take > cap) {
                g_vmsc.status = 1U;
            } else if (dir_in) {
                memcpy(p, g_host_disk + byte_off, take);
            } else {
                memcpy(g_host_disk + byte_off, p, take);
            }
        } else if (dir_in) {
            memset(p, 0, take);
            size_t avail = (g_vmsc.data_pos < g_vmsc.resp_len) ? (g_vmsc.resp_len - g_vmsc.data_pos) : 0U;
            size_t cp = (take < avail) ? take : avail;
            if (cp > 0U) memcpy(p, g_vmsc.resp + g_vmsc.data_pos, cp);
        }
        g_vmsc.data_pos += (uint32_t)take;
        if (actual_out) *actual_out = take;
        return 0;
    }

    /* CSW stage (13 bytes IN) */
    if (dir_in && len == 13U) {
        memset(p, 0, 13);
        p[0] = 'U'; p[1] = 'S'; p[2] = 'B'; p[3] = 'S';
        p[4] = (uint8_t)(g_vmsc.tag & 0xFFU);
        p[5] = (uint8_t)((g_vmsc.tag >> 8) & 0xFFU);
        p[6] = (uint8_t)((g_vmsc.tag >> 16) & 0xFFU);
        p[7] = (uint8_t)((g_vmsc.tag >> 24) & 0xFFU);
        p[12] = g_vmsc.status;
        g_vmsc.have_cbw = false;
        if (actual_out) *actual_out = 13U;
        return 0;
    }
    return -5;
}
#endif /* LANTERN_HOST_TEST */

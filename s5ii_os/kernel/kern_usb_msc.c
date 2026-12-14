/*
 * Lumix Lightbulb OS — USB Mass Storage Bulk-Only Transport (BOT) & SCSI Block Driver
 * (kernel/kern_usb_msc.c)
 *
 * Sits cleanly above kernel/kern_usb_xhci.c and provides block READ/WRITE/SYNC
 * to kernel/kern_exfat.c. Supports > 2 TB NVMe/USB-C SSDs via READ CAPACITY(16)
 * and READ(16)/WRITE(16), with automatic BOT stall recovery.
 */

#include "lantern_internal.h"
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>

#define CBW_SIG 0x43425355U /* "USBC" */
#define CSW_SIG 0x53425355U /* "USBS" */

/* Dedicated 64-byte-aligned DMA buffers so cache maintenance never aliases adjacent data */
static struct {
    uint8_t cbw[64];
    uint8_t csw[64];
    uint8_t scratch[64];
} g_msc_dma __attribute__((aligned(64)));

static struct {
    bool     ready;
    uint32_t tag;
    uint8_t  iface;
    uint8_t  bulk_in_ep;
    uint8_t  bulk_out_ep;
    uint8_t  lun;
    uint8_t  use_rw16;
    uint32_t max_bytes;
    uint32_t block_size;
    uint64_t block_count;
} g_msc;

/* Keep the first failure, including when a subsequent cleanup command
 * succeeds. Data acknowledged by the device is separate from bytes submitted. */
static struct {
    uint64_t read_bytes, write_bytes, lba;
    uint32_t commands, requested, transferred, residue, cc, op, status;
    uint32_t key, asc, ascq;
    int rc;
    const char *phase;
} trace;

/* Time successful full-sized WRITE commands only. Exclude directory,
 * bitmap and short tail I/O. Reset at open and read after writer drain. */
static struct {
    uint64_t cbw, data, csw, worst;
    uint32_t count;
} timing;

void kern_msc_timing_reset(void)
{
    memset(&timing, 0, sizeof(timing));
}

int kern_msc_timing_report(char *out, size_t cap)
{
    if (!timing.count) return 0;
    uint64_t divisor = (uint64_t)timing.count * S5II_TICKS_PER_US;
    return snprintf(out, cap,
        "USB_WRITE_BYTES=%u\nUSB_WRITE_COUNT=%u\nUSB_AVG_CBW_US=%u\n"
        "USB_AVG_DATA_US=%u\nUSB_AVG_CSW_US=%u\nUSB_MAX_WRITE_US=%u\n",
        g_msc.max_bytes, timing.count, (unsigned)(timing.cbw / divisor),
        (unsigned)(timing.data / divisor), (unsigned)(timing.csw / divisor),
        (unsigned)(timing.worst / S5II_TICKS_PER_US));
}

void kern_msc_trace_reset(void) { memset(&trace, 0, sizeof(trace)); }

int kern_msc_trace_report(char *out, size_t cap)
{
    return snprintf(out, cap,
        "MAX_CMD=%u\nCMDS=%u\nSCSI_READ=%lu\nSCSI_WRITTEN=%lu\n"
        "FIRST_ERROR=%d\nPHASE=%s\nOP=%02x\nLBA=%lu\nREQUEST=%u\nDATA=%u\n"
        "XHCI_CC=%u\nCSW=%u\nRESIDUE=%u\nSENSE=%02x/%02x/%02x\n",
        g_msc.max_bytes, trace.commands, (unsigned long)trace.read_bytes,
        (unsigned long)trace.write_bytes, trace.rc, trace.rc && trace.phase ? trace.phase : "OK",
        trace.op, (unsigned long)trace.lba, trace.requested, trace.transferred,
        trace.cc, trace.status, trace.residue, trace.key, trace.asc, trace.ascq);
}

static inline void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static inline uint32_t get_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline uint32_t get_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static inline uint64_t get_be64(const uint8_t *p)
{
    return ((uint64_t)get_be32(p) << 32) | (uint64_t)get_be32(p + 4);
}

static inline void put_be16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)(v & 0xFFU);
}

static inline void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)((v >> 16) & 0xFFU);
    p[2] = (uint8_t)((v >> 8) & 0xFFU);
    p[3] = (uint8_t)(v & 0xFFU);
}

static inline void put_be64(uint8_t *p, uint64_t v)
{
    put_be32(p, (uint32_t)(v >> 32));
    put_be32(p + 4, (uint32_t)(v & 0xFFFFFFFFULL));
}

static void bot_clear_halt(bool dir_in)
{
    uint16_t ep = dir_in ? (uint16_t)(0x80U | g_msc.bulk_in_ep) : (uint16_t)g_msc.bulk_out_ep;
    (void)kern_xhci_reset_endpoint(dir_in);
    (void)kern_xhci_control_xfer(0x02U, 1U /* CLEAR_FEATURE */, 0U /* ENDPOINT_HALT */, ep, NULL, 0U, false);
}

static void bot_reset_recovery(void)
{
    (void)kern_xhci_control_xfer(0x21U, 0xFFU /* BOT Reset */, 0U, g_msc.iface, NULL, 0U, false);
    bot_clear_halt(true);
    bot_clear_halt(false);
}

static int bot_cmd(const uint8_t *cdb, uint8_t cdb_len, void *data, uint32_t data_len,
                   bool dir_in, uint32_t timeout_ms, uint8_t *csw_status_out)
{
    if (csw_status_out) *csw_status_out = 0xFFU;
    if (!cdb || cdb_len == 0U || cdb_len > 16U) return -22;

    uint32_t tag = ++g_msc.tag;
    if (tag == 0U) tag = ++g_msc.tag;

    memset(g_msc_dma.cbw, 0, 31U);
    put_le32(g_msc_dma.cbw + 0, CBW_SIG);
    put_le32(g_msc_dma.cbw + 4, tag);
    put_le32(g_msc_dma.cbw + 8, data_len);
    g_msc_dma.cbw[12] = (data_len > 0U && dir_in) ? 0x80U : 0x00U;
    g_msc_dma.cbw[13] = g_msc.lun & 0x0FU;
    g_msc_dma.cbw[14] = cdb_len;
    memcpy(g_msc_dma.cbw + 15, cdb, cdb_len);

    ++trace.commands;
    if (!trace.rc) {
        trace.phase = "CBW";
        trace.op = cdb[0];
        trace.requested = data_len;
        trace.transferred = trace.residue = trace.cc = 0;
        trace.status = 255;
    }
    size_t got = 0U;
    bool measure = data_len == g_msc.max_bytes && (cdb[0] == 0x2a || cdb[0] == 0x8a);
    uint64_t t0 = measure ? lantern_cntvct() : 0;
    int rc = kern_xhci_bulk_xfer(false, g_msc_dma.cbw, 31U, &got, 2000U);
    if (rc != 0 || got != 31U) {
        if (!trace.rc) trace.cc = kern_xhci_bulk_cc();
        bot_reset_recovery();
        return rc ? rc : -5;
    }

    uint64_t t1 = measure ? lantern_cntvct() : 0;
    bool exact = true;
    if (data_len > 0U && data) {
        rc = kern_xhci_bulk_xfer(dir_in, data, data_len, &got, timeout_ms ? timeout_ms : 5000U);
        exact = rc == 0 && got == data_len;
        if (!trace.rc) {
            trace.phase = "DATA";
            trace.transferred = (uint32_t)got;
            trace.cc = kern_xhci_bulk_cc();
        }
        if (rc == -110) return rc;
        if (rc != 0) {
            /* USB Mass Storage BOT spec §6.7: clear stall on data pipe, then still read CSW */
            bot_clear_halt(dir_in);
        }
    }

    uint64_t t2 = measure ? lantern_cntvct() : 0;
    if (!trace.rc && exact) trace.phase = "CSW";
    memset(g_msc_dma.csw, 0, 13U);
    rc = kern_xhci_bulk_xfer(true, g_msc_dma.csw, 13U, &got, 2000U);
    if (rc != 0 || got != 13U) {
        bot_clear_halt(true);
        rc = kern_xhci_bulk_xfer(true, g_msc_dma.csw, 13U, &got, 2000U);
        if (rc != 0 || got != 13U) {
            bot_reset_recovery();
            return rc ? rc : -5;
        }
    }

    uint32_t sig = get_le32(g_msc_dma.csw + 0);
    uint32_t rtag = get_le32(g_msc_dma.csw + 4);
    uint8_t  st = g_msc_dma.csw[12];
    if (!trace.rc) {
        trace.status = st;
        trace.residue = get_le32(g_msc_dma.csw + 8);
        if (exact) trace.cc = kern_xhci_bulk_cc();
    }
    if (sig != CSW_SIG || rtag != tag || st > 1U) {
        bot_reset_recovery();
        return -5;
    }
    if (csw_status_out) *csw_status_out = st;
    /* Never use a partial sector as a bitmap, or acknowledge a short
     * media write. A successful CSW alone cannot establish the byte count. */
    if ((cdb[0] == 0x28 || cdb[0] == 0x2a || cdb[0] == 0x88 || cdb[0] == 0x8a) &&
        (!exact || get_le32(g_msc_dma.csw + 8))) return -5;
    if (measure && !st) {
        uint64_t end = lantern_cntvct();
        ++timing.count;
        timing.cbw += t1 - t0;
        timing.data += t2 - t1;
        timing.csw += end - t2;
        if (end - t0 > timing.worst) timing.worst = end - t0;
    }
    return (st == 0U) ? 0 : -5;
}

static void trim_ascii(char *dst, const uint8_t *src, size_t n)
{
    size_t end = n;
    while (end > 0U && (src[end - 1U] == ' ' || src[end - 1U] == '\0')) end--;
    for (size_t i = 0; i < end; i++) {
        uint8_t c = src[i];
        dst[i] = (c >= 0x20U && c <= 0x7EU) ? (char)c : ' ';
    }
    dst[end] = '\0';
}

static void scsi_request_sense(void)
{
    uint8_t cdb[6] = { 0x03U, 0, 0, 0, 18U, 0 };
    uint8_t st = 0;
    memset(g_msc_dma.scratch, 0, 18);
    if (!bot_cmd(cdb, 6U, g_msc_dma.scratch, 18U, true, 1500U, &st) && trace.rc) {
        const uint8_t *d = g_msc_dma.scratch;
        bool desc = (d[0] & 0x7e) == 0x72;
        trace.key = d[desc ? 1 : 2] & 15;
        trace.asc = d[desc ? 2 : 12];
        trace.ascq = d[desc ? 3 : 13];
    }
}

void kern_msc_reset_state(void)
{
    memset(&g_msc, 0, sizeof(g_msc));
}

int kern_msc_init(const lb_usb_dev_info_t *usb, lb_msc_info_t *out)
{
    lb_msc_info_t info;
    memset(&info, 0, sizeof(info));
    memset(&g_msc, 0, sizeof(g_msc));
    if (!usb || !usb->bulk_in_ep || !usb->bulk_out_ep) return -22;

    kern_msc_trace_reset();
    g_msc.max_bytes = usb->speed < 4U ? 65536U : 512U * 1024U;
    g_msc.iface       = usb->iface_num;
    g_msc.bulk_in_ep  = usb->bulk_in_ep;
    g_msc.bulk_out_ep = usb->bulk_out_ep;
    g_msc.lun         = 0U;

    /* GET_MAX_LUN (optional: stall is permitted for single-LUN drives) */
    uint8_t max_lun = 0U;
    if (kern_xhci_control_xfer(0xA1U, 0xFEU, 0U, g_msc.iface, &max_lun, 1U, true) == 0 && max_lun <= 15U) {
        info.max_lun = max_lun;
    }

    /* 1. SCSI INQUIRY (36 bytes) */
    uint8_t inq_cdb[6] = { 0x12U, 0, 0, 0, 36U, 0 };
    uint8_t st = 0;
    memset(g_msc_dma.scratch, 0, 36U);
    int rc = bot_cmd(inq_cdb, 6U, g_msc_dma.scratch, 36U, true, 2000U, &st);
    if (rc != 0) return rc;
    uint8_t pdt = g_msc_dma.scratch[0] & 0x1FU;
    if (pdt != 0x00U && pdt != 0x0EU) return -19; /* Must be Direct Access Block Device */
    trim_ascii(info.vendor,  g_msc_dma.scratch + 8,  8U);
    trim_ascii(info.product, g_msc_dma.scratch + 16, 16U);
    trim_ascii(info.rev,     g_msc_dma.scratch + 32, 4U);

    /* 2. TEST UNIT READY retry loop (NVMe bridges often report Unit Attention once on connect) */
    uint8_t tur_cdb[6] = { 0x00U, 0, 0, 0, 0, 0 };
    bool unit_ready = false;
    for (int attempt = 0; attempt < 10; attempt++) {
        rc = bot_cmd(tur_cdb, 6U, NULL, 0U, false, 1500U, &st);
        if (rc == 0 && st == 0U) { unit_ready = true; break; }
        scsi_request_sense();
        kern_sleep_ms(50);
    }
    if (!unit_ready) return -19;

    /* 3. READ CAPACITY(10), falling back to READ CAPACITY(16) for > 2 TB drives */
    uint8_t rc10_cdb[10] = { 0x25U, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    memset(g_msc_dma.scratch, 0, 8U);
    rc = bot_cmd(rc10_cdb, 10U, g_msc_dma.scratch, 8U, true, 2000U, &st);
    if (rc != 0) {
        scsi_request_sense();
        rc = bot_cmd(rc10_cdb, 10U, g_msc_dma.scratch, 8U, true, 2000U, &st);
        if (rc != 0) return rc;
    }
    uint32_t last_lba32 = get_be32(g_msc_dma.scratch + 0);
    uint32_t blk_sz     = get_be32(g_msc_dma.scratch + 4);
    uint64_t blk_cnt    = (uint64_t)last_lba32 + 1ULL;
    uint8_t  use16      = 0U;

    if (last_lba32 == 0xFFFFFFFFU) {
        uint8_t rc16_cdb[16];
        memset(rc16_cdb, 0, sizeof(rc16_cdb));
        rc16_cdb[0]  = 0x9EU;
        rc16_cdb[1]  = 0x10U; /* SAI = READ CAPACITY(16) */
        rc16_cdb[13] = 32U;
        memset(g_msc_dma.scratch, 0, 32U);
        rc = bot_cmd(rc16_cdb, 16U, g_msc_dma.scratch, 32U, true, 2000U, &st);
        if (rc != 0) return rc;
        blk_cnt = get_be64(g_msc_dma.scratch + 0) + 1ULL;
        blk_sz  = get_be32(g_msc_dma.scratch + 8);
        use16   = 1U;
    }

    if ((blk_sz != 512U && blk_sz != 4096U) || blk_cnt < 64ULL) return -22;

    g_msc.block_size  = blk_sz;
    g_msc.block_count = blk_cnt;
    g_msc.use_rw16    = use16;

    /* 4. Optional SCSI INQUIRY VPD Page 0xB0 (Block Limits): query the bridge's
     * exact MAXIMUM TRANSFER LENGTH so SSP drives that allow 1-2 MiB SCSI writes
     * cut CSW overhead 2-4x while drives capped at 512 KiB never see a rejected CDB! */
    if (usb->speed >= 4U) {
        uint8_t vpd_cdb[6] = { 0x12U, 0x01U, 0xB0U, 0U, 64U, 0U };
        uint8_t vst = 0xFFU;
        memset(g_msc_dma.scratch, 0, 64U);
        if (bot_cmd(vpd_cdb, 6U, g_msc_dma.scratch, 64U, true, 1500U, &vst) == 0 &&
            vst == 0U && g_msc_dma.scratch[1] == 0xB0U && g_msc_dma.scratch[3] >= 12U) {
            uint32_t max_lba = get_be32(g_msc_dma.scratch + 8);
            uint64_t cap_b   = (usb->speed >= 5U) ? (2ULL * 1048576ULL) : (1ULL * 1048576ULL);
            uint64_t dev_b   = (max_lba > 0U) ? ((uint64_t)max_lba * (uint64_t)blk_sz) : (512ULL * 1024ULL);
            if (dev_b > cap_b) dev_b = cap_b;
            if (dev_b >= 65536ULL) {
                /* Round down to a clean power-of-two multiple of 64 KiB */
                uint32_t chosen = (uint32_t)(dev_b & ~65535ULL);
                if (chosen >= 65536U) g_msc.max_bytes = chosen;
            }
        }
    }

    g_msc.ready       = true;

    info.block_size  = blk_sz;
    info.block_count = blk_cnt;
    info.use_rw16    = use16;
    info.lun         = g_msc.lun;
    if (out) *out = info;
    return 0;
}

static int scsi_rw(bool is_write, uint64_t lba, uint32_t count, void *buf)
{
    if (!g_msc.ready || !buf || count == 0U) return -22;
    if (lba >= g_msc.block_count || (uint64_t)count > g_msc.block_count - lba) return -22;

    /* Keep staging independent of the bridge command limit. The Extreme
     * rejected the first large payload while single-sector writes worked. */
    uint32_t max_secs = g_msc.max_bytes / g_msc.block_size;
    if (!g_msc.use_rw16 && max_secs > 0xFFFFU) max_secs = 0xFFFFU;

    uint8_t *p = (uint8_t *)buf;
    uint32_t rem = count;
    while (rem > 0U) {
        uint32_t n = (rem < max_secs) ? rem : max_secs;
        uint32_t bytes = n * g_msc.block_size;
        uint8_t  cdb[16];
        uint8_t  cdb_len;
        memset(cdb, 0, sizeof(cdb));
        if (g_msc.use_rw16 || lba > 0xFFFFFFFFULL || n > 0xFFFFU) {
            cdb[0] = is_write ? 0x8AU : 0x88U; /* WRITE(16) / READ(16) */
            put_be64(cdb + 2, lba);
            put_be32(cdb + 10, n);
            cdb_len = 16U;
        } else {
            cdb[0] = is_write ? 0x2AU : 0x28U; /* WRITE(10) / READ(10) */
            put_be32(cdb + 2, (uint32_t)lba);
            put_be16(cdb + 7, (uint16_t)n);
            cdb_len = 10U;
        }

        uint8_t st = 0xff;
        if (!trace.rc) trace.lba = lba;
        int rc = bot_cmd(cdb, cdb_len, p, bytes, !is_write, 8000U, &st);
        if (rc) {
            /* Never repeat a write after an ambiguous completion. */
            if (!trace.rc) {
                trace.rc = rc;
                if (st == 1) scsi_request_sense();
            }
            return rc;
        }
        if (is_write) trace.write_bytes += bytes;
        else trace.read_bytes += bytes;
        lba += (uint64_t)n;
        p   += bytes;
        rem -= n;
    }
    return 0;
}

int kern_msc_read(uint64_t lba, uint32_t count, void *buf)
{
    return scsi_rw(false, lba, count, buf);
}

int kern_msc_write(uint64_t lba, uint32_t count, const void *buf)
{
    return scsi_rw(true, lba, count, (void *)buf);
}

int kern_msc_sync_cache(void)
{
    if (!g_msc.ready) return -19;
    uint8_t cdb[10] = { 0x35U, 0, 0, 0, 0, 0, 0, 0, 0, 0 }; /* SYNCHRONIZE CACHE(10) */
    uint8_t st = 0U;
    int rc = bot_cmd(cdb, 10U, NULL, 0U, false, 8000U, &st);
    if (rc && !trace.rc) {
        trace.rc = rc;
        if (st == 1) scsi_request_sense();
    }
    return rc;
}

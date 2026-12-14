/*
 * Lumix Lightbulb OS — Unified USB-C SSD Recording Sink (kernel/kern_ssd.c)
 *
 * Supports two transparent backends under one uniform kern_ssd_*() API:
 *  - Path L (Linux mailbox): Linux helper lb-ssd owns xHCI + filesystem and
 *    services commands through lb_ssd_mailbox_t at LANTERN_IPC_UNCACHED.
 *  - Path R (RTOS native):   Bare-metal DWC3 + polling xHCI + SCSI BOT +
 *    MBR/GPT + streaming exFAT (kern_usb_xhci.c / kern_usb_msc.c / kern_exfat.c).
 */
#include "lantern_internal.h"
#include "lb_ssd.h"
#include "lantern_raw.h"
#include <stdio.h>
#include <string.h>

#ifdef LANTERN_HOST_TEST
lb_ssd_mailbox_t lb_ssd_host_box;
#define BOX (&lb_ssd_host_box)
#else
#define BOX ((volatile lb_ssd_mailbox_t *)LANTERN_IPC_UNCACHED)
#endif

static const uint8_t *pool;
static size_t cap;
static uint32_t started;
static bool pending, opened, failed;

/* Path R (RTOS native xHCI + MSC + exFAT) state */
static bool             g_rtos_mounted;
static bool             g_rtos_opened;
static bool             g_rtos_pending;
static int              g_rtos_last_rc;
static size_t           g_rtos_last_written;
static lb_usb_dev_info_t g_rtos_usb;
static bool verify_take;
static uint32_t verify_crc;
static uint64_t verify_bytes, verify_submitted;
static lb_msc_info_t     g_rtos_msc;
static lb_exfat_info_t   g_rtos_ef;

/* Dedicated background SMP writer task ("LBSSD") so USB SSD bulk writes run
 * in parallel with sensor capture and 3-core RAW encoding instead of blocking! */
static const void       *g_rtos_job_src;
static size_t            g_rtos_job_bytes;
static volatile uint32_t g_rtos_job_req;
static volatile uint32_t g_rtos_job_ack;
static volatile uint32_t g_rtos_wr_alive;
static volatile uint32_t g_rtos_wr_stop;

#ifndef LANTERN_HOST_TEST
typedef struct {
    void     *exinf;
    uint32_t  tskatr;
    uint32_t  _pad0;
    void    (*task)(int32_t stacd, void *exinf);
    int32_t   itskpri;
    int32_t   stksz;
    int32_t   sstksz;
    int32_t   _pad1;
    void     *stkptr;
    void     *uatb;
    int32_t   lsid;
    int32_t   resid;
    char      dsname[8];
    void     *bufptr;
} ssd_T_CTSK;

typedef int32_t (*ssd_cre_tsk_fn)(const ssd_T_CTSK *pk_ctsk);
typedef int32_t (*ssd_sta_tsk_fn)(int32_t tskid, int32_t stacd);
typedef void    (*ssd_exd_tsk_fn)(void);
typedef int32_t (*ssd_slp_tsk_fn)(int32_t tmout);

static void ssd_writer_entry(int32_t stacd, void *exinf)
{
    (void)stacd; (void)exinf;
    ssd_slp_tsk_fn slp = (ssd_slp_tsk_fn)S5II_TK_SLP_TSK_VA;
    ssd_exd_tsk_fn exd = (ssd_exd_tsk_fn)S5II_TK_EXD_TSK_VA;
    __atomic_store_n(&g_rtos_wr_alive, 1U, __ATOMIC_RELEASE);
    while (!__atomic_load_n(&g_rtos_wr_stop, __ATOMIC_ACQUIRE)) {
        uint32_t req = __atomic_load_n(&g_rtos_job_req, __ATOMIC_ACQUIRE);
        if (req == __atomic_load_n(&g_rtos_job_ack, __ATOMIC_RELAXED)) {
            slp(1);
            continue;
        }
        const void *src = g_rtos_job_src;
        size_t bytes    = g_rtos_job_bytes;
        if (verify_take) verify_submitted += bytes;
        int rc = kern_exfat_write(src, bytes);
        if (!rc && verify_take) {
            verify_crc = s5rv_crc32_extend(verify_crc, src, bytes);
            verify_bytes += bytes;
        }
        g_rtos_last_rc      = rc;
        g_rtos_last_written = (rc == 0) ? bytes : 0U;
        __asm__ volatile("dsb ishst" ::: "memory");
        __atomic_store_n(&g_rtos_job_ack, req, __ATOMIC_RELEASE);
    }
    __atomic_store_n(&g_rtos_wr_alive, 0U, __ATOMIC_RELEASE);
    exd();
}

static void ssd_writer_start(void)
{
    if (__atomic_load_n(&g_rtos_wr_alive, __ATOMIC_ACQUIRE)) return;
    __atomic_store_n(&g_rtos_wr_stop, 0U, __ATOMIC_RELEASE);
    uint32_t cur = __atomic_load_n(&g_rtos_job_req, __ATOMIC_ACQUIRE);
    __atomic_store_n(&g_rtos_job_ack, cur, __ATOMIC_RELEASE);

    ssd_T_CTSK c;
    memset(&c, 0, sizeof(c));
    c.tskatr  = 0x00000043U; /* TA_HLNG | TA_SSTKSZ | TA_DSNAME, general regs only */
    c.task    = ssd_writer_entry;
    /* Stay just below the three priority-118 encoders (and above pri-120 idle/UI)
     * so LBSSD never preempts an encoder band mid-frame (which previously cost
     * Band 2 10-17 ms/frame on SEN_6K3K) and flushes cleanly in the V-blank idle gap. */
    c.itskpri = 119;
    c.sstksz  = 0x8000;      /* 32 KiB stack */
    memcpy(c.dsname, "LBSSD\0\0\0", 8);

    ssd_cre_tsk_fn cre = (ssd_cre_tsk_fn)S5II_TK_CRE_TSK_VA;
    ssd_sta_tsk_fn sta = (ssd_sta_tsk_fn)S5II_TK_STA_TSK_VA;
    int32_t tid = cre(&c);
    if (tid <= 0) {
        lantern_log_printf("USBSSD: async writer create failed (%d), using sync\n", (int)tid);
        return;
    }
    if (sta(tid, 0) != 0) {
        lantern_log_printf("USBSSD: async writer start failed, using sync\n");
        return;
    }
    for (uint32_t i = 0; i < 40U && !__atomic_load_n(&g_rtos_wr_alive, __ATOMIC_ACQUIRE); i++)
        kern_sleep_ms(1);
}

static void ssd_writer_stop(void)
{
    if (!__atomic_load_n(&g_rtos_wr_alive, __ATOMIC_ACQUIRE)) return;
    /* Wait for any in-flight write to finish cleanly first */
    while (__atomic_load_n(&g_rtos_job_ack, __ATOMIC_ACQUIRE) !=
           __atomic_load_n(&g_rtos_job_req, __ATOMIC_ACQUIRE)) {
        kern_sleep_ms(1);
    }
    __atomic_store_n(&g_rtos_wr_stop, 1U, __ATOMIC_RELEASE);
    for (uint32_t i = 0; i < 100U && __atomic_load_n(&g_rtos_wr_alive, __ATOMIC_ACQUIRE); i++)
        kern_sleep_ms(1);
}
#else
static void ssd_writer_start(void) {}
static void ssd_writer_stop(void) {}
#endif

static bool linux_ssd_present(void)
{
    return !failed && BOX->magic == LB_SSD_MAGIC &&
           __atomic_load_n(&BOX->ready, __ATOMIC_ACQUIRE) == LB_SSD_MAGIC;
}

void kern_ssd_init(void *base, size_t bytes)
{
    kern_movie_init(base, bytes);
    pool = base;
    cap = bytes < LB_SSD_WINDOW ? bytes : LB_SSD_WINDOW;
    BOX->magic = 0;
    BOX->request = BOX->ack = 0;
    BOX->window = (uint32_t)cap;
    BOX->ready = 0;
    pending = opened = failed = false;
    g_rtos_mounted = g_rtos_opened = g_rtos_pending = false;
    g_rtos_last_rc = 0;
    g_rtos_last_written = 0;
    __atomic_store_n(&BOX->magic, LB_SSD_MAGIC, __ATOMIC_RELEASE);
}

int kern_ssd_rtos_unmount(void)
{
    if (!g_rtos_mounted && !kern_xhci_is_up()) return 0;
    kern_movie_cancel();
    ssd_writer_stop();
    lantern_log_printf("USBSSD: unmount open=%u pending=%u\n",
                       (unsigned)g_rtos_opened, (unsigned)g_rtos_pending);
    kern_log_flush_sd(true);
    int rc = 0;
    if (g_rtos_opened) {
        rc = kern_exfat_close_clip();
        g_rtos_opened = false;
    }
    kern_exfat_unmount();
    kern_msc_reset_state();
    lantern_log_printf("USBSSD: filesystem closed rc=%d, stopping host\n", rc);
    kern_log_flush_sd(true);
    kern_xhci_stop();
    lantern_log_printf("USBSSD: host stopped\n");
    kern_log_flush_sd(true);
    g_rtos_mounted      = false;
    g_rtos_pending      = false;
    g_rtos_last_rc      = 0;
    g_rtos_last_written = 0;
    return rc;
}

bool kern_ssd_rtos_mounted(void)
{
    return g_rtos_mounted && kern_exfat_is_mounted();
}

void kern_ssd_shutdown(void)
{
    if (g_rtos_mounted || kern_xhci_is_up()) {
        (void)kern_ssd_rtos_unmount();
    }
    __atomic_store_n(&BOX->magic, 0U, __ATOMIC_RELEASE);
}

bool kern_ssd_present(void)
{
    return kern_ssd_rtos_mounted() || linux_ssd_present();
}

bool kern_ssd_slow_link(void)
{
    return kern_ssd_rtos_mounted() && g_rtos_usb.speed < 4U;
}

static const char *usb_speed_name(uint8_t spd)
{
    switch (spd) {
        case 1U: return "FS";
        case 2U: return "LS";
        case 3U: return "HS";
        case 4U: return "SS";
        case 5U: return "SSP";
        default: return "NONE";
    }
}

static const char *part_type_name(uint8_t pt)
{
    switch (pt) {
        case 0U: return "SUPERFLOPPY";
        case 1U: return "MBR";
        case 2U: return "GPT";
        default: return "NONE";
    }
}

void kern_ssd_status_str(char *buf, size_t cap_out)
{
    if (!buf || cap_out == 0U) return;
    if (kern_ssd_rtos_mounted()) {
        uint64_t free_gb = ((uint64_t)g_rtos_ef.free_clusters * g_rtos_ef.cluster_bytes) >> 30;
        snprintf(buf, cap_out, "RTOS %s %uGB FREE", usb_speed_name(g_rtos_usb.speed), (unsigned)free_gb);
    } else if (linux_ssd_present()) {
        snprintf(buf, cap_out, "LINUX SSD READY");
    } else {
        snprintf(buf, cap_out, "USB SSD OFFLINE");
    }
}

static void write_usbssd_report(const char *status_line, int rc_stage,
                                const lb_usb_dev_info_t *usb,
                                const lb_msc_info_t *msc,
                                const lb_exfat_info_t *ef)
{
    char txt[2048];
    uint64_t cap_mb  = (msc->block_count * (uint64_t)msc->block_size) >> 20;
    uint64_t free_mb = ((uint64_t)ef->free_clusters * (uint64_t)ef->cluster_bytes) >> 20;
    int n = snprintf(txt, sizeof(txt),
        "# LUMIX LIGHTBULB OS — RTOS USB 3.1 SSD MOUNT REPORT\n"
        "SCHEMA=usbssd-v2\n"
        "FW_ID=%s\n"
        "STATUS=%s\n"
        "RC=%d\n"
        "DWC3_GCTL=0x%08x\n"
        "DWC3_GSTS=0x%08x\n"
        "XHCI_CAPLEN=0x%x\n"
        "XHCI_HCSPARAMS1=0x%08x\n"
        "XHCI_HCCPARAMS1=0x%08x\n"
        "XHCI_USBCMD=0x%08x\n"
        "XHCI_USBSTS=0x%08x\n"
        "XHCI_NPORTS=%u\n"
        "VBUS_PDR_PRE=0x%08x\n"
        "VBUS_PDR_POST=0x%08x\n"
        "VBUS_DDR=0x%08x\n"
        "VBUS_EPCR=0x%08x\n"
        "SUBMICON_ANCHOR=%u\n"
        "SUBMICON_HOST=%u->%u\n"
        "GLUE_RST64=0x%016lx\n"
        "GLUE_RST32=0x%08x\n"
        "GLUE_CTL32=0x%08x\n"
        "PORTSC=0x%08x 0x%08x 0x%08x 0x%08x\n"
        "USB_PORT=%u\n"
        "USB_SPEED=%s (%u)\n"
        "USB_SLOT=%u\n"
        "USB_VID_PID=%04x:%04x\n"
        "USB_BULK_EP=IN:%u(%uB) OUT:%u(%uB)\n"
        "SCSI_VENDOR=%s\n"
        "SCSI_PRODUCT=%s\n"
        "SCSI_REV=%s\n"
        "SCSI_BLOCK_BYTES=%u\n"
        "SCSI_BLOCKS=%lu\n"
        "SCSI_CAPACITY_MIB=%lu\n"
        "SCSI_RW16=%u\n"
        "EXFAT_CHECK=%s\n"
        "EXFAT_FLAGS=0x%04x\n"
        "EXFAT_VOLUME_SECTORS=%lu\n"
        "EXFAT_PART_SECTORS=%lu\n"
        "EXFAT_FATS=%u\n"
        "EXFAT_FAT_LBA=%lu\n"
        "EXFAT_FAT_SECTORS=%u\n"
        "EXFAT_HEAP_LBA=%lu\n"
        "EXFAT_ROOT_CLUSTER=%u\n"
        "EXFAT_PART=%s\n"
        "EXFAT_PART_LBA=%lu\n"
        "EXFAT_CLUSTER_BYTES=%u\n"
        "EXFAT_CLUSTERS=%u\n"
        "EXFAT_FREE_CLUSTERS=%u\n"
        "EXFAT_FREE_MIB=%lu\n",
        LANTERN_FW_ID_STR, status_line ? status_line : "", rc_stage,
        (unsigned)usb->gctl, (unsigned)usb->gsts,
        (unsigned)usb->caplength, (unsigned)usb->hcsparams1, (unsigned)usb->hccparams1,
        (unsigned)usb->usbcmd, (unsigned)usb->usbsts, (unsigned)usb->nports,
        (unsigned)usb->vbus_pdr_pre, (unsigned)usb->vbus_pdr_post,
        (unsigned)usb->vbus_ddr, (unsigned)usb->vbus_epcr,
        (unsigned)usb->submicon_anchor_ok,
        (unsigned)usb->submicon_host_pre, (unsigned)usb->submicon_host_post,
        (unsigned long)usb->glue_rst64, (unsigned)usb->glue_rst32, (unsigned)usb->glue_ctl32,
        (unsigned)usb->portsc[0], (unsigned)usb->portsc[1], (unsigned)usb->portsc[2], (unsigned)usb->portsc[3],
        (unsigned)usb->port, usb_speed_name(usb->speed), (unsigned)usb->speed,
        (unsigned)usb->slot_id, (unsigned)usb->vid, (unsigned)usb->pid,
        (unsigned)usb->bulk_in_ep, (unsigned)usb->bulk_in_mps,
        (unsigned)usb->bulk_out_ep, (unsigned)usb->bulk_out_mps,
        msc->vendor, msc->product, msc->rev,
        (unsigned)msc->block_size, (unsigned long)msc->block_count,
        (unsigned long)cap_mb, (unsigned)msc->use_rw16,
        ef->check ? ef->check : "not reached", (unsigned)ef->volume_flags,
        (unsigned long)ef->volume_sectors, (unsigned long)ef->part_sectors, (unsigned)ef->num_fats,
        (unsigned long)ef->fat_lba, ef->fat_sectors, (unsigned long)ef->heap_lba, ef->root_cluster,
        ef->check ? part_type_name(ef->part_type) : "NONE", (unsigned long)ef->part_lba,
        (unsigned)ef->cluster_bytes, (unsigned)ef->cluster_count,
        (unsigned)ef->free_clusters, (unsigned long)free_mb);
    if (n > 0) {
        size_t len = ((size_t)n < sizeof(txt)) ? (size_t)n : sizeof(txt) - 1U;
        char actual[64];
        actual[0] = '\0';
        (void)kern_broker_file_write("\\DATA\\USBSSD.TXT", txt, len, actual, sizeof(actual));
    }
}

int kern_ssd_rtos_mount(char *detail, size_t cap_out)
{
    if (linux_ssd_present()) {
        if (detail && cap_out) snprintf(detail, cap_out, "LINUX USB SSD ALREADY READY");
        return 0;
    }
    if (g_rtos_mounted) (void)kern_ssd_rtos_unmount();

    lb_usb_dev_info_t usb;
    lb_msc_info_t     msc;
    lb_exfat_info_t   ef;
    memset(&usb, 0, sizeof(usb));
    memset(&msc, 0, sizeof(msc));
    memset(&ef,  0, sizeof(ef));

    char err[96];
    err[0] = '\0';

    int rc = kern_xhci_start_and_enum(&usb, err, sizeof(err));
    if (rc != 0) {
        write_usbssd_report(err[0] ? err : "XHCI_ENUM_FAIL", rc, &usb, &msc, &ef);
        if (detail && cap_out) snprintf(detail, cap_out, "%s", err[0] ? err : "USB ENUM FAILED");
        lantern_log_printf("USBSSD: xHCI enum failed rc=%d (%s)\n", rc, err);
        kern_log_flush_sd(true);
        return rc;
    }

    rc = kern_msc_init(&usb, &msc);
    if (rc != 0) {
        snprintf(err, sizeof(err), "SCSI INIT FAIL (%d) %04x:%04x", rc, (unsigned)usb.vid, (unsigned)usb.pid);
        write_usbssd_report(err, rc, &usb, &msc, &ef);
        kern_xhci_stop();
        if (detail && cap_out) snprintf(detail, cap_out, "%s", err);
        lantern_log_printf("USBSSD: %s\n", err);
        return rc;
    }

    rc = kern_exfat_mount(&msc, &ef);
    if (rc != 0) {
        snprintf(err, sizeof(err), "EXFAT ERR %s (%d)", ef.check ? ef.check : "mount", rc);
        write_usbssd_report(err, rc, &usb, &msc, &ef);
        kern_msc_reset_state();
        kern_xhci_stop();
        if (detail && cap_out) snprintf(detail, cap_out, "%s", err);
        lantern_log_printf("USBSSD: %s\n", err);
        return rc;
    }

    g_rtos_usb     = usb;
    g_rtos_msc     = msc;
    g_rtos_ef      = ef;
    g_rtos_mounted = true;

    uint64_t free_gb = ((uint64_t)ef.free_clusters * (uint64_t)ef.cluster_bytes) >> 30;
    uint64_t free_mb = ((uint64_t)ef.free_clusters * (uint64_t)ef.cluster_bytes) >> 20;
    const char *dtag = (ef.volume_flags & 2U) ? " (DIRTY)" : "";
    if (free_gb > 0ULL) {
        snprintf(err, sizeof(err), "SSD OK%s %s %s %uGB FREE",
                 dtag, usb_speed_name(usb.speed), part_type_name(ef.part_type), (unsigned)free_gb);
    } else {
        snprintf(err, sizeof(err), "SSD OK%s %s %s %uMB FREE",
                 dtag, usb_speed_name(usb.speed), part_type_name(ef.part_type), (unsigned)free_mb);
    }
    write_usbssd_report("MOUNTED", 0, &usb, &msc, &ef);
    if (detail && cap_out) snprintf(detail, cap_out, "%s", err);
    lantern_log_printf("USBSSD: %s (%s %s)\n", err, msc.vendor, msc.product);
    return 0;
}

static int post(uint32_t op, uint32_t clip, uint32_t offset, uint32_t len)
{
    if (!linux_ssd_present()) return -19;
    if (pending) return -16;
    BOX->op = op;
    BOX->clip = clip;
    BOX->offset = offset;
    BOX->length = len;
    started = kern_time_ms();
    pending = true;
    __atomic_store_n(&BOX->request, BOX->request + 1U, __ATOMIC_RELEASE);
    return 0;
}

bool kern_ssd_busy(void)
{
    if (kern_ssd_rtos_mounted()) {
        if (!g_rtos_pending) return false;
        if (!__atomic_load_n(&g_rtos_wr_alive, __ATOMIC_ACQUIRE)) return false;
        return __atomic_load_n(&g_rtos_job_ack, __ATOMIC_ACQUIRE) !=
               __atomic_load_n(&g_rtos_job_req, __ATOMIC_ACQUIRE);
    }
#ifdef LANTERN_HOST_TEST
    lb_ssd_host_poll();
#endif
    return pending && __atomic_load_n(&BOX->ack, __ATOMIC_ACQUIRE) != BOX->request &&
           linux_ssd_present() && kern_time_ms() - started < 3000U;
}

int kern_ssd_wait(size_t *written)
{
    if (written) *written = 0;
    if (kern_ssd_rtos_mounted()) {
        if (!g_rtos_pending) return -22;
        while (kern_ssd_busy()) kern_sleep_ms(1);
        g_rtos_pending = false;
        if (written) *written = g_rtos_last_written;
        return g_rtos_last_rc;
    }
    if (!pending) return -22;
    while (kern_ssd_busy()) kern_sleep_ms(1);
    pending = false;
    if (__atomic_load_n(&BOX->ack, __ATOMIC_ACQUIRE) != BOX->request) {
        /* Do not reuse the channel after a lost response. */
        failed = true;
        kern_ssd_shutdown();
        return -110;
    }
    int result = BOX->result;
    if (result < 0) return result;
    if ((uint32_t)result != BOX->length) return -5;
    if (written) *written = (size_t)result;
    return 0;
}

static int command(uint32_t op, uint32_t clip)
{
    int rc = post(op, clip, 0, 0);
    return rc ? rc : kern_ssd_wait(NULL);
}

int kern_ssd_ping(void)
{
    if (kern_ssd_rtos_mounted()) return 0;
    return command(LB_PING, 0);
}

int kern_ssd_open(uint32_t clip)
{
    if (kern_ssd_rtos_mounted()) {
        if (g_rtos_opened || clip > 999U) return -22;
        kern_msc_timing_reset();
        int rc = kern_exfat_open_clip(clip);
        g_rtos_opened = (rc == 0);
        if (g_rtos_opened) ssd_writer_start();
        return rc;
    }
    if (opened || clip > 999U) return -22;
    int rc = command(LB_OPEN, clip);
    opened = !rc;
    return rc;
}

#ifdef LANTERN_HOST_TEST
const uint8_t *kern_ssd_host_pool(void) { return pool; }
#endif

static int submit_data(uint32_t op, const void *src, size_t bytes)
{
    uintptr_t off = (uintptr_t)src - (uintptr_t)pool;
    if (!opened || !pool || !bytes || bytes > LB_SSD_CHUNK ||
        (off & 7U) || off >= cap || bytes > cap - off) return -22;
#ifndef LANTERN_HOST_TEST
    lantern_dc_cvac_range((uintptr_t)src, bytes);
    __asm__ volatile("dsb sy" ::: "memory");
#endif
    return post(op, 0, (uint32_t)off, (uint32_t)bytes);
}

int kern_ssd_submit(const void *src, size_t bytes)
{
    if (kern_ssd_rtos_mounted()) {
        if (!g_rtos_opened || g_rtos_pending || !src || !bytes || bytes > LB_SSD_CHUNK) return -22;
        if (__atomic_load_n(&g_rtos_wr_alive, __ATOMIC_ACQUIRE)) {
            g_rtos_job_src   = src;
            g_rtos_job_bytes = bytes;
            g_rtos_pending   = true;
#ifndef LANTERN_HOST_TEST
            __asm__ volatile("dsb ishst" ::: "memory");
#endif
            __atomic_store_n(&g_rtos_job_req, g_rtos_job_req + 1U, __ATOMIC_RELEASE);
            return 0;
        }
        if (verify_take) verify_submitted += bytes;
        int rc = kern_exfat_write(src, bytes);
        if (!rc && verify_take) {
            verify_crc = s5rv_crc32_extend(verify_crc, src, bytes);
            verify_bytes += bytes;
        }
        g_rtos_pending      = true;
        g_rtos_last_rc      = rc;
        g_rtos_last_written = (rc == 0) ? bytes : 0U;
        return 0;
    }
    return submit_data(LB_WRITE, src, bytes);
}

int kern_ssd_frame_begin(void)
{
    if (kern_ssd_rtos_mounted()) {
        if (!g_rtos_opened || g_rtos_pending) return -22;
        return kern_exfat_frame_begin();
    }
    return opened ? command(LB_FRAME_BEGIN, 0) : -22;
}

int kern_ssd_frame_end(const void *header)
{
    if (kern_ssd_rtos_mounted()) {
        if (!g_rtos_opened || g_rtos_pending || !header) return -22;
        return kern_exfat_frame_end(header);
    }
    int rc = submit_data(LB_FRAME_END, header, sizeof(s5rv_frame_hdr_t));
    return rc ? rc : kern_ssd_wait(NULL);
}

int kern_ssd_close(void)
{
    if (kern_ssd_rtos_mounted()) {
        if (!g_rtos_opened || g_rtos_pending) return -22;
        ssd_writer_stop();
        g_rtos_opened = false;
        return kern_exfat_close_clip();
    }
    if (!opened || pending) return -22;
    opened = false;
    return command(LB_CLOSE, 0);
}

/* Host policy, task state and Linux request. Do not touch the clock-gated
 * controller. Log at most one row per tick and reserve space for the result. */
enum { TRACE_COLUMNS = 17, TRACE_ROW = 192, TRACE_TAIL = 192 };
static struct {
    uint32_t start, last, prev[TRACE_COLUMNS], samples, changes;
    uint64_t linux_cursor;
    size_t used;
    char text[8192];
} trace;

/* Inputs of 0x11d0881e0, before the state machine in 0x11cf63d00.
 * Preserve raw selectors for comparing USB tethering with normal operation. */
static uint32_t trace_byte(uintptr_t va)
{
    return (lantern_mmio_read32(va & ~3UL) >> (8 * (va & 3U))) & 255U;
}

static uint32_t policy_byte(unsigned offset)
{
    return trace_byte(S5II_USB_CONFIG_VA + offset);
}

void kern_ssd_trace_begin(void)
{
    trace.linux_cursor = kern_usb_log_cursor();
    trace.start = kern_time_ms();
    trace.last = trace.start - 50U;
    trace.samples = trace.changes = 0;
    trace.used = (size_t)snprintf(trace.text, sizeof(trace.text),
        "FW=%s\nSCHEMA=usbhost-v2\nms event state role previous setting writer "
        "policy latch request link_a link_b block flags_a flags_b gate saved link_mask\n", LANTERN_FW_ID_STR);
}

bool kern_ssd_trace_poll(bool stop, char *status, size_t cap_status)
{
    uint32_t now = kern_time_ms(), elapsed = now - trace.start;
    bool done = stop || elapsed >= 15000U;
    if (!done && now - trace.last < 50U) return false;
    trace.last = now;
    ++trace.samples;
    uint32_t v[TRACE_COLUMNS] = {
        lantern_mmio_read32(S5II_USB_HOST_EVENT_VA), lantern_mmio_read32(S5II_USB_HOST_STATE_VA),
        lantern_mmio_read32(S5II_USB_HOST_ROLE_VA), lantern_mmio_read32(S5II_USB_HOST_PREV_VA),
        trace_byte(S5II_USB_SETTING_VA), kern_ssd_present(),
        /* 0x11d0881e0 writes role 3 when inhibited. The other selector bytes
         * choose among roles 0/1 and the saved request for role 2. */
        policy_byte(0x6a08) | (policy_byte(0x6a23) << 8), policy_byte(0xba),
        lantern_mmio_read32(S5II_USB_REQUEST_VA),  /* USB_StartHost argument */
        lantern_mmio_read32(S5II_USB_LINK_A_VA), lantern_mmio_read32(S5II_USB_LINK_B_VA),
        trace_byte(S5II_USB_INHIBIT_VA),
        policy_byte(0x6a0a) | (policy_byte(0x6a25) << 8),
        policy_byte(0x6bfa) | (policy_byte(0x6bfb) << 8),
        lantern_mmio_read32(S5II_USB_GATE_VA),
        trace_byte(S5II_USB_SAVED_SETTING_VA), trace_byte(S5II_USB_LINK_MASK_VA)
    };
    bool changed = trace.samples > 1 && memcmp(v, trace.prev, sizeof(v));
    if (trace.samples == 1 || changed || done) {
        memcpy(trace.prev, v, sizeof(v));
        trace.changes += changed;
        size_t left = sizeof(trace.text) - trace.used;
        int n = snprintf(trace.text + trace.used, left,
            "%u %u %u %u %u %u %u %04x %u %u %u %u %u %04x %04x %u %u %u\n",
            (unsigned)elapsed, v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7],
            v[8], v[9], v[10], v[11], v[12], v[13], v[14], v[15], v[16]);
        if (n > 0 && (size_t)n < left) trace.used += (size_t)n;
    }
    if (!done && trace.used + TRACE_ROW + TRACE_TAIL < sizeof(trace.text)) {
        snprintf(status, cap_status, "USB %us  CONNECT SSD  SET:FINISH", (unsigned)((15999U - elapsed) / 1000U));
        return false;
    }
    char summary[144], actual[64];
    const char *linux_result = kern_usb_log_summary(trace.linux_cursor, summary, sizeof(summary));
    size_t left = sizeof(trace.text) - trace.used;
    int n = snprintf(trace.text + trace.used, left, "END=%s samples=%u changes=%u\n%s\n",
                     stop ? "key" : done ? "timer" : "full", trace.samples, trace.changes, linux_result);
    if (n > 0 && (size_t)n < left) trace.used += (size_t)n;
    int rc = kern_broker_file_write("\\DATA\\USBHOST.TXT", trace.text, trace.used, actual, sizeof(actual));
    snprintf(status, cap_status, "USBHOST.TXT %s", rc ? "WRITE FAILED" : done ? "SAVED" : "BUFFER FULL");
    return true;
}

/* Short, fixed LL12 recording on the established SRO path. Never change
 * the user's saved source, codec, crop or audio preferences. */
int kern_ssd_test_clip(char *detail, size_t size)
{
    if (!kern_ssd_rtos_mounted() || g_rtos_opened) {
        snprintf(detail, size, "ERR mount SSD first");
        return -19;
    }
    lantern_raw_rec_cfg_t cfg = {
        .codec_id = S5RV_CODEC_S5R2_LL12, .rec_mode = S5RV_REC_STREAM,
        .crop_id = S5RV_CROP_FULL, .tap_source = S5RV_TAP_SRO0_BIN,
        .usb_ssd = 1, .enable_payload_crc = 1, .max_frames = 3
    };
    lantern_raw_rec_result_t take = {0};
    verify_crc = 0;
    verify_bytes = verify_submitted = 0;
    kern_msc_trace_reset();
    uint32_t t0 = kern_time_ms();
    verify_take = true;
    int rc = kern_raw_record(&cfg, &take, NULL, NULL);
    verify_take = false;
    if (!rc && (take.stop_reason || take.frames_recorded != 3)) rc = -5;
    uint32_t t1 = kern_time_ms();
    const char *phase = "RECORD";
    if (!rc) {
        phase = "READBACK";
        rc = kern_exfat_verify_clip(verify_bytes, verify_crc);
        if (!rc) phase = "VERIFIED";
    }
    char report[768], path[64];
    int n = snprintf(report, sizeof(report),
                     "RC=%d\nSTAGE=%s\nCLIP=%s\nFRAMES=%u\nSUBMITTED=%lu\nBYTES=%lu\nCRC32=%08x\n"
                     "USB=%s\nREC_MS=%u\nVERIFY_MS=%u\n%s\n",
                     rc, phase, take.clip_path, take.frames_recorded, (unsigned long)verify_submitted,
                     (unsigned long)verify_bytes, verify_crc, usb_speed_name(g_rtos_usb.speed),
                     t1-t0, kern_time_ms()-t1, take.detail);
    if (n > 0 && (size_t)n < sizeof(report))
        n += kern_msc_trace_report(report+n, sizeof(report)-n);
    if (n > 0 && (size_t)n < sizeof(report))
        (void)kern_broker_file_write("\\DATA\\SSDTEST.TXT", report, n, path, sizeof(path));
    lantern_log_printf("USBSSD: test %s rc=%d accepted=%lu submitted=%lu\n",
                       phase, rc, (unsigned long)verify_bytes, (unsigned long)verify_submitted);
    kern_log_flush_sd(true);
    if (rc) {
        /* Do not leave a failed writer armed until Exit to Stock. */
        int urc = kern_ssd_rtos_unmount();
        snprintf(detail, size, "SSD %s ERR %d  %s", phase, rc, urc ? "CLOSE FAILED" : "UNMOUNTED");
    } else snprintf(detail, size, "SSD READBACK OK  %s", take.clip_path);
    return rc;
}

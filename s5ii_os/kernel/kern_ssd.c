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
static size_t cap, frame_pool_bytes;
static uint32_t started;
static bool pending, opened, failed;

/* Path R (RTOS native xHCI + MSC + exFAT) state */
static bool             g_rtos_mounted;
static bool             g_rtos_opened;
static bool             g_rtos_pending;
static int              g_rtos_last_rc;
static size_t           g_rtos_last_written;
static size_t           g_rtos_batch_written;
static lb_usb_dev_info_t g_rtos_usb;
static bool verify_take;
static uint32_t verify_crc;
static uint64_t verify_bytes, verify_submitted;
static lb_msc_info_t     g_rtos_msc;
static lb_exfat_info_t   g_rtos_ef;

/* Dedicated background SMP writer task ("LBSSD") so USB SSD bulk writes run
 * in parallel with sensor capture and 3-core RAW encoding instead of blocking!
 * An 8-slot SPSC ring lets 6K RCM absorb long SSD GC stalls without dropping frames. */
#define SSD_JOB_Q 8U
typedef struct {
    const void *src;
    size_t      bytes;
    bool        planes;
} ssd_job_t;
static ssd_job_t         g_rtos_jobs[SSD_JOB_Q];
static const void       *g_rtos_job_src;
static size_t            g_rtos_job_bytes;
#ifdef LANTERN_HOST_TEST
/* Emulate a slow controller which fetches the bank only at wait(). */
static bool deferred_plane;
#endif
static volatile uint32_t g_rtos_job_req;
static volatile uint32_t g_rtos_job_ack;
static volatile uint32_t g_rtos_wr_alive;
static volatile uint32_t g_rtos_wr_stop;
static int32_t           g_rtos_wr_tid;
static struct {
    uint64_t ticks;
    uint32_t count, max_us, over_24p;
} plane_timing;

static int write_planes(const void *src, size_t bytes)
{
    uint64_t t0 = lantern_cntvct();
    int rc = kern_exfat_write_planes(src, bytes);
    uint64_t elapsed = lantern_cntvct() - t0;
    if (!rc) {
        uint32_t us = (uint32_t)(elapsed / S5II_TICKS_PER_US);
        plane_timing.ticks += elapsed;
        ++plane_timing.count;
        if (us > plane_timing.max_us) plane_timing.max_us = us;
        if (elapsed >= S5II_CNTVCT_HZ / 24U) ++plane_timing.over_24p;
    }
    return rc;
}

/* Called only after joining the writer at close. Unlike the queue wait
 * counter these measurements include every data and status transfer. */
int kern_ssd_plane_report(char *out, size_t size)
{
    if (!plane_timing.count) return 0;
    return snprintf(out, size,
        "PLANE_WRITES=%u\nPLANE_WRITE_AVG_US=%u\nPLANE_WRITE_MAX_US=%u\nPLANE_WRITE_OVER_24P=%u\n",
        (unsigned)plane_timing.count,
        (unsigned)(plane_timing.ticks / plane_timing.count / S5II_TICKS_PER_US),
        (unsigned)plane_timing.max_us, (unsigned)plane_timing.over_24p);
}

#ifndef LANTERN_HOST_TEST
/* Exact verified 88-byte S5 II T_CTSK layout (matches kern_main.c / kern_raw_rec.c / kern_movie.c). */
typedef struct {
    void     *exinf;     /* +0x00 */
    uint32_t  tskatr;    /* +0x08 */
    uint32_t  _pad0;     /* +0x0C */
    void    (*task)(int32_t stacd, void *exinf); /* +0x10 */
    int32_t   itskpri;   /* +0x18 */
    int32_t   stksz;     /* +0x1C */
    int32_t   sstksz;    /* +0x20 */
    int32_t   _pad1;     /* +0x24 */
    void     *bufptr;    /* +0x28 */
    uint64_t  ttbr0;     /* +0x30 */
    uint32_t  asid;      /* +0x38 */
    int32_t   slicetime; /* +0x3C */
    uint32_t  domid;     /* +0x40 */
    uint32_t  _pad2;     /* +0x44 */
    uint64_t  assprc;    /* +0x48 */
    char      dsname[8]; /* +0x50 */
} ssd_T_CTSK;
_Static_assert(sizeof(ssd_T_CTSK) == 0x58U, "ssd_T_CTSK must match verified 88-byte RTOS T_CTSK");

typedef int32_t (*ssd_cre_tsk_fn)(const ssd_T_CTSK *pk_ctsk);
typedef int32_t (*ssd_sta_tsk_fn)(int32_t tskid, int32_t stacd);
typedef void    (*ssd_exd_tsk_fn)(void);
typedef int32_t (*ssd_slp_tsk_fn)(int32_t tmout);
typedef int32_t (*ssd_wup_tsk_fn)(int32_t tskid);
#define SSD_TK_WUP_TSK_VA  0x10F959E60UL  /* svc 0x801C0100: tk_wup_tsk(tskid) */

static void ssd_writer_entry(int32_t stacd, void *exinf)
{
    (void)stacd; (void)exinf;
    ssd_slp_tsk_fn slp = (ssd_slp_tsk_fn)S5II_TK_SLP_TSK_VA;
    ssd_exd_tsk_fn exd = (ssd_exd_tsk_fn)S5II_TK_EXD_TSK_VA;
    __atomic_store_n(&g_rtos_wr_alive, 1U, __ATOMIC_RELEASE);
    while (!__atomic_load_n(&g_rtos_wr_stop, __ATOMIC_ACQUIRE)) {
        uint32_t ack = __atomic_load_n(&g_rtos_job_ack, __ATOMIC_RELAXED);
        uint32_t req = __atomic_load_n(&g_rtos_job_req, __ATOMIC_ACQUIRE);
        if (req == ack) {
            slp(10); /* woken immediately via tk_wup_tsk on submit/stop */
            continue;
        }
        uint32_t slot   = ack & (SSD_JOB_Q - 1U);
        const void *src = g_rtos_jobs[slot].src;
        size_t bytes    = g_rtos_jobs[slot].bytes;
        bool planes     = g_rtos_jobs[slot].planes;
        if (verify_take) verify_submitted += bytes;
        int rc = g_rtos_last_rc ? g_rtos_last_rc
                                : (planes ? write_planes(src, bytes) : kern_exfat_write(src, bytes));
        if (!rc && verify_take) {
            verify_crc = s5rv_crc32_extend(verify_crc, src, bytes);
            verify_bytes += bytes;
        }
        g_rtos_last_rc      = rc;
        g_rtos_last_written = (rc == 0) ? bytes : 0U;
        if (rc == 0) g_rtos_batch_written += bytes;
        __asm__ volatile("dsb ishst" ::: "memory");
        __atomic_store_n(&g_rtos_job_ack, ack + 1U, __ATOMIC_RELEASE);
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
    /* Priority 117 (matching LBSEN V-blank, 1 above the pri-118 encoders) so CBWs
     * and xHCI doorbells fire with zero preemption lag (~7 us instead of ~298 us).
     * poll_event() yields via kern_sleep_ms(1) during bulk DMA and caps spins at
     * <= 600 us so encoders and lower-priority stock tasks are never starved. */
    c.itskpri = 117;
    c.sstksz  = 0x8000;      /* 32 KiB stack */
    memcpy(c.dsname, "LBSSD\0\0\0", 8);

    ssd_cre_tsk_fn cre = (ssd_cre_tsk_fn)S5II_TK_CRE_TSK_VA;
    ssd_sta_tsk_fn sta = (ssd_sta_tsk_fn)S5II_TK_STA_TSK_VA;
    int32_t tid = cre(&c);
    if (tid <= 0) {
        lantern_log_printf("USBSSD: async writer create failed (%d), using sync\n", (int)tid);
        return;
    }
    g_rtos_wr_tid = tid;
    if (sta(tid, 0) != 0) {
        g_rtos_wr_tid = 0;
        lantern_log_printf("USBSSD: async writer start failed, using sync\n");
        return;
    }
    for (uint32_t i = 0; i < 40U && !__atomic_load_n(&g_rtos_wr_alive, __ATOMIC_ACQUIRE); i++)
        kern_sleep_ms(1);
}

static void ssd_writer_stop(void)
{
    if (!__atomic_load_n(&g_rtos_wr_alive, __ATOMIC_ACQUIRE)) {
        g_rtos_wr_tid = 0;
        return;
    }
    /* Wait for any in-flight write to finish cleanly first */
    while (__atomic_load_n(&g_rtos_job_ack, __ATOMIC_ACQUIRE) !=
           __atomic_load_n(&g_rtos_job_req, __ATOMIC_ACQUIRE)) {
        kern_sleep_ms(1);
    }
    __atomic_store_n(&g_rtos_wr_stop, 1U, __ATOMIC_RELEASE);
    if (g_rtos_wr_tid > 0) (void)((ssd_wup_tsk_fn)SSD_TK_WUP_TSK_VA)(g_rtos_wr_tid);
    for (uint32_t i = 0; i < 100U && __atomic_load_n(&g_rtos_wr_alive, __ATOMIC_ACQUIRE); i++)
        kern_sleep_ms(1);
    g_rtos_wr_tid = 0;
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
    frame_pool_bytes = bytes;
    cap = bytes < LB_SSD_WINDOW ? bytes : LB_SSD_WINDOW;
    BOX->magic = 0;
    BOX->request = BOX->ack = 0;
    BOX->window = (uint32_t)cap;
    BOX->ready = 0;
    pending = opened = failed = false;
    g_rtos_mounted = g_rtos_opened = g_rtos_pending = false;
    g_rtos_last_rc = 0;
    g_rtos_last_written = 0;
    g_rtos_batch_written = 0;
    __atomic_store_n(&BOX->magic, LB_SSD_MAGIC, __ATOMIC_RELEASE);
}

int kern_ssd_rtos_unmount(void)
{
    if (!g_rtos_mounted && !kern_xhci_is_up()) return 0;
    if (kern_movie_direct_recording()) return -16;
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
        "USB_BULK_BURST=IN:%u OUT:%u\n"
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
        (unsigned)usb->bulk_in_burst, (unsigned)usb->bulk_out_burst,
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
#ifdef LANTERN_HOST_TEST
        if (deferred_plane) return true;
#endif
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
#ifdef LANTERN_HOST_TEST
        if (deferred_plane) {
            g_rtos_last_rc = write_planes(g_rtos_job_src, g_rtos_job_bytes);
            g_rtos_last_written = g_rtos_last_rc ? 0U : g_rtos_job_bytes;
            if (!g_rtos_last_rc) g_rtos_batch_written += g_rtos_job_bytes;
            deferred_plane = false;
        }
#endif
        /* A timeout here cannot safely return the active DMA buffer to the
         * encoder. Record the stalled job once while the transport retries. */
        uint32_t wait_start = kern_time_ms();
        bool reported = false;
        while (kern_ssd_busy()) {
            if (!reported && kern_time_ms() - wait_start >= 2000U) {
                lantern_log_printf("SSD: writer stalled req=%u ack=%u bytes=%u\n",
                                   (unsigned)g_rtos_job_req, (unsigned)g_rtos_job_ack,
                                   (unsigned)g_rtos_job_bytes);
                reported = true;
            }
            kern_sleep_ms(1);
        }
        g_rtos_pending = false;
        if (written) *written = g_rtos_batch_written;
        g_rtos_batch_written = 0;
        g_rtos_last_written  = 0;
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
        kern_msc_trace_reset();
        kern_msc_timing_reset();
        memset(&plane_timing, 0, sizeof(plane_timing));
        int rc = kern_exfat_open_clip(clip);
        g_rtos_opened = (rc == 0);
        if (g_rtos_opened) {
            g_rtos_last_rc = 0;
            g_rtos_last_written = 0;
            g_rtos_batch_written = 0;
            ssd_writer_start();
        }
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

/* Only DMA-backed SEN and RCM frames may exceed the mailbox chunk size. Hold the
 * entire bank until the writer acknowledges every BOT command. */
static int ssd_submit_buffer(const void *src, size_t bytes, size_t prefix, bool allow_queue)
{
    if (!src || !bytes || (!prefix && bytes > LB_SSD_CHUNK)) return -22;
    if (kern_ssd_rtos_mounted()) {
        if (!g_rtos_opened) return -22;
        if (!allow_queue && g_rtos_pending) return -22;
#ifdef LANTERN_HOST_TEST
        if (prefix && !allow_queue) {
            g_rtos_job_src = src;
            g_rtos_job_bytes = bytes;
            deferred_plane = g_rtos_pending = true;
            return 0;
        }
#else
        if (prefix) {
            /* SEN or RCM owns the rest of the cache-clean bank. Clean AND invalidate
             * the CPU-written prefix so no cached lines linger across arena wraps, then
             * hand the uncached alias directly to xHCI without a 23 MB cache walk. */
            lantern_dc_civac_range((uintptr_t)src, prefix);
            __asm__ volatile("dsb sy" ::: "memory");
            src = (const void *)((uintptr_t)src + LANTERN_UNCACHED_DELTA);
        }
#endif
        if (__atomic_load_n(&g_rtos_wr_alive, __ATOMIC_ACQUIRE)) {
            uint32_t req = __atomic_load_n(&g_rtos_job_req, __ATOMIC_RELAXED);
            uint32_t ack = __atomic_load_n(&g_rtos_job_ack, __ATOMIC_ACQUIRE);
            if ((uint32_t)(req - ack) >= SSD_JOB_Q) return -16;
            uint32_t slot = req & (SSD_JOB_Q - 1U);
            g_rtos_jobs[slot].src    = src;
            g_rtos_jobs[slot].bytes  = bytes;
            g_rtos_jobs[slot].planes = (prefix != 0);
            g_rtos_job_src           = src;
            g_rtos_job_bytes         = bytes;
            g_rtos_pending           = true;
#ifndef LANTERN_HOST_TEST
            __asm__ volatile("dsb ishst" ::: "memory");
#endif
            __atomic_store_n(&g_rtos_job_req, req + 1U, __ATOMIC_RELEASE);
#ifndef LANTERN_HOST_TEST
            if (g_rtos_wr_tid > 0) (void)((ssd_wup_tsk_fn)SSD_TK_WUP_TSK_VA)(g_rtos_wr_tid);
#endif
            return 0;
        }
        if (verify_take) verify_submitted += bytes;
        int rc = g_rtos_last_rc ? g_rtos_last_rc
                                : (prefix ? write_planes(src, bytes) : kern_exfat_write(src, bytes));
        if (!rc && verify_take) {
            verify_crc = s5rv_crc32_extend(verify_crc, src, bytes);
            verify_bytes += bytes;
        }
        uint32_t req = __atomic_load_n(&g_rtos_job_req, __ATOMIC_RELAXED) + 1U;
        __atomic_store_n(&g_rtos_job_req, req, __ATOMIC_RELEASE);
        __atomic_store_n(&g_rtos_job_ack, req, __ATOMIC_RELEASE);
        g_rtos_pending      = true;
        g_rtos_last_rc      = rc;
        g_rtos_last_written = (rc == 0) ? bytes : 0U;
        if (rc == 0) g_rtos_batch_written += bytes;
        return allow_queue ? rc : 0;
    }
    return prefix ? -19 : submit_data(LB_WRITE, src, bytes);
}

int kern_ssd_submit(const void *src, size_t bytes)
{
    return ssd_submit_buffer(src, bytes, 0, false);
}

static const uint8_t *g_rcm_arena;
static size_t g_rcm_arena_bytes;

void kern_ssd_set_rcm_arena(const void *base, size_t bytes)
{
    bool ok = base && bytes && !(((uintptr_t)base | bytes) & 4095U);
    g_rcm_arena = ok ? (const uint8_t *)base : NULL;
    g_rcm_arena_bytes = ok ? bytes : 0U;
}

static int submit_dma_in(const uint8_t *base, size_t len, const void *src, size_t prefix, size_t payload, bool allow_queue)
{
    uintptr_t off = (uintptr_t)src - (uintptr_t)base;
    if (!base || !src || !prefix || prefix > 256U*1024U || !payload ||
        ((prefix | payload | off) & 4095U) ||
        off >= len || prefix + payload > len - off ||
        !kern_ssd_rtos_mounted() || kern_ssd_slow_link() || verify_take) return -22;
    return ssd_submit_buffer(src, prefix + payload, prefix, allow_queue);
}

static int submit_dma_frame(const void *src, size_t prefix, size_t payload, bool allow_queue)
{
    return submit_dma_in(pool, frame_pool_bytes, src, prefix, payload, allow_queue);
}

int kern_ssd_submit_planes(const void *src, size_t prefix, size_t payload)
{
    if (payload > 3968U*9216U || payload % 9216U) return -22;
    return submit_dma_frame(src, prefix, payload, false);
}

int kern_ssd_submit_rcm(const void *src, size_t prefix, size_t payload)
{
    const uint8_t *p = (const uint8_t *)src;
    if (g_rcm_arena && p >= g_rcm_arena && p < g_rcm_arena + g_rcm_arena_bytes)
        return submit_dma_in(g_rcm_arena, g_rcm_arena_bytes, src, prefix, payload, true);
    if (payload > 30U*1048576U) return -22;
    return submit_dma_frame(src, prefix, payload, true);
}

uint32_t kern_ssd_rcm_submitted(void)
{
    return __atomic_load_n(&g_rtos_job_req, __ATOMIC_ACQUIRE);
}

uint32_t kern_ssd_rcm_completed(void)
{
    return __atomic_load_n(&g_rtos_job_ack, __ATOMIC_ACQUIRE);
}

int kern_ssd_rcm_wait_until(uint32_t target_ack)
{
    if (!kern_ssd_rtos_mounted()) return -22;
    if (!__atomic_load_n(&g_rtos_wr_alive, __ATOMIC_ACQUIRE)) {
        g_rtos_pending = false;
        return g_rtos_last_rc;
    }
    uint32_t wait_start = kern_time_ms();
    bool reported = false;
    while ((int32_t)(__atomic_load_n(&g_rtos_job_ack, __ATOMIC_ACQUIRE) - target_ack) < 0) {
        if (!reported && kern_time_ms() - wait_start >= 2000U) {
            lantern_log_printf("SSD: rcm writer stalled ack=%u target=%u req=%u\n",
                               (unsigned)g_rtos_job_ack, (unsigned)target_ack,
                               (unsigned)g_rtos_job_req);
            reported = true;
        }
        kern_sleep_ms(1);
    }
    return g_rtos_last_rc;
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

/* Multi-GB sustained sequential USB-C SSD write benchmark (4 MiB chunks on hardware).
 * Separately measures:
 *   - STREAM_MBPS:         pure sequential xHCI/exFAT write throughput (before SYNCHRONIZE CACHE)
 *   - TAIL_MBPS:           second-half throughput (within-SLC steady check; not full-drive NAND exhaustion)
 *   - TOTAL_WITH_SYNC_MBPS: end-to-end including final SYNCHRONIZE CACHE + dir commit
 * Writes a clean SSDBENnn.BIN file, supports live progress + early cancel, and saves
 * DATA/SSDBENCH.TXT on SD for offline inspection. */
int kern_ssd_bench_sustained(uint32_t target_mib, uint32_t *stream_mbps_x10_out,
                             uint32_t *tail_mbps_x10_out, char *detail, size_t detail_cap,
                             lb_ssd_bench_cb_t cb, void *cb_ctx)
{
    if (stream_mbps_x10_out) *stream_mbps_x10_out = 0U;
    if (tail_mbps_x10_out)   *tail_mbps_x10_out   = 0U;
    if (!kern_ssd_rtos_mounted() || g_rtos_opened || kern_movie_active()) {
        if (detail && detail_cap) snprintf(detail, detail_cap, "ERR mount SSD first");
        return -19;
    }
    if (!pool || cap < 65536U) {
        if (detail && detail_cap) snprintf(detail, detail_cap, "ERR pool unavailable");
        return -12;
    }

    const size_t chunk = (cap >= 4U * 1048576U) ? (4U * 1048576U) : 65536U;
    uint32_t iters = (chunk >= 4U * 1048576U) ? ((target_mib >= 4U) ? (target_mib / 4U) : 16U) : 4U;
    uint64_t free_bytes = (uint64_t)g_rtos_ef.free_clusters * (uint64_t)g_rtos_ef.cluster_bytes;
    if (free_bytes < (uint64_t)chunk) {
        if (detail && detail_cap) snprintf(detail, detail_cap, "SSD bench: low free space");
        return -28;
    }
    uint32_t max_iters = (uint32_t)((free_bytes / 2ULL) / chunk);
    if (max_iters < 1U) max_iters = 1U;
    if (iters > max_iters) iters = max_iters;
    const uint32_t total_mib = (uint32_t)(((uint64_t)iters * chunk) >> 20);

    /* Fill one 4 MiB buffer with incompressible pseudo-random bytes so NVMe flash writes real blocks */
    uint8_t *buf = (uint8_t *)(uintptr_t)pool;
    uint32_t seed = 0x12345678U;
    for (size_t i = 0; i < chunk; i += 4U) {
        seed = seed * 1664525U + 1013904223U;
        buf[i + 0U] = (uint8_t)(seed);
        buf[i + 1U] = (uint8_t)(seed >> 8);
        buf[i + 2U] = (uint8_t)(seed >> 16);
        buf[i + 3U] = (uint8_t)(seed >> 24);
    }

    char fname[24];
    fname[0] = '\0';
    int rc = kern_exfat_open_bench(fname, sizeof(fname));
    if (rc != 0) {
        if (detail && detail_cap) snprintf(detail, detail_cap, "SSD bench open failed (%d)", rc);
        return rc;
    }

    kern_msc_trace_reset();
    kern_msc_timing_reset();
    uint64_t t0 = lantern_cntvct();
    uint64_t t_mid = t0;
    uint32_t mid_iter = iters / 2U;
    uint32_t worst_ms = 0U;
    uint32_t done_iters = 0U;
    bool cancelled = false;
    for (uint32_t i = 0; i < iters; i++) {
        if (i == mid_iter) t_mid = lantern_cntvct();
        uint64_t c0 = lantern_cntvct();
        rc = kern_exfat_write(buf, chunk);
        uint64_t c1 = lantern_cntvct();
        if (rc != 0) break;
        uint32_t cms = (uint32_t)((c1 > c0 ? (c1 - c0) : 0ULL) / S5II_TICKS_PER_MS);
        if (cms > worst_ms) worst_ms = cms;
        done_iters++;
        if (cb && ((done_iters & 7U) == 0U || done_iters == iters)) {
            uint64_t el = (c1 > t0) ? (c1 - t0) : 1ULL;
            uint32_t cur10 = (uint32_t)(((uint64_t)done_iters * chunk * 240ULL) / el);
            uint32_t done_mib = (uint32_t)(((uint64_t)done_iters * chunk) >> 20);
            if (!cb(done_mib, total_mib ? total_mib : 1U, cur10, worst_ms, cb_ctx)) {
                cancelled = true;
                break;
            }
        }
    }
    uint64_t t_stream_end = lantern_cntvct();
    int crc = kern_exfat_close_clip();
    uint64_t t_sync_end = lantern_cntvct();
    if (!rc && crc) rc = crc;

    uint64_t dt_stream = (t_stream_end > t0) ? (t_stream_end - t0) : 1ULL;
    uint64_t dt_total  = (t_sync_end > t0) ? (t_sync_end - t0) : 1ULL;
    uint64_t dt_sync   = (t_sync_end > t_stream_end) ? (t_sync_end - t_stream_end) : 0ULL;
    uint64_t wrote = (uint64_t)done_iters * chunk;
    /* Decimal MB/s * 10 = (bytes * CNTVCT_HZ * 10) / (ticks * 1,000,000) = (bytes * 240) / ticks */
    uint32_t stream10 = (rc == 0 && done_iters > 0U) ? (uint32_t)((wrote * 240ULL) / dt_stream) : 0U;
    uint32_t total10  = (rc == 0 && done_iters > 0U) ? (uint32_t)((wrote * 240ULL) / dt_total) : 0U;
    uint32_t tail10   = stream10;
    if (rc == 0 && done_iters > mid_iter && t_stream_end > t_mid) {
        uint64_t tail_bytes = (uint64_t)(done_iters - mid_iter) * chunk;
        tail10 = (uint32_t)((tail_bytes * 240ULL) / (t_stream_end - t_mid));
    }
    if (stream_mbps_x10_out) *stream_mbps_x10_out = stream10;
    if (tail_mbps_x10_out)   *tail_mbps_x10_out   = tail10;

    char rep[1280], actual[64];
    int n = snprintf(rep, sizeof(rep),
        "# LUMIX LIGHTBULB OS — USB-C SSD SUSTAINED BENCHMARK\n"
        "SCHEMA=ssdbench-v2\n"
        "FW_ID=%s\n"
        "RC=%d\n"
        "CANCELLED=%u\n"
        "FILE=%s\n"
        "USB_SPEED=%s (%u)\n"
        "USB_BULK_BURST=IN:%u OUT:%u\n"
        "BYTES=%lu\n"
        "MIB=%u\n"
        "CHUNK_BYTES=%u\n"
        "STREAM_MS=%u\n"
        "SYNC_CLOSE_MS=%u\n"
        "ELAPSED_MS=%u\n"
        "WORST_CHUNK_MS=%u\n"
        "STREAM_MBPS=%u.%u\n"
        "TAIL_MBPS=%u.%u\n"
        "SUSTAINED_MBPS=%u.%u\n",
        LANTERN_FW_ID_STR, rc, cancelled ? 1U : 0U, fname,
        usb_speed_name(g_rtos_usb.speed), (unsigned)g_rtos_usb.speed,
        (unsigned)g_rtos_usb.bulk_in_burst, (unsigned)g_rtos_usb.bulk_out_burst,
        (unsigned long)wrote, (unsigned)(wrote >> 20), (unsigned)chunk,
        (unsigned)(dt_stream / S5II_TICKS_PER_MS),
        (unsigned)(dt_sync / S5II_TICKS_PER_MS),
        (unsigned)(dt_total / S5II_TICKS_PER_MS), (unsigned)worst_ms,
        (unsigned)(stream10 / 10U), (unsigned)(stream10 % 10U),
        (unsigned)(tail10 / 10U), (unsigned)(tail10 % 10U),
        (unsigned)(total10 / 10U), (unsigned)(total10 % 10U));
    if (n > 0 && (size_t)n < sizeof(rep))
        n += kern_msc_timing_report(rep + n, sizeof(rep) - (size_t)n);
    if (n > 0 && (size_t)n < sizeof(rep))
        (void)kern_broker_file_write("\\DATA\\SSDBENCH.TXT", rep, (size_t)n, actual, sizeof(actual));

    if (detail && detail_cap) {
        if (rc == 0) {
            snprintf(detail, detail_cap, "SSD %uM %s: %u.%u MB/s (2nd-half %u.%u, max %ums)",
                     (unsigned)(wrote >> 20), usb_speed_name(g_rtos_usb.speed),
                     (unsigned)(stream10 / 10U), (unsigned)(stream10 % 10U),
                     (unsigned)(tail10 / 10U), (unsigned)(tail10 % 10U), (unsigned)worst_ms);
        } else {
            snprintf(detail, detail_cap, "SSD bench ERR %d", rc);
        }
    }
    return rc;
}

int kern_ssd_bench_64m(uint32_t *mbps_x10_out, char *detail, size_t detail_cap)
{
    return kern_ssd_bench_sustained(64U, mbps_x10_out, NULL, detail, detail_cap, NULL, NULL);
}

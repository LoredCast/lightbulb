/* Linux file writer for a mounted USB exFAT volume. No block writes, mount,
 * module loading, device role changes or data supplied paths. */
#include "lb_ssd.h"
#include "lantern_raw.h"
#include "lantern_mem.h"

#ifdef LANTERN_HOST_TEST
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include "lantern_internal.h"
static int make_file(int d, const char *path) {
    int fd = openat(d, path, O_CREAT | O_EXCL | O_WRONLY, 0600);
    return fd < 0 ? -errno : fd;
}
static long put(int fd, const void *buf, size_t n) {
    long rc = write(fd, buf, n);
    return rc < 0 ? -errno : rc;
}
static int sync_file(int fd) { return fsync(fd) ? -errno : 0; }
static int close_file(int fd) { return close(fd) ? -errno : 0; }
#else
/* Freestanding AArch64 Linux ABI, no dependency on the camera's libc. */
static long call(long nr, long a, long b, long c, long d, long e, long f)
{
    register long x0 asm("x0") = a, x1 asm("x1") = b, x2 asm("x2") = c;
    register long x3 asm("x3") = d, x4 asm("x4") = e, x5 asm("x5") = f;
    register long x8 asm("x8") = nr;
    asm volatile("svc 0" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5), "r"(x8) : "memory", "cc");
    return x0;
}
static int make_file(int d, const char *path) {
    return call(56, d, (long)path, 1 | 0100 | 0200, 0600, 0, 0);
}
static long put(int fd, const void *buf, size_t n) { return call(64, fd, (long)buf, n, 0, 0, 0); }
static int sync_file(int fd) { return call(82, fd, 0, 0, 0, 0, 0); }
static int close_file(int fd) { return call(57, fd, 0, 0, 0, 0, 0); }
#endif

static int root = -1, file = -1;
static volatile lb_ssd_mailbox_t *box;
static const volatile uint8_t *pool;
static size_t window;

#ifdef LANTERN_HOST_TEST
static bool volume_live(void) { return root >= 0; }
#else
static bool volume_live(void);
#endif

/* Backfill only the 32-byte frame header reserved in this newly created
 * file. A position is never supplied by the other core. Keep the write
 * cursor at EOF so interleaved audio and later frames append normally. */
static long frame_start = -1;
static long cursor(void)
{
#ifdef LANTERN_HOST_TEST
    long pos = lseek(file, 0, SEEK_CUR);
    return pos < 0 ? -errno : pos;
#else
    return call(62, file, 0, 1, 0, 0, 0);
#endif
}

static int frame_begin(void)
{
    if (file < 0 || frame_start >= 0) return -22;
    long pos = cursor();
    if (pos < (long)sizeof(s5rv_file_hdr_t)) return -22;
    frame_start = pos;
    static const s5rv_frame_hdr_t blank;
    long n = put(file, &blank, sizeof(blank));
    return n == sizeof(blank) ? 0 : -5;
}

static int frame_end(uint32_t off, uint32_t len)
{
    if (file < 0 || frame_start < 0 || len != sizeof(s5rv_frame_hdr_t) ||
        off >= window || len > window - off || (off & 7U)) return -22;
    s5rv_frame_hdr_t hdr;
    for (size_t i = 0; i < sizeof(hdr); ++i) ((uint8_t *)&hdr)[i] = pool[off+i];
    long end = cursor();
    if (hdr.magic != S5RV_FRAME_MAGIC || !hdr.payload_bytes || end < frame_start ||
        end - frame_start != (long)sizeof(hdr) + hdr.payload_bytes) return -22;
#ifdef LANTERN_HOST_TEST
    long n = pwrite(file, &hdr, sizeof(hdr), frame_start);
#else
    long n = call(68, file, (long)&hdr, sizeof(hdr), frame_start, 0, 0);
#endif
    if (n != sizeof(hdr)) return -5;
    frame_start = -1;
    return (int)n;
}

static int finish(void)
{
    if (file < 0) return -9;
    bool incomplete = frame_start >= 0;
    if (incomplete) {
        /* Retain every committed frame if compression or a write failed.
         * Even if truncation fails, the blank header stops the clip reader. */
#ifdef LANTERN_HOST_TEST
        (void)ftruncate(file, frame_start);
#else
        (void)call(46, file, frame_start, 0, 0, 0, 0);
#endif
        frame_start = -1;
    }
    int rc = sync_file(file);
    int end = close_file(file);
    file = -1;
    return rc ? rc : end ? end : incomplete ? -5 : 0;
}

static int request(uint32_t seq)
{
    uint32_t clip = box->clip, off = box->offset, n = box->length;
    switch (box->op) {
    case LB_PING: return !volume_live() ? -19 : file < 0 ? 0 : -16;
    case LB_OPEN: {
        if (file >= 0 || clip > 999) return -22;
        if (!volume_live()) return -19;
        char path[] = "RAW000.BIN";
        path[3] += clip / 100;
        path[4] += (clip / 10) % 10;
        path[5] += clip % 10;
        file = make_file(root, path);
        return file < 0 ? file : 0;
    }
    case LB_WRITE: {
        if (file < 0 || !n || n > LB_SSD_CHUNK || off >= window || n > window - off || (off & 7U))
            return -22;
        /* /dev/exmem may use device memory attributes. Read aligned words,
         * then issue filesystem writes from ordinary Linux memory. */
        static uint64_t block[32768];
        size_t done = 0;
        while (done < n) {
            size_t len = n - done;
            if (len > sizeof(block)) len = sizeof(block);
            const volatile uint8_t *src = pool + off + done;
            for (size_t i = 0; i < len / 8; i++)
                block[i] = ((const volatile uint64_t *)src)[i];
            for (size_t i = len & ~(size_t)7; i < len; i++) ((uint8_t *)block)[i] = src[i];
            if (box->magic != LB_SSD_MAGIC || box->request != seq) return -125;
            for (size_t i = 0; i < len;) {
                long rc = put(file, (uint8_t *)block + i, len - i);
                if (rc == -4) continue;
                if (rc <= 0) return rc ? (int)rc : -5;
                i += rc;
            }
            done += len;
        }
        return (int)n;
    }
    case LB_FRAME_BEGIN: return frame_begin();
    case LB_FRAME_END: return frame_end(off, n);
    case LB_CLOSE: return finish();
    default: return -22;
    }
}

static void poll_request(void)
{
    uint32_t seq = __atomic_load_n(&box->request, __ATOMIC_ACQUIRE);
    if (seq == box->ack || box->magic != LB_SSD_MAGIC) return;
    int result = request(seq);
    if (box->magic != LB_SSD_MAGIC || box->request != seq) return;
    box->result = result;
    __atomic_store_n(&box->ack, seq, __ATOMIC_RELEASE);
}

#ifdef LANTERN_HOST_TEST
int lb_ssd_host_attach(const char *dir)
{
    if (root >= 0) return -16;
    root = open(dir, O_RDONLY | O_DIRECTORY);
    if (root < 0) return -errno;
    box = &lb_ssd_host_box;
    pool = kern_ssd_host_pool();
    window = box->window;
    box->ready = LB_SSD_MAGIC;
    return 0;
}
void lb_ssd_host_poll(void) { if (root >= 0) poll_request(); }
void lb_ssd_host_detach(void)
{
    if (root < 0) return;
    box->ready = 0;
    if (file >= 0) finish();
    close_file(root);
    root = -1;
}
#else
static int open_path(const char *p, int flags) {
    return call(56, -100, (long)p, flags, 0, 0, 0);
}
static bool prefix(const char *s, const char *pattern)
{
    while (*pattern) if (*s++ != *pattern++) return false;
    return true;
}

/* Require an existing mount, never write into the empty mount point. */
static bool mounted(void)
{
    static char buf[16384];
    int fd = open_path("/proc/mounts", 0);
    if (fd < 0) return false;
    size_t n = 0;
    while (n < sizeof(buf)-1) {
        long got = call(63, fd, (long)buf + n, sizeof(buf)-1-n, 0, 0, 0);
        if (got <= 0) break;
        n += got;
    }
    close_file(fd);
    buf[n] = 0;
    for (size_t i = 0; i < n; i++)
        if ((!i || buf[i-1] == '\n') &&
            prefix(buf+i, "/dev/sda1 /run/lbssd exfat rw,")) return true;
    return false;
}
/* /dev contains static nodes. Require the partition to exist in sysfs too. */
static bool volume_live(void)
{
    int fd = open_path("/sys/class/block/sda1/dev", 0);
    if (fd < 0) return false;
    char dev[8];
    long got = call(63, fd, (long)dev, sizeof(dev), 0, 0, 0);
    close_file(fd);
    return got == 4 && dev[0] == '8' && dev[1] == ':' && dev[2] == '1' && dev[3] == '\n' && mounted();
}
static int serve(void)
{
    if (!volume_live()) return 1;
    root = open_path("/run/lbssd", 040000 | 0100000);
    if (root < 0 || !mounted() || call(32, root, 6, 0, 0, 0, 0) < 0) return 2;
    int mem = open_path("/dev/exmem", 2 | 0x101000);
    if (mem < 0) return 3;
    long ipc = call(222, 0, 4096, 3, 1, mem, LANTERN_IPC_UNCACHED);
    window = LB_SSD_WINDOW;
    long data = call(222, 0, window, 1, 1, mem, LANTERN_FRAME_POOL_BASE + LANTERN_UNCACHED_DELTA);
    if (ipc < 0 || data < 0) return 4;
    box = (volatile lb_ssd_mailbox_t *)ipc;
    pool = (const volatile uint8_t *)data;
    if (__atomic_load_n(&box->magic, __ATOMIC_ACQUIRE) != LB_SSD_MAGIC ||
        box->window != window || box->request != box->ack || box->ready) return 5;
    __atomic_store_n(&box->ready, LB_SSD_MAGIC, __ATOMIC_RELEASE);
    unsigned idle = 0;
    while (box->magic == LB_SSD_MAGIC && box->ready == LB_SSD_MAGIC) {
        if (box->request != box->ack) poll_request();
        else {
            if (file < 0 && ++idle == 100) {
                idle = 0;
                if (!volume_live()) {
                    __atomic_store_n(&box->ready, 0, __ATOMIC_RELEASE);
                    return 6;
                }
            }
            const long ts[2] = {0, file >= 0 ? 250000 : 10000000};
            call(101, (long)ts, 0, 0, 0, 0, 0);
        }
    }
    if (file >= 0) finish();
    return 0;
}
void _start(void)
{
    call(93, serve(), 0, 0, 0, 0, 0);
    __builtin_unreachable();
}
#endif

#ifndef LB_SSD_H
#define LB_SSD_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/* Single producer on the RTOS, single consumer on Linux. Only frame pool
 * offsets cross the boundary, never pointers, path strings or disk LBAs.
 * Publish request/acknowledgment last, on separate cache lines. */
#define LB_SSD_MAGIC 0x3144534cU
#define LB_SSD_CHUNK (4U * 1024U * 1024U)
#define LB_SSD_WINDOW (8U * LB_SSD_CHUNK)
/* Commands 1..4 retain the original sequential writer ABI. An older
 * helper fails LB_FRAME_BEGIN before it can receive a headerless payload. */
enum { LB_PING = 1, LB_OPEN, LB_WRITE, LB_CLOSE, LB_FRAME_BEGIN, LB_FRAME_END };
typedef struct {
    uint32_t magic, request, op, clip, offset, length, window, reserved[9];
    uint32_t ready, ack;
    int32_t result;
} lb_ssd_mailbox_t;
_Static_assert(offsetof(lb_ssd_mailbox_t, ready) == 64, "mailbox layout");

/* Optional one-take MOV/MP4 mirror and direct SSD movie sink. */
void kern_movie_init(void *base, size_t bytes);
bool kern_movie_heal_hooks(void);
bool kern_movie_active(void);
void kern_movie_cancel(void);
void kern_movie_tick(void);
const char *kern_movie_status(void);
int kern_movie_arm(const char *dcim);
int kern_movie_arm_auto(void);
bool kern_movie_mirror_active(void);
void kern_movie_mirror_cancel(void);
bool kern_movie_hint(char dcim[22]);
void kern_movie_skip_existing(char dcim[22]);

/* Direct MOV/MP4 SSD recording (RTOS DFS/CFS movie redirect, SSD only). */
int  kern_movie_direct_arm(void);
void kern_movie_direct_disarm(void);
bool kern_movie_direct_active(void);
bool kern_movie_direct_recording(void);
uint32_t kern_movie_direct_takes_saved(void);
const char *kern_movie_direct_status(void);
#ifdef LANTERN_HOST_TEST
/* Direct DFS hook entry points exposed for full host lifecycle replay tests. */
uint16_t kern_movie_hook_dfs_avopen(uint64_t vol, uint64_t *fh_out, const char *path, uint16_t mode, uint16_t flag, void *opt);
uint16_t kern_movie_hook_dfs_avstart(uint64_t fh, void *ring_info, uint32_t swap);
uint16_t kern_movie_hook_dfs_avwrite_async7(uint64_t vol, uint64_t fh, void (*cb)(void *), void *stream_ctx, const void *cur_buf, uint32_t size, uint64_t flags);
uint16_t kern_movie_hook_dfs_avwrite_async(uint64_t vol, uint64_t fh, void (*cb)(void *), void *stream_ctx, const void *cur_buf, uint64_t off, uint32_t size, uint8_t flags);
uint16_t kern_movie_hook_dfs_avseek(uint64_t fh, int64_t offset, uint16_t whence, uint16_t flag, void *opt);
uint16_t kern_movie_hook_dfs_avclose(uint64_t fh, void *opt);
uint16_t kern_movie_hook_dfs_avinfo(uint64_t fh, void *info_out);
uint16_t kern_movie_hook_dfs_open(uint64_t vol, uint64_t *fh_out, const char *path, uint16_t mode, uint16_t flag, void *opt);
uint16_t kern_movie_hook_dfs_close(uint64_t fh, void *opt);
uint16_t kern_movie_hook_dfs_read(uint64_t fh, void *buf, uint32_t len, uint32_t *got_out, uint8_t flag, void *opt);
uint16_t kern_movie_hook_dfs_write(uint64_t fh, const void *buf, uint32_t len, uint32_t *wrote_out, uint8_t flag, void *opt);
uint16_t kern_movie_hook_dfs_seek(uint64_t fh, int64_t offset, uint16_t whence, uint16_t flag, void *opt);
uint16_t kern_movie_hook_dfs_getpos(uint64_t fh, uint64_t *pos_out, void *opt);
uint16_t kern_movie_hook_dfs_getfilesize(uint64_t fh, uint64_t *size_out);
uint16_t kern_movie_hook_dfs_rename(uint64_t vol, const char *old_path, const char *new_path, void *opt);
uint16_t kern_movie_hook_dfs_delete(uint64_t vol, const char *path, uint8_t f0, uint8_t f1, void *opt);
uint16_t kern_movie_hook_dfs_trunc(uint64_t vol, const char *path, uint64_t new_size, void *opt);
uint16_t kern_movie_hook_dfs_combine(uint64_t vol, const char *path1, const char *path2, uint16_t mode, void *opt);
uint16_t kern_movie_hook_dfs_getattr(uint64_t vol, const char *path, uint32_t *attr_out, void *opt);
uint16_t kern_movie_hook_dfs_setattr(uint64_t vol, const char *path, uint32_t attr, void *opt);
void     kern_movie_direct_host_pump(void);
void     kern_movie_direct_host_set_mvd(const uint8_t *data, size_t len);
#endif
void kern_ssd_init(void *base, size_t bytes);
void kern_ssd_shutdown(void);
bool kern_ssd_present(void);
bool kern_ssd_slow_link(void);
typedef bool (*lb_ssd_bench_cb_t)(uint32_t done_mib, uint32_t total_mib,
                                  uint32_t cur_mbps_x10, uint32_t worst_ms, void *ctx);
int kern_ssd_test_clip(char *detail, size_t cap);
int kern_ssd_bench_sustained(uint32_t target_mib, uint32_t *stream_mbps_x10_out,
                             uint32_t *tail_mbps_x10_out, char *detail, size_t cap,
                             lb_ssd_bench_cb_t cb, void *cb_ctx);
int kern_ssd_bench_64m(uint32_t *mbps_x10_out, char *detail, size_t cap);
int kern_ssd_ping(void);
int kern_ssd_open(uint32_t clip);
int kern_ssd_submit(const void *src, size_t bytes);
int kern_ssd_submit_rcm(const void *src, size_t prefix, size_t payload);
/* Multi-slot RCM queue progress (allows the 94 MiB circular arena to hold
 * multiple whole compressed frames during SSD GC stalls). */
uint32_t kern_ssd_rcm_submitted(void);
uint32_t kern_ssd_rcm_completed(void);
int      kern_ssd_rcm_wait_until(uint32_t target_ack);
/* Open-gate RCM frames live outside the frame pool. The recorder names the
 * cache-clean arena for one take (NULL clears it); RCM frames inside it may
 * exceed the pool payload limit. */
void kern_ssd_set_rcm_arena(const void *base, size_t bytes);
int kern_ssd_submit_planes(const void *src, size_t prefix, size_t payload);
int kern_ssd_plane_report(char *out, size_t size);
bool kern_ssd_busy(void);
int kern_ssd_wait(size_t *written);
int kern_ssd_frame_begin(void);
int kern_ssd_frame_end(const void *header);
int kern_ssd_close(void);
void kern_ssd_trace_begin(void);
bool kern_ssd_trace_poll(bool stop, char *status, size_t cap_status);

/* RTOS native USB 3.1 DWC3 + xHCI + SCSI BOT + MBR/GPT + exFAT backend (Path R).
 * Transparently unified with the Linux helper mailbox (Path L) in kern_ssd.c. */
int  kern_ssd_rtos_mount(char *detail, size_t cap);
int  kern_ssd_rtos_unmount(void);
bool kern_ssd_rtos_mounted(void);
uint64_t kern_exfat_free_bytes(void);
void kern_ssd_status_str(char *buf, size_t cap);

#ifdef LANTERN_HOST_TEST
int lb_ssd_host_attach(const char *dir);
const uint8_t *kern_ssd_host_pool(void);
void lb_ssd_host_detach(void);
void lb_ssd_host_poll(void);
extern lb_ssd_mailbox_t lb_ssd_host_box;
/* Host-test virtual block disk behind the RTOS xHCI + SCSI BOT + exFAT stack */
void lb_ssd_host_fail_write(unsigned nth);
unsigned lb_ssd_host_max_command(void);
int  lb_ssd_rtos_host_attach_disk(uint8_t *image, uint64_t sectors, uint32_t sector_bytes);
void lb_ssd_rtos_host_detach_disk(void);
bool lb_ssd_rtos_host_vbus_is_on(void);
void lb_ssd_rtos_host_set_hs(bool hs);
void lb_ssd_rtos_host_set_pc_busy(bool busy);
#endif
#endif

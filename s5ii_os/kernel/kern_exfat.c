/*
 * Lumix Lightbulb OS — Minimal Streaming exFAT Filesystem Writer (MBR & GPT)
 * (kernel/kern_exfat.c)
 *
 * Designed specifically for high-throughput USB-C SSD RAW video recording:
 *  - Supports superfloppy exFAT, MBR (type 0x07), and GPT (> 2 TB) disks.
 *  - Supports both 512 B and 4096 B logical sectors.
 *  - Mount is 100% read-only; no sector is written until a clip is opened.
 *  - Exclusive clip creation (RAW000.BIN..RAW999.BIN): refuses to overwrite.
 *  - Contiguous-first cluster allocation (NoFatChain=1) with automatic FAT
 *    chain fallback if the SSD is fragmented.
 *  - Zero-copy multi-sector SCSI WRITE(10/16) directly from the RAW pool.
 *  - Supports frame_begin() / frame_end() 32-byte s5rv_frame_hdr_t backfill
 *    for full-resolution 6K (5952x3968) sliced LL12 streaming!
 */

#include "lantern_internal.h"
#include "lantern_raw.h"
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>

#define EXFAT_MAX_EXTENTS 512U

typedef struct {
    uint32_t start;
    uint32_t count;
} exfat_extent_t;

static struct {
    bool            mounted;
    lb_exfat_info_t info;
    uint32_t        bps;       /* 512 or 4096 */
    uint32_t        spc;       /* sectors per cluster */
    uint32_t        cl_bytes;  /* bps * spc */

    /* Open clip state */
    bool            clip_open, movie;
    char            clip_name[16]; /* "RAW000.BIN" */
    uint64_t        dir_lba[3];
    uint32_t        dir_off[3];

    exfat_extent_t  ext[EXFAT_MAX_EXTENTS];
    uint32_t        nextents;
    uint32_t        alloc_clusters;
    uint32_t        bm_hint;       /* next cluster to probe in allocation bitmap */

    uint32_t        cur_cl;
    uint32_t        cur_sec_in_cl;
    uint32_t        cur_ext_idx;
    uint32_t        cur_ext_off;   /* clusters consumed in ext[cur_ext_idx] */

    uint64_t        file_size;
    uint64_t        flushed_bytes; /* always a multiple of bps */
    uint32_t        sec_used;      /* file_size - flushed_bytes (< bps) */
    uint8_t         sec_buf[4096] __attribute__((aligned(64)));

    int             write_error;
    bool            frame_open;
    uint64_t        frame_hdr_off;
    uint64_t        frame_end;       /* Last acknowledged whole RAW frame. */
    uint64_t        published;
    uint32_t        publish_ms;
    uint32_t        create_dos_ts;
    uint8_t         create_10ms;
} g_ef;

/* Retained extent map of the most recently committed movie so post-record
 * read-only verification or thumbnail reads can serve directly from SSD. */
static struct {
    bool           valid;
    char           name[16];
    uint64_t       size;
    uint64_t       dir_lba[3];
    uint32_t       dir_off[3];
    uint32_t       nextents;
    exfat_extent_t ext[EXFAT_MAX_EXTENTS];
} g_last_mv;

/* Header backfills may start at arbitrary byte offsets. Never memcpy a
 * misaligned header into device-mapped xHCI memory. This cached workspace
 * has exclusive cache lines and uses the bulk driver's DMA maintenance. */
static uint8_t meta[65536] __attribute__((aligned(64)));
static int publish_clip(uint64_t bytes);
static int checkpoint(void);
static int publish_prefix(uint64_t bytes);

static inline uint16_t rd_le16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static inline uint32_t rd_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline uint64_t rd_le64(const uint8_t *p)
{
    return (uint64_t)rd_le32(p) | ((uint64_t)rd_le32(p + 4) << 32);
}

static inline void wr_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)(v >> 8);
}

static inline void wr_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)(v >> 24);
}

static inline void wr_le64(uint8_t *p, uint64_t v)
{
    wr_le32(p, (uint32_t)(v & 0xFFFFFFFFULL));
    wr_le32(p + 4, (uint32_t)(v >> 32));
}

static inline uint64_t cluster_to_lba(uint32_t cl)
{
    return g_ef.info.heap_lba + (uint64_t)(cl - 2U) * (uint64_t)g_ef.spc;
}

static bool is_exfat_vbr(const uint8_t *sec)
{
    return memcmp(sec + 3, "EXFAT   ", 8) == 0 && sec[510] == 0x55U && sec[511] == 0xAAU;
}

static int read_fat_next(uint32_t cl, uint32_t *next_out)
{
    uint32_t max_cl = g_ef.info.cluster_count + 1U;
    if (cl < 2U || cl > max_cl) return -22;
    uint32_t ents_per_sec = g_ef.bps / 4U;
    uint64_t sec_idx = (uint64_t)cl / ents_per_sec;
    uint32_t off     = (cl % ents_per_sec) * 4U;
    if (sec_idx >= g_ef.info.fat_sectors) return -22;

    uint8_t *buf = meta;
    int rc = kern_msc_read(g_ef.info.fat_lba + sec_idx, 1U, buf);
    if (rc != 0) return rc;
    *next_out = rd_le32(buf + off);
    return 0;
}

/* Read-modify-write each extent in sector batches. The first and last
 * sectors may also contain entries owned by other files or earlier runs. */
static int write_fat_chain(void)
{
    uint32_t per = g_ef.bps / 4U;
    uint32_t copies = g_ef.info.num_fats;
    if (!per || !copies || copies > 2U) return -22;
    for (uint32_t e = 0; e < g_ef.nextents; ++e) {
        uint32_t cl = g_ef.ext[e].start, count = g_ef.ext[e].count;
        if (cl < 2U || !count || (uint64_t)cl + count > (uint64_t)g_ef.info.cluster_count + 2U)
            return -22;
    }
    for (uint32_t f = 0; f < copies; ++f) {
        uint64_t base = g_ef.info.fat_lba + (uint64_t)f * g_ef.info.fat_sectors;
        for (uint32_t e = 0; e < g_ef.nextents; ++e) {
            uint32_t cl = g_ef.ext[e].start, left = g_ef.ext[e].count;
            uint32_t link = e + 1U < g_ef.nextents ? g_ef.ext[e + 1U].start : 0xFFFFFFFFU;
            while (left) {
                uint32_t sec = cl / per, first = cl % per;
                uint32_t take = sizeof(meta) / 4U - first;
                if (take > left) take = left;
                uint32_t nsec = (first + take + per - 1U) / per;
                if ((uint64_t)sec + nsec > g_ef.info.fat_sectors) return -22;
                int rc = kern_msc_read(base + sec, nsec, meta);
                if (rc) return rc;
                for (uint32_t j = 0; j < take; ++j)
                    wr_le32(meta + (first + j) * 4U, j + 1U < left ? cl + j + 1U : link);
                rc = kern_msc_write(base + sec, nsec, meta);
                if (rc) return rc;
                cl += take;
                left -= take;
            }
        }
    }
    return 0;
}

static uint32_t popcount8(uint8_t v)
{
    uint32_t c = 0U;
    while (v) { v &= (uint8_t)(v - 1U); c++; }
    return c;
}

static int find_exfat_partition(const lb_msc_info_t *msc, uint8_t *part_type_out,
                                uint64_t *part_lba_out, uint64_t *part_secs_out)
{
    uint8_t *buf = meta;

    int rc = kern_msc_read(0ULL, 1U, buf);
    if (rc != 0) return rc;

    /* 1. Superfloppy (exFAT VBR directly at LBA 0) */
    if (is_exfat_vbr(buf)) {
        *part_type_out = 0U;
        *part_lba_out  = 0ULL;
        *part_secs_out = msc->block_count;
        return 0;
    }

    if (buf[510] != 0x55U || buf[511] != 0xAAU) return -22;

    /* Copy MBR partition table (64 bytes) so we can reuse buf for probes */
    uint8_t mbr_parts[64];
    memcpy(mbr_parts, buf + 446, 64);

    bool is_gpt = false;
    for (int i = 0; i < 4; i++) {
        if (mbr_parts[i * 16 + 4] == 0xEEU) { is_gpt = true; break; }
    }

    /* 2. GPT partition table */
    if (is_gpt) {
        rc = kern_msc_read(1ULL, 1U, buf);
        if (rc == 0 && memcmp(buf, "EFI PART", 8) == 0) {
            uint64_t pe_lba   = rd_le64(buf + 72);
            uint32_t pe_count = rd_le32(buf + 80);
            uint32_t pe_size  = rd_le32(buf + 84);
            if (pe_count > 128U) pe_count = 128U;
            if (pe_size >= 128U && pe_size <= 512U) {
                uint32_t ents_per_sec = msc->block_size / pe_size;
                if (ents_per_sec == 0U) ents_per_sec = 1U;
                uint8_t *probe = buf + msc->block_size;
                for (uint32_t i = 0U; i < pe_count; i++) {
                    if ((i % ents_per_sec) == 0U) {
                        rc = kern_msc_read(pe_lba + (uint64_t)(i / ents_per_sec), 1U, buf);
                        if (rc != 0) break;
                    }
                    const uint8_t *pe = buf + (size_t)(i % ents_per_sec) * pe_size;
                    bool empty = true;
                    for (int k = 0; k < 16; k++) if (pe[k] != 0U) { empty = false; break; }
                    if (empty) continue;
                    uint64_t first_lba = rd_le64(pe + 32);
                    uint64_t last_lba  = rd_le64(pe + 40);
                    if (first_lba == 0ULL || last_lba <= first_lba || last_lba >= msc->block_count) continue;
                    if (kern_msc_read(first_lba, 1U, probe) == 0 && is_exfat_vbr(probe)) {
                        *part_type_out = 2U;
                        *part_lba_out  = first_lba;
                        *part_secs_out = last_lba - first_lba + 1ULL;
                        return 0;
                    }
                }
            }
        }
    }

    /* 3. Standard MBR partitions (prefer type 0x07, accept any valid exFAT VBR) */
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < 4; i++) {
            uint8_t  ptype = mbr_parts[i * 16 + 4];
            uint32_t start = rd_le32(mbr_parts + i * 16 + 8);
            uint32_t count = rd_le32(mbr_parts + i * 16 + 12);
            if (ptype == 0U || ptype == 0xEEU || start == 0U || count < 64U) continue;
            if (pass == 0 && ptype != 0x07U) continue;
            if ((uint64_t)start + (uint64_t)count > msc->block_count) continue;
            if (kern_msc_read((uint64_t)start, 1U, buf) == 0 && is_exfat_vbr(buf)) {
                *part_type_out = 1U;
                *part_lba_out  = (uint64_t)start;
                *part_secs_out = (uint64_t)count;
                return 0;
            }
        }
    }
    return -19;
}

int kern_exfat_mount(const lb_msc_info_t *msc, lb_exfat_info_t *out)
{
    memset(&g_ef, 0, sizeof(g_ef));
    lb_exfat_info_t probe = {0};
    if (!out) out = &probe;
    *out = (lb_exfat_info_t){ .part_type = 255, .check = "sector size" };
    if (!msc || (msc->block_size != 512U && msc->block_size != 4096U)) return -22;

    uint8_t  ptype = 0U;
    uint64_t plba = 0ULL, psecs = 0ULL;
    out->check = "partition table";
    int rc = find_exfat_partition(msc, &ptype, &plba, &psecs);
    if (rc != 0) return rc;

    out->part_type = ptype;
    out->part_lba = plba;
    out->part_sectors = psecs;
    out->check = "boot sector";
    uint8_t *buf = meta;
    rc = kern_msc_read(plba, 1U, buf);
    if (rc) return rc;
    if (!is_exfat_vbr(buf)) return -22;
    out->volume_flags = rd_le16(buf + 106);
    out->volume_sectors = rd_le64(buf + 72);
    out->check = "sector shifts";

    uint8_t bps_shift = buf[108];
    uint8_t spc_shift = buf[109];
    if (bps_shift < 9U || bps_shift > 12U || spc_shift > (25U - bps_shift)) return -22;
    uint32_t bps = 1U << bps_shift;
    uint32_t spc = 1U << spc_shift;
    if (bps != msc->block_size) return -22;

    uint32_t fat_off   = rd_le32(buf + 80);
    uint32_t fat_len   = rd_le32(buf + 84);
    uint32_t heap_off  = rd_le32(buf + 88);
    uint32_t cl_count  = rd_le32(buf + 92);
    uint32_t root_cl   = rd_le32(buf + 96);
    uint8_t  num_fats  = buf[110];

    out->bytes_per_sector = bps;
    out->sectors_per_cluster = spc;
    out->cluster_bytes = bps * spc;
    out->cluster_count = cl_count;
    out->fat_lba = plba + fat_off;
    out->fat_sectors = fat_len;
    out->num_fats = num_fats;
    out->heap_lba = plba + heap_off;
    out->root_cluster = root_cl;

    out->check = "cluster bounds";
    if (cl_count < 2U || cl_count > 0xfffffff5U || root_cl < 2U || root_cl > cl_count + 1U) return -22;
    out->check = "volume length";
    if (!out->volume_sectors || out->volume_sectors > psecs) return -22;
    out->check = "FAT bounds";
    if (fat_off < 24 || (uint64_t)fat_off + fat_len > heap_off ||
        ((uint64_t)cl_count + 2U)*4U > (uint64_t)fat_len*bps) return -22;
    out->check = "heap bounds";
    if ((uint64_t)heap_off + (uint64_t)cl_count*spc > out->volume_sectors) return -22;
    out->check = "unsupported FAT";
    if (num_fats != 1 || (out->volume_flags & 1U)) return -22;
    if (out->volume_flags & 4U) { out->check = "media failure"; return -5; }
    /* VolumeDirty (bit 1) is routinely left set by Linux/Windows when an SSD is unplugged
     * without an explicit unmount. Allow mounting while keeping the flag intact, and guard
     * cluster allocation with an extra FAT==0 check so un-synced chains are never clobbered. */

    out->check = "root directory";
    g_ef.bps = bps;
    g_ef.spc = spc;
    g_ef.cl_bytes = bps * spc;
    g_ef.info = *out;

    /* Scan root directory to locate the Allocation Bitmap (entry type 0x81) */
    uint32_t cl = root_cl;
    bool found_bm = false;
    for (uint32_t hops = 0U; hops < 256U && cl >= 2U && cl <= cl_count + 1U && !found_bm; hops++) {
        uint64_t cl_lba = cluster_to_lba(cl);
        bool end_dir = false;
        for (uint32_t s = 0U; s < spc && !found_bm && !end_dir; s++) {
            rc = kern_msc_read(cl_lba + s, 1U, buf);
            if (rc != 0) return rc;
            for (uint32_t off = 0U; off < bps; off += 32U) {
                uint8_t et = buf[off];
                if (et == 0x00U) { end_dir = true; break; }
                if (et == 0x81U) {
                    g_ef.info.bitmap_cluster = rd_le32(buf + off + 20);
                    g_ef.info.bitmap_len     = rd_le64(buf + off + 24);
                    found_bm = true;
                    break;
                }
            }
        }
        if (found_bm || end_dir) break;
        uint32_t nxt = 0U;
        if (read_fat_next(cl, &nxt) != 0 || nxt < 2U || nxt >= 0xFFFFFFF8U) break;
        cl = nxt;
    }

    out->check = "bitmap bounds";
    if (!found_bm || g_ef.info.bitmap_cluster < 2U || g_ef.info.bitmap_cluster > cl_count+1U ||
        g_ef.info.bitmap_len > (uint64_t)(cl_count+2U-g_ef.info.bitmap_cluster)*g_ef.cl_bytes ||
        g_ef.info.bitmap_len < ((uint64_t)cl_count + 7ULL) / 8ULL) {
        return -22;
    }

    /* The bitmap accessors use linear sector offsets. Verify that every
     * needed cluster is adjacent before trusting that addressing. */
    out->check = "bitmap chain";
    uint64_t need = ((uint64_t)cl_count + 7ULL)/8ULL;
    for (uint32_t k = 1; (uint64_t)k*g_ef.cl_bytes < need; ++k) {
        uint32_t next;
        if (read_fat_next(g_ef.info.bitmap_cluster+k-1, &next) ||
            next != g_ef.info.bitmap_cluster+k) return -22;
    }
    /* Count free clusters (read-only scan of the Allocation Bitmap) */
    out->check = "bitmap read";
    uint64_t bm_lba   = cluster_to_lba(g_ef.info.bitmap_cluster);
    uint32_t bm_bytes = (cl_count + 7U) / 8U;
    uint32_t bm_secs  = (bm_bytes + bps - 1U) / bps;
    uint32_t used_cl  = 0U;
    uint32_t rem_bits = cl_count;
    g_ef.bm_hint = 0;
    for (uint32_t s = 0U; s < bm_secs && rem_bits > 0U; s++) {
        rc = kern_msc_read(bm_lba + s, 1U, buf);
        if (rc != 0) return rc;
        for (uint32_t i = 0U; i < bps && rem_bits > 0U; i++) {
            uint8_t b = buf[i];
            if (rem_bits < 8U) b &= (uint8_t)((1U << rem_bits) - 1U);
            if (!g_ef.bm_hint && b != 255U)
                g_ef.bm_hint = 2U + cl_count - rem_bits;
            used_cl  += popcount8(b);
            rem_bits  = (rem_bits > 8U) ? (rem_bits - 8U) : 0U;
        }
    }
    g_ef.info.free_clusters = (cl_count > used_cl) ? (cl_count - used_cl) : 0U;
    if (!g_ef.bm_hint) g_ef.bm_hint = 2U;
    g_ef.mounted            = true;
    g_ef.info.check = (g_ef.info.volume_flags & 2U) ? "OK (dirty)" : "OK";
    *out = g_ef.info;
    return 0;
}

void kern_exfat_unmount(void)
{
    kern_exfat_read_cache_clear();
    kern_exfat_abort_movie();
    if (g_ef.clip_open) (void)kern_exfat_close_clip();
    memset(&g_ef, 0, sizeof(g_ef));
    memset(&g_last_mv, 0, sizeof(g_last_mv));
}

bool kern_exfat_is_mounted(void)
{
    return g_ef.mounted;
}

/* Allocate up to want_clusters contiguous free clusters from the Allocation Bitmap,
 * immediately marking them allocated on disk. Returns count allocated (0 if full, <0 on I/O err). */
static int alloc_clusters_run(uint32_t want_clusters, uint32_t *first_cl_out)
{
    if (!g_ef.mounted || want_clusters == 0U) return -22;
    uint32_t cl_count = g_ef.info.cluster_count;
    uint64_t bm_lba0  = cluster_to_lba(g_ef.info.bitmap_cluster);
    uint8_t *buf      = meta;
    uint32_t bits_per_sec = g_ef.bps * 8U;

    /* Search starting at bm_hint, wrapping once around cluster 2.
     * On a dirty volume (VolumeDirty bit set), also verify FAT[cl] == 0 using a batched
     * sector cache (meta + 4096, up to 32 sectors = 16 KiB) so multi-GB streaming never
     * issues per-sector FAT reads. */
    bool     check_fat     = (g_ef.info.volume_flags & 2U) != 0U;
    uint8_t *fat_buf       = meta + 4096;
    uint32_t fat_sec_base  = 0xFFFFFFFFU;
    uint32_t fat_sec_cnt   = 0U;
    uint32_t fat_per_sec   = g_ef.bps / 4U;
    uint32_t fat_batch_max = 16384U / g_ef.bps;
    if (fat_batch_max < 1U) fat_batch_max = 1U;
    if (fat_batch_max > 32U) fat_batch_max = 32U;

    uint32_t start_idx = (g_ef.bm_hint >= 2U && g_ef.bm_hint < cl_count + 2U)
                             ? (g_ef.bm_hint - 2U) : 0U;
    uint32_t found_idx = 0xFFFFFFFFU;
    uint32_t loaded_sec = 0xFFFFFFFFU;

    for (int pass = 0; pass < 2 && found_idx == 0xFFFFFFFFU; pass++) {
        uint32_t lo = (pass == 0) ? start_idx : 0U;
        uint32_t hi = (pass == 0) ? cl_count : start_idx;
        for (uint32_t idx = lo; idx < hi; ) {
            uint32_t sec = idx / bits_per_sec;
            if (sec != loaded_sec) {
                int rc = kern_msc_read(bm_lba0 + sec, 1U, buf);
                if (rc != 0) return rc;
                loaded_sec = sec;
            }
            uint32_t bit_in_sec = idx % bits_per_sec;
            uint32_t byte_i     = bit_in_sec >> 3;
            if ((bit_in_sec & 7U) == 0U && buf[byte_i] == 0xFFU) {
                idx += 8U;
                continue;
            }
            if ((buf[byte_i] & (1U << (bit_in_sec & 7U))) == 0U) {
                if (check_fat) {
                    uint32_t cl = idx + 2U;
                    uint32_t fsec = cl / fat_per_sec;
                    if (fsec < fat_sec_base || fsec >= fat_sec_base + fat_sec_cnt) {
                        uint32_t rem_f = (fsec < g_ef.info.fat_sectors) ? (g_ef.info.fat_sectors - fsec) : 1U;
                        uint32_t nread = (rem_f < fat_batch_max) ? rem_f : fat_batch_max;
                        int rc = kern_msc_read(g_ef.info.fat_lba + fsec, nread, fat_buf);
                        if (rc != 0) return rc;
                        fat_sec_base = fsec;
                        fat_sec_cnt  = nread;
                    }
                    const uint8_t *fp = fat_buf + (size_t)(fsec - fat_sec_base) * g_ef.bps;
                    if (rd_le32(fp + (cl % fat_per_sec) * 4U) != 0U) {
                        idx++;
                        continue;
                    }
                }
                found_idx = idx;
                break;
            }
            idx++;
        }
    }

    if (found_idx == 0xFFFFFFFFU) return -28; /* ENOSPC */

    /* Claim up to want_clusters consecutive free bits starting at found_idx */
    uint32_t claimed = 0U;
    uint32_t idx = found_idx;
    bool dirty = false;
    while (claimed < want_clusters && idx < cl_count) {
        uint32_t sec = idx / bits_per_sec;
        if (sec != loaded_sec) {
            if (dirty) {
                int rc = kern_msc_write(bm_lba0 + loaded_sec, 1U, buf);
                if (rc != 0) return rc;
                dirty = false;
            }
            int rc = kern_msc_read(bm_lba0 + sec, 1U, buf);
            if (rc != 0) return rc;
            loaded_sec = sec;
        }
        uint32_t bit_in_sec = idx % bits_per_sec;
        uint8_t  mask       = (uint8_t)(1U << (bit_in_sec & 7U));
        if (buf[bit_in_sec >> 3] & mask) break; /* Hit an allocated cluster */
        if (check_fat) {
            uint32_t cl = idx + 2U;
            uint32_t fsec = cl / fat_per_sec;
            if (fsec < fat_sec_base || fsec >= fat_sec_base + fat_sec_cnt) {
                uint32_t rem_f = (fsec < g_ef.info.fat_sectors) ? (g_ef.info.fat_sectors - fsec) : 1U;
                uint32_t nread = (rem_f < fat_batch_max) ? rem_f : fat_batch_max;
                int rc = kern_msc_read(g_ef.info.fat_lba + fsec, nread, fat_buf);
                if (rc != 0) return rc;
                fat_sec_base = fsec;
                fat_sec_cnt  = nread;
            }
            const uint8_t *fp = fat_buf + (size_t)(fsec - fat_sec_base) * g_ef.bps;
            if (rd_le32(fp + (cl % fat_per_sec) * 4U) != 0U) break;
        }
        buf[bit_in_sec >> 3] |= mask;
        dirty = true;
        claimed++;
        idx++;
    }
    if (dirty) {
        int rc = kern_msc_write(bm_lba0 + loaded_sec, 1U, buf);
        if (rc != 0) return rc;
    }

    *first_cl_out = found_idx + 2U;
    g_ef.bm_hint  = found_idx + 2U + claimed;
    if (g_ef.bm_hint >= cl_count + 2U) g_ef.bm_hint = 2U;
    if (g_ef.info.free_clusters >= claimed) g_ef.info.free_clusters -= claimed;
    else g_ef.info.free_clusters = 0U;
    return (int)claimed;
}

static bool ascii_eq_utf16le(const char *ascii, size_t len, const uint8_t *u16)
{
    for (size_t i = 0; i < len; i++) {
        uint16_t ch = rd_le16(u16 + i * 2U);
        if (ch >= 'a' && ch <= 'z') ch = (uint16_t)(ch - 'a' + 'A');
        uint8_t a = (uint8_t)ascii[i];
        if (a >= 'a' && a <= 'z') a = (uint8_t)(a - 'a' + 'A');
        if (ch != (uint16_t)a) return false;
    }
    return true;
}

static uint16_t exfat_name_hash(const char *ascii, size_t len)
{
    uint16_t hash = 0U;
    for (size_t i = 0; i < len; i++) {
        uint8_t lo = (uint8_t)ascii[i];
        if (lo >= 'a' && lo <= 'z') lo = (uint8_t)(lo - 'a' + 'A');
        hash = (uint16_t)(((hash & 1U) ? 0x8000U : 0U) + (hash >> 1) + lo);
        hash = (uint16_t)(((hash & 1U) ? 0x8000U : 0U) + (hash >> 1) + 0U);
    }
    return hash;
}

static uint16_t exfat_entry_set_checksum(const uint8_t *entries, size_t bytes)
{
    uint16_t csum = 0U;
    for (size_t i = 0; i < bytes; i++) {
        if (i == 2U || i == 3U) continue;
        csum = (uint16_t)(((csum & 1U) ? 0x8000U : 0U) + (csum >> 1) + entries[i]);
    }
    return csum;
}

static int scan_root_file(const char *fname, bool movie, bool check_only)
{
    if (!g_ef.mounted || (g_ef.clip_open && !check_only)) return -16;
    size_t flen = strlen(fname);
    if (!flen || flen > 15) return -22;

    uint8_t *buf = meta;
    uint32_t cl = g_ef.info.root_cluster;
    uint32_t cl_count = g_ef.info.cluster_count;

    /* Track 3 consecutive free/deleted directory slots */
    bool     found_slots = false;
    uint32_t free_run    = 0U;
    uint64_t slot_lba[3] = { 0, 0, 0 };
    uint32_t slot_off[3] = { 0, 0, 0 };

    /* Track matching 0x85 -> 0xC0 -> 0xC1 state to refuse overwriting existing RAWnnn.BIN */
    uint8_t  st_phase    = 0U; /* 0=none, 1=saw 0x85, 2=saw 0xC0 matching len */
    bool     hit_zero    = false;

    uint32_t max_batch = (uint32_t)(sizeof(meta) / g_ef.bps);
    if (max_batch > 32U) max_batch = 32U;
    if (max_batch < 1U)  max_batch = 1U;

    for (uint32_t hops = 0U; hops < 256U && cl >= 2U && cl <= cl_count + 1U; hops++) {
        uint64_t cl_lba = cluster_to_lba(cl);
        for (uint32_t s = 0U; s < g_ef.spc; ) {
            uint32_t chunk = g_ef.spc - s;
            if (chunk > max_batch) chunk = max_batch;
            int rc = kern_msc_read(cl_lba + s, chunk, buf);
            if (rc != 0) return rc;
            for (uint32_t k = 0U; k < chunk; k++) {
                const uint8_t *sec = buf + (size_t)k * g_ef.bps;
                for (uint32_t off = 0U; off < g_ef.bps; off += 32U) {
                    uint8_t et = sec[off];
                    if (et == 0x00U || (et & 0x80U) == 0U) {
                        st_phase = 0U;
                        if (!found_slots) {
                            slot_lba[free_run] = cl_lba + s + k;
                            slot_off[free_run] = off;
                            free_run++;
                            if (free_run == 3U) found_slots = true;
                        }
                        if (et == 0x00U) {
                            hit_zero = true;
                            /* If we already found 3 slots, we can stop scanning the root dir! */
                            if (found_slots) goto scan_done;
                        }
                    } else {
                        if (!found_slots) free_run = 0U;
                        if (et == 0x85U) {
                            st_phase = 1U;
                        } else if (et == 0xC0U && st_phase == 1U) {
                            st_phase = (sec[off + 3U] == (uint8_t)flen) ? 2U : 0U;
                        } else if (et == 0xC1U && st_phase == 2U) {
                            if (ascii_eq_utf16le(fname, flen, sec + off + 2U)) return -17; /* EEXIST */
                            st_phase = 0U;
                        } else {
                            st_phase = 0U;
                        }
                    }
                }
            }
            s += chunk;
        }
        if (hit_zero && found_slots) break;
        uint32_t nxt = 0U;
        if (read_fat_next(cl, &nxt) != 0) return -5;
        if (nxt >= 0xFFFFFFF8U) goto scan_done;
        if (nxt < 2U || nxt > cl_count + 1U) return -5;
        cl = nxt;
    }
    return -5;

scan_done:
    if (check_only) return 0;
    if (!found_slots) return -28;
    memcpy(g_ef.clip_name, fname, flen + 1U);
    g_ef.movie = movie;
    memcpy(g_ef.dir_lba, slot_lba, sizeof(slot_lba));
    memcpy(g_ef.dir_off, slot_off, sizeof(slot_off));
    g_ef.nextents       = 0U;
    g_ef.alloc_clusters = 0U;
    g_ef.cur_cl         = 0U;
    g_ef.cur_sec_in_cl  = 0U;
    g_ef.cur_ext_idx    = 0U;
    g_ef.cur_ext_off    = 0U;
    g_ef.file_size      = 0ULL;
    g_ef.flushed_bytes  = 0ULL;
    g_ef.sec_used       = 0U;
    g_ef.frame_open     = false;
    g_ef.frame_hdr_off  = 0ULL;
    g_ef.frame_end      = 0ULL;
    g_ef.published      = 0ULL;
    g_ef.publish_ms     = kern_time_ms();
    g_ef.create_dos_ts  = kern_rtc_dos_timestamp(&g_ef.create_10ms, NULL, 0);
    g_ef.write_error    = 0;
    g_ef.clip_open      = true;
    return 0;
}

static int open_root_file(const char *fname, bool movie)
{
    return scan_root_file(fname, movie, false);
}

int kern_exfat_open_clip(uint32_t clip_idx)
{
    if (clip_idx > 999U) return -22;
    char name[16];
    snprintf(name, sizeof(name), "RAW%03u.BIN", (unsigned)clip_idx);
    return open_root_file(name, false);
}

int kern_exfat_open_bench(char *name_out, size_t cap)
{
    for (uint32_t i = 0U; i < 100U; i++) {
        char name[16];
        snprintf(name, sizeof(name), "SSDBEN%02u.BIN", (unsigned)i);
        int rc = open_root_file(name, false);
        if (rc == 0) {
            if (name_out && cap) snprintf(name_out, cap, "%s", name);
            return 0;
        }
        if (rc != -17) return rc;
    }
    return -28;
}

static bool valid_movie_fname(const char *name)
{
    if (!name || strlen(name) != 12U || (strcmp(name + 8, ".MOV") && strcmp(name + 8, ".MP4")))
        return false;
    for (unsigned i = 0U; i < 8U; ++i) {
        char c = name[i];
        if (c != '_' && !(c >= '0' && c <= '9') && !(c >= 'A' && c <= 'Z')) return false;
    }
    return true;
}

int kern_exfat_open_movie(const char *name)
{
    if (!valid_movie_fname(name)) return -22;
    g_last_mv.valid = false;
    return open_root_file(name, true);
}

int kern_exfat_open_file(const char *name)
{
    if (!name || !name[0]) return -22;
    size_t len = strlen(name);
    if (len == 0U || len > 15U) return -22;
    for (size_t i = 0; i < len; ++i) {
        char c = name[i];
        if (c < 0x20 || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|')
            return -22;
    }
    return open_root_file(name, false);
}

int kern_exfat_list_root(lantern_dir_entry_t *out, uint32_t cap, uint32_t *count_out)
{
    if (count_out) *count_out = 0U;
    if (!g_ef.mounted || !out || cap == 0U) return -22;

    uint8_t *buf = meta;
    uint32_t cl = g_ef.info.root_cluster;
    uint32_t cl_count = g_ef.info.cluster_count;
    uint32_t max_batch = (uint32_t)(sizeof(meta) / g_ef.bps);
    if (max_batch > 32U) max_batch = 32U;
    if (max_batch < 1U)  max_batch = 1U;

    uint32_t cnt = 0U;
    uint8_t  phase = 0U;
    uint8_t  cur_is_dir = 0U;
    uint8_t  name_expect = 0U;
    uint8_t  name_pos = 0U;
    uint64_t cur_size = 0ULL;
    char     cur_name[64];
    cur_name[0] = '\0';

    for (uint32_t hops = 0U; hops < 256U && cl >= 2U && cl <= cl_count + 1U; hops++) {
        uint64_t cl_lba = cluster_to_lba(cl);
        for (uint32_t s = 0U; s < g_ef.spc; ) {
            uint32_t chunk = g_ef.spc - s;
            if (chunk > max_batch) chunk = max_batch;
            int rc = kern_msc_read(cl_lba + s, chunk, buf);
            if (rc != 0) return rc;
            for (uint32_t k = 0U; k < chunk; k++) {
                const uint8_t *sec = buf + (size_t)k * g_ef.bps;
                for (uint32_t off = 0U; off < g_ef.bps; off += 32U) {
                    uint8_t et = sec[off];
                    if (et == 0x00U) goto list_done;
                    if ((et & 0x80U) == 0U) { phase = 0U; continue; }
                    if (et == 0x85U) {
                        uint16_t attr = (uint16_t)sec[off + 4U] | ((uint16_t)sec[off + 5U] << 8);
                        cur_is_dir = (attr & 0x10U) ? 1U : 0U;
                        phase = 1U;
                        name_pos = 0U;
                        name_expect = 0U;
                        cur_size = 0ULL;
                    } else if (et == 0xC0U && phase == 1U) {
                        name_expect = sec[off + 3U];
                        cur_size = rd_le64(sec + off + 8U);
                        phase = 2U;
                    } else if (et == 0xC1U && phase == 2U) {
                        for (uint32_t j = 0U; j < 15U && name_pos < name_expect; j++) {
                            uint16_t ch = (uint16_t)sec[off + 2U + j * 2U] | ((uint16_t)sec[off + 3U + j * 2U] << 8);
                            if (name_pos < sizeof(cur_name) - 1U)
                                cur_name[name_pos] = (ch >= 0x20U && ch < 0x7FU) ? (char)ch : '_';
                            name_pos++;
                        }
                        if (name_pos >= name_expect) {
                            uint32_t nlen = name_pos < sizeof(cur_name) - 1U ? name_pos : (uint32_t)(sizeof(cur_name) - 1U);
                            cur_name[nlen] = '\0';
                            if (cnt < cap && cur_name[0] != '\0') {
                                memset(&out[cnt], 0, sizeof(out[cnt]));
                                memcpy(out[cnt].name, cur_name, nlen + 1U);
                                out[cnt].size   = cur_size;
                                out[cnt].is_dir = cur_is_dir;
                                cnt++;
                            }
                            phase = 0U;
                        }
                    } else {
                        phase = 0U;
                    }
                }
            }
            s += chunk;
        }
        uint32_t nxt = 0U;
        if (read_fat_next(cl, &nxt) != 0) break;
        if (nxt >= 0xFFFFFFF8U || nxt < 2U || nxt > cl_count + 1U) break;
        cl = nxt;
    }
list_done:
    if (count_out) *count_out = cnt;
    return 0;
}

uint32_t kern_exfat_cluster_bytes(void)
{
    return g_ef.mounted ? g_ef.cl_bytes : 0U;
}

/* Free space on the SSD now: clusters a recording has claimed already count as used. */
uint64_t kern_exfat_free_bytes(void)
{
    return g_ef.mounted ? (uint64_t)g_ef.info.free_clusters * (uint64_t)g_ef.cl_bytes : 0ULL;
}

uint64_t kern_exfat_movie_size(void)
{
    if (g_ef.mounted && g_ef.clip_open && g_ef.movie) return g_ef.file_size;
    if (g_ef.mounted && g_last_mv.valid) return g_last_mv.size;
    return 0ULL;
}

static bool ext_off_to_lba(const exfat_extent_t *ext, uint32_t nextents,
                           uint64_t file_off, uint64_t *lba_out, uint32_t *sec_off_out,
                           uint32_t *contig_secs_out)
{
    uint64_t cl_idx    = file_off / g_ef.cl_bytes;
    uint32_t in_cl_off = (uint32_t)(file_off % g_ef.cl_bytes);
    uint64_t acc = 0ULL;
    for (uint32_t i = 0U; i < nextents; i++) {
        if (cl_idx < acc + (uint64_t)ext[i].count) {
            uint32_t off_cl = (uint32_t)(cl_idx - acc);
            uint32_t cl     = ext[i].start + off_cl;
            uint32_t sec_in = in_cl_off / g_ef.bps;
            *lba_out        = cluster_to_lba(cl) + sec_in;
            *sec_off_out    = in_cl_off % g_ef.bps;
            if (contig_secs_out)
                *contig_secs_out = (ext[i].count - off_cl) * g_ef.spc - sec_in;
            return true;
        }
        acc += (uint64_t)ext[i].count;
    }
    return false;
}

/* Ensure at least `min_clusters` are available from the current write cursor */
static int ensure_clusters_for_write(uint32_t want_clusters)
{
    if (g_ef.cur_cl != 0U) return 0;

    /* Check if the current extent still has unused clusters */
    if (g_ef.nextents > 0U && g_ef.cur_ext_idx < g_ef.nextents &&
        g_ef.cur_ext_off < g_ef.ext[g_ef.cur_ext_idx].count) {
        g_ef.cur_cl        = g_ef.ext[g_ef.cur_ext_idx].start + g_ef.cur_ext_off;
        g_ef.cur_sec_in_cl = 0U;
        return 0;
    }

    if (want_clusters < 1U) want_clusters = 1U;
    /* Pre-allocate in large contiguous runs (up to 128 MiB, capped at 512 clusters
     * and <= half of currently free clusters so movie-prepend & metadata always have room). */
    uint32_t min_batch = (128U * 1048576U + g_ef.cl_bytes - 1U) / g_ef.cl_bytes;
    uint32_t half_free = g_ef.info.free_clusters / 2U;
    if (min_batch > half_free) min_batch = half_free;
    if (min_batch < 1U) min_batch = 1U;
    if (want_clusters < min_batch) want_clusters = min_batch;
    if (want_clusters > 512U) want_clusters = 512U;

    if (g_ef.nextents >= EXFAT_MAX_EXTENTS) return -28;
    uint32_t first_cl = 0U;
    int got = alloc_clusters_run(want_clusters, &first_cl);
    if (got < 1) return (got < 0) ? got : -28;

    /* Merge with previous extent if contiguous! */
    if (g_ef.nextents > 0U &&
        g_ef.ext[g_ef.nextents - 1U].start + g_ef.ext[g_ef.nextents - 1U].count == first_cl) {
        uint32_t prev_cnt = g_ef.ext[g_ef.nextents - 1U].count;
        g_ef.ext[g_ef.nextents - 1U].count += (uint32_t)got;
        g_ef.cur_ext_idx = g_ef.nextents - 1U;
        g_ef.cur_ext_off = prev_cnt;
    } else {
        if (g_ef.nextents >= EXFAT_MAX_EXTENTS) return -28;
        g_ef.cur_ext_idx = g_ef.nextents++;
        g_ef.ext[g_ef.cur_ext_idx].start = first_cl;
        g_ef.ext[g_ef.cur_ext_idx].count = (uint32_t)got;
        g_ef.cur_ext_off = 0U;
    }
    g_ef.alloc_clusters += (uint32_t)got;
    g_ef.cur_cl          = first_cl;
    g_ef.cur_sec_in_cl   = 0U;
    return 0;
}

static void advance_write_cursor(uint32_t sectors_written)
{
    while (sectors_written > 0U) {
        uint32_t left_in_cl = g_ef.spc - g_ef.cur_sec_in_cl;
        if (sectors_written < left_in_cl) {
            g_ef.cur_sec_in_cl += sectors_written;
            return;
        }
        sectors_written   -= left_in_cl;
        g_ef.cur_sec_in_cl = 0U;
        g_ef.cur_ext_off++;
        if (g_ef.cur_ext_off < g_ef.ext[g_ef.cur_ext_idx].count) {
            g_ef.cur_cl = g_ef.ext[g_ef.cur_ext_idx].start + g_ef.cur_ext_off;
        } else {
            g_ef.cur_cl = 0U; /* Will trigger next extent allocation when needed */
        }
    }
}

static int append_data(const void *buf, size_t len)
{
    if (!g_ef.mounted || !g_ef.clip_open || !buf || len == 0U) return -22;
    const uint8_t *p = (const uint8_t *)buf;

    /* 1. Complete any partial sector buffered in RAM */
    if (g_ef.sec_used > 0U) {
        size_t space = g_ef.bps - g_ef.sec_used;
        size_t take  = (len < space) ? len : space;
        memcpy(g_ef.sec_buf + g_ef.sec_used, p, take);
        g_ef.sec_used  += (uint32_t)take;
        g_ef.file_size += (uint64_t)take;
        p              += take;
        len            -= take;
        if (g_ef.sec_used == g_ef.bps) {
            int rc = ensure_clusters_for_write(1U);
            if (rc != 0) return rc;
            uint64_t lba = cluster_to_lba(g_ef.cur_cl) + g_ef.cur_sec_in_cl;
            rc = kern_msc_write(lba, 1U, g_ef.sec_buf);
            if (rc != 0) return rc;
            advance_write_cursor(1U);
            g_ef.flushed_bytes += g_ef.bps;
            g_ef.sec_used       = 0U;
        }
    }

    /* 2. Zero-copy multi-sector writes directly across contiguous clusters */
    while (len >= g_ef.bps) {
        uint32_t want_secs = (uint32_t)(len / g_ef.bps);
        uint32_t want_cls  = (want_secs + g_ef.spc - 1U) / g_ef.spc;
        int rc = ensure_clusters_for_write(want_cls);
        if (rc != 0) return rc;

        uint32_t rem_cl_in_ext = g_ef.ext[g_ef.cur_ext_idx].count - g_ef.cur_ext_off;
        uint32_t avail_secs    = rem_cl_in_ext * g_ef.spc - g_ef.cur_sec_in_cl;
        uint32_t take_secs     = (want_secs < avail_secs) ? want_secs : avail_secs;
        uint64_t lba           = cluster_to_lba(g_ef.cur_cl) + g_ef.cur_sec_in_cl;

        rc = kern_msc_write(lba, take_secs, p);
        if (rc != 0) return rc;

        size_t bytes = (size_t)take_secs * g_ef.bps;
        advance_write_cursor(take_secs);
        g_ef.flushed_bytes += bytes;
        g_ef.file_size     += bytes;
        p                  += bytes;
        len                -= bytes;
    }

    /* 3. Buffer any trailing sub-sector tail */
    if (len > 0U) {
        memcpy(g_ef.sec_buf, p, len);
        g_ef.sec_used   = (uint32_t)len;
        g_ef.file_size += (uint64_t)len;
    }
    return 0;
}

static bool file_off_to_lba(uint64_t file_off, uint64_t *lba_out, uint32_t *sec_off_out)
{
    uint64_t cl_idx    = file_off / g_ef.cl_bytes;
    uint32_t in_cl_off = (uint32_t)(file_off % g_ef.cl_bytes);
    uint64_t acc = 0ULL;
    for (uint32_t i = 0U; i < g_ef.nextents; i++) {
        if (cl_idx < acc + (uint64_t)g_ef.ext[i].count) {
            uint32_t cl = g_ef.ext[i].start + (uint32_t)(cl_idx - acc);
            *lba_out     = cluster_to_lba(cl) + (in_cl_off / g_ef.bps);
            *sec_off_out = in_cl_off % g_ef.bps;
            return true;
        }
        acc += (uint64_t)g_ef.ext[i].count;
    }
    return false;
}

/* Byte-addressable muxer output. Permit a header backfill to cross
 * sector, extent and buffered-tail boundaries. Never allocate a hole,
 * move the append cursor backwards or expose an unfinished directory entry.
 * The caller owns the single open movie until commit or abort. */
int kern_exfat_movie_write_at(uint64_t off, const void *buf, size_t bytes)
{
    if (!g_ef.mounted || !g_ef.clip_open || !g_ef.movie || g_ef.published ||
        !buf || !bytes || bytes>UINT32_MAX || off>g_ef.file_size || off+bytes<off) return -22;
    if (g_ef.write_error) return g_ef.write_error;
    const uint8_t *p = buf;
    while (bytes && off < g_ef.flushed_bytes) {
        uint64_t lba;
        uint32_t in;
        if (!file_off_to_lba(off,&lba,&in)) return g_ef.write_error=-5;
        size_t n = g_ef.cl_bytes - off % g_ef.cl_bytes;
        if (n>bytes) n=bytes;
        if (n>g_ef.flushed_bytes-off) n=(size_t)(g_ef.flushed_bytes-off);
        int rc;
        if (in || n<g_ef.bps) {
            if (n>g_ef.bps-in) n=g_ef.bps-in;
            rc=kern_msc_read(lba,1,meta);
            if (!rc) {
                memcpy(meta+in,p,n);
                rc=kern_msc_write(lba,1,meta);
            }
        } else {
            n-=n%g_ef.bps;
            rc=kern_msc_write(lba,n/g_ef.bps,p);
        }
        if (rc) return g_ef.write_error=rc;
        off+=n; p+=n; bytes-=n;
    }
    if (bytes && off<g_ef.file_size) {
        size_t n=(size_t)(g_ef.file_size-off);
        if (n>bytes) n=bytes;
        memcpy(g_ef.sec_buf+(size_t)(off-g_ef.flushed_bytes),p,n);
        p+=n; bytes-=n;
    }
    return bytes ? kern_exfat_write(p,bytes) : 0;
}

/* O(1) exFAT cluster-chain prepend for stock .mvd + .mdt movie combine:
 * allocates `padded_bytes / cl_bytes` fresh clusters, writes `hdr_data`
 * followed by zero padding into them, and prepends those extents in front
 * of the already-streamed .mdt extents without touching or copying .mdt! */
int kern_exfat_movie_prepend_clusters(const void *hdr_data, size_t hdr_bytes, size_t padded_bytes)
{
    if (!g_ef.mounted || !g_ef.clip_open || !g_ef.movie || g_ef.published ||
        !hdr_data || !hdr_bytes || padded_bytes < hdr_bytes ||
        (padded_bytes % g_ef.cl_bytes) != 0U)
        return -22;
    if (g_ef.write_error) return g_ef.write_error;

    uint32_t need_cl = (uint32_t)(padded_bytes / g_ef.cl_bytes);
    if (need_cl == 0U || g_ef.info.free_clusters < need_cl) return -28;

    exfat_extent_t pre[16];
    uint32_t n_pre = 0U, got_cl = 0U;
    while (got_cl < need_cl) {
        if (n_pre >= 16U || g_ef.nextents + n_pre >= EXFAT_MAX_EXTENTS) return -28;
        uint32_t first_cl = 0U;
        int got = alloc_clusters_run(need_cl - got_cl, &first_cl);
        if (got < 1) return (got < 0) ? got : -28;
        if (n_pre > 0U && pre[n_pre - 1U].start + pre[n_pre - 1U].count == first_cl) {
            pre[n_pre - 1U].count += (uint32_t)got;
        } else {
            pre[n_pre].start = first_cl;
            pre[n_pre].count = (uint32_t)got;
            n_pre++;
        }
        got_cl += (uint32_t)got;
    }

    const uint8_t *src = (const uint8_t *)hdr_data;
    size_t pos = 0U;
    const uint32_t max_secs = (uint32_t)(sizeof(meta) / g_ef.bps);
    for (uint32_t e = 0U; e < n_pre; ++e) {
        uint64_t lba = cluster_to_lba(pre[e].start);
        uint32_t rem_secs = pre[e].count * g_ef.spc;
        while (rem_secs > 0U) {
            uint32_t chunk_secs = (rem_secs < max_secs) ? rem_secs : max_secs;
            size_t   chunk_bytes = (size_t)chunk_secs * g_ef.bps;
            if (pos + chunk_bytes <= hdr_bytes) {
                memcpy(meta, src + pos, chunk_bytes);
            } else if (pos < hdr_bytes) {
                size_t avail = hdr_bytes - pos;
                memcpy(meta, src + pos, avail);
                memset(meta + avail, 0, chunk_bytes - avail);
            } else {
                memset(meta, 0, chunk_bytes);
            }
            int rc = kern_msc_write(lba, chunk_secs, meta);
            if (rc != 0) return g_ef.write_error = rc;
            lba      += chunk_secs;
            rem_secs -= chunk_secs;
            pos      += chunk_bytes;
        }
    }

    memmove(&g_ef.ext[n_pre], &g_ef.ext[0], (size_t)g_ef.nextents * sizeof(exfat_extent_t));
    memcpy(&g_ef.ext[0], pre, (size_t)n_pre * sizeof(exfat_extent_t));
    g_ef.nextents       += n_pre;
    g_ef.cur_ext_idx    += n_pre;
    g_ef.alloc_clusters += got_cl;
    g_ef.file_size      += (uint64_t)padded_bytes;
    g_ef.flushed_bytes  += (uint64_t)padded_bytes;
    return 0;
}

/* Arbitrary-size movie reads (box walk, muxer header check, and post-record
 * playback/thumbnail reads). All USB DMA stays in aligned `meta` storage. */
static int read_from_extents(const exfat_extent_t *ext, uint32_t nextents,
                             uint64_t total_size, uint64_t flushed_bytes,
                             const uint8_t *tail_buf,
                             uint64_t off, void *buf, size_t cap, size_t *got)
{
    *got = 0U;
    if (!g_ef.mounted || !buf) return -22;
    const uint32_t max_meta_secs = (uint32_t)(sizeof(meta) / g_ef.bps);
    while (*got < cap && off < total_size) {
        size_t n = cap - *got;
        if (n > (size_t)(total_size - off)) n = (size_t)(total_size - off);
        uint8_t *p = (uint8_t *)buf + *got;
        if (tail_buf && off >= flushed_bytes) {
            memcpy(p, tail_buf + (size_t)(off - flushed_bytes), n);
        } else {
            uint64_t lba = 0ULL;
            uint32_t in = 0U, contig = 0U;
            if (!ext_off_to_lba(ext, nextents, off, &lba, &in, &contig)) return -5;
            size_t limit = tail_buf ? (size_t)(flushed_bytes - off) : n;
            if (n > limit) n = limit;
            uint32_t want_secs = (uint32_t)((in + n + g_ef.bps - 1U) / g_ef.bps);
            if (want_secs > contig) want_secs = contig;
            if (want_secs > max_meta_secs) want_secs = max_meta_secs;
            if (kern_msc_read(lba, want_secs, meta) != 0) return -5;
            size_t avail = (size_t)want_secs * g_ef.bps - in;
            if (n > avail) n = avail;
            memcpy(p, meta + in, n);
        }
        off += n;
        *got += n;
    }
    return 0;
}

int kern_exfat_movie_read_at(uint64_t off, void *buf, size_t cap, size_t *got)
{
    if (!got) return -22;
    *got = 0U;
    if (!g_ef.mounted || !g_ef.clip_open || !g_ef.movie || !buf || g_ef.write_error)
        return -22;
    return read_from_extents(g_ef.ext, g_ef.nextents, g_ef.file_size,
                             g_ef.flushed_bytes, g_ef.sec_buf, off, buf, cap, got);
}

int kern_exfat_last_movie_read_at(uint64_t off, void *buf, size_t cap, size_t *got)
{
    if (!got) return -22;
    *got = 0U;
    if (!g_ef.mounted || !g_last_mv.valid || !buf) return -22;
    return read_from_extents(g_last_mv.ext, g_last_mv.nextents, g_last_mv.size,
                             g_last_mv.size, NULL, off, buf, cap, got);
}

/* Cached open-for-read state for SSD file reading (Audio Studio / copier) */
static struct {
    char         name[64];
    uint64_t     size;
    exfat_extent_t ext[256];
    uint32_t     nextents;
    bool         valid;
} g_rd_cache;

static bool ascii_eq_ci_utf16le(const char *s, size_t n, const uint8_t *u16)
{
    for (size_t i = 0; i < n; i++) {
        uint16_t c = (uint16_t)u16[i * 2U] | ((uint16_t)u16[i * 2U + 1U] << 8);
        char a = s[i];
        char b = (c < 128U) ? (char)c : 0;
        if (a >= 'a' && a <= 'z') a = (char)(a - 'a' + 'A');
        if (b >= 'a' && b <= 'z') b = (char)(b - 'a' + 'A');
        if (a != b) return false;
    }
    return true;
}

void kern_exfat_read_cache_clear(void)
{
    g_rd_cache.valid = false;
    g_rd_cache.name[0] = '\0';
}

int kern_exfat_read_file_at(const char *name, uint64_t off, void *buf, size_t cap,
                            size_t *got, uint64_t *size_out)
{
    if (got) *got = 0U;
    if (size_out) *size_out = 0ULL;
    if (!g_ef.mounted || !name || !name[0] || !buf || !got) return -22;

    if (!g_rd_cache.valid || strcmp(g_rd_cache.name, name) != 0) {
        size_t flen = strlen(name);
        if (flen == 0U || flen >= sizeof(g_rd_cache.name)) return -22;

        uint8_t *mb = meta;
        uint32_t cl = g_ef.info.root_cluster;
        uint32_t cl_count = g_ef.info.cluster_count;
        uint32_t max_batch = (uint32_t)(sizeof(meta) / g_ef.bps);
        if (max_batch > 32U) max_batch = 32U;
        if (max_batch < 1U)  max_batch = 1U;

        uint8_t  phase = 0U, flags = 0U, nlen = 0U, npos = 0U;
        uint32_t first_cl = 0U;
        uint64_t fsize = 0ULL;
        bool     matched = false;
        bool     name_ok = false;

        for (uint32_t hops = 0U; hops < 256U && cl >= 2U && cl <= cl_count + 1U; hops++) {
            uint64_t cl_lba = cluster_to_lba(cl);
            for (uint32_t s = 0U; s < g_ef.spc; ) {
                uint32_t chunk = g_ef.spc - s;
                if (chunk > max_batch) chunk = max_batch;
                int rc = kern_msc_read(cl_lba + s, chunk, mb);
                if (rc != 0) return rc;
                for (uint32_t k = 0U; k < chunk; k++) {
                    const uint8_t *sec = mb + (size_t)k * g_ef.bps;
                    for (uint32_t o = 0U; o < g_ef.bps; o += 32U) {
                        uint8_t et = sec[o];
                        if (et == 0x00U) goto rd_scan_end;
                        if ((et & 0x80U) == 0U) { phase = 0U; continue; }
                        if (et == 0x85U) {
                            uint16_t attr = (uint16_t)sec[o + 4U] | ((uint16_t)sec[o + 5U] << 8);
                            phase = (attr & 0x10U) ? 0U : 1U;
                        } else if (et == 0xC0U && phase == 1U) {
                            flags    = sec[o + 1U];
                            nlen     = sec[o + 3U];
                            fsize    = rd_le64(sec + o + 8U);
                            first_cl = rd_le32(sec + o + 20U);
                            npos     = 0U;
                            name_ok  = (nlen == (uint8_t)flen);
                            phase    = name_ok ? 2U : 0U;
                        } else if (et == 0xC1U && phase == 2U) {
                            uint32_t rem = nlen - npos;
                            uint32_t take = rem > 15U ? 15U : rem;
                            if (!ascii_eq_ci_utf16le(name + npos, take, sec + o + 2U)) {
                                name_ok = false;
                                phase = 0U;
                            } else {
                                npos += (uint8_t)take;
                                if (npos >= nlen && name_ok) { matched = true; goto rd_scan_end; }
                            }
                        } else {
                            phase = 0U;
                        }
                    }
                }
                s += chunk;
            }
            uint32_t nxt = 0U;
            if (read_fat_next(cl, &nxt) != 0) break;
            if (nxt >= 0xFFFFFFF8U || nxt < 2U || nxt > cl_count + 1U) break;
            cl = nxt;
        }
rd_scan_end:
        if (!matched) return -2;
        if (fsize > (uint64_t)cl_count * g_ef.cl_bytes ||
            (fsize && (first_cl < 2U || first_cl > cl_count + 1U))) return -5;
        g_rd_cache.valid = false;
        g_rd_cache.nextents = 0U;
        g_rd_cache.size = fsize;
        uint32_t need_cl = (uint32_t)((fsize + g_ef.cl_bytes - 1ULL) / g_ef.cl_bytes);
        if (fsize > 0ULL && first_cl >= 2U) {
            if (flags & 0x02U) {
                if (need_cl > cl_count - (first_cl - 2U)) return -5;
                g_rd_cache.ext[0].start = first_cl;
                g_rd_cache.ext[0].count = need_cl;
                g_rd_cache.nextents = 1U;
            } else {
                uint32_t c = first_cl, rem = need_cl;
                while (rem > 0U && c >= 2U && c <= cl_count + 1U) {
                    if (g_rd_cache.nextents > 0U &&
                        g_rd_cache.ext[g_rd_cache.nextents - 1U].start + g_rd_cache.ext[g_rd_cache.nextents - 1U].count == c) {
                        g_rd_cache.ext[g_rd_cache.nextents - 1U].count++;
                    } else if (g_rd_cache.nextents < 256U) {
                        g_rd_cache.ext[g_rd_cache.nextents].start = c;
                        g_rd_cache.ext[g_rd_cache.nextents].count = 1U;
                        g_rd_cache.nextents++;
                    } else {
                        break;
                    }
                    rem--;
                    if (rem == 0U) break;
                    uint32_t nxt = 0U;
                    if (read_fat_next(c, &nxt) != 0 || nxt >= 0xFFFFFFF8U) break;
                    c = nxt;
                }
                if (rem) return -5;
            }
        }
        memcpy(g_rd_cache.name, name, flen + 1U);
        g_rd_cache.valid = true;
    }

    if (size_out) *size_out = g_rd_cache.size;
    if (off >= g_rd_cache.size || cap == 0U) return 0;
    return read_from_extents(g_rd_cache.ext, g_rd_cache.nextents, g_rd_cache.size,
                             g_rd_cache.size, NULL, off, buf, cap, got);
}

int kern_exfat_set_movie_name(const char *name)
{
    if (!g_ef.mounted || !valid_movie_fname(name)) return -22;
    if (g_ef.clip_open && g_ef.movie && !g_ef.published) {
        if (strcmp(g_ef.clip_name, name) == 0) return 0;
        int rc = scan_root_file(name, true, true);
        if (rc) return rc;
        memcpy(g_ef.clip_name, name, 13U);
        return 0;
    }
    if (g_last_mv.valid && !g_ef.clip_open) {
        if (strcmp(g_last_mv.name, name) == 0) return 0;
        int rc = scan_root_file(name, true, true);
        if (rc) return rc;
        kern_exfat_read_cache_clear();
        /* Update the already-published 96-byte exFAT entry set in-place (same 12-char length). */
        uint8_t es[96];
        for (uint32_t k = 0U; k < 3U; ++k) {
            if (kern_msc_read(g_last_mv.dir_lba[k], 1U, meta) != 0) return -5;
            memcpy(es + k * 32U, meta + g_last_mv.dir_off[k], 32U);
        }
        if (es[0] != 0x85U || es[1] != 2U || es[32] != 0xC0U || es[35] != 12U ||
            es[64] != 0xC1U || !ascii_eq_utf16le(g_last_mv.name, 12U, es + 66U) ||
            rd_le16(es + 2U) != exfat_entry_set_checksum(es, 96U)) return -5;
        size_t flen = 12U;
        wr_le16(es + 32U + 4U, exfat_name_hash(name, flen));
        for (size_t i = 0U; i < flen; ++i) wr_le16(es + 64U + 2U + i * 2U, (uint16_t)(uint8_t)name[i]);
        wr_le16(es + 2U, exfat_entry_set_checksum(es, 96U));
        for (uint32_t k = 0U; k < 3U; ++k) {
            if (kern_msc_read(g_last_mv.dir_lba[k], 1U, meta) != 0) return -5;
            memcpy(meta + g_last_mv.dir_off[k], es + k * 32U, 32U);
            if (kern_msc_write(g_last_mv.dir_lba[k], 1U, meta) != 0) return -5;
        }
        if (kern_msc_sync_cache() != 0) return -5;
        memcpy(g_last_mv.name, name, 13U);
        return 0;
    }
    return -22;
}

void kern_exfat_abort_movie(void)
{
    if (g_ef.clip_open && g_ef.movie && !g_ef.published) {
        g_ef.write_error = -5;
        (void)kern_exfat_close_clip();
    }
}

int kern_exfat_write(const void *buf, size_t len)
{
    if (!g_ef.clip_open) return -22;
    if (g_ef.write_error) return g_ef.write_error;
    int rc = append_data(buf, len);
    if (rc) g_ef.write_error = rc;
    return rc;
}

void kern_exfat_fail_raw(int rc)
{
    if (g_ef.clip_open && !g_ef.movie && !g_ef.write_error) g_ef.write_error = rc;
}

/* Called with exclusive ownership of the writer, either inside the
 * plane job or between sequential submissions. The live cursor may be
 * several MB into the next frame. Never expose those bytes in the root. */
int kern_exfat_ack_frame(uint64_t end)
{
    if (!g_ef.clip_open || g_ef.movie || g_ef.frame_open || g_ef.write_error ||
        !end || end <= g_ef.frame_end || end > g_ef.file_size) return -22;
    g_ef.frame_end = end;
    if (end > g_ef.flushed_bytes || g_ef.nextents != 1 ||
        kern_time_ms() - g_ef.publish_ms < 5000U) return 0;
    int rc = publish_prefix(end);
    if (rc) g_ef.write_error = rc;
    return rc;
}

/* One aligned write per complete frame. Never issue a sub-sector
 * memcpy from the device-mapped alias or publish an incomplete bank. */
int kern_exfat_write_planes(const void *buf, size_t len)
{
    if (!g_ef.clip_open || g_ef.movie || g_ef.frame_open || g_ef.sec_used ||
        g_ef.file_size != g_ef.frame_end || !len || (len & 4095U)) return -22;
    int rc = kern_exfat_write(buf, len);
    return rc ? rc : kern_exfat_ack_frame(g_ef.file_size);
}

int kern_exfat_frame_begin(void)
{
    if (!g_ef.mounted || !g_ef.clip_open || g_ef.movie || g_ef.frame_open) return -22;
    g_ef.frame_hdr_off = g_ef.file_size;
    g_ef.frame_open    = true;
    static const uint8_t k_zero32[32] = { 0 };
    return kern_exfat_write(k_zero32, sizeof(k_zero32));
}

int kern_exfat_frame_end(const void *hdr32)
{
    if (!g_ef.mounted || !g_ef.clip_open || !g_ef.frame_open || !hdr32) return -22;
    s5rv_frame_hdr_t h;
    memcpy(&h, hdr32, sizeof(h));
    if (h.magic != S5RV_FRAME_MAGIC || !h.payload_bytes ||
        g_ef.file_size != g_ef.frame_hdr_off + sizeof(h) + h.payload_bytes ||
        h.header_crc32 != s5rv_crc32(&h, offsetof(s5rv_frame_hdr_t, header_crc32))) return -22;
    const uint8_t *src = (const uint8_t *)hdr32;
    uint64_t off = g_ef.frame_hdr_off;
    size_t   rem = 32U;
    uint8_t *buf = meta;

    while (rem > 0U) {
        if (off >= g_ef.flushed_bytes) {
            /* Still inside RAM tail buffer g_ef.sec_buf */
            uint32_t boff = (uint32_t)(off - g_ef.flushed_bytes);
            size_t   take = (rem < g_ef.bps - boff) ? rem : (g_ef.bps - boff);
            memcpy(g_ef.sec_buf + boff, src, take);
            off += take;
            src += take;
            rem -= take;
        } else {
            /* Already flushed to SSD: read-modify-write the exact sector */
            uint64_t lba = 0ULL;
            uint32_t soff = 0U;
            if (!file_off_to_lba(off, &lba, &soff)) return -5;
            size_t take = (rem < g_ef.bps - soff) ? rem : (g_ef.bps - soff);
            int rc = kern_msc_read(lba, 1U, buf);
            if (rc != 0) return rc;
            memcpy(buf + soff, src, take);
            rc = kern_msc_write(lba, 1U, buf);
            if (rc != 0) return rc;
            off += take;
            src += take;
            rem -= take;
        }
    }

    g_ef.frame_open = false;
    g_ef.frame_end = g_ef.file_size;
    /* Expose the first complete wide frame before stop, then refresh
     * every 5 s to minimize SYNCHRONIZE CACHE overhead on USB 2.0 HS. */
    if (g_ef.nextents == 1 && (!g_ef.published || kern_time_ms() - g_ef.publish_ms >= 5000U))
        return checkpoint();
    return 0;
}

/* Trim unused pre-allocated trailing clusters back to the Allocation Bitmap */
static int release_unused_tail_clusters(void)
{
    uint32_t needed_cl = g_ef.file_size
        ? (uint32_t)((g_ef.file_size + g_ef.cl_bytes - 1ULL) / g_ef.cl_bytes) : 0U;
    if (needed_cl >= g_ef.alloc_clusters) return 0;

    uint64_t bm_lba0      = cluster_to_lba(g_ef.info.bitmap_cluster);
    uint8_t *buf          = meta;
    uint32_t bits_per_sec = g_ef.bps * 8U;
    uint32_t loaded_sec   = 0xFFFFFFFFU;
    bool     dirty        = false;

    uint32_t kept = 0U;
    for (uint32_t e = 0U; e < g_ef.nextents; e++) {
        uint32_t cnt = g_ef.ext[e].count;
        uint32_t keep_here = (kept < needed_cl)
            ? ((needed_cl - kept < cnt) ? (needed_cl - kept) : cnt) : 0U;
        for (uint32_t k = keep_here; k < cnt; k++) {
            uint32_t idx = (g_ef.ext[e].start + k) - 2U;
            uint32_t sec = idx / bits_per_sec;
            if (sec != loaded_sec) {
                if (dirty) {
                    if (kern_msc_write(bm_lba0 + loaded_sec, 1U, buf)) return -5;
                    dirty = false;
                }
                if (kern_msc_read(bm_lba0 + sec, 1U, buf) != 0) return -5;
                loaded_sec = sec;
            }
            uint32_t bit = idx % bits_per_sec;
            buf[bit >> 3] &= (uint8_t)~(1U << (bit & 7U));
            dirty = true;
            g_ef.info.free_clusters++;
        }
        g_ef.ext[e].count = keep_here;
        kept += keep_here;
    }
    if (dirty && kern_msc_write(bm_lba0 + loaded_sec, 1U, buf)) return -5;
    while (g_ef.nextents > 0U && g_ef.ext[g_ef.nextents - 1U].count == 0U) g_ef.nextents--;
    g_ef.alloc_clusters = kept;
    return 0;
}

int kern_exfat_close_clip(void)
{
    if (!g_ef.mounted || !g_ef.clip_open) return -22;
    int rc = 0;

    bool partial = g_ef.frame_open;
    if (partial) {
        /* Discard uncommitted frame bytes, including any in the RAM tail. */
        g_ef.file_size = g_ef.frame_hdr_off;
        g_ef.sec_used = g_ef.file_size > g_ef.flushed_bytes ?
            (uint32_t)(g_ef.file_size - g_ef.flushed_bytes) : 0;
    }
    if (g_ef.write_error && !partial) {
        /* A later slot may contain half a frame even after a checkpoint.
         * Trim to the most recent acknowledged boundary before returning
         * unused clusters. Movies and benchmarks have no RAW boundary. */
        g_ef.file_size = g_ef.frame_end;
        g_ef.sec_used = g_ef.file_size > g_ef.flushed_bytes ?
            (uint32_t)(g_ef.file_size - g_ef.flushed_bytes) : 0U;
    }
    /* 1. Flush any partial tail sector */
    if (g_ef.sec_used > 0U) {
        memset(g_ef.sec_buf + g_ef.sec_used, 0, g_ef.bps - g_ef.sec_used);
        rc = ensure_clusters_for_write(1U);
        if (rc == 0) {
            uint64_t lba = cluster_to_lba(g_ef.cur_cl) + g_ef.cur_sec_in_cl;
            rc = kern_msc_write(lba, 1U, g_ef.sec_buf);
            if (rc == 0) {
                advance_write_cursor(1U);
                g_ef.flushed_bytes += g_ef.bps;
                g_ef.sec_used       = 0U;
            }
        }
    }

    /* 2. Return any unused pre-allocated trailing clusters to the Allocation Bitmap */
    if (!rc) rc = release_unused_tail_clusters();

    if (!rc && g_ef.nextents > 1U) rc = write_fat_chain();

    /* A failed first transfer has no complete bytes. Return reservations,
     * sync the bitmap and leave the directory unchanged. */
    if (!rc) rc = g_ef.file_size ? publish_clip(g_ef.file_size) : kern_msc_sync_cache();
    if (!rc) rc = g_ef.write_error;
    if (rc == 0 && partial) rc = -5;
    if (rc == 0 && g_ef.movie && g_ef.file_size > 0ULL && g_ef.nextents <= EXFAT_MAX_EXTENTS) {
        g_last_mv.valid    = true;
        memcpy(g_last_mv.name, g_ef.clip_name, sizeof(g_last_mv.name));
        g_last_mv.size     = g_ef.file_size;
        memcpy(g_last_mv.dir_lba, g_ef.dir_lba, sizeof(g_last_mv.dir_lba));
        memcpy(g_last_mv.dir_off, g_ef.dir_off, sizeof(g_last_mv.dir_off));
        g_last_mv.nextents = g_ef.nextents;
        memcpy(g_last_mv.ext, g_ef.ext, g_ef.nextents * sizeof(exfat_extent_t));
    }
    g_ef.clip_open  = false;
    g_ef.frame_open = false;
    return rc;
}

static int publish_clip(uint64_t bytes)
{
    int rc = kern_msc_sync_cache();
    bool contiguous = g_ef.nextents <= 1;
    /* 4. Construct and write the 96-byte exFAT File + Stream + Name directory entry set */
    if (rc == 0) {
        uint8_t es[96];
        memset(es, 0, sizeof(es));
        size_t flen = strlen(g_ef.clip_name);
        uint32_t first_cl = (g_ef.nextents > 0U && bytes > 0ULL) ? g_ef.ext[0].start : 0U;

        /* Entry 0: 0x85 File Directory Entry */
        es[0] = 0x85U;
        es[1] = 2U; /* SecondaryCount: 0xC0 + 0xC1 */
        wr_le16(es + 4, 0x0020U); /* FileAttributes = Archive */
        /* Real wall-clock DOS timestamps from FW 3.7 RTC (fallback 2026-12-20 12:00:00) */
        uint8_t mod_10ms = 0U;
        const uint32_t mod_ts = kern_rtc_dos_timestamp(&mod_10ms, NULL, 0);
        const uint32_t cr_ts  = g_ef.create_dos_ts ? g_ef.create_dos_ts : mod_ts;
        wr_le32(es + 8,  cr_ts);  /* CreateTimestamp */
        wr_le32(es + 12, mod_ts); /* LastModifiedTimestamp */
        wr_le32(es + 16, mod_ts); /* LastAccessedTimestamp */
        es[20] = g_ef.create_10ms; /* Create10msIncrement */
        es[21] = mod_10ms;         /* LastModified10msIncrement */

        /* Entry 1: 0xC0 Stream Extension */
        uint8_t *e1 = es + 32;
        e1[0] = 0xC0U;
        e1[1] = (first_cl != 0U && contiguous) ? 0x03U : 0x01U; /* AllocationPossible | NoFatChain */
        e1[3] = (uint8_t)flen;
        wr_le16(e1 + 4, exfat_name_hash(g_ef.clip_name, flen));
        wr_le64(e1 + 8,  bytes); /* ValidDataLength */
        wr_le32(e1 + 20, first_cl);       /* FirstCluster */
        wr_le64(e1 + 24, bytes); /* DataLength */

        /* Entry 2: 0xC1 File Name (UTF-16LE) */
        uint8_t *e2 = es + 64;
        e2[0] = 0xC1U;
        e2[1] = 0x00U;
        for (size_t i = 0; i < flen && i < 15U; i++) {
            wr_le16(e2 + 2U + i * 2U, (uint16_t)(uint8_t)g_ef.clip_name[i]);
        }

        /* Entry-set checksum in Entry 0 bytes [2..3] */
        wr_le16(es + 2, exfat_entry_set_checksum(es, sizeof(es)));

        /* Commit the 3 entries (handles entries spanning 1, 2, or 3 sectors) */
        uint8_t *buf = meta;
        for (int i = 0; i < 3 && rc == 0; i++) {
            uint64_t lba = g_ef.dir_lba[i];
            rc = kern_msc_read(lba, 1U, buf);
            if (rc != 0) break;
            memcpy(buf + g_ef.dir_off[i], es + (size_t)i * 32U, 32U);
            /* Coalesce subsequent entries sharing the same LBA into one write */
            while (i + 1 < 3 && g_ef.dir_lba[i + 1] == lba) {
                i++;
                memcpy(buf + g_ef.dir_off[i], es + (size_t)i * 32U, 32U);
            }
            rc = kern_msc_write(lba, 1U, buf);
        }
    }

    return rc ? rc : kern_msc_sync_cache();
}

static int checkpoint(void)
{
    if (g_ef.sec_used) {
        /* Snapshot the last sector without consuming the append cursor. */
        int rc = ensure_clusters_for_write(1);
        if (rc) return rc;
        if (g_ef.nextents != 1) return 0;
        memset(g_ef.sec_buf + g_ef.sec_used, 0, g_ef.bps - g_ef.sec_used);
        rc = kern_msc_write(cluster_to_lba(g_ef.cur_cl) + g_ef.cur_sec_in_cl, 1, g_ef.sec_buf);
        if (rc) return rc;
    }
    return publish_prefix(g_ef.file_size);
}

static int publish_prefix(uint64_t bytes)
{
    int rc = publish_clip(bytes);
    if (!rc) {
        g_ef.published = bytes;
        g_ef.publish_ms = kern_time_ms();
    }
    return rc;
}

/* Read back the just-closed short diagnostic take through SCSI. Validate
 * the directory entry independently of the payload CRC. */
int kern_exfat_verify_clip(uint64_t bytes, uint32_t crc)
{
    if (!g_ef.mounted || g_ef.clip_open || !bytes || bytes != g_ef.file_size || !g_ef.nextents)
        return -22;
    uint8_t es[96];
    for (unsigned i = 0; i < 3; ++i) {
        if (kern_msc_read(g_ef.dir_lba[i], 1, meta)) return -5;
        memcpy(es + i*32, meta + g_ef.dir_off[i], 32);
    }
    if (es[0] != 0x85 || es[32] != 0xc0 || es[64] != 0xc1 ||
        rd_le16(es+2) != exfat_entry_set_checksum(es, sizeof(es)) ||
        rd_le64(es+40) != bytes || rd_le64(es+56) != bytes ||
        rd_le32(es+52) != g_ef.ext[0].start ||
        !ascii_eq_utf16le(g_ef.clip_name, strlen(g_ef.clip_name), es+66)) return -5;
    uint32_t actual = 0;
    for (uint64_t off = 0; off < bytes;) {
        uint64_t lba;
        uint32_t skip;
        if (!file_off_to_lba(off, &lba, &skip) || skip) return -5;
        size_t n = g_ef.cl_bytes - off % g_ef.cl_bytes;
        if (n > sizeof(meta)) n = sizeof(meta);
        if (n > bytes-off) n = (size_t)(bytes-off);
        if (kern_msc_read(lba, (uint32_t)((n+g_ef.bps-1)/g_ef.bps), meta)) return -5;
        actual = s5rv_crc32_extend(actual, meta, n);
        off += n;
    }
    return actual == crc ? 0 : -5;
}

#ifndef RAM_DUMP_CORE_H
#define RAM_DUMP_CORE_H

#include <stdint.h>
#include <stddef.h>

#define RDMP_MAGIC      0x504D4452U  /* 'RDMP' */
#define RDMP_RUNNING    0x52554E31U  /* 'RUN1' */
#define RDMP_DONE       0x44444444U

#define RDMP_FLAG_SKIP_EMPTY_CHUNKS  (1U << 0)
#define RDMP_FLAG_WRITE_MANIFEST     (1U << 1)

/* Status high 16 bits: failure step */
#define RDMP_STEP_OK            0U
#define RDMP_STEP_OPEN          1U
#define RDMP_STEP_WRITE         2U
#define RDMP_STEP_CLOSE         3U
#define RDMP_STEP_MANIFEST      4U
#define RDMP_STEP_BAD_PARAMS    5U
#define RDMP_STEP_BACKEND_INIT  6U
#define RDMP_STEP_NO_PAGES      7U

#define RDMP_PAGE_SIZE          4096U
#define RDMP_MAX_CHUNK_SIZE     (4U * 1024U * 1024U)
#define RDMP_DEFAULT_SEG_MAX    (1024U * 1024U * 1024U) /* 1 GiB FAT32-safe */

/* Host-written parameter block (fixed 64 bytes, 8-byte aligned). */
typedef struct {
    uint32_t magic;          /* 0x00: RDMP_MAGIC */
    uint32_t flags;          /* 0x04: RDMP_FLAG_* */
    uint64_t start_va;       /* 0x08: 4 KiB aligned start VA in 0x1_0000_0000..0x1_FFFF_FFFF */
    uint64_t total_len;      /* 0x10: 4 KiB multiple, > 0 */
    uint32_t chunk_size;     /* 0x18: multiple of 4 KiB, <= 4 MiB (0 -> 4 MiB) */
    uint32_t seg_max_bytes;  /* 0x1C: segment rotation size (0 -> 1 GiB) */
    char     dir_prefix[16]; /* 0x20: NUL-terminated dir prefix, e.g. "\\" or "A:\\" */
    char     range_base[8];  /* 0x30: NUL-terminated range base, e.g. "ram" */
    uint32_t reserved[2];    /* 0x38: zero */
} ram_dump_params_t;

/* Camera-written progress/result block (fixed 64 bytes, 8-byte aligned). */
typedef struct {
    uint32_t done;           /* 0x00: RDMP_RUNNING while active, RDMP_DONE on exit */
    uint32_t status;         /* 0x04: (step << 16) | (rc & 0xFFFF) */
    uint64_t bytes_written;  /* 0x08: total RAM bytes written across all segments */
    uint64_t current_va;     /* 0x10: last processed VA */
    uint32_t chunks_written; /* 0x18: number of chunks emitted to manifest */
    uint32_t chunks_skipped; /* 0x1C: completely unmapped/device chunks skipped */
    uint32_t hole_pages;     /* 0x20: 4 KiB unmapped/device pages zero-filled */
    uint32_t files_created;  /* 0x24: number of RTDMPnn.BIN segment files */
    uint32_t last_fnv;       /* 0x28: FNV-1a of last written chunk */
    uint32_t manifest_bytes; /* 0x2C: total manifest bytes written */
    uint32_t reserved[4];    /* 0x30..0x3F */
} ram_dump_status_t;

/* Platform backend callbacks implemented per camera model (or host test mock). */
typedef struct {
    /* Initialize storage/DMA state; returns 0 on success or 16-bit error code. */
    uint32_t (*init)(void *ctx);
    /* Return 1 if the 4 KiB page at page_va is mapped Normal RAM, 0 otherwise. */
    int (*page_is_normal_ram)(void *ctx, uint64_t page_va);
    /* Open/create file for sequential writing; slot 0 = segment, slot 1 = manifest.
     * Returns 0 on success or non-zero 16-bit error code. */
    uint32_t (*file_open)(void *ctx, int slot, const char *path);
    /* Write len bytes from src_va (normal RAM, page-aligned) to open slot.
     * Returns 0 on success or non-zero 16-bit error code. */
    uint32_t (*file_write_ram)(void *ctx, int slot, uint64_t src_va, uint32_t len, uint32_t *fnv_io);
    /* Write len zero bytes (multiple of 4 KiB) to open slot and update FNV-1a. */
    uint32_t (*file_write_zeros)(void *ctx, int slot, uint32_t len, uint32_t *fnv_io);
    /* Write small ASCII manifest buffer to open manifest slot. */
    uint32_t (*file_write_text)(void *ctx, int slot, const char *text, uint32_t len);
    /* Close open slot (flushes any buffered text on slot 1). */
    uint32_t (*file_close)(void *ctx, int slot);
    /* Optional periodic yield between chunks (may be NULL). */
    void (*yield_chunk)(void *ctx);
    /* Publish updated status block (must handle uncached/cache-clean visibility). */
    void (*publish_status)(void *ctx, const ram_dump_status_t *st);
} ram_dump_ops_t;

uint32_t ram_dump_fnv_update(uint32_t h, const uint8_t *p, uint32_t len);
uint32_t ram_dump_fnv_zeros(uint32_t h, uint32_t len);
uint32_t ram_dump_run(const ram_dump_params_t *params, const ram_dump_ops_t *ops, void *ctx);

#endif /* RAM_DUMP_CORE_H */

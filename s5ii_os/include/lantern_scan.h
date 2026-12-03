#ifndef LANTERN_SCAN_H
#define LANTERN_SCAN_H

#include <stdint.h>
#include <stddef.h>

/* Read-only app-region scanner core.
 *
 * This module only examines a caller-provided buffer. It does not read or
 * write camera memory; the caller decides what range to pass. It is safe for
 * freestanding AArch64 and host tests.
 */

#define LANTERN_SCAN_WINDOW      64U
#define LANTERN_SCAN_MAX_HITS    256U
#define LANTERN_SCAN_MAX_IDS     96U
#define LANTERN_SCAN_MAX_STRINGS 16U

typedef enum {
    LANTERN_SCAN_HIT_CONST_06000013 = 1,
    LANTERN_SCAN_HIT_CONST_201D     = 2,
    LANTERN_SCAN_HIT_ID_SEQUENCE    = 3,
    LANTERN_SCAN_HIT_ID_RUN3        = 4,
    LANTERN_SCAN_HIT_QID_PAIR       = 5,
    LANTERN_SCAN_HIT_ASCII          = 6,
} lantern_scan_pattern_t;

typedef struct {
    uint64_t address;
    uint8_t  pattern;
    uint8_t  window_len;
    uint16_t pattern_index;
    uint32_t reserved;
    uint8_t  window[LANTERN_SCAN_WINDOW];
} lantern_scan_hit_t;

typedef struct {
    uint64_t start;
    uint64_t end;
    const uint16_t *ids;
    size_t id_count;
    const char *const *strings;
    size_t string_count;
    uint32_t max_hits;
} lantern_scan_config_t;

typedef struct {
    lantern_scan_hit_t hits[LANTERN_SCAN_MAX_HITS];
    uint32_t hit_count;
    uint32_t truncated;
    uint64_t bytes_scanned;
} lantern_scan_result_t;

/* Scan buf[0..len) as if it were mapped at base_addr. Returns 0 on success,
 * negative on invalid arguments. Hits are appended to out->hits up to
 * out->max_hits; out->truncated is set if the cap was reached. */
int lantern_scan_buffer(const uint8_t *buf, size_t len, uint64_t base_addr,
                        const lantern_scan_config_t *cfg,
                        lantern_scan_result_t *out);

#endif /* LANTERN_SCAN_H */

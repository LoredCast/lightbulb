#include "lantern_scan.h"

/* Freestanding-safe helpers: no libc, no unaligned wide loads. */

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static size_t str_len(const char *s)
{
    size_t n = 0;
    if (!s) return 0;
    while (s[n]) n++;
    return n;
}

static int bytes_eq(const uint8_t *p, const char *s, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) {
        if (p[i] != (uint8_t)s[i]) return 0;
    }
    return 1;
}

static void copy_window(uint8_t *dst, const uint8_t *src, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) dst[i] = src[i];
}

#define ID_HASH_SIZE 256U

typedef struct {
    uint16_t id;
    uint8_t  index;
    uint8_t  used;
} id_slot_t;

static uint32_t id_hash(uint16_t id)
{
    return ((uint32_t)id * 2654435761U) >> 24;
}

static void id_table_build(const uint16_t *ids, size_t count, id_slot_t *tab)
{
    size_t i;
    for (i = 0; i < ID_HASH_SIZE; i++) {
        tab[i].id = 0;
        tab[i].index = 0;
        tab[i].used = 0;
    }
    for (i = 0; i < count && i < LANTERN_SCAN_MAX_IDS; i++) {
        uint32_t h = id_hash(ids[i]) & (ID_HASH_SIZE - 1U);
        while (tab[h].used && tab[h].id != ids[i]) {
            h = (h + 1U) & (ID_HASH_SIZE - 1U);
        }
        if (!tab[h].used) {
            tab[h].used = 1;
            tab[h].id = ids[i];
            tab[h].index = (uint8_t)i;
        }
    }
}

static int id_table_find(const id_slot_t *tab, uint16_t id)
{
    uint32_t h = id_hash(id) & (ID_HASH_SIZE - 1U);
    uint32_t n;
    for (n = 0; n < ID_HASH_SIZE; n++) {
        if (!tab[h].used) return -1;
        if (tab[h].id == id) return (int)tab[h].index;
        h = (h + 1U) & (ID_HASH_SIZE - 1U);
    }
    return -1;
}

static void record_hit(lantern_scan_result_t *out,
                       const lantern_scan_config_t *cfg,
                       uint64_t address,
                       uint8_t pattern,
                       uint16_t pattern_index,
                       const uint8_t *src,
                       size_t available)
{
    lantern_scan_hit_t *hit;
    size_t n;

    if (out->hit_count >= cfg->max_hits) {
        out->truncated = 1;
        return;
    }
    hit = &out->hits[out->hit_count++];
    n = available < LANTERN_SCAN_WINDOW ? available : LANTERN_SCAN_WINDOW;
    hit->address = address;
    hit->pattern = pattern;
    hit->pattern_index = pattern_index;
    hit->reserved = 0;
    hit->window_len = (uint8_t)n;
    copy_window(hit->window, src, n);
}

int lantern_scan_buffer(const uint8_t *buf, size_t len, uint64_t base_addr,
                        const lantern_scan_config_t *cfg,
                        lantern_scan_result_t *out)
{
    id_slot_t id_tab[ID_HASH_SIZE];
    size_t id_count;
    size_t string_count;
    size_t off;
    size_t suppress_run3_until = 0;

    if (!buf || !cfg || !out) return -1;
    if (cfg->end < cfg->start) return -2;
    if (base_addr != cfg->start) return -3;
    if (cfg->id_count && !cfg->ids) return -4;
    if (cfg->string_count && !cfg->strings) return -5;

    out->hit_count = 0;
    out->truncated = 0;
    out->bytes_scanned = 0;

    id_count = cfg->id_count;
    if (id_count > LANTERN_SCAN_MAX_IDS) id_count = LANTERN_SCAN_MAX_IDS;
    string_count = cfg->string_count;
    if (string_count > LANTERN_SCAN_MAX_STRINGS) string_count = LANTERN_SCAN_MAX_STRINGS;

    if (cfg->end - cfg->start < (uint64_t)len) {
        len = (size_t)(cfg->end - cfg->start);
    }

    id_table_build(cfg->ids, id_count, id_tab);

    for (off = 0; off < len; off++) {
        const uint8_t *p = buf + off;
        size_t remain = len - off;

        if (remain >= 4) {
            uint32_t v32 = rd32(p);
            if (v32 == 0x06000013U) {
                record_hit(out, cfg, base_addr + off,
                           LANTERN_SCAN_HIT_CONST_06000013, 0, p, remain);
                if (out->truncated) break;
            }
            if (v32 == 0x0000201DU) {
                record_hit(out, cfg, base_addr + off,
                           LANTERN_SCAN_HIT_CONST_201D, 0, p, remain);
                if (out->truncated) break;
            }
        }

        if (remain >= 2 && id_count) {
            uint16_t v16 = rd16(p);
            int idx = id_table_find(id_tab, v16);
            if (idx >= 0) {
                size_t i = (size_t)idx;
                /* Full sequence, only when it starts at the first ID. */
                if (i == 0) {
                    size_t k = 1;
                    while (k < id_count) {
                        if (remain < (k + 1) * 2 || rd16(p + k * 2) != cfg->ids[k]) break;
                        k++;
                    }
                    if (k == id_count) {
                        record_hit(out, cfg, base_addr + off,
                                   LANTERN_SCAN_HIT_ID_SEQUENCE, 0, p, remain);
                        suppress_run3_until = off + id_count * 2;
                        if (out->truncated) break;
                    }
                }
                /* Three consecutive IDs starting at this match. */
                if (off >= suppress_run3_until && i + 2 < id_count && remain >= 6 &&
                    rd16(p + 2) == cfg->ids[i + 1] &&
                    rd16(p + 4) == cfg->ids[i + 2]) {
                    record_hit(out, cfg, base_addr + off,
                               LANTERN_SCAN_HIT_ID_RUN3, (uint16_t)i, p, remain);
                    if (out->truncated) break;
                }
                /* qid, 0x8000|qid pair. */
                if (off >= suppress_run3_until && remain >= 4 &&
                    rd16(p + 2) == (uint16_t)(v16 | 0x8000U)) {
                    record_hit(out, cfg, base_addr + off,
                               LANTERN_SCAN_HIT_QID_PAIR, (uint16_t)i, p, remain);
                    if (out->truncated) break;
                }
            }
        }

        if (string_count && cfg->strings) {
            size_t si;
            for (si = 0; si < string_count; si++) {
                const char *s = cfg->strings[si];
                size_t n;
                if (!s || !s[0]) continue;
                if (p[0] != (uint8_t)s[0]) continue;
                n = str_len(s);
                if (n && remain >= n && bytes_eq(p, s, n)) {
                    record_hit(out, cfg, base_addr + off,
                               LANTERN_SCAN_HIT_ASCII, (uint16_t)si, p, remain);
                    if (out->truncated) break;
                }
            }
            if (out->truncated) break;
        }
    }

    out->bytes_scanned = (uint64_t)off;
    return 0;
}

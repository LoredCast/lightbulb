#include "lantern_scan.h"

#include <stdio.h>
#include <string.h>

static int g_failures;

#define CHECK(cond, msg) do { \
    if (cond) { printf("  PASS: %s\n", msg); } \
    else { printf("  FAIL: %s\n", msg); g_failures++; } \
} while (0)

static void put32le(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void put16le(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static int count_pattern(const lantern_scan_result_t *r, uint8_t pattern)
{
    uint32_t i;
    int n = 0;
    for (i = 0; i < r->hit_count; i++) {
        if (r->hits[i].pattern == pattern) n++;
    }
    return n;
}

static int has_hit_at(const lantern_scan_result_t *r, uint64_t addr, uint8_t pattern)
{
    uint32_t i;
    for (i = 0; i < r->hit_count; i++) {
        if (r->hits[i].address == addr && r->hits[i].pattern == pattern) return 1;
    }
    return 0;
}

int main(void)
{
    static const uint16_t ids[] = {
        0x02e6, 0x019c, 0x00ed, 0x02e7, 0x00f0,
        0x02ea, 0x01e6, 0x0192, 0x01e9, 0x0194,
        0x017d, 0x01ea, 0x00de, 0x01eb, 0x01f0,
    };
    static const char *const strings[] = {
        "videoquality",
        "Quality",
        "PTP",
    };
    uint8_t buf[0x400];
    uint8_t clean[0x100];
    uint8_t edge[0x100];
    uint8_t many[0x100];
    lantern_scan_config_t cfg;
    lantern_scan_result_t res;
    uint64_t base = 0x11CA39000ULL;

    memset(buf, 0xAA, sizeof(buf));
    memset(&cfg, 0, sizeof(cfg));
    cfg.start = base;
    cfg.end = base + sizeof(buf);
    cfg.ids = ids;
    cfg.id_count = sizeof(ids) / sizeof(ids[0]);
    cfg.strings = strings;
    cfg.string_count = sizeof(strings) / sizeof(strings[0]);
    cfg.max_hits = LANTERN_SCAN_MAX_HITS;

    put32le(buf + 0x10, 0x06000013U);
    put32le(buf + 0x20, 0x0000201DU);

    for (int i = 0; i < (int)(sizeof(ids) / sizeof(ids[0])); i++) {
        put16le(buf + 0x30 + i * 2, ids[i]);
    }

    put16le(buf + 0x80, 0x01F0);
    put16le(buf + 0x82, (uint16_t)(0x01F0 | 0x8000U));

    memcpy(buf + 0xA0, "videoquality", 12);

    put16le(buf + 0x100, ids[10]);
    put16le(buf + 0x102, ids[11]);
    put16le(buf + 0x104, ids[12]);

    printf("== full scan ==\n");
    CHECK(lantern_scan_buffer(buf, sizeof(buf), base, &cfg, &res) == 0, "scan returns 0");
    CHECK(res.bytes_scanned == sizeof(buf), "bytes_scanned matches");
    CHECK(has_hit_at(&res, base + 0x10, LANTERN_SCAN_HIT_CONST_06000013),
          "0x06000013 hit at +0x10");
    CHECK(has_hit_at(&res, base + 0x20, LANTERN_SCAN_HIT_CONST_201D),
          "0x201D hit at +0x20");
    CHECK(has_hit_at(&res, base + 0x30, LANTERN_SCAN_HIT_ID_SEQUENCE),
          "full ID sequence at +0x30");
    CHECK(count_pattern(&res, LANTERN_SCAN_HIT_ID_RUN3) >= 1,
          "three-ID run detected");
    CHECK(has_hit_at(&res, base + 0x80, LANTERN_SCAN_HIT_QID_PAIR),
          "qid/0x8000 pair at +0x80");
    CHECK(has_hit_at(&res, base + 0xA0, LANTERN_SCAN_HIT_ASCII),
          "ASCII string at +0xA0");
    CHECK(res.truncated == 0, "not truncated");
    for (uint32_t hi = 0; hi < res.hit_count; hi++) {
        printf("  hit[%u] addr=+0x%llx pattern=%u idx=%u\n",
               (unsigned)hi,
               (unsigned long long)(res.hits[hi].address - base),
               (unsigned)res.hits[hi].pattern,
               (unsigned)res.hits[hi].pattern_index);
    }

    printf("== clean buffer ==\n");
    memset(clean, 0x55, sizeof(clean));
    cfg.start = base;
    cfg.end = base + sizeof(clean);
    CHECK(lantern_scan_buffer(clean, sizeof(clean), base, &cfg, &res) == 0,
          "clean scan returns 0");
    CHECK(res.hit_count == 0, "clean buffer has no hits");

    printf("== boundary ==\n");
    memset(edge, 0xAA, sizeof(edge));
    put32le(edge + sizeof(edge) - 4, 0x06000013U);
    cfg.start = base;
    cfg.end = base + sizeof(edge);
    CHECK(lantern_scan_buffer(edge, sizeof(edge), base, &cfg, &res) == 0,
          "edge scan returns 0");
    CHECK(has_hit_at(&res, base + sizeof(edge) - 4, LANTERN_SCAN_HIT_CONST_06000013),
          "constant at end of buffer");
    CHECK(res.hits[res.hit_count - 1].window_len == 4,
          "edge hit window is 4 bytes");

    printf("== hit cap ==\n");
    memset(many, 0, sizeof(many));
    for (int i = 0; i + 4 <= (int)sizeof(many); i += 4) {
        put32le(many + i, 0x06000013U);
    }
    cfg.start = base;
    cfg.end = base + sizeof(many);
    cfg.max_hits = 4;
    CHECK(lantern_scan_buffer(many, sizeof(many), base, &cfg, &res) == 0,
          "cap scan returns 0");
    CHECK(res.hit_count == 4, "hit cap honored");
    CHECK(res.truncated == 1, "truncated flag set");

    printf("\nscan_host_test: failures=%d\n", g_failures);
    return g_failures ? 1 : 0;
}

/*
 * Menu text map (test). The camera's GUI label strings are UTF-16LE in RAM, but nothing in
 * the dump points at them, so which screen element draws which string is found on the
 * camera: every known label string is replaced by a short tag (#xx or @x, never longer
 * than the stock text), the camera's screens are photographed, and the tags are looked up
 * in docs/status/TEXTMAP_FW37.tsv.
 *
 * A string is tagged only while it holds its exact stock text, and given back only while it
 * holds exactly its tag, so text a recording mode has changed is left alone both ways.
 * Boot gives back any tag a warm resume kept.
 */
#include <stdint.h>
#include <stdbool.h>
#include "lantern_internal.h"

typedef struct {
    uint32_t addr_lo;   /* address - 0x1_0000_0000 */
    uint16_t len;       /* UTF-16 units, without the NUL */
    uint16_t pool;      /* index of the stock text; the tag follows it */
} ktext_t;

#ifdef LB_TARGET_S5IIX
#include "kern_textmap_data_s5iix.h"
#else
#include "kern_textmap_data.h"
#endif

#define HI 0x100000000UL

#ifndef LANTERN_HOST_TEST
static uint16_t rd16(const ktext_t *t, uint32_t i)
{
    return *(volatile const uint16_t *)(HI + t->addr_lo + 2UL * i);
}
static void wr16(const ktext_t *t, uint32_t i, uint16_t v)
{
    *(volatile uint16_t *)(HI + t->addr_lo + 2UL * i) = v;
}
#else
/* Host: the strings start as stock text. */
static uint16_t g_host_text[sizeof(k_text_pool) / sizeof(k_text_pool[0])];
static bool     g_host_text_init;
static uint16_t *host_cell(const ktext_t *t, uint32_t i)
{
    if (!g_host_text_init) {
        for (uint32_t k = 0; k < KTEXTMAP_COUNT; k++)
            for (uint32_t c = 0; c < k_text[k].len; c++)
                g_host_text[k_text[k].pool + c] = k_text_pool[k_text[k].pool + c];
        g_host_text_init = true;
    }
    return &g_host_text[t->pool + i];
}
static uint16_t rd16(const ktext_t *t, uint32_t i) { return *host_cell(t, i); }
static void wr16(const ktext_t *t, uint32_t i, uint16_t v) { *host_cell(t, i) = v; }
#endif

static bool holds(const ktext_t *t, const uint16_t *want)
{
    for (uint32_t i = 0; i < t->len; i++)
        if (rd16(t, i) != want[i]) return false;
    return true;
}

static void put(const ktext_t *t, const uint16_t *src)
{
    for (uint32_t i = 0; i < t->len; i++) wr16(t, i, src[i]);
}

static bool g_textmap_on;

/* on: tag every string that holds its stock text. off: give back every tag.
 * Returns how many strings changed. */
uint32_t kern_textmap_set(bool on)
{
    uint32_t n = 0, skipped = 0;
    for (uint32_t k = 0; k < KTEXTMAP_COUNT; k++) {
        const ktext_t *t = &k_text[k];
        const uint16_t *stock = &k_text_pool[t->pool];
        const uint16_t *tag = stock + t->len;
        if (on ? holds(t, stock) : holds(t, tag)) {
            put(t, on ? tag : stock);
            n++;
        } else if (on && !holds(t, tag)) {
            skipped++;
        }
    }
    g_textmap_on = on;
    lantern_log_printf("TEXTMAP: %s %u strings%s", on ? "tagged" : "gave back", (unsigned)n,
                       on ? "" : "\n");
    if (on) lantern_log_printf(", %u left alone (not stock: a mode or the camera changed them)\n",
                               (unsigned)skipped);
    return n;
}

bool kern_textmap_on(void) { return g_textmap_on; }

/* Boot: a warm resume can keep tags from the last session. */
void kern_textmap_heal(void)
{
    uint32_t n = 0;
    for (uint32_t k = 0; k < KTEXTMAP_COUNT; k++) {
        const ktext_t *t = &k_text[k];
        const uint16_t *stock = &k_text_pool[t->pool];
        if (holds(t, stock + t->len)) { put(t, stock); n++; }
    }
    if (n) lantern_log_printf("TEXTMAP: gave back %u tags kept by a warm resume\n", (unsigned)n);
}

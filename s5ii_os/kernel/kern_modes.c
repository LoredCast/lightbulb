/*
 * Extra recording modes (full sensor, All-Intra, ProRes): kernel/kern_modes.c
 *
 * Works like Lightbulb Studio and tools/mode_lab.py: every mode is a set of memory cells plus entries
 * for the camera's recording menu. The stock menu tables are copied to unused memory, the new entries
 * are added at the end, and the camera's pointers are moved to the copies.
 */

#include <string.h>
#include "lantern_internal.h"
#include "lantern_patch.h"
#include "lantern_modes.h"
#ifdef LB_TARGET_S5IIX
#include "kern_modes_data_s5iix.h"
#else
#include "kern_modes_data.h"
#endif
#include "kern_badge_data.h"

#define N_CELLS  (sizeof(k_mode_cells) / sizeof(k_mode_cells[0]))
#define N_MODES  (sizeof(k_modes) / sizeof(k_modes[0]))
#define HI       0x100000000UL

_Static_assert(N_MODES <= 32U, "the mask has 32 bits");

#define MARKER_VA  0x1028D0F00UL  /* tells Lightbulb Studio which modes are on */
#define MARK_MAGIC 0x314D424CU    /* "LBM1" */

typedef struct {
    uint32_t stock, ring, limit, bytes;
    uint32_t ptr[2];  /* 0 = unused */
    bool     list;    /* 16-byte list rows; otherwise 2-byte whitelist entries */
    bool     always;  /* moved whenever any mode is on */
} menu_table_t;

static const menu_table_t k_tables[KMODES_TABLES] = {
#ifdef LB_TARGET_S5IIX
    /* S5 IIX (MC8223X, FW 2.7): stock tables include All-Intra & ProRes rows */
    { 0x0FA00610U, 0x028CF000U, 0x028CFA00U, 0x760U, { 0x1CB4AAC8U, 0U }, true,  true },
    { 0x1E776B60U, 0x028CFA00U, 0x028D0000U, 488U,   { 0x1D00B6A0U, 0x1D00B8F0U }, false, true },
    { 0x0FA00D80U, 0x028D0000U, 0x028D0A00U, 0x420U, { 0x1CB4AA90U, 0U }, true,  true },
    { 0x1E776D50U, 0x028D0A00U, 0x028D0F00U, 308U,   { 0x1D00B690U, 0x1D00B8E0U }, false, true },
    { 0x0FA00240U, 0x028D1000U, 0x028D1A00U, 0x3C0U, { 0x1CB4AA58U, 0U }, true,  false },
    { 0x1E776A90U, 0x028D1A00U, 0x028D2000U, 196U,   { 0x1D00B698U, 0x1D00B8E8U }, false, false },
#else
    { 0x0FA00338U, 0x028CF000U, 0x028CFA00U, 0x4C0U, { 0x1CB4AA68U, 0U }, true,  true },
    { 0x1E7570E0U, 0x028CFA00U, 0x028D0000U, 332U,   { 0x1D001B00U, 0x1D001D50U }, false, true },
    { 0x0FA00808U, 0x028D0000U, 0x028D0A00U, 0x2A0U, { 0x1CB4AA30U, 0U }, true,  true },
    { 0x1E757230U, 0x028D0A00U, 0x028D0F00U, 212U,   { 0x1D001AF0U, 0x1D001D40U }, false, true },
    { 0x0FA000C8U, 0x028D1000U, 0x028D1A00U, 0x260U, { 0x1CB4A9F8U, 0U }, true,  false },
    { 0x1E757060U, 0x028D1A00U, 0x028D2000U, 124U,   { 0x1D001AF8U, 0x1D001D48U }, false, false },
#endif
};

static uint32_t g_mask;
static bool     g_foreign;        /* another tool set modes before we started */
static uint16_t g_want[N_CELLS];  /* op index + 1 that decides each cell, 0 = stock */
static bool     g_follow;         /* modes follow the selected recording quality */
static uint32_t g_live;           /* modes whose settings are in memory now (all of g_mask unless g_follow) */

static uint8_t lp_kind(uint8_t k)
{
    return k == 0U ? LPATCH_OP_DRAM16 : k == 1U ? LPATCH_OP_DRAM32 : LPATCH_OP_CODE32;
}

static uint32_t rd32(uint32_t lo)            { return kern_cell_read(LPATCH_OP_DRAM32, HI + lo); }
static void     wr32(uint32_t lo, uint32_t v) { kern_cell_write(LPATCH_OP_DRAM32, HI + lo, v); }

uint32_t       kern_modes_count(void)     { return (uint32_t)N_MODES; }
const kmode_t *kern_modes_get(uint32_t i) { return i < N_MODES ? &k_modes[i] : NULL; }
uint32_t       kern_modes_mask(void)      { return g_mask; }
uint32_t       kern_modes_excl(uint32_t i) { return i < N_MODES ? k_mode_excl[i] : 0U; }

uint32_t kern_modes_clashing(uintptr_t addr, uint32_t width, uint32_t bits, uint32_t val)
{
    uint32_t out = 0U;
    for (uint32_t m = 0; m < N_MODES; m++)
        for (uint32_t k = 0; k < k_modes[m].op_count && !(out & (1U << m)); k++) {
            const kmode_op_t *op = &k_mode_ops[k_modes[m].op_start + k];
            uintptr_t ca = HI + k_mode_cells[op->cell].addr_lo;
            uint32_t cw = k_mode_cells[op->cell].kind == 0U ? 2U : 4U;
            if (addr + width <= ca || ca + cw <= addr) continue;
            for (uint32_t i = 0; i < width; i++) {
                uintptr_t x = addr + i;
                if (x < ca || x >= ca + cw) continue;
                uint32_t s = 8U * i, sc = 8U * (uint32_t)(x - ca);
                if ((((val >> s) ^ (op->val >> sc)) & (bits >> s) & 0xFFU) != 0U) { out |= 1U << m; break; }
            }
        }
    return out;
}

/* QIDs B7 and B8 share icon 3C42. Never publish new contours there.
 * FW 3.7 has a second 42x24 slot (1B04) absent from the quality lists.
 * Keep its own pointers, layer and dimensions. Copy only bounded path data
 * before switching the two B8 rows. Neither row points into Lightbulb. */
#define ICON_SRC   0x120C32998UL
#define ICON_DST   0x120C3CE68UL
#define ICON_BYTES 0xD48U
#define ROW_STOCK  0x3C4200B8U
#define ROW_3K     0x3C7600B8U
static const uintptr_t badge_rows[] = { BADGE_ROW_A, BADGE_ROW_B };
static const uintptr_t badge_va[] = { BADGE_UPPER_VA, BADGE_LOWER_VA };
static uint32_t icon_backup[ICON_BYTES / 4];
static bool badge_active, backup_valid;
#ifdef LANTERN_HOST_TEST
/* Host MMIO seeds just the digit, with zero padding elsewhere. */
#define SRC_HASH 0xe6b2167eU
#define DST_HASH 0x2e280265U
#define NEW_HASH 0x68e612c3U
#else
#define SRC_HASH 0x3641ca57U
#define DST_HASH 0x679a40e9U
#define NEW_HASH 0x297442adU
#endif

static bool badge_mode(uint32_t mask)
{
    for (unsigned i = 0; i < N_MODES; ++i)
        if ((mask & (1U << i)) && !strcmp(k_modes[i].id, "3k_og_48p")) return true;
    return false;
}

static bool badge_page(uintptr_t p)
{
#ifndef LANTERN_HOST_TEST
    uint64_t par;
    __asm__ volatile("at s1e1w, %1\n\tisb\n\tmrs %0, par_el1"
                     : "=r"(par) : "r"(p) : "memory");
    return !(par & 1U) && (par >> 60);
#else
    (void)p;
    return true;
#endif
}

static uint32_t badge_hash(uintptr_t va, unsigned bytes)
{
    uint32_t h = 2166136261U;
    for (unsigned i = 0; i < bytes; i += 4) {
        uint32_t v = kern_cell_read(LPATCH_OP_DRAM32, va + i);
        for (unsigned j = 0; j < 32; j += 8)
            h = (h ^ ((v >> j) & 255U)) * 16777619U;
    }
    return h;
}

/* Undo the first experiment on warm start only if BOTH paths match. */
static void undo_shared_badge(void)
{
    if (!kern_patches_preconditions_ok() || !badge_page(BADGE_UPPER_VA)) return;
    for (unsigned i = 0; i < 2; ++i)
        for (unsigned j = 0; j < 24; ++j)
            if (kern_cell_read(LPATCH_OP_DRAM32, badge_va[i] + 4UL*j) != badge_words[i][1][j])
                return;
    for (unsigned i = 0; i < 2; ++i)
        for (unsigned j = 0; j < 24; ++j)
            kern_cell_write(LPATCH_OP_DRAM32, badge_va[i] + 4UL*j, badge_words[i][0][j]);
}

static void badge_store(const uint32_t *words)
{
    /* Exclude all pointers, header, layer and unused tail. */
    for (unsigned off = 24; off < 0xD1C; off += 4) {
        if ((off >= 0x108 && off < 0x110) || (off >= 0xCE8 && off < 0xD18)) continue;
        if (kern_patches_addr_allowed(LPATCH_OP_DRAM32, ICON_DST + off, 4) &&
            kern_cell_read(LPATCH_OP_DRAM32, ICON_DST + off) != words[off/4])
            kern_cell_write(LPATCH_OP_DRAM32, ICON_DST + off, words[off/4]);
    }
}

static int badge_prepare(void)
{
    static uint32_t copy[ICON_BYTES / 4];
    if (!badge_page(ICON_SRC) || !badge_page(ICON_SRC + 0xD0F) || !badge_page(ICON_DST) ||
        !badge_page(ICON_DST + ICON_BYTES - 1U)) return -2;
    if (badge_hash(ICON_SRC, 0xD10) != SRC_HASH) return -3;
    uint32_t dst = badge_hash(ICON_DST, ICON_BYTES);
    if (dst == NEW_HASH) return 0; /* retained across a warm restart */
    if (dst != DST_HASH) return -3;
    for (unsigned off = 0; off < ICON_BYTES; off += 4) {
        icon_backup[off/4] = kern_cell_read(LPATCH_OP_DRAM32, ICON_DST + off);
        copy[off/4] = icon_backup[off/4];
    }
    backup_valid = true;
    for (unsigned off = 24; off < 0xCE0; off += 4) {
        /* The spare's coordinates start eight bytes later. */
        unsigned to = off < 0x108 ? off : off + 8;
        copy[to/4] = kern_cell_read(LPATCH_OP_DRAM32, ICON_SRC + off);
    }
    for (unsigned i = 0; i < 2; i++)
        memcpy(&copy[(badge_va[i] - ICON_SRC + 8) / 4], badge_words[i][1], 96);
    copy[0xD18/4] = 238;
    badge_store(copy);
    if (badge_hash(ICON_DST, ICON_BYTES) == NEW_HASH) return 0;
    badge_store(icon_backup);
    backup_valid = false;
    return -3;
}

bool kern_badge_on(void) { return badge_active; }

int kern_badge_set(bool on)
{
    if (on && !badge_mode(g_mask)) return -1;
    if (!kern_patches_preconditions_ok()) return -2;
    for (unsigned i = 0; i < 2; ++i) {
        uintptr_t va = badge_rows[i];
        if (!badge_page(va) || !kern_patches_addr_allowed(LPATCH_OP_DRAM32, va, 4)) return -2;
        uint32_t row = kern_cell_read(LPATCH_OP_DRAM32, va);
        if ((row != ROW_STOCK && row != ROW_3K) ||
            kern_cell_read(LPATCH_OP_DRAM32, va + 4) != 0x46AEU) return -3;
    }
    /* 11EFC0FA0 builds {qid, icon, detail} at 1211FB660. Index 103
     * is B8. Reject a different layout or language variant before enable.
     * On exit restore owned selectors even if the GUI has been rebuilt. */
    if (!badge_page(BADGE_CACHED_ICON) ||
        !kern_patches_addr_allowed(LPATCH_OP_DRAM32, BADGE_CACHED_ICON, 4)) return -2;
    uint32_t cached = kern_cell_read(LPATCH_OP_DRAM32, BADGE_CACHED_ICON);
    bool match = kern_cell_read(LPATCH_OP_DRAM32, BADGE_CACHED_ICON - 4) == 0x00B81BD4U &&
                 (cached == 0x1BB43C42U || cached == 0x1BB43C76U);
    if (on) {
        if (!match) return -3;
        int rc = badge_prepare();
        if (rc) return rc;
    }
    uint32_t value = on ? ROW_3K : ROW_STOCK;
    for (unsigned i = 0; i < 2; ++i)
        if (kern_cell_read(LPATCH_OP_DRAM32, badge_rows[i]) != value)
            kern_cell_write(LPATCH_OP_DRAM32, badge_rows[i], value);
    if (match) {
        uint32_t selected = on ? 0x1BB43C76U : 0x1BB43C42U;
        if (cached != selected) kern_cell_write(LPATCH_OP_DRAM32, BADGE_CACHED_ICON, selected);
    }
    if (!on && backup_valid && badge_page(ICON_DST) && badge_page(ICON_DST + ICON_BYTES - 1U) &&
        badge_hash(ICON_DST, ICON_BYTES) == NEW_HASH) {
        badge_store(icon_backup);
        backup_valid = false;
    }
    if (badge_active != on) lantern_log_printf("BADGE: B8 -> %08x\n", (unsigned)value);
    badge_active = on;
    return 0;
}

void kern_modes_init(void)
{
    undo_shared_badge();
    badge_active = false;
    (void)kern_badge_set(false); /* Undo a test retained across warm restart. */
    g_mask = 0U;
    memset(g_want, 0, sizeof(g_want));
    g_follow = false;
    g_live = 0U;
    g_foreign = rd32(k_tables[0].ptr[0]) == k_tables[0].ring;
}

static int find_cell(uint8_t lpatch_kind, uintptr_t addr)
{
    if (addr < HI || addr >= HI + 0x100000000UL) return -1;
    uint32_t lo = (uint32_t)(addr - HI);
    for (uint32_t i = 0; i < N_CELLS; i++)
        if (k_mode_cells[i].addr_lo == lo && lp_kind(k_mode_cells[i].kind) == lpatch_kind) return (int)i;
    return -1;
}

bool kern_modes_owns(uint8_t lpatch_kind, uintptr_t addr)
{
    if (g_mask == 0U) return false;
    int i = find_cell(lpatch_kind, addr);
    return i >= 0 && g_want[i] != 0U;
}

bool kern_modes_stock(uint8_t lpatch_kind, uintptr_t addr, uint32_t *out)
{
    int i = find_cell(lpatch_kind, addr);
    if (i < 0) return false;
    *out = k_mode_cells[i].stock;
    return true;
}

/* May this code cell hold `cur` right now? Stock, any mode's value, or a patch that is on. */
static bool code_known(uint32_t cell, uint32_t cur)
{
    const kmode_cell_t *c = &k_mode_cells[cell];
    if (cur == c->stock) return true;
    for (uint32_t k = 0; k < sizeof(k_mode_ops) / sizeof(k_mode_ops[0]); k++)
        if (k_mode_ops[k].cell == cell && k_mode_ops[k].val == cur) return true;
    return kern_patches_cell_value(LPATCH_OP_CODE32, HI + c->addr_lo, c->stock) == cur;
}

static uint32_t table_rows(uint32_t t, uint32_t mask, uint16_t *out, uint32_t max)
{
    uint32_t n = 0;
    for (uint32_t m = 0; m < N_MODES; m++) {
        if (!(mask & (1U << m))) continue;
        uint32_t q = k_modes[m].qid_start;
        for (uint32_t i = 0; i < t; i++) q += k_modes[m].rows[i];
        for (uint32_t i = 0; i < k_modes[m].rows[t]; i++, q++) {
            bool dup = false;
            for (uint32_t k = 0; k < n; k++) dup |= out[k] == k_mode_qids[q];
            if (dup) continue;
            if (n >= max) return max + 1U;
            out[n++] = k_mode_qids[q];
        }
    }
    return n;
}

/* Modes that own the quality the camera has selected. */
static uint32_t modes_with_quality(uint32_t mask)
{
    uint32_t q, out = 0U;
    if (!kern_movie_mov_quality(&q)) return 0U;
    for (uint32_t m = 0; m < N_MODES; m++) {
        if (!(mask & (1U << m))) continue;
        uint32_t n = 0U;
        for (uint32_t t = 0; t < KMODES_TABLES; t++) n += k_modes[m].rows[t];
        for (uint32_t i = 0; i < n; i++)
            if (k_mode_qids[k_modes[m].qid_start + i] == q) { out |= 1U << m; break; }
    }
    return out;
}

/* Texts and menu descriptions name the mode's entry in the camera's menu, so they stay while the
 * mode is on. They don't touch the sensor, the image pipeline or the encoder. */
static bool menu_cell(const kmode_cell_t *c)
{
    return (c->addr_lo >= 0x1F1FC000U && c->addr_lo < 0x1F2C0000U) ||
           (c->addr_lo >= 0x0FA4EC00U && c->addr_lo < 0x0FA54000U);
}

/* Which op decides each cell. Modes in `mask` but not in `live` only keep their menu cells. */
static void choose_ops(uint32_t mask, uint32_t live, uint16_t *next)
{
    memset(next, 0, N_CELLS * sizeof(*next));
    for (uint32_t m = 0; m < N_MODES; m++) {
        if (!(mask & (1U << m))) continue;
        for (uint32_t k = 0; k < k_modes[m].op_count; k++) {
            uint32_t op = (uint32_t)k_modes[m].op_start + k, cell = k_mode_ops[op].cell;
            if (next[cell] == 0U && ((live & (1U << m)) || menu_cell(&k_mode_cells[cell])))
                next[cell] = (uint16_t)(op + 1U);
        }
    }
}

/* Check every cell that changes hands before the first write. */
static int check_cells(const uint16_t *next)
{
    for (uint32_t i = 0; i < N_CELLS; i++) {
        if (!next[i] && !g_want[i] && !g_foreign) continue;
        const kmode_cell_t *c = &k_mode_cells[i];
        uint8_t kind = lp_kind(c->kind);
        if (!kern_patches_addr_allowed(kind, HI + c->addr_lo, c->kind == 0U ? 2U : 4U)) return -5;
        if (kind == LPATCH_OP_CODE32) {
            uint32_t cur = kern_cell_read(kind, HI + c->addr_lo);
            if (!code_known(i, cur)) {
                lantern_log_printf("MODES: unexpected code at 0x1%08x (0x%08x); nothing changed\n", (unsigned)c->addr_lo, (unsigned)cur);
                return -6;
            }
        }
    }
    return 0;
}

/* The mode's value, or give the cell back to a patch that is on, or stock. */
static void write_cells(const uint16_t *next)
{
    for (uint32_t i = 0; i < N_CELLS; i++) {
        if (!next[i] && !g_want[i] && !g_foreign) continue;
        const kmode_cell_t *c = &k_mode_cells[i];
        uint8_t kind = lp_kind(c->kind);
        uint32_t v = next[i] ? k_mode_ops[next[i] - 1U].val : kern_patches_cell_value(kind, HI + c->addr_lo, c->stock);
        if (kern_cell_read(kind, HI + c->addr_lo) != v) kern_cell_write(kind, HI + c->addr_lo, v);
    }
    memcpy(g_want, next, sizeof(g_want));
}

static uint16_t g_next[N_CELLS];

/* The camera's quality list: 40-byte rows, number at +0, picture size class at +8 (4 = Full HD). */
#ifdef LB_TARGET_S5IIX
#define QLIST_LO    0x0FA4F660U
#else
#define QLIST_LO    0x0FA4EEC0U
#endif
#define QLIST_ROWS  447U
#define LEAVE_MS    2000U

static uint32_t size_class(uint32_t q)
{
    for (uint32_t i = 0; i < QLIST_ROWS; i++)
        if (rd32(QLIST_LO + 40U * i) == q) return rd32(QLIST_LO + 40U * i + 8U);
    return 0U;
}

static uint32_t g_leave_q, g_leave_ms;   /* quality the camera is changing to (+1), since when */

/* After a change to a quality of another picture size the camera is still taking the mode's sensor and
 * encoder setup down, so its settings stay for a moment. A quality of the same size reads the same
 * tables when it starts and needs stock ones at once (issue 24). */
static bool leave_later(uint32_t live)
{
    uint32_t q;
    if ((live & ~g_live) != 0U || !kern_movie_mov_quality(&q)) { g_leave_q = 0U; return false; }
    if (g_leave_q != q + 1U) {
        uint32_t size = size_class(q);
        if (size == 0U) return false;
        for (uint32_t m = 0; m < N_MODES; m++) {
            if (!((g_live & ~live) & (1U << m))) continue;
            uint32_t n = 0U;
            for (uint32_t t = 0; t < KMODES_TABLES; t++) n += k_modes[m].rows[t];
            for (uint32_t i = 0; i < n; i++)
                if (size_class(k_mode_qids[k_modes[m].qid_start + i]) == size) return false;
        }
        g_leave_q  = q + 1U;
        g_leave_ms = kern_time_ms();
        return true;
    }
    if (kern_time_ms() - g_leave_ms < LEAVE_MS) return true;
    g_leave_q = 0U;
    return false;
}

/* Called from the shell loop (every 25 ms while hidden). Issue 24: a mode changes the tables of a
 * whole picture size, so stock recordings of that size went wrong while it was on. */
void kern_modes_follow_tick(void)
{
    if (!g_follow || g_mask == 0U) return;
    uint32_t live = modes_with_quality(g_mask);
    if (live == g_live) { g_leave_q = 0U; return; }
    if (leave_later(live)) return;
    choose_ops(g_mask, live, g_next);
    int rc = check_cells(g_next);
    if (rc != 0) {
        lantern_log_printf("MODES: follow quality stopped rc=%d\n", rc);
        g_follow = false; /* would repeat every tick */
        return;
    }
    write_cells(g_next);
    lantern_log_printf("MODES: quality changed, settings of 0x%08x -> 0x%08x\n", (unsigned)g_live, (unsigned)live);
    g_live = live;
}

int kern_modes_set_follow(bool on)
{
    if (on == g_follow) return 0;
    g_follow = on;
    return g_mask != 0U ? kern_modes_apply(g_mask) : 0;
}

uint32_t kern_modes_live(void) { return g_live; }

int kern_modes_apply(uint32_t mask)
{
    uint16_t *next = g_next;
    static uint16_t rows[KMODES_TABLES][96];
    static uint32_t n_rows[KMODES_TABLES];

    if (!kern_patches_preconditions_ok()) return -2;
    for (uint32_t m = 0; m < N_MODES; m++)
        if ((mask & (1U << m)) && (mask & k_mode_excl[m])) {
            lantern_log_printf("MODES: %s can't be on together with mask 0x%08x; nothing changed\n",
                               k_modes[m].id, (unsigned)(mask & k_mode_excl[m]));
            return -7;
        }

    uint32_t live = g_follow ? modes_with_quality(mask) : mask;
    choose_ops(mask, live, next);

    /* Check everything before the first write. */
    for (uint32_t t = 0; t < KMODES_TABLES; t++) {
        const menu_table_t *mt = &k_tables[t];
        n_rows[t] = table_rows(t, mask, rows[t], 96U);
        uint32_t unit = mt->list ? 16U : 4U;
        if (n_rows[t] > 96U || mt->ring + mt->bytes + (n_rows[t] + 1U) * unit > mt->limit) return -3;
        for (uint32_t k = 0; k < 2U && mt->ptr[k]; k++) {
            uint32_t lo = rd32(mt->ptr[k]);
            if (rd32(mt->ptr[k] + 4U) != 1U || (lo != mt->stock && lo != mt->ring)) {
                lantern_log_printf("MODES: menu pointer 0x1%08x holds 0x%08x; nothing changed\n", (unsigned)mt->ptr[k], (unsigned)lo);
                return -4;
            }
        }
    }
    int rc = check_cells(next);
    if (rc != 0) return rc;

    if (badge_active && !badge_mode(mask) && kern_badge_set(false)) return -5;

    write_cells(next);

    /* Menu tables. The copy is complete before the pointer moves to it. */
    for (uint32_t t = 0; t < KMODES_TABLES; t++) {
        const menu_table_t *mt = &k_tables[t];
        bool moved = mask != 0U && (mt->always || n_rows[t] != 0U);
        if (moved) {
            for (uint32_t off = 0; off < mt->bytes; off += 4U) wr32(mt->ring + off, rd32(mt->stock + off));
            uint32_t a = mt->ring + mt->bytes;
            for (uint32_t k = 0; k < n_rows[t]; k++) {
                uint32_t q = rows[t][k];
                if (mt->list) {
                    wr32(a, 0x01010000U | q); wr32(a + 4U, 0U); wr32(a + 8U, 0U); wr32(a + 12U, 0U);
                    a += 16U;
                } else {
                    wr32(a, q | ((0x8000U | q) << 16));
                    a += 4U;
                }
            }
            if (mt->list) { wr32(a, 0xFFFFU); wr32(a + 4U, 0U); wr32(a + 8U, 0U); wr32(a + 12U, 0U); }
            else          { wr32(a, 0xFFFFFFFFU); }
            /* 4:2:2 twins of an added entry show its text but keep their stock size: point their rows at
             * the added entry, so the list can't offer a picture that records green. */
            for (uint32_t m = 0; m < N_MODES; m++) {
                if (!(mask & (1U << m))) continue;
                for (uint32_t k = 0; k < k_modes[m].swap_count; k++) {
                    const kmode_swap_t *sw = &k_mode_swaps[k_modes[m].swap_start + k];
                    if (sw->table == t && sw->off < mt->bytes) wr32(mt->ring + sw->off, sw->word);
                }
            }
        }
        for (uint32_t k = 0; k < 2U && mt->ptr[k]; k++) wr32(mt->ptr[k], moved ? mt->ring : mt->stock);
    }
    wr32((uint32_t)(MARKER_VA - HI),       mask ? MARK_MAGIC : 0U);
    wr32((uint32_t)(MARKER_VA - HI) + 4U,  mask);
    wr32((uint32_t)(MARKER_VA - HI) + 8U,  ~mask);
    wr32((uint32_t)(MARKER_VA - HI) + 12U, KMODES_CATALOG_ID);

    g_mask = mask;
    g_live = live;
    g_foreign = false;
    lantern_log_printf("MODES: mask 0x%08x, %u list entries\n", (unsigned)mask, (unsigned)n_rows[0]);
    return 0;
}

#ifdef LANTERN_HOST_TEST
void kern_modes_host_seed(void (*code)(uintptr_t, uint32_t), void (*dram)(uintptr_t, uint32_t))
{
    for (uint32_t i = 0; i < N_CELLS; i++) {
        const kmode_cell_t *c = &k_mode_cells[i];
        if (c->kind == 2U)      code(HI + c->addr_lo, c->stock);
        else                    dram(HI + c->addr_lo, c->stock);
    }
    dram(BADGE_CACHED_ICON - 4, 0x00B81BD4U);
    dram(BADGE_CACHED_ICON, 0x1BB43C42U);
    for (unsigned i = 0; i < 2; i++) {
        dram(badge_rows[i] - 8, 0x3C4200B7U);
        dram(badge_rows[i], ROW_STOCK);
        dram(badge_rows[i] + 4, 0x46AEU);
    }
    for (unsigned i = 0; i < 2; ++i)
        for (unsigned j = 0; j < 24; ++j)
            dram(badge_va[i] + 4UL*j, badge_words[i][0][j]);
    for (uint32_t t = 0; t < KMODES_TABLES; t++)
        for (uint32_t k = 0; k < 2U && k_tables[t].ptr[k]; k++) {
            dram(HI + k_tables[t].ptr[k], k_tables[t].stock);
            dram(HI + k_tables[t].ptr[k] + 4U, 1U);
        }
}
#endif

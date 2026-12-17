#ifndef LANTERN_HUD_AA_H
#define LANTERN_HUD_AA_H

/* Live HUD anti-alias palette entries (see tools/gen_hud_font.py).
 * These CLUT indices are installed by kern_disp_plane.c pal_load() after the R/B swap
 * and only affect the private plane 0x15 palette copy. */
#include <stdint.h>

typedef struct {
    uint8_t idx, r, g, b, a;
} lhud_aa_entry_t;

/* Background contexts used by kern_disp_hud_text() for coverage blending. */
#define LHUD_BG_SCRIM50  0U   /* white/gold over the 50% black scrim bands */
#define LHUD_BG_PANEL70  1U   /* white/gold/dim/red/green over the 70% panel sheet */
#define LHUD_BG_TILE     2U   /* tile text over opaque LCOL_PANEL */
#define LHUD_BG_TILE_SEL 3U   /* tile text over opaque LCOL_DKGRAY */

static const uint8_t LHUD_AA_SCRIM_WHITE_1 = 0x90U;  /* rgba(128,128,128,170) */
static const uint8_t LHUD_AA_SCRIM_WHITE_2 = 0x91U;  /* rgba(204,204,204,213) */
static const uint8_t LHUD_AA_SCRIM_GOLD_1 = 0x92U;  /* rgba(128,90,11,170) */
static const uint8_t LHUD_AA_SCRIM_GOLD_2 = 0x93U;  /* rgba(204,143,18,213) */
static const uint8_t LHUD_AA_PANEL_WHITE_1 = 0x94U;  /* rgba(107,107,107,204) */
static const uint8_t LHUD_AA_PANEL_WHITE_2 = 0x95U;  /* rgba(189,189,189,230) */
static const uint8_t LHUD_AA_PANEL_GOLD_1 = 0x96U;  /* rgba(107,75,10,204) */
static const uint8_t LHUD_AA_PANEL_GOLD_2 = 0x97U;  /* rgba(189,133,17,230) */
static const uint8_t LHUD_AA_PANEL_DIM_1 = 0x99U;  /* rgba(60,60,60,204) */
static const uint8_t LHUD_AA_PANEL_DIM_2 = 0x9AU;  /* rgba(106,106,106,230) */
static const uint8_t LHUD_AA_PANEL_RED_1 = 0x9BU;  /* rgba(101,3,3,204) */
static const uint8_t LHUD_AA_PANEL_RED_2 = 0x9CU;  /* rgba(179,4,4,230) */
static const uint8_t LHUD_AA_PANEL_GREEN_1 = 0x9DU;  /* rgba(12,90,11,204) */
static const uint8_t LHUD_AA_PANEL_GREEN_2 = 0x9EU;  /* rgba(21,159,18,230) */
static const uint8_t LHUD_AA_TILE_WHITE_1 = 0x9FU;  /* rgba(102,102,102,255) */
static const uint8_t LHUD_AA_TILE_WHITE_2 = 0xA0U;  /* rgba(179,179,179,255) */
static const uint8_t LHUD_AA_TILE_GOLD_1 = 0xA1U;  /* rgba(102,77,25,255) */
static const uint8_t LHUD_AA_TILE_GOLD_2 = 0xA2U;  /* rgba(179,128,23,255) */
static const uint8_t LHUD_AA_TILE_DIM_1 = 0xA3U;  /* rgba(65,65,65,255) */
static const uint8_t LHUD_AA_TILE_DIM_2 = 0xA4U;  /* rgba(104,104,104,255) */
static const uint8_t LHUD_AA_TILE_SEL_WHITE_1 = 0xA5U;  /* rgba(118,120,122,255) */
static const uint8_t LHUD_AA_TILE_SEL_WHITE_2 = 0xA6U;  /* rgba(186,187,188,255) */
static const uint8_t LHUD_AA_TILE_SEL_GOLD_1 = 0xA7U;  /* rgba(118,94,44,255) */
static const uint8_t LHUD_AA_TILE_SEL_GOLD_2 = 0xA8U;  /* rgba(186,137,33,255) */
static const uint8_t LHUD_AA_TILE_SEL_DIM_1 = 0xA9U;  /* rgba(80,82,84,255) */
static const uint8_t LHUD_AA_TILE_SEL_DIM_2 = 0xAAU;  /* rgba(112,113,114,255) */

static const lhud_aa_entry_t g_lhud_aa_palette[] = {
    { 0x90U, 128U, 128U, 128U, 170U }, /* SCRIM_WHITE L1 */
    { 0x91U, 204U, 204U, 204U, 213U }, /* SCRIM_WHITE L2 */
    { 0x92U, 128U,  90U,  11U, 170U }, /* SCRIM_GOLD L1 */
    { 0x93U, 204U, 143U,  18U, 213U }, /* SCRIM_GOLD L2 */
    { 0x94U, 107U, 107U, 107U, 204U }, /* PANEL_WHITE L1 */
    { 0x95U, 189U, 189U, 189U, 230U }, /* PANEL_WHITE L2 */
    { 0x96U, 107U,  75U,  10U, 204U }, /* PANEL_GOLD L1 */
    { 0x97U, 189U, 133U,  17U, 230U }, /* PANEL_GOLD L2 */
    { 0x99U,  60U,  60U,  60U, 204U }, /* PANEL_DIM L1 */
    { 0x9AU, 106U, 106U, 106U, 230U }, /* PANEL_DIM L2 */
    { 0x9BU, 101U,   3U,   3U, 204U }, /* PANEL_RED L1 */
    { 0x9CU, 179U,   4U,   4U, 230U }, /* PANEL_RED L2 */
    { 0x9DU,  12U,  90U,  11U, 204U }, /* PANEL_GREEN L1 */
    { 0x9EU,  21U, 159U,  18U, 230U }, /* PANEL_GREEN L2 */
    { 0x9FU, 102U, 102U, 102U, 255U }, /* TILE_WHITE L1 */
    { 0xA0U, 179U, 179U, 179U, 255U }, /* TILE_WHITE L2 */
    { 0xA1U, 102U,  77U,  25U, 255U }, /* TILE_GOLD L1 */
    { 0xA2U, 179U, 128U,  23U, 255U }, /* TILE_GOLD L2 */
    { 0xA3U,  65U,  65U,  65U, 255U }, /* TILE_DIM L1 */
    { 0xA4U, 104U, 104U, 104U, 255U }, /* TILE_DIM L2 */
    { 0xA5U, 118U, 120U, 122U, 255U }, /* TILE_SEL_WHITE L1 */
    { 0xA6U, 186U, 187U, 188U, 255U }, /* TILE_SEL_WHITE L2 */
    { 0xA7U, 118U,  94U,  44U, 255U }, /* TILE_SEL_GOLD L1 */
    { 0xA8U, 186U, 137U,  33U, 255U }, /* TILE_SEL_GOLD L2 */
    { 0xA9U,  80U,  82U,  84U, 255U }, /* TILE_SEL_DIM L1 */
    { 0xAAU, 112U, 113U, 114U, 255U }, /* TILE_SEL_DIM L2 */
};

#endif /* LANTERN_HUD_AA_H */

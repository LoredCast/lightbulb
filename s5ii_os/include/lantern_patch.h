#ifndef LANTERN_PATCH_H
#define LANTERN_PATCH_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/* ============================================================================
 * Lumix Lightbulb OS v0.8 — Precompiled Extensible Camera Patch Registry
 * (include/lantern_patch.h)
 *
 * All patches are precompiled into BULB.TXT (no external patch files to track).
 * Adding a new camera patch (ISP NR, Sharpening, or Recording Mode) takes only
 * a few declarative lines in kernel/kern_patches.c — it automatically gets:
 *   - Category tab placement & UI row in Camera Patches (mod_patches.c)
 *   - Persistence as patch.<id>=<choice> in \DATA\BULBCFG.TXT
 *   - Automatic save-before-touch & exact stock restoration on exit
 *   - Optional background re-assertion (LPATCH_FLAG_REASSERT)
 *   - Hardcoded volatile-only address guardrails & MC8223 FW 3.7 preconditions
 * ============================================================================ */

#define LANTERN_MAX_PATCHES          64U
#define LANTERN_MAX_PATCH_CHOICES    8U
#define LANTERN_MAX_PATCH_OPS        64U

typedef enum {
    LPATCH_GRP_ALL      = 0,
    LPATCH_GRP_ISP_NR   = 1, /* Noise reduction (3DNR, R2Y YNR, EdgeNR, CNR) */
    LPATCH_GRP_SHARPEN  = 2, /* Edge sharpening & demosaic HPF */
    LPATCH_GRP_REC_MODE = 3, /* Recording modes that were tested on a camera */
    LPATCH_GRP_EXPERIMENTAL = 4, /* Recording modes, sizes, bitrates, All-Intra, ProRes: not tested yet */
    LPATCH_GRP_COUNT    = 5,
} lantern_patch_group_t;

typedef enum {
    LPATCH_OP_NONE   = 0,
    LPATCH_OP_MMIO32 = 1, /* 32-bit volatile MMIO RMW: (cur & ~mask) | val */
    LPATCH_OP_DRAM16 = 2, /* 16-bit volatile DRAM write (count slots, stride bytes, dc cvac) */
    LPATCH_OP_DRAM32 = 3, /* 32-bit volatile DRAM RMW (count slots, stride bytes, dc cvac) */
    LPATCH_OP_CODE32 = 4, /* 32-bit ARM64 insn patch (clear_mask = expected stock word, SMP flush) */
} lantern_patch_op_kind_t;

#define LPATCH_FLAG_NONE        0U
#define LPATCH_FLAG_REASSERT    (1U << 0) /* Re-assert in background tick if firmware overwrites */
#define LPATCH_FLAG_INFO_ONLY   (1U << 1) /* Read-only / placeholder entry (cannot mutate HW) */
#define LPATCH_FLAG_MODE        (1U << 2) /* Extra recording mode, see lantern_modes.h */

typedef struct {
    uint8_t   kind;       /* lantern_patch_op_kind_t */
    uint8_t   count;      /* 1..20 slots (for DRAM16/DRAM32 ranges; 1 for MMIO32) */
    uint16_t  stride;     /* byte stride between slots (e.g. 2 for u16, 4 for u32) */
    uintptr_t addr;       /* target volatile DRAM or MMIO VA */
    uint32_t  clear_mask; /* bits to clear before ORing set_val (0xFFFF/0xFFFFFFFF = full write) */
    uint32_t  set_val;    /* value to write / OR */
} lantern_patch_op_t;

typedef struct {
    char               label[24];
    uint8_t            op_count;
    lantern_patch_op_t ops[LANTERN_MAX_PATCH_OPS];
} lantern_patch_choice_t;

typedef struct {
    char     id[24];       /* stable config key (persisted as patch.<id>=<choice>) */
    char     name[32];     /* display label in Camera Patches menu */
    char     desc[64];     /* plain-English 1-line description shown in status bar */
    uint8_t  group;        /* lantern_patch_group_t */
    uint8_t  flags;        /* LPATCH_FLAG_* */
    uint8_t  choice_count; /* >= 1; choice 0 is ALWAYS STOCK / OFF */
    uint8_t  cur_choice;   /* active choice index (0 = STOCK) */
    lantern_patch_choice_t choices[LANTERN_MAX_PATCH_CHOICES];
} lantern_patch_t;

/* Kernel Patch Engine API (kernel/kern_patches.c) */
void     kern_patches_init(void);
uint32_t kern_patches_count(void);
const lantern_patch_t *kern_patches_get(uint32_t idx);
int      kern_patches_find_by_id(const char *id);
int      kern_patches_set_choice(uint32_t idx, uint8_t choice);
int      kern_patches_set_by_id(const char *id, uint8_t choice);
uint8_t  kern_patches_active_count(void);
void     kern_patches_restore_all_stock(void);
void     kern_patches_tick(void);
bool     kern_patches_addr_allowed(uint8_t kind, uintptr_t addr, uint32_t span_bytes);
const char *kern_patches_group_label(uint8_t group);
int      kern_patches_count_by_group_active(uint8_t group);
/* What a cell should hold with the patches that are on now, starting from its stock value. */
uint32_t kern_patches_cell_value(uint8_t kind, uintptr_t addr, uint32_t stock);
uint32_t kern_cell_read(uint8_t kind, uintptr_t addr);
void     kern_cell_write(uint8_t kind, uintptr_t addr, uint32_t val);
bool     kern_patches_preconditions_ok(void);
void     kern_patches_get_precond_diag(uint16_t *model_out, uint16_t *fw16_out, uint16_t *nr10_out);
void     kern_patches_set_tdnr_all_floor(bool all_floor);
/* One line on the last patch change (what was written, or why not), for the menu banner. */
const char *kern_patches_last_note(void);
uint32_t    kern_patches_ops_dropped(void); /* ops that didn't fit in a choice: must be 0 */
/* Patch changes refused or only partly applied since boot. */
uint32_t kern_patches_problem_count(void);

#endif /* LANTERN_PATCH_H */

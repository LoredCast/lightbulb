#ifndef LB_BODY_H
#define LB_BODY_H
#include <stdint.h>

/* Shared read-only camera identities and sensor layouts. Match both words.
 * A sensor layout is not permission to load an OS image or patch firmware. */
#define LB_MODEL_VA 0x10F93601CULL
#define LB_FIRMWARE_VA 0x10F936008ULL
#define LB_MODEL_S5II 0x0157U
#define LB_FW_S5II_37 0x0374U
#define LB_MODEL_S5IIX 0x0160U
#define LB_FW_S5IIX_27 0x0274U
#define LB_SENSOR_ROWS 24U
#define LB_SENSOR_STRIDE 192U

typedef struct {
    uint16_t model, firmware;
    const char *name, *product, *version;
    uint64_t active, table, crop;
    uint64_t drive[2], rates, slots, dispatch, palette;
    unsigned monitor_us; /* 0 uses the standard transport settings. */
    unsigned experimental;
    unsigned raw_id; /* S5RV file id, independent of firmware revision */
} lb_body_t;

static const lb_body_t lb_bodies[] = {
        {LB_MODEL_S5II, LB_FW_S5II_37, "Lumix S5 II", "DC-S5M2", "3.7",
         0x1172B1220ULL, 0x11EAD94B0ULL, 0x1172C1FF8ULL,
         {0x1172B7D74ULL, 0x1172B7DC4ULL}, 0x11EAB8470ULL, 0x11EAB4C30ULL,
         0x11EADA6B0ULL, 0x11E8A0640ULL, 0, 0, 0},
        {LB_MODEL_S5IIX, LB_FW_S5IIX_27, "Lumix S5 IIX", "DC-S5M2X", "2.7",
         0x1172B7020ULL, 0x11EAF9120ULL, 0x1172C7DF8ULL,
         {0x1172BDB74ULL, 0x1172BDBC4ULL}, 0x11EAD8050ULL, 0x11EAD4810ULL,
         0x11EAFA320ULL, 0x11E8C0220ULL, 8000, 1, 1},
};
#define LB_BODY_COUNT (sizeof(lb_bodies) / sizeof(lb_bodies[0]))

static inline const lb_body_t *lb_body(uint16_t model, uint16_t fw)
{
    for (unsigned i = 0; i < LB_BODY_COUNT; ++i)
        if (lb_bodies[i].model == model && lb_bodies[i].firmware == fw) return lb_bodies + i;
    return 0;
}

/* File flags 8..15. Legacy recordings are id 0. A new firmware profile
 * for the same body must keep the same id, even if its sensor tables move. */
#define LB_RAW_ID_SHIFT 8U
static inline unsigned lb_raw_id(uint32_t flags) { return (flags >> LB_RAW_ID_SHIFT) & 255U; }
static inline uint32_t lb_raw_flags(const lb_body_t *body)
{
    return (body ? body->raw_id : 255U) << LB_RAW_ID_SHIFT;
}
static inline const char *lb_raw_product(unsigned id)
{
    for (unsigned i = 0; i < LB_BODY_COUNT; ++i)
        if (lb_bodies[i].raw_id == id) return lb_bodies[i].product;
    return "Unknown Lumix";
}

static inline int lb_sensor_index(const lb_body_t *body, uint64_t active)
{
    if (!body || active < body->table) return -1;
    uint64_t off = active - body->table;
    if (off >= LB_SENSOR_ROWS * LB_SENSOR_STRIDE || off % LB_SENSOR_STRIDE) return -1;
    return (int)(off / LB_SENSOR_STRIDE);
}

/* Both firmware tables have identical rasters and binning. Row numbers are
 * descriptor indices, not the differently ordered drive-mode IDs. */
static inline const char *lb_sensor_label(int row)
{
    static const char *const labels[LB_SENSOR_ROWS] = {
        "6K 6064x4040 14b", "6K 6064x4040 1x1", "4K 4160x2160 1x1", "4K 4160x2160 1x1",
        "6K 6064x1342 1x3", "2K 2020x1342 3x3", "2K 2020x952 3x3", "2K 2020x1156 3x3",
        "2K 2020x1138 3x3", "LV 2020x1342 3x3", "2K 2020x672 3x6", "3K 3032x1708 2x2",
        "3K 3032x2012 2x2", "3K 3032x952 2x2", "3K 3032x1152 2x2", "3K 3032x1112 2x2",
        "3K 3032x1176 2x2", "3K 3032x2012 HS", "2K 2020x336 3x12", "6K 6064x4040 1x1",
        "6K 6064x2360 1x1", "4K 4160x2772 1x1", "4K 4160x2320 1x1", "4K 4160x2772 1x1",
    };
    return (unsigned)row < LB_SENSOR_ROWS ? labels[row] : "UNKNOWN";
}
#endif

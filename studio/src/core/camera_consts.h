// Verified per-camera firmware layouts (MC8223 FW 3.7 and MC8223X FW 2.7).
#pragma once
#include "lb_body.h"
#include <cstdint>

namespace lb::fw {

enum class TargetKind { S5II, S5IIX };

struct TargetLayout {
  TargetKind kind;
  uint16_t model, fw16;
  const char* name;
  const char* product;
  const char* version;
  const char* sd_bin_name;   // e.g. "BULB.TXT" or "BULBX.TXT"
  const char* sd_bak_name;   // e.g. "BULB.BAK" or "BULBX.BAK"
  uint64_t tdnr_nr10_va;
  uint16_t tdnr_nr10_stock;
  uint64_t cave_va;
  uint64_t op66_va;
  uint32_t op66_stock;
  uint32_t op66_branch;
  uint64_t sitea_va;
  uint32_t sitea_stock;
  uint32_t sitea_hook;
  uint64_t siteb_va;
  uint32_t siteb_stock;
  uint64_t btn_diag_uncached;
  uint64_t stage1_diag_uncached;
  uint64_t imx410_mode_ptr_va;
  uint64_t imx410_modes_base_va;
  uint64_t r2y_edge_shdw_lo;
  uint64_t r2y_edge_shdw_hi;
  bool stock_has_prores;
  bool stock_has_alli;
};

constexpr TargetLayout kS5II{
    TargetKind::S5II, LB_MODEL_S5II, LB_FW_S5II_37,
    "Lumix S5 II", "DC-S5M2", "3.7",
    "BULB.TXT", "BULB.BAK",
    0x10F883EA6ULL, 0xA680U,
    0x11FCF0000ULL, 0x11FCF02D0ULL, 0xAA0003E4U, 0x17FFFF4CU,
    0x11D0ABA10ULL, 0x97FFFCACU, 0x94B11218U,
    0x11D0ABB80ULL, 0x97F09EBCU,
    0x41FCF0280ULL, 0x41FCF02B0ULL,
    0x1172B1220ULL, 0x11EAD94B0ULL,
    0x117D1A510ULL, 0x117D1A538ULL,
    false, false,
};

constexpr TargetLayout kS5IIX{
    TargetKind::S5IIX, LB_MODEL_S5IIX, LB_FW_S5IIX_27,
    "Lumix S5 IIX", "DC-S5M2X", "2.7",
    "BULBX.TXT", "BULBX.BAK",
    0x10F883EA6ULL, 0xA680U,
    0x11FC16400ULL, 0x11FCEFD50ULL, 0xAA0003E4U, 0x17FC99ACU,
    0x11D0BAB50ULL, 0x97FFFCACU, 0x94AD6EC8U,
    0x11D0BACC0ULL, 0x97F06F90U,
    0x41FC16680ULL, 0x41FC166B0ULL,
    0x1172B7020ULL, 0x11EAF9120ULL,
    0x117D20310ULL, 0x117D20338ULL,
    true, true,
};

inline const TargetLayout* target_layout(uint16_t model, uint16_t fw16) {
  if (model == kS5II.model && fw16 == kS5II.fw16) return &kS5II;
  if (model == kS5IIX.model && fw16 == kS5IIX.fw16) return &kS5IIX;
  return nullptr;
}

inline const TargetLayout& target_layout(TargetKind k) {
  return k == TargetKind::S5IIX ? kS5IIX : kS5II;
}

constexpr uint64_t MODEL_VA = LB_MODEL_VA;
constexpr uint64_t FW_VA = LB_FIRMWARE_VA;
constexpr uint16_t MODEL_EXPECTED = LB_MODEL_S5II;
constexpr uint16_t FW_LOW16_EXPECTED = LB_FW_S5II_37;
constexpr uint64_t TDNR_NR10_VA = kS5II.tdnr_nr10_va;
constexpr uint16_t TDNR_NR10_STOCK = kS5II.tdnr_nr10_stock;

constexpr uint64_t OP66_VA = kS5II.op66_va;
constexpr uint32_t OP66_STOCK = kS5II.op66_stock;
constexpr uint64_t SITEA_VA = kS5II.sitea_va;
constexpr uint32_t SITEA_STOCK = kS5II.sitea_stock;
constexpr uint64_t SITEB_VA = kS5II.siteb_va;
constexpr uint32_t SITEB_STOCK = kS5II.siteb_stock;

constexpr uint64_t BTN_DIAG_BASE_UNCACHED = kS5II.btn_diag_uncached;
constexpr uint64_t STAGE1_DIAG_BASE_UNCACHED = kS5II.stage1_diag_uncached;
// Lightbulb OS pages. After nightly 1.9.0.25 they live in the resident block 0x1_F000_0000
// (lantern_mem.h): stock High Resolution mode and video overwrite the video ring while
// Lightbulb is hidden (issue 13). Older builds keep them in the ring; Studio finds either.
constexpr uint64_t STATUS_PAGE_UNCACHED = 0x4F100F000;
constexpr uint64_t LOG_RING_UNCACHED = 0x4F1000000;
constexpr uint32_t LOG_RING_SIZE = 0xE000;
constexpr uint64_t IMX410_MODE_PTR_VA = 0x1172B1220;
constexpr uint64_t IMX410_MODES_BASE_VA = 0x11EAD94B0;
constexpr uint64_t RIG_CMD_BASE = 0x4F100F100;

constexpr uint32_t BOOT_MAGIC = 0x424F4F54;    // 'BOOT' : AF-ON+DISP hook armed
// Status page magic. rig.py (host CLI) documents the "LBO" family; the old
// Studio bridge checked 'LTRN'. Both are accepted; the layout is chosen by magic.
constexpr uint32_t STATUS_MAGIC = 0x4C54524E;          // 'LTRN' legacy layout (old bridge)
constexpr uint32_t STATUS_RUNNING = 0x4C424F01;        // rig.py layout: RUNNING
constexpr uint32_t STATUS_CLEAN_EXIT = 0x4C424F02;     // rig.py layout: CLEAN_EXIT
constexpr uint32_t STATUS_ERROR = 0x4C424FEE;          // rig.py layout: ERROR
constexpr uint64_t RIG_CMD_VA = 0x1F100F100;           // RIG! mailbox (cached alias, as rig.py)
struct OsPages { uint64_t status, log, cmd; };
constexpr OsPages kPages{STATUS_PAGE_UNCACHED, LOG_RING_UNCACHED, RIG_CMD_VA};
constexpr OsPages kLegacyPages{0x4C8C0F000, 0x4C8C00000, 0x1C8C0F100};  // OS 1.9.0.25 and older
constexpr uint32_t RIG_CMD_MAGIC = 0x52494721;         // "RIG!"
// RIG! command ids from rig.py CMD_MAP
constexpr uint32_t RIG_MOD_LAUNCH = 2;
constexpr uint32_t RIG_MOD_STOP = 3;
constexpr uint32_t RIG_RECOVERY_AUDIT = 12;
constexpr uint32_t RIG_QUIT = 99;
// "Back to REC, keep patches" uses RIG_CMD_QUIT (99) with arg0=1 (lantern_mem.h:320).
constexpr uint32_t RIG_CMD_QUIT = 99;
}  // namespace lb::fw

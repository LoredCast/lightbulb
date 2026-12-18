// Proven MC8223 FW 3.7 constants (verified word-for-word against rtdump.bin).
#pragma once
#include <cstdint>

namespace lb::fw {
constexpr uint64_t MODEL_VA = 0x10F93601C;
constexpr uint64_t FW_VA = 0x10F936008;
constexpr uint16_t MODEL_EXPECTED = 0x0157;
constexpr uint16_t FW_LOW16_EXPECTED = 0x0374;
constexpr uint64_t TDNR_NR10_VA = 0x10F883EA6;
constexpr uint16_t TDNR_NR10_STOCK = 0xA680;

constexpr uint64_t OP66_VA = 0x11FCF02D0;
constexpr uint32_t OP66_STOCK = 0xAA0003E4;
constexpr uint64_t SITEA_VA = 0x11D0ABA10;
constexpr uint32_t SITEA_STOCK = 0x97FFFCAC;
constexpr uint64_t SITEB_VA = 0x11D0ABB80;
constexpr uint32_t SITEB_STOCK = 0x97F09EBC;

constexpr uint64_t BTN_DIAG_BASE_UNCACHED = 0x41FCF0280;
constexpr uint64_t STAGE1_DIAG_BASE_UNCACHED = 0x41FCF02B0;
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

#include "core/guardrails.h"

namespace lb {
namespace {
struct Range { uint64_t lo, hi; };

constexpr Range kCodeWindows[] = {
    {0x11CB4A2A0, 0x11CB4A2E0},
    {0x11CE59DD0, 0x11CE5A0D0}, {0x11CF7F9B4, 0x11CF7F9B8},
    {0x11D064EC8, 0x11D064ECC}, {0x11D064F08, 0x11D064F0C},
    {0x11D14E300, 0x11D14E340}, {0x11D14F800, 0x11D14F840},
    {0x11D153B70, 0x11D153E00}, {0x11D157B20, 0x11D157B50}, {0x11D158420, 0x11D158450},
    {0x11D15AF40, 0x11D15AF60}, {0x11D15BC20, 0x11D15BC50},
    {0x11D217654, 0x11D217658},  // pq_3dnr.c weight read (tdnr_wght_max, B25)
    {0x11D253010, 0x11D253050}, {0x11D2AC41C, 0x11D2AC428}, {0x11D2ACA20, 0x11D2ACE00}, {0x11D2AEA10, 0x11D2AEA50},
    {0x11D2AEE70, 0x11D2AEE90},
    {0x11D2F5750, 0x11D2F5780}, {0x11D325440, 0x11D325480}, {0x11D3287E0, 0x11D328820}, {0x11D363B50, 0x11D363BC4},
    {0x11DA61254, 0x11DA61270}, {0x11DA61530, 0x11DA61590}, {0x11DA698C0, 0x11DA69D00}, {0x11DABEEB0, 0x11DAC0700},
    {0x11DAC09B8, 0x11DAC09BC}, {0x11DAC0ECC, 0x11DAC0ED0}, {0x11DAC11D4, 0x11DAC11D8}, {0x11DAC148C, 0x11DAC1490},
    {0x11DAC1698, 0x11DAC169C},
    {0x11DAC4F44, 0x11DAC4F48},
    {0x11F5372A0, 0x11F5374D0}, {0x11F560AA0, 0x11F560AB0}, {0x11F7A3388, 0x11F7A3398},
    {0x11F8DCD58, 0x11F8DCD68},
};

// No window may overlap 0x10F810000..0x10F916400: the RAM copies the camera can save to
// flash (ow, adj, eep_fix and the 0x10F89xxxx blocks, B24). core_tests checks this.
constexpr Range kDramWindows[] = {
    {0x1028CF000, 0x1028D2000},
    {0x10F9FEF40, 0x10F9FEF80}, {0x10FA00300, 0x10FA00B00}, {0x10FA01EA8, 0x10FA027C0}, {0x10FA4EC00, 0x10FA53600},
    {0x110C83000, 0x110CA0000}, {0x1172B0000, 0x117880000}, {0x117D1A510, 0x117D1A538},
    {0x11CB4A9F0, 0x11CB4AA80}, {0x11D001AE0, 0x11D001D60},
    {0x11DB802D8, 0x11DB80380},  // motion search block per encoder profile
    {0x11DC20700, 0x11DC22600}, {0x11DC22600, 0x11DC40800}, {0x11DCA6ADC, 0x11DCAA540},
    {0x11DCB2EF4, 0x11DCB2FD8}, {0x11DCB6954, 0x11DCB6A38}, {0x11DCBF3F8, 0x11DCBF4DC},
    {0x11DD08000, 0x11DD17800},
    {0x11E6C47D0, 0x11E6CE028}, {0x11E757000, 0x11E757400}, {0x11EAB4C00, 0x11EAB4F00},
    {0x11EAB67C0, 0x11EAB68C8}, {0x11EAB8470, 0x11EAB8600}, {0x11EAD3770, 0x11EAD3810},  // Full HD 95.90p: records, frame rates, timing
    {0x11EABEF00, 0x11EABF1B0},
    {0x11EAC99E0, 0x11EAC9A40}, {0x11EADA6B0, 0x11EADA840}, {0x11EADAC00, 0x11EADB0F0},
    {0x11F200000, 0x11F2C0000},
    {0x11F2FF9C0, 0x11F2FF9D0}, {0x11F3032D0, 0x11F3032E0}, {0x11F303FC0, 0x11F303FF8},
    {0x11F30AA00, 0x11F30AA10}, {0x11F30B640, 0x11F30B650},
    {0x1C8C0C000, 0x1C8C0EC00},
};

// Verified MC8223X (S5 IIX, FW 2.7) surgical code allowlist: strictly excludes ProRes size gate
// (0x11D070EF8) & All-Intra rate gate (0x11D070F38), cave (0x11FC16400), op66 handler (0x11FCEFD50),
// TSK4302, and flash.
constexpr Range kS5IIXCodeWindows[] = {
    {0x11CB4A31C, 0x11CB4A320},
    {0x11CE627BC, 0x11CE6283C}, {0x11CE628A0, 0x11CE628A4}, {0x11CE62A3C, 0x11CE62A70},
    {0x11CF87574, 0x11CF87578},
    {0x11D1603E0, 0x11D1603E8}, {0x11D1618D8, 0x11D1618E0},
    {0x11D166C44, 0x11D166C4C}, {0x11D166D00, 0x11D166D0C}, {0x11D166D50, 0x11D166D98},
    {0x11D166DFC, 0x11D166E68}, {0x11D16ABE4, 0x11D16ABEC}, {0x11D16B4E8, 0x11D16B4F0},
    {0x11D16E000, 0x11D16E008}, {0x11D16ECE0, 0x11D16ECE8},
    {0x11D22D964, 0x11D22D968},
    {0x11D269330, 0x11D269338},
    {0x11D2BED4C, 0x11D2BED58}, {0x11D2BF358, 0x11D2BF364}, {0x11D2BF41C, 0x11D2BF420},
    {0x11D2BF564, 0x11D2BF570}, {0x11D2BF6E8, 0x11D2BF6F0}, {0x11D2C1348, 0x11D2C1368},
    {0x11D2C17A4, 0x11D2C17B0},
    {0x11D309090, 0x11D3090A8}, {0x11D338E54, 0x11D338E88}, {0x11D33C210, 0x11D33C218},
    {0x11D37656C, 0x11D376578}, {0x11D3765C4, 0x11D3765D0},
    {0x11DA7FC74, 0x11DA7FC90}, {0x11DA7FF64, 0x11DA7FF98},
    {0x11DA88304, 0x11DA8833C}, {0x11DA88698, 0x11DA886C8},
    {0x11DADE8E8, 0x11DADE8EC}, {0x11DADEA68, 0x11DADEA6C}, {0x11DADECAC, 0x11DADECB0},
    {0x11DADF038, 0x11DADF03C}, {0x11DADF4BC, 0x11DADF4C0}, {0x11DADF848, 0x11DADF84C},
    {0x11DADFCD8, 0x11DADFCDC}, {0x11DAE0074, 0x11DAE0078}, {0x11DAE03D8, 0x11DAE03DC},
    {0x11DAE08EC, 0x11DAE08F0}, {0x11DAE0BF4, 0x11DAE0BF8}, {0x11DAE0EAC, 0x11DAE0EB0},
    {0x11DAE20B8, 0x11DAE20BC}, {0x11DAE5964, 0x11DAE5968},
    {0x11F5372C4, 0x11F5372C8}, {0x11F537400, 0x11F537410}, {0x11F5374A8, 0x11F5374B8},
    {0x11F560AA4, 0x11F560AAC}, {0x11F7A338C, 0x11F7A3394}, {0x11F8DD53C, 0x11F8DD544},
};

// Verified MC8223X (S5 IIX, FW 2.7) volatile DRAM allowlist: strictly excludes ProRes Rec File Format
// slot (0x10F9FEF40..80) and flash-backed EEPROM mirrors (0x10F810000..0x10F916400).
constexpr Range kS5IIXDramWindows[] = {
    {0x1028CF000, 0x1028D2000},
    {0x10FA00610, 0x10FA01200}, {0x10FA025F0, 0x10FA02ED0}, {0x10FA4F600, 0x10FA53E00},
    {0x110C83000, 0x110CA0000}, {0x1172B0000, 0x117880000}, {0x117D20310, 0x117D20338},
    {0x11CB4AA50, 0x11CB4AAD8}, {0x11D00B688, 0x11D00B900},
    {0x11DB9FD38, 0x11DB9FDE0},
    {0x11DC40100, 0x11DC60400}, {0x11DCC6500, 0x11DCCAA00},
    {0x11DCD2950, 0x11DCD2A40}, {0x11DCD63B0, 0x11DCD64A0}, {0x11DCDEE50, 0x11DCDEF40},
    {0x11DD27A00, 0x11DD37400},
    {0x11E6E4200, 0x11E6EE000}, {0x11E776A00, 0x11E776F00},
    {0x11EAD4800, 0x11EAD4B00}, {0x11EAD63A0, 0x11EAD64B0}, {0x11EAD8050, 0x11EAD8200},
    {0x11EADEB70, 0x11EADEE20}, {0x11EAE9650, 0x11EAE96B0},
    {0x11EAF33E0, 0x11EAF3480}, {0x11EAFA320, 0x11EAFA4B0}, {0x11EAFA870, 0x11EAFAD60},
    {0x11F1FC000, 0x11F2BD000},
    {0x11F2FCCB0, 0x11F2FCCC0}, {0x11F3005C0, 0x11F3005D0}, {0x11F3012B0, 0x11F3012E8},
    {0x11F307D00, 0x11F307D10}, {0x11F308940, 0x11F308950},
    {0x1C8C0C000, 0x1C8C0EC00},
};

// Legacy windows permitted ONLY when restoring already-backed-up stock values from older sessions.
constexpr Range kLegacyRestoreDramWindows[] = {
    {0x10F870000, 0x10F8B0000},
};

template <size_t N>
bool in_any(const Range (&r)[N], uint64_t a) {
  for (auto& x : r)
    if (a >= x.lo && a < x.hi) return true;
  return false;
}

bool in_blocked_cave(fw::TargetKind target, uint64_t addr) {
  if (target == fw::TargetKind::S5IIX) {
    if ((addr >= 0x11FC16000 && addr < 0x11FC17000) || (addr >= 0x41FC16000 && addr < 0x41FC17000)) return true;
    if ((addr >= 0x11FCEFD00 && addr < 0x11FCFFE00) || (addr >= 0x41FCEFD00 && addr < 0x41FCFFE00)) return true;
    return false;
  }
  return (addr >= 0x11FCF0000 && addr < 0x11FD00000) || (addr >= 0x41FCF0000 && addr < 0x41FD00000);
}
}  // namespace

bool addr_allowed(fw::TargetKind target, OpKind kind, uint64_t addr) {
  if (in_blocked_cave(target, addr)) return false;
  switch (kind) {
    case OpKind::Mmio32:
    case OpKind::Mmio32Rmw:
      return addr >= 0x16200000 && addr < 0x164A0000 && (addr & 3) == 0;
    case OpKind::Code32:
      return (addr & 3) == 0 && (target == fw::TargetKind::S5IIX ? in_any(kS5IIXCodeWindows, addr) : in_any(kCodeWindows, addr));
    case OpKind::Dram16:
      return (addr & 1) == 0 && (target == fw::TargetKind::S5IIX ? in_any(kS5IIXDramWindows, addr) : in_any(kDramWindows, addr));
    case OpKind::Dram32:
    case OpKind::Dram32Rmw:
      return (addr & 3) == 0 && (target == fw::TargetKind::S5IIX ? in_any(kS5IIXDramWindows, addr) : in_any(kDramWindows, addr));
  }
  return false;
}

bool addr_allowed(OpKind kind, uint64_t addr) {
  return addr_allowed(fw::TargetKind::S5II, kind, addr);
}

bool restore_addr_allowed(fw::TargetKind target, OpKind kind, uint64_t addr) {
  if (addr_allowed(target, kind, addr)) return true;
  if (in_blocked_cave(target, addr)) return false;
  if (target == fw::TargetKind::S5IIX) return false;
  if (kind == OpKind::Dram16) return (addr & 1) == 0 && in_any(kLegacyRestoreDramWindows, addr);
  if (kind == OpKind::Dram32 || kind == OpKind::Dram32Rmw) return (addr & 3) == 0 && in_any(kLegacyRestoreDramWindows, addr);
  return false;
}

bool restore_addr_allowed(OpKind kind, uint64_t addr) {
  return restore_addr_allowed(fw::TargetKind::S5II, kind, addr);
}

uint64_t to_uncached(uint64_t va) {
  return (va >= 0x100000000ull && va < 0x200000000ull) ? va + kUncachedDelta : va;
}

}  // namespace lb

#include "core/mock_transport.h"

#include <cstring>

#include "core/camera_consts.h"
#include "core/guardrails.h"

namespace lb {

using namespace fw;

constexpr uint32_t HEVC_BR_50M = 0x1DC227F8, HEVC_BR_150M = 0x1DC22718, HEVC_BR_200M = 0x1DC22768;

const char* rig_action_name(RigAction a) {
  switch (a) {
    case RigAction::Quit: return "quit";
    case RigAction::Audit: return "audit";
    case RigAction::LaunchPatches: return "launch-patches";
    case RigAction::LaunchWorkbench: return "launch-workbench";
    case RigAction::LaunchDoom: return "launch-doom";
    case RigAction::LaunchSettings: return "launch-settings";
    case RigAction::StopModule: return "stop-mod";
  }
  return "?";
}

Result<uint16_t> Link::read16(uint64_t va) {
  auto w = read32(va & ~3ull);
  if (!w) return err(w.error());
  return uint16_t((*w >> ((va & 2) ? 16 : 0)) & 0xFFFF);
}

Status Link::write16(uint64_t va, uint16_t val) {
  uint64_t aligned = va & ~3ull;
  auto cur = read32(aligned);
  if (!cur) return err(cur.error());
  uint32_t nxt = (va & 2) ? ((*cur & 0x0000FFFFu) | (uint32_t(val) << 16)) : ((*cur & 0xFFFF0000u) | val);
  return write32(aligned, nxt);
}

MockLink::MockLink() {
  mem_ = {
      {MODEL_VA, MODEL_EXPECTED},
      {FW_VA, FW_LOW16_EXPECTED},
      {TDNR_NR10_VA & ~3ull, (uint32_t(TDNR_NR10_STOCK) << 16) | 0xA080},
      {OP66_VA, OP66_STOCK},
      {SITEA_VA, SITEA_STOCK},
      {SITEB_VA, SITEB_STOCK},
      {IMX410_MODE_PTR_VA, uint32_t((IMX410_MODES_BASE_VA + 0xC0) & 0xFFFFFFFF)},
      {IMX410_MODE_PTR_VA + 4, 1},
      {BTN_DIAG_BASE_UNCACHED + 0x04 - kUncachedDelta, BOOT_MAGIC},
      {BTN_DIAG_BASE_UNCACHED + 0x08 - kUncachedDelta, 142},
      {0x10F883E7C, 0x80808080},
      {0x10F881BD8, 0},
      {0x11DA61544, 0x39400023}, {0x11DA61570, 0x39400C21}, {0x11DA61574, 0x33101C22},
      {0x11DABEEC8, 0x33000443}, {0x11DABF048, 0x33000062},
      {0x11DA69C78, 0x33000002}, {0x11DA69C94, 0x33000062}, {0x11DA69CA4, 0x33000062},
      {0x11DA698E4, 0x33000003}, {0x11DA69908, 0x33000062}, {0x11DA69918, 0x33000062},
      {0x11DABF618, 0x330000C2}, {0x11DABFE28, 0x330000C2}, {0x11DAC0654, 0x330000A2},
      {0x11CE5A05C, 0x5282E000}, {0x11CE5A064, 0x52819E00}, {0x11D153C98, 0x5282E000},
      {0x11D153CA0, 0x52819E00}, {0x11D2AEA2C, 0x5282E000}, {0x11D2AEA34, 0x52819E00},
      {0x11CE5A084, 0x5282E800}, {0x11CE5A08C, 0x5281F000}, {0x11D153CD4, 0x5282E800},
      {0x11D153CDC, 0x5281F000},
      {0x11DD08858, 0x1DC3ED88}, {0x11EADA788, 0x1EADA530}, {0x11DC3F80C, 5952},
      {0x10FA00718, 0x010100FD},
      {0x11DD087C0, HEVC_BR_200M}, {0x11DD0A0C8, HEVC_BR_50M}, {0x11DD08850, HEVC_BR_200M},
      {0x11DD09DE0, HEVC_BR_200M}, {0x11DD083B8, HEVC_BR_150M}, {0x11DD08358, HEVC_BR_200M},
      {0x11DC227D0, 300000000}, {0x11EADA6C8, 0x1EAD9570},
  };
}

Result<uint32_t> MockLink::read32(uint64_t va) {
  if (auto it = mem_.find(va); it != mem_.end()) return it->second;
  uint64_t cached = (va >= 0x400000000ull && va < 0x500000000ull) ? va - kUncachedDelta : va;
  if (auto it = mem_.find(cached); it != mem_.end()) return it->second;
  return 0u;
}

Result<std::vector<uint8_t>> MockLink::read_bytes(uint64_t va, size_t len) {
  if (va == LOG_RING_UNCACHED) {
    std::string msg =
        "=== Lightbulb OS v1.3 (MC8223-FW3.7) DEMO LOG ===\n"
        "AUDIT: op66=0xaa0003e4 siteA=0x97fffcac siteB=0x97f09ebc -> PASS\n"
        "PATCH: 20 precompiled patches registered\n";
    if (os_running_) msg += "BOOT: BG-OSAL up, RIG! mailbox ready\n";
    std::vector<uint8_t> out(std::max(len, msg.size() + 1), 0);
    std::memcpy(out.data(), msg.data(), msg.size());
    out.resize(len);
    return out;
  }
  std::vector<uint8_t> out;
  out.reserve(len + 4);
  for (size_t off = 0; off < len; off += 4) {
    uint32_t w = *read32(va + off);
    for (int b = 0; b < 4; ++b) out.push_back(uint8_t(w >> (8 * b)));
  }
  out.resize(len);
  return out;
}

Status MockLink::write32(uint64_t va, uint32_t val) {
  uint64_t cached = (va >= 0x400000000ull && va < 0x500000000ull) ? va - kUncachedDelta : va;
  mem_[cached] = val;
  writes_.emplace_back(va, val);
  return {};
}

Result<ToolOutput> MockLink::boot(bool dry_run, bool warm) {
  ToolOutput o;
  o.ok = true;
  o.command = std::string("rig.py boot") + (dry_run ? "" : " --execute") + (warm ? " --warm" : "");
  if (dry_run) {
    o.out = "[DEMO] Dry run: preconditions OK, BULB.TXT would be booted in BG-OSAL mode.";
    return o;
  }
  os_running_ = true;
  mem_[SITEA_VA] = 0x94000000;  // hook installed
  mem_[STATUS_PAGE_UNCACHED - kUncachedDelta] = STATUS_RUNNING;
  mem_[BTN_DIAG_BASE_UNCACHED + 0x04 - kUncachedDelta] = 0;
  mem_[BTN_DIAG_BASE_UNCACHED + 0x04] = 0;
  mem_[STATUS_PAGE_UNCACHED + 8] = (uptime_ms_ += 4200);  // rig.py layout: uptime @ +8
  mem_[STATUS_PAGE_UNCACHED + 4] = 1;                      // heartbeat
  o.out = "[DEMO] Lightbulb OS v1.3 BG-OSAL booted cleanly.";
  return o;
}

Result<ToolOutput> MockLink::rig(RigAction a) {
  ToolOutput o;
  o.ok = true;
  o.command = std::string("rig.py ") + rig_action_name(a);
  if (a == RigAction::Quit) {
    os_running_ = false;
    mem_[SITEA_VA] = SITEA_STOCK;
    mem_[STATUS_PAGE_UNCACHED - kUncachedDelta] = STATUS_CLEAN_EXIT;
  } else if (!os_running_) {
    o.ok = false;
    o.err = "Lightbulb OS is not running. Start it first.";
    return o;
  }
  o.out = std::string("[DEMO] RIG! ") + rig_action_name(a) + " acknowledged";
  return o;
}

Result<ToolOutput> MockLink::isp_audit(std::string& raw) {
  raw = R"JSON({"stages":[
{"id":"1_B2B_ELF","name":"PRO/B2B RAW Spatial ELF NR","active":false,"detail":"elf_en=0x0"},
{"id":"2_B2R_HPF","name":"B2R Demosaic High-Pass Filter","active":false,"detail":"ctl=0x0"},
{"id":"3_LTM","name":"LTM Local Tone Mapping / HF","active":false,"detail":"hf=0x0"},
{"id":"4a_TDNR_TEMP","name":"TDNR0 3D Temporal NR","active":false,"detail":"Wght0=2047 ALPHASEL=1 ALPHAVAL=0xFFFFFF"},
{"id":"4b_TDNR_SPNR","name":"TDNR0 Spatial NR (SPNR0/1)","active":false,"detail":"SPNR0EN=0x0 SPNR1EN=0x0"},
{"id":"5a_R2Y_YNR","name":"R2Y Luma Noise Reduction","active":false,"detail":"ctl=0x0"},
{"id":"5b_R2Y_EDGENR","name":"R2Y Edge Noise Reduction","active":false,"detail":"ctl=0x0"},
{"id":"5c_R2Y_EDGE","name":"R2Y Sharpening (High/Med/Low)","active":false,"detail":"H=0 M=0 L=0"},
{"id":"5d_R2Y_EDGEDOT","name":"R2Y Edge Dot Suppression","active":false,"detail":"ctl=0x0"},
{"id":"5e_R2Y_COLOR","name":"R2Y Color NR & Chroma Suppress","active":false,"detail":"ColorNR=0"},
{"id":"6_CNR_OTF","name":"Post-R2Y OTF Chroma & Luma NR","active":false,"detail":"OTF_C=0 OTF_Y=0"}]})JSON";
  ToolOutput o;
  o.ok = true;
  o.command = "b22_isp_pipeline_audit.py audit (demo)";
  o.out = "[DEMO] 0 of 11 ISP stages active";
  return o;
}

}  // namespace lb

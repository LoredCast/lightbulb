// Camera link abstraction.
//
// Link = raw memory access (Transport) + the camera-side commands that today
// live in the s5ii_os Python tooling (boot, RIG! module control, ISP audit).
//
//   MockLink    offline simulator (demo mode + tests), stateful.
//   HelperLink  live camera via helper/lb_usb_helper.py, which wraps the proven
//               s5ii_m5_fbscan.S5II USB transport and rig.py.
//
// A future NativeUsbLink (libusb on desktop, UsbManager fd on Android) only has
// to implement this interface; nothing above it changes.
#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "core/result.h"

namespace lb {

using ByteProgress = std::function<void(size_t done, size_t total)>;
using StepProgress = std::function<void(const std::string& stage, float frac)>;

struct ToolOutput {
  bool ok = false;
  int exit_code = 0;
  std::string out, err;
  std::string command;  // what ran, for the log
};

// Camera-side actions exposed by rig.py / the Lightbulb OS RIG! mailbox.
enum class RigAction { Quit, Audit, LaunchPatches, LaunchWorkbench, LaunchDoom, LaunchSettings, StopModule };
const char* rig_action_name(RigAction a);

class Link {
 public:
  virtual ~Link() = default;
  virtual std::string describe() const = 0;
  virtual bool is_mock() const = 0;
  virtual bool gone() const { return false; }

  // Raw memory primitives. Addresses are passed exactly as the original bridge did.
  virtual Result<uint32_t> read32(uint64_t va) = 0;
  virtual Result<std::vector<uint8_t>> read_bytes(uint64_t va, size_t len) = 0;
  virtual Status write32(uint64_t va, uint32_t val) = 0;
  virtual Status write_block(uint64_t va, const std::vector<uint8_t>& data, const ByteProgress& progress = {});  // length is a multiple of 4
  virtual Status run_op66() = 0;  // runs the commit program (see camera_modes.cpp)

  virtual Result<uint16_t> read16(uint64_t va);
  virtual Status write16(uint64_t va, uint16_t val);  // native 16-bit where available, else RMW

  // Higher-level camera commands.
  virtual Result<ToolOutput> boot(bool dry_run, bool warm) = 0;
  virtual Result<ToolOutput> boot(bool dry_run, bool warm, const StepProgress& /*progress*/) { return boot(dry_run, warm); }
  virtual Result<ToolOutput> rig(RigAction a) = 0;
  virtual Result<ToolOutput> isp_audit(std::string& raw_json_out) = 0;
};

}  // namespace lb

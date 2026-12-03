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
#include <string>
#include <vector>

#include "core/result.h"

namespace lb {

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

  // Raw memory primitives. Addresses are passed exactly as the original bridge did.
  virtual Result<uint32_t> read32(uint64_t va) = 0;
  virtual Result<std::vector<uint8_t>> read_bytes(uint64_t va, size_t len) = 0;
  virtual Status write32(uint64_t va, uint32_t val) = 0;

  Result<uint16_t> read16(uint64_t va);
  Status write16(uint64_t va, uint16_t val);  // read-modify-write of the aligned word

  // Higher-level camera commands.
  virtual Result<ToolOutput> boot(bool dry_run, bool warm) = 0;
  virtual Result<ToolOutput> rig(RigAction a) = 0;
  virtual Result<ToolOutput> isp_audit(std::string& raw_json_out) = 0;
};

}  // namespace lb

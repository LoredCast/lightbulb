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

#include "core/camera_consts.h"
#include "core/result.h"
#include "lb_body.h"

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
  virtual void configure_monitor(const lb_body_t&) {}
  virtual void set_target(fw::TargetKind) {}

  // Raw memory primitives. Addresses are passed exactly as the original bridge did.
  virtual Result<uint32_t> read32(uint64_t va) = 0;
  virtual Result<std::vector<uint8_t>> read_bytes(uint64_t va, size_t len) = 0;
  virtual Status write32(uint64_t va, uint32_t val) = 0;
  // write32 when the cell is known to hold old_val right now (just read). A link that writes in
  // halfwords may skip the halves that already match.
  virtual Status write32_changed(uint64_t va, uint32_t /*old_val*/, uint32_t new_val) { return write32(va, new_val); }
  virtual Status write_block(uint64_t va, const std::vector<uint8_t>& data, const ByteProgress& progress = {});  // length is a multiple of 4
  virtual Status run_op66() = 0;  // runs the commit program (see camera_modes.cpp)

  virtual Result<uint16_t> read16(uint64_t va);
  virtual Status write16(uint64_t va, uint16_t val);  // native 16-bit where available, else RMW

  // Higher-level camera commands.
  virtual Result<ToolOutput> boot(bool dry_run, bool warm) = 0;
  virtual Result<ToolOutput> boot(bool dry_run, bool warm, const StepProgress& /*progress*/) { return boot(dry_run, warm); }
  virtual Result<ToolOutput> rig(RigAction a) = 0;
  virtual Result<ToolOutput> isp_audit(std::string& raw_json_out) = 0;

  // Changes when camera memory may have changed outside this link's memory primitives: a new USB
  // session (replug, battery pull), a boot or a Lightbulb OS command. A check made in the same
  // epoch (the commit program in the cave) need not be repeated.
  uint64_t epoch() const { return epoch_; }

 protected:
  void new_epoch() { ++epoch_; }

 private:
  uint64_t epoch_ = 0;
};

}  // namespace lb

// Standalone whole-RAM-to-SD dumper for DC-S5 II (FW 3.7), DC-S5 IIX (FW 2.7),
// and DC-S9 (FW 2.1).
//
// Strictly volatile and read-only on flash/EEPROM:
//   - S5 II / S5 IIX: Service Mode USB (04DA:2370), stages an AArch64 payload into
//     unused RAM cave 0x11FC16400..0x11FC16FFF, fires a single one-shot op 0x66
//     trigger, polls uncached status until done, and restores/zeroes all modified RAM.
//   - S9: Step 1 flips the volatile RAM console selector (0x9340 = 1) over Service Mode
//     USB while verifying both saved EEPROM banks are unchanged. Step 2 connects over
//     the USB CDC serial console, immediately restores 0x9340 = 0, stages an AArch64
//     payload into scratch RAM 0x11E5AA400..0x11E5B3FFF, executes it once, and restores
//     every modified word and callback slot.
#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "core/result.h"
#include "core/rt_dump.h"
#include "core/s5_protocol.h"

namespace lb {

enum class DumpCamera {
  S5II = 0,
  S5IIX = 1,
  S9 = 2,
};

enum class DumpProfile {
  Smoke = 0,
  Rtos = 1,
  Full1G = 2,
  Full4G = 3,
};

// Do not offer a profile with a reported hang and no confirmed cleanup.
constexpr bool dump_profile_available(DumpCamera camera, DumpProfile profile) {
  return !(camera == DumpCamera::S5IIX && profile == DumpProfile::Full4G);
}

struct DumpProfileInfo {
  const char* id;
  const char* label;
  const char* note;
  uint64_t start_va;
  uint64_t total_len;
  uint32_t chunk_size;
  uint32_t seg_max_bytes;
};

struct RamDumpStatus {
  uint32_t done = 0;
  uint32_t status = 0;
  uint64_t bytes_written = 0;
  uint64_t current_va = 0;
  uint32_t chunks_written = 0;
  uint32_t chunks_skipped = 0;
  uint32_t hole_pages = 0;
  uint32_t files_created = 0;
  uint32_t last_fnv = 0;
  uint32_t manifest_bytes = 0;

  uint16_t step() const { return static_cast<uint16_t>(status >> 16); }
  uint16_t rc() const { return static_cast<uint16_t>(status & 0xFFFFu); }
  bool ok() const { return done == 0x44444444u && status == 0u; }
};

struct RamDumpResult {
  DumpCamera camera = DumpCamera::S5II;
  DumpProfile profile = DumpProfile::Rtos;
  RamDumpStatus status{};
  std::string summary;
  bool cleaned_up = true;
};

struct S9SelectorResult {
  uint8_t before_val = 0;
  uint8_t after_val = 0;
  std::string summary;
};

struct RamDumpOptions {
  int timeout_sec = 900;
  int trigger_timeout_ms = 120000;
  int poll_interval_ms = 250;
  // Negative selects the model default. Zero disables pacing for simulated devices.
  int write_pace_us = -1;
  int read_pace_us = -1;
  std::function<void(std::chrono::milliseconds)> sleep;  // injectable for unit tests
};

// Abstract byte-oriented serial port used by the S9 console dumper (testable with a mock).
class SerialConsolePort {
 public:
  virtual ~SerialConsolePort() = default;
  virtual Status write_bytes(std::span<const uint8_t> data) = 0;
  // Reads up to max_len bytes, waiting up to timeout_ms. Returns empty vector on timeout.
  virtual Result<std::vector<uint8_t>> read_some(size_t max_len, int timeout_ms) = 0;
  virtual std::string describe() const = 0;
};

struct SerialPortInfo {
  std::string path;
  std::string label;
  bool likely_camera = false;
};

const char* dump_camera_name(DumpCamera cam);
const DumpProfileInfo& dump_profile_info(DumpProfile profile);
const char* dump_step_name(uint16_t step);

std::vector<uint8_t> pack_ram_dump_params(uint64_t start_va, uint64_t total_len, uint32_t chunk_size,
                                          uint32_t seg_max_bytes, const std::string& dir_prefix,
                                          const std::string& range_base = "ram");
Result<RamDumpStatus> unpack_ram_dump_status(std::span<const uint8_t> data);

// Enumerate host serial ports for S9 console connection (POSIX /dev/ttyACM*, /dev/cu.usb*, Win32 COM*).
std::vector<SerialPortInfo> list_serial_ports();
Result<std::unique_ptr<SerialConsolePort>> open_system_serial_port(const std::string& port_path,
                                                                   int baud = 115200);

// S5 II (FW 3.7) and S5 IIX (FW 2.7): Service Mode USB whole-RAM-to-SD dump.
Result<RamDumpResult> run_service_ram_dump(std::unique_ptr<UsbPipe> pipe, DumpCamera cam,
                                           DumpProfile profile, const DumpProgress& progress = {},
                                           RamDumpOptions opt = {});

// S9 (FW 2.1): Step 1 — toggle volatile RAM console selector (0x9340 = 1 or 0) over Service Mode USB.
Result<S9SelectorResult> s9_set_console_selector(
    std::unique_ptr<UsbPipe> pipe, bool enable, const DumpProgress& progress = {},
    std::function<void(std::chrono::milliseconds)> sleep = {});

// S9 (FW 2.1): Step 2 — whole-RAM-to-SD dump over USB CDC serial console (restores 0x9340 = 0 first).
Result<RamDumpResult> run_s9_console_ram_dump(std::unique_ptr<SerialConsolePort> port,
                                              DumpProfile profile, const DumpProgress& progress = {},
                                              RamDumpOptions opt = {});

}  // namespace lb

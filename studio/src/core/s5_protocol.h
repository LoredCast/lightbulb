// Lumix S5 II service-mode USB protocol (04DA:2370, interface class ff/a0/b0).
//
// A straight port of s5ii_usb_check.py (S5IIReadOnly.xfer / build_frame),
// s5ii_poke76.py (write16 / index_from_va) and the read_bytes75 / read32 /
// write_block helpers of s5ii_m5_fbscan.py, including their retry behaviour.
//
// One transfer:
//   ctrl(0x40,0,0,0) -> BULK-OUT frame -> ctrl(0x40,0,0,1) -> 1-byte reply class
//   -> ctrl(0x40,0,0,1) -> reply frame (length given by the class)
//
// Frame: [cls, 0x00, 0xFF, op, operands..., csum, 0x00], csum = sum(f[1:L-2]) & 0xFF.
//
//   op 0x75  read 16 bits at index  (index = (va - 0x1_0000_0000) / 2)   reply op 0x36
//   op 0x48  read 32 bits at a VA   (operands 00 03 <u64 va>)            reply op 0x49
//   op 0x76  write 16 bits at index (operands <u32 index><u16 value>)    reply op 0x01
//
// op 0x75 is an uncached ldrh at 0x4_0000_0000 + 2 * index. op 0x48 at the same 0x4_ address
// is an uncached ldr of the same memory, so DRAM reads use it where it is safe (uncached48):
// half the USB commands for the same bytes.
//
// The byte pipe (UsbPipe) is separate so the protocol is testable without hardware
// and so Android can hand in a file descriptor from UsbManager.
#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "core/result.h"
#include "lb_body.h"

namespace lb {

class UsbPipe {
 public:
  virtual ~UsbPipe() = default;
  // Vendor control request: bmRequestType 0x40, bRequest 0, wValue 0, wIndex = windex, no data.
  virtual Status control(uint16_t windex, int timeout_ms) = 0;
  virtual Status bulk_out(const std::vector<uint8_t>& data, int timeout_ms) = 0;
  // Reads up to max_len bytes. A timeout is an error whose text starts with "timeout".
  // `no_device` is set when the camera went away (errno 19): never retried.
  virtual Result<std::vector<uint8_t>> bulk_in(size_t max_len, int timeout_ms) = 0;
  virtual size_t max_packet() const = 0;
  virtual bool gone() const { return false; }
  virtual std::string describe() const = 0;
};

namespace s5 {

constexpr uint16_t VID = 0x04DA;
constexpr uint16_t PID = 0x2370;
constexpr uint64_t CACHE_BASE = 0x1'0000'0000ull;
constexpr uint64_t UNCACHED_BASE = 0x4'0000'0000ull;
constexpr uint64_t UNCACHED_DELTA = UNCACHED_BASE - CACHE_BASE;

constexpr uint8_t OP_READ16 = 0x75, OP_READ16_REPLY = 0x36;
constexpr uint8_t OP_READ32 = 0x48, OP_READ32_REPLY = 0x49;
constexpr uint8_t OP_WRITE16 = 0x76, OP_WRITE16_REPLY = 0x01;

// Frame length for a class byte (CLASS_LEN in s5ii_usb_check.py); unknown classes read 16.
size_t class_len(uint8_t cls);
std::vector<uint8_t> build_frame(uint8_t cls, uint8_t op, const std::vector<uint8_t>& operands = {});
bool checksum_ok(const std::vector<uint8_t>& frame);

// index_from_va() from s5ii_poke76.py. Accepts the 0x1_ cached alias (and, like
// read_bytes75, the 0x4_ uncached alias, which maps to the same index).
Result<uint32_t> index_from_va(uint64_t va);

// The uncached 0x4_ alias of [va, va + len) when op 0x48 may read it: 4-byte aligned DRAM
// (0x1_ or 0x4_ alias) entirely below bit 31. op 0x48 sign-extends bit 31 and crashes the
// camera on such addresses (the video ring, STAGE, the log ring), so those stay on op 0x75.
std::optional<uint64_t> uncached48(uint64_t va, size_t len);

}  // namespace s5

class S5Protocol {
 public:
  struct Options {
    // Normal op 0x75/0x76/0x48 timeout (trigger66 uses its own). A reply takes ~3 ms and the
    // Python dumpers use 80-150 ms; about 1 in 700 commands times out (RESEARCH_LOG_B24), so
    // this is what each of those costs before the queue is drained and the anchors checked.
    int timeout_ms = 500;
    int write_pace_us = 2000;  // inter-halfword write pacing (2 ms)
    int read_pace_us = 1000;   // inter-halfword read pacing (1 ms)
    bool verify_anchors = true;  // after timeout/error, drain queue & verify immutable model/FW anchors
    bool dram_reads_48 = true;   // read aligned DRAM below bit 31 with op 0x48 (4 B) instead of op 0x75 (2 B)
    std::function<void(std::chrono::milliseconds)> sleep;  // injectable for tests
  };
  explicit S5Protocol(std::unique_ptr<UsbPipe> pipe);
  S5Protocol(std::unique_ptr<UsbPipe> pipe, Options o);

  struct Reply {
    uint8_t cls = 0;
    std::vector<uint8_t> frame;
    bool csum_ok = false;
  };
  // One request/response, no retry (S5IIReadOnly.xfer).
  Result<Reply> xfer(uint8_t cls, uint8_t op, const std::vector<uint8_t>& operands);

  // With fbscan's retry policy (drain a stale packet, back off, give up on no-device).
  Result<uint16_t> read16_index(uint32_t index);
  Result<uint32_t> read32_48(uint64_t va);  // op 0x48 mode 3; refuses VAs with bit 31 set
  Status write16_index(uint32_t index, uint16_t value);
  Result<std::vector<uint8_t>> read_bytes75(uint64_t va, size_t len);
  // Like read_bytes75, 4 bytes per command: va must be s5::uncached48(va, len), len a multiple of 4.
  Result<std::vector<uint8_t>> read_bytes48(uint64_t va, size_t len);
  // A halfword that needed a retry is sent again after the resync and the block carries on;
  // callers read the block back (stage, commit program, cells) instead of rewriting it all.
  Status write_block(uint64_t va, const std::vector<uint8_t>& data,
                     const std::function<void(size_t done, size_t total)>& progress = {});

  // op 0x66 (fbscan.trigger): one try, its own reply timeout.
  Status trigger66(int timeout_ms);
  void pause(std::chrono::milliseconds d) { opt_.sleep(d); }
  void pace_write();
  void pace_read();
  bool monitoring() const { return monitor_model_ != 0; }
  void configure_monitor(const lb_body_t& body) {
    if (opt_.read_pace_us < int(body.monitor_us)) opt_.read_pace_us = int(body.monitor_us);
    opt_.dram_reads_48 = false;
    monitor_model_ = body.model;
    monitor_fw_ = body.firmware;
    pace_read();
  }

  const Options& options() const { return opt_; }
  UsbPipe& pipe() { return *pipe_; }
  uint64_t transfers() const { return transfers_; }
  uint64_t retries() const { return retries_; }

 private:
  Result<std::vector<uint8_t>> read_bulk_exact(size_t expected);
  bool check_anchors_once();
  void drain_and_wait(int attempt, int base_ms);

  std::unique_ptr<UsbPipe> pipe_;
  Options opt_;
  bool custom_sleep_ = false;
  uint16_t monitor_model_ = 0, monitor_fw_ = 0;
  uint64_t transfers_ = 0, retries_ = 0;
};

}  // namespace lb

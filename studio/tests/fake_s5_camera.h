// Test doubles for the native USB path: a byte-level S5 II service-mode camera.
#pragma once

#include <cstdio>
#include <deque>
#include <map>
#include <string>
#include <vector>

#include "core/catalog.h"
#include "core/mock_transport.h"
#include "core/s5_protocol.h"

namespace lbtest {

using lb::Result;
using lb::Status;

inline std::string to_hex(const std::vector<uint8_t>& v) {
  std::string s;
  char b[3];
  for (auto x : v) {
    std::snprintf(b, sizeof b, "%02x", x);
    s += b;
  }
  return s;
}

inline uint32_t rd32(const std::vector<uint8_t>& f, size_t o) {
  return uint32_t(f[o]) | uint32_t(f[o + 1]) << 8 | uint32_t(f[o + 2]) << 16 | uint32_t(f[o + 3]) << 24;
}
inline uint64_t rd64(const std::vector<uint8_t>& f, size_t o) { return rd32(f, o) | uint64_t(rd32(f, o + 4)) << 32; }

// Speaks the wire protocol and checks the host follows the ctrl/out/ctrl/in/ctrl/in order.
class FramePipe : public lb::UsbPipe {
 public:
  std::vector<std::string> log;  // "ctrl:N" / "out:<hex>"
  int protocol_errors = 0;
  int drop_replies = 0;      // lose the next N replies (host sees a timeout)
  int drop_reply_in = -1;    // lose the reply of the op this many ops from now (0 = the next one)
  int corrupt_replies = 0;   // send the next N replies with a bad checksum
  int late_replies = 0;      // next N ops time out, then inject stale 0xDEAD packets into IN FIFO
  int late_stale_pairs = 5;  // >3 pairs (10 packets) so a partial 3-packet drain would desync
  bool preserve_queue = false;
  bool unplugged = false;

  Status control(uint16_t w, int) override {
    if (unplugged) return lb::err("The camera was disconnected");
    log.push_back("ctrl:" + std::to_string(w));
    if (w == 0) expect_out_ = true;
    return {};
  }
  Status bulk_out(const std::vector<uint8_t>& f, int) override {
    if (unplugged) return lb::err("The camera was disconnected");
    log.push_back("out:" + to_hex(f));
    if (!expect_out_) ++protocol_errors;
    expect_out_ = false;
    if (!lb::s5::checksum_ok(f)) ++protocol_errors;
    if (!preserve_queue) q_.clear();
    std::vector<uint8_t> r(16, 0);
    r[0] = 0x08;
    r[2] = 0xFF;
    answer(f, r);
    unsigned sum = 0;
    for (int i = 1; i < 14; ++i) sum += r[i];
    r[14] = uint8_t(sum);
    if (late_replies > 0) {
      --late_replies;
      // Host times out on the first bulk_in, then late_stale_pairs stale replies arrive in the IN queue.
      std::vector<uint8_t> stale(16, 0);
      stale[0] = 0x08;
      stale[2] = 0xFF;
      stale[3] = 0x36;
      stale[4] = 0xAD;
      stale[5] = 0xDE;  // 0xDEAD
      unsigned ssum = 0;
      for (int i = 1; i < 14; ++i) ssum += stale[i];
      stale[14] = uint8_t(ssum);
      pending_late_.clear();
      for (int i = 0; i < late_stale_pairs; ++i) {
        pending_late_.push_back({0x08});
        pending_late_.push_back(stale);
      }
      return {};
    }
    if (drop_replies > 0) {
      --drop_replies;
      return {};
    }
    if (drop_reply_in >= 0 && drop_reply_in-- == 0) return {};
    if (corrupt_replies > 0) {
      --corrupt_replies;
      r[14] ^= 0x55;
    }
    q_.push_back({0x08});
    q_.push_back(r);
    return {};
  }
  Result<std::vector<uint8_t>> bulk_in(size_t max_len, int) override {
    if (unplugged) return lb::err("The camera was disconnected");
    if (q_.empty()) {
      if (!pending_late_.empty()) {
        q_.swap(pending_late_);
      }
      return lb::err("timeout (bulk in)");
    }
    auto v = q_.front();
    q_.pop_front();
    if (v.size() > max_len) ++protocol_errors;
    return v;
  }
  size_t max_packet() const override { return 512; }
  bool gone() const override { return unplugged; }
  std::string describe() const override { return "fake"; }

 protected:
  virtual void answer(const std::vector<uint8_t>& f, std::vector<uint8_t>& r) = 0;

 private:
  bool expect_out_ = false;
  std::deque<std::vector<uint8_t>> q_;
  std::deque<std::vector<uint8_t>> pending_late_;
};

// Same answers as the recording fake in tests/data/s5_reference.json (generated
// from the real s5ii_usb_check / s5ii_poke76 / s5ii_m5_fbscan Python code).
class ReferencePipe final : public FramePipe {
  void answer(const std::vector<uint8_t>& f, std::vector<uint8_t>& r) override {
    if (f[3] == 0x75) {
      uint32_t idx = rd32(f, 4);
      uint16_t v = uint16_t(idx * 7);
      r[3] = 0x36;
      r[4] = uint8_t(v);
      r[5] = uint8_t(v >> 8);
    } else if (f[3] == 0x48) {
      uint32_t v = uint32_t(rd64(f, 6) * 3);
      r[3] = 0x49;
      r[4] = 3;
      for (int i = 0; i < 4; ++i) r[5 + i] = uint8_t(v >> (8 * i));
    } else if (f[3] == 0x76) {
      r[3] = 0x01;
    }
  }
};

// A camera running Lightbulb OS: memory from MockLink, plus the firmware side of
// the RIG! mailbox, which (like the real poller) acts when seq changes.
class EmulatedCamera final : public FramePipe {
 public:
  EmulatedCamera() {
    // Seed all static FW 3.7 stock values from the catalog so real-camera stock verification
    // sees authentic FW 3.7 DRAM contents (including multi-cell patches like rec_cs6k).
    for (auto& p : lb::builtin_catalog().patches)
      for (auto& ch : p.choices)
        for (auto& op : ch.ops)
          if (op.stock) {
            for (int k = 0; k < op.count; ++k) {
              uint64_t a = op.addr + uint64_t(k) * op.effective_stride();
              if (lb::is16(op.kind)) (void)mem.write16(a, uint16_t(*op.stock));
              else (void)mem.write32(a, *op.stock);
            }
          }
    mem.clear_writes();
  }
  lb::MockLink mem;
  std::vector<uint32_t> rig_cmds;
  int32_t rig_rc = 0;
  std::vector<std::pair<uint64_t, uint16_t>> halfword_writes;

 private:
  static constexpr uint64_t MB = 0x1C8C0F100ull;
  uint32_t last_seq_ = 0;

  void answer(const std::vector<uint8_t>& f, std::vector<uint8_t>& r) override {
    if (f[3] == 0x75) {
      uint64_t va = lb::s5::CACHE_BASE + uint64_t(rd32(f, 4)) * 2;
      uint32_t w = *mem.read32(va & ~3ull);
      uint16_t v = uint16_t((va & 2) ? w >> 16 : w);
      r[3] = 0x36;
      r[4] = uint8_t(v);
      r[5] = uint8_t(v >> 8);
    } else if (f[3] == 0x48) {
      uint32_t v = *mem.read32(rd64(f, 6));
      r[3] = 0x49;
      r[4] = 3;
      for (int i = 0; i < 4; ++i) r[5 + i] = uint8_t(v >> (8 * i));
    } else if (f[3] == 0x76) {
      uint64_t va = lb::s5::CACHE_BASE + uint64_t(rd32(f, 4)) * 2;
      uint16_t v = uint16_t(f[8] | f[9] << 8);
      halfword_writes.emplace_back(va, v);
      uint64_t word = va & ~3ull;
      uint32_t w = *mem.read32(word);
      w = (va & 2) ? (w & 0x0000FFFF) | uint32_t(v) << 16 : (w & 0xFFFF0000) | v;
      (void)mem.write32(word, w);
      r[3] = 0x01;
      if (word == MB + 4 && w != last_seq_) {
        last_seq_ = w;
        rig_cmds.push_back(*mem.read32(MB + 0x0C));
        (void)mem.write32(MB + 0x18, uint32_t(rig_rc));
        (void)mem.write32(MB + 0x1C, 3);
        (void)mem.write32(MB + 0x20, 0x004B4F);  // "OK"
        (void)mem.write32(MB + 0x08, w);         // ack last
      }
    } else if (f[3] == 0x66) {
      (void)mem.run_op66();
      r[3] = 0x01;
    }
  }
};

// Plain memory, same answers as the recorder in tools/gen_boot_reference.py.
class MemPipe final : public FramePipe {
 public:
  std::map<uint64_t, uint32_t> mem;
  bool no_reply = false;

 private:
  uint32_t w32(uint64_t va) {
    if (va < 0x100000000ull) return uint32_t(va * 2654435761ull >> 7);
    auto it = mem.find(va);
    return it == mem.end() ? 0 : it->second;
  }
  void answer(const std::vector<uint8_t>& f, std::vector<uint8_t>& r) override {
    uint64_t va = lb::s5::CACHE_BASE + uint64_t(rd32(f, 4)) * 2;
    if (f[3] == 0x75) {
      uint32_t w = w32(va & ~3ull);
      uint16_t v = uint16_t((va & 2) ? w >> 16 : w);
      r[3] = 0x36; r[4] = uint8_t(v); r[5] = uint8_t(v >> 8);
    } else if (f[3] == 0x48) {
      uint32_t v = w32(rd64(f, 6));
      r[3] = 0x49; r[4] = 3;
      for (int i = 0; i < 4; ++i) r[5 + i] = uint8_t(v >> (8 * i));
    } else if (f[3] == 0x76) {
      uint32_t v = uint32_t(f[8] | f[9] << 8), &w = mem[va & ~3ull];
      w = (va & 2) ? (w & 0xFFFF) | v << 16 : (w & 0xFFFF0000u) | v;
      r[3] = 0x01;
    } else if (f[3] == 0x66) {
      r[3] = 0x01;
      if (no_reply) drop_replies = 1;
      if (w32(0x11FCF02BC)) mem[0x11FCF02C0] = 0x44444444;  // the loader ran
    }
  }
};

// Lets a long-lived fake be "reopened" by NativeUsbLink.
class PipeRef final : public lb::UsbPipe {
 public:
  explicit PipeRef(FramePipe& p) : p_(p) {}
  Status control(uint16_t w, int t) override { return p_.control(w, t); }
  Status bulk_out(const std::vector<uint8_t>& f, int t) override { return p_.bulk_out(f, t); }
  Result<std::vector<uint8_t>> bulk_in(size_t n, int t) override { return p_.bulk_in(n, t); }
  size_t max_packet() const override { return p_.max_packet(); }
  bool gone() const override { return p_.gone(); }
  std::string describe() const override { return p_.describe(); }

 private:
  FramePipe& p_;
};

}  // namespace lbtest

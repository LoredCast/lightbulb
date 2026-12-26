#include "core/s5_protocol.h"

#include <thread>
#include <utility>

#include "core/camera_consts.h"
#include "core/log.h"
#include "core/shutdown.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
#endif

namespace lb {

namespace s5 {

size_t class_len(uint8_t cls) {
  switch (cls) {
    case 0x08: return 16;
    case 0x01: return 1030;
    case 0x02: return 32774;
    case 0x03: return 8198;
    case 0x04: return 4102;
    case 0x05: return 106;
    case 0x10: return 262;
    default: return 16;
  }
}

std::vector<uint8_t> build_frame(uint8_t cls, uint8_t op, const std::vector<uint8_t>& operands) {
  size_t L = class_len(cls);
  std::vector<uint8_t> f(L, 0);
  f[0] = cls;
  f[1] = 0x00;
  f[2] = 0xFF;
  f[3] = op;
  for (size_t i = 0; i < operands.size() && 4 + i < L - 2; ++i) f[4 + i] = operands[i];
  unsigned sum = 0;
  for (size_t i = 1; i < L - 2; ++i) sum += f[i];
  f[L - 2] = uint8_t(sum & 0xFF);
  f[L - 1] = 0x00;
  return f;
}

bool checksum_ok(const std::vector<uint8_t>& r) {
  if (r.size() < 6 || r.back() != 0) return false;
  unsigned sum = 0;
  for (size_t i = 1; i + 2 < r.size(); ++i) sum += r[i];
  return r[r.size() - 2] == uint8_t(sum & 0xFF);
}

Result<uint32_t> index_from_va(uint64_t va) {
  if (va >= UNCACHED_BASE && va < UNCACHED_BASE + CACHE_BASE) va -= UNCACHED_DELTA;
  if (va < CACHE_BASE || va >= 2 * CACHE_BASE || (va & 1))
    return err("Address " + hex(va, 9) + " is not an even 0x1_/0x4_ DRAM address");
  return uint32_t((va - CACHE_BASE) / 2);
}

std::optional<uint64_t> uncached48(uint64_t va, size_t len) {
  if (va >= CACHE_BASE && va < 2 * CACHE_BASE) va += UNCACHED_DELTA;
  constexpr uint64_t kBit31 = UNCACHED_BASE + 0x8000'0000ull;  // first 0x4_ address with bit 31 set
  if (len == 0 || (va & 3) || va < UNCACHED_BASE || va >= kBit31 || len > kBit31 - va) return std::nullopt;
  return va;
}

}  // namespace s5

namespace {
void put_u32(std::vector<uint8_t>& v, uint32_t x) {
  for (int i = 0; i < 4; ++i) v.push_back(uint8_t(x >> (8 * i)));
}

// Waits about `us`. The pacing is 1-2 ms, but on Windows Sleep() (and so sleep_for) rounds up
// to the 15.6 ms system tick unless the process raised the timer resolution, which made every
// paced USB command ~5x slower there. A high-resolution waitable timer is exact.
void pause_us(int us) {
#ifdef _WIN32
  struct Timer {
    HANDLE h = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    ~Timer() { if (h) CloseHandle(h); }
  };
  thread_local Timer t;
  if (t.h) {
    LARGE_INTEGER due;
    due.QuadPart = -int64_t(us) * 10;  // relative, in 100 ns units
    if (SetWaitableTimer(t.h, &due, 0, nullptr, nullptr, FALSE) && WaitForSingleObject(t.h, INFINITE) == WAIT_OBJECT_0)
      return;
  }
  // Windows before 10 1803 has no high-resolution timer: spin instead of oversleeping.
  auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(us);
  while (std::chrono::steady_clock::now() < until) std::this_thread::yield();
#else
  std::this_thread::sleep_for(std::chrono::microseconds(us));
#endif
}
}  // namespace

S5Protocol::S5Protocol(std::unique_ptr<UsbPipe> pipe) : S5Protocol(std::move(pipe), Options{}) {}

S5Protocol::S5Protocol(std::unique_ptr<UsbPipe> pipe, Options o)
    : pipe_(std::move(pipe)), opt_(std::move(o)), custom_sleep_(bool(opt_.sleep)) {
  if (!opt_.sleep) opt_.sleep = [](std::chrono::milliseconds d) { std::this_thread::sleep_for(d); };
}

void S5Protocol::pace_write() {
  if (opt_.write_pace_us <= 0) return;
  if (custom_sleep_)
    opt_.sleep(std::chrono::ceil<std::chrono::milliseconds>(std::chrono::microseconds(opt_.write_pace_us)));
  else
    pause_us(opt_.write_pace_us);
}

void S5Protocol::pace_read() {
  if (opt_.read_pace_us <= 0) return;
  if (custom_sleep_)
    opt_.sleep(std::chrono::ceil<std::chrono::milliseconds>(std::chrono::microseconds(opt_.read_pace_us)));
  else
    pause_us(opt_.read_pace_us);
}

Result<std::vector<uint8_t>> S5Protocol::read_bulk_exact(size_t expected) {
  using namespace std::chrono;
  std::vector<uint8_t> buf;
  size_t mps = pipe_->max_packet();
  auto budget = milliseconds(std::max<int64_t>(3000, opt_.timeout_ms + int64_t(expected) / 50));
  auto deadline = steady_clock::now() + budget;
  while (buf.size() < expected && steady_clock::now() < deadline) {
    size_t rem = expected - buf.size();
    size_t req = ((rem + mps - 1) / mps) * mps;  // multiples of wMaxPacketSize avoid xHCI EOVERFLOW
    auto chunk = pipe_->bulk_in(req, opt_.timeout_ms);
    if (!chunk) return err(chunk.error());
    if (chunk->empty()) break;
    buf.insert(buf.end(), chunk->begin(), chunk->end());
    if (chunk->size() < mps) break;
  }
  return buf;
}

Result<S5Protocol::Reply> S5Protocol::xfer(uint8_t cls, uint8_t op, const std::vector<uint8_t>& operands) {
  if (stopping()) return err("Lightbulb Studio is closing");
  ++transfers_;
  auto frame = s5::build_frame(cls, op, operands);
  const int t = opt_.timeout_ms;
  LB_TRY(pipe_->control(0, t));
  LB_TRY(pipe_->bulk_out(frame, t));
  LB_TRY(pipe_->control(1, t));
  auto type = pipe_->bulk_in(pipe_->max_packet(), t);
  if (!type) return err(type.error());
  if (type->size() != 1) return err("Expected a 1-byte reply header, got " + std::to_string(type->size()) + " bytes");
  Reply r;
  r.cls = (*type)[0];
  LB_TRY(pipe_->control(1, t));
  auto body = read_bulk_exact(s5::class_len(r.cls));
  if (!body) return err(body.error());
  r.frame = std::move(*body);
  r.csum_ok = s5::checksum_ok(r.frame);
  return r;
}

bool S5Protocol::check_anchors_once() {
  auto read_anchor = [&](uint64_t va, uint16_t expected) -> bool {
    auto idx = s5::index_from_va(va);
    if (!idx) return false;
    std::vector<uint8_t> ops;
    put_u32(ops, *idx);
    auto r = xfer(0x08, s5::OP_READ16, ops);
    if (!r || !r->csum_ok || r->frame.size() < 6 || r->frame[3] != s5::OP_READ16_REPLY) return false;
    uint16_t got = uint16_t(r->frame[4] | r->frame[5] << 8);
    return got == expected;
  };
  if (monitor_model_) {
    if (!read_anchor(LB_MODEL_VA, monitor_model_)) return false;
    pace_read();
    bool ok = read_anchor(LB_FIRMWARE_VA, monitor_fw_);
    pace_read();
    return ok;
  }
  return read_anchor(fw::MODEL_VA, fw::MODEL_EXPECTED) && read_anchor(fw::FW_VA, fw::FW_LOW16_EXPECTED);
}

void S5Protocol::drain_and_wait(int attempt, int base_ms) {
  ++retries_;
  auto drain_queue = [&] {
    // Empty the entire USB IN queue until timeout/empty so late replies cannot shift future reads.
    for (int i = 0; i < 32 && !pipe_->gone() && !stopping(); ++i) {
      auto d = pipe_->bulk_in(pipe_->max_packet(), 20);
      if (!d || d->empty()) break;
    }
  };
  drain_queue();
  opt_.sleep(std::chrono::milliseconds(base_ms * (attempt + 1)));
  drain_queue();  // a reply that came in while waiting is not taken for the next one
  if (!opt_.verify_anchors || pipe_->gone() || stopping()) return;
  // Replies carry no address: prove stream alignment by reading two immutable firmware anchors.
  for (int k = 0; k < 3 && !pipe_->gone() && !stopping(); ++k) {
    if (check_anchors_once()) return;
    drain_queue();
    opt_.sleep(std::chrono::milliseconds(base_ms));
  }
}

Result<uint16_t> S5Protocol::read16_index(uint32_t index) {
  std::string last;
  for (int attempt = 0; attempt < 5; ++attempt) {
    std::vector<uint8_t> ops;
    put_u32(ops, index);
    auto r = xfer(0x08, s5::OP_READ16, ops);
    if (r && r->csum_ok && r->frame.size() >= 6 && r->frame[3] == s5::OP_READ16_REPLY)
      return uint16_t(r->frame[4] | r->frame[5] << 8);
    last = r ? "bad 0x75 reply at index " + hex(index) : r.error();
    if (pipe_->gone() || stopping()) break;
    drain_and_wait(attempt, 20);
  }
  return err("USB read failed at " + hex(s5::CACHE_BASE + uint64_t(index) * 2, 9) + ": " + last);
}

Result<uint32_t> S5Protocol::read32_48(uint64_t va) {
  if (va & 3) return err("op 0x48 needs a 4-byte aligned address");
  if ((va >> 31) & 1) return err("op 0x48 sign-extends bit 31; refusing " + hex(va, 9));
  std::vector<uint8_t> ops{0x00, 0x03};  // read, 64-bit VA, 32-bit load
  for (int i = 0; i < 8; ++i) ops.push_back(uint8_t(va >> (8 * i)));
  std::string last;
  for (int attempt = 0; attempt < 5; ++attempt) {
    auto r = xfer(0x08, s5::OP_READ32, ops);
    if (r && r->csum_ok && r->frame.size() >= 9 && r->frame[3] == s5::OP_READ32_REPLY && r->frame[4] == 0x03) {
      auto& f = r->frame;
      return uint32_t(f[5]) | uint32_t(f[6]) << 8 | uint32_t(f[7]) << 16 | uint32_t(f[8]) << 24;
    }
    last = r ? "bad 0x48 reply" : r.error();
    if (pipe_->gone() || stopping()) break;
    drain_and_wait(attempt, 20);
  }
  return err("USB read failed at " + hex(va, 9) + ": " + last);
}

Status S5Protocol::write16_index(uint32_t index, uint16_t value) {
  std::vector<uint8_t> ops;
  put_u32(ops, index);
  ops.push_back(uint8_t(value));
  ops.push_back(uint8_t(value >> 8));
  std::string last;
  // Retrying is safe: writing the same halfword twice is idempotent.
  for (int attempt = 0; attempt < 4; ++attempt) {
    auto r = xfer(0x08, s5::OP_WRITE16, ops);
    if (r && r->csum_ok && r->frame.size() >= 6 && r->frame[3] == s5::OP_WRITE16_REPLY) return {};
    last = r ? "unexpected 0x76 reply" : r.error();
    if (pipe_->gone() || stopping()) break;
    drain_and_wait(attempt, 50);
  }
  return err("USB write failed at " + hex(s5::CACHE_BASE + uint64_t(index) * 2, 9) + ": " + last);
}

Result<std::vector<uint8_t>> S5Protocol::read_bytes75(uint64_t va, size_t len) {
  auto base = s5::index_from_va(va);
  if (!base) return err(base.error());
  const size_t n_words = (len + 1) / 2;
  for (int pass = 0; pass < 3; ++pass) {
    uint64_t start_retries = retries_;
    std::vector<uint8_t> out;
    out.reserve(len + 1);
    bool clean = true;
    for (size_t i = 0; i < n_words; ++i) {
      auto w = read16_index(*base + uint32_t(i));
      if (!w) return err(w.error());
      out.push_back(uint8_t(*w));
      out.push_back(uint8_t(*w >> 8));
      if (i + 1 < n_words) pace_read();
      if (retries_ != start_retries && pass < 2) {
        // A timeout/resync happened mid-block: redo the entire block so no stale reply can slip in.
        clean = false;
        break;
      }
    }
    if (clean) {
      out.resize(len);
      return out;
    }
  }
  return err("USB block read could not complete cleanly at " + hex(va, 9));
}

Result<std::vector<uint8_t>> S5Protocol::read_bytes48(uint64_t va, size_t len) {
  // Callers pass the alias uncached48 returned; check again so no caller can send op 0x48 to a
  // bit-31 address (read32_48 refuses those too).
  if ((len & 3) || s5::uncached48(va, len) != va) return err("op 0x48 block read refused at " + hex(va, 9));
  const size_t n_words = len / 4;
  for (int pass = 0; pass < 3; ++pass) {
    uint64_t start_retries = retries_;
    std::vector<uint8_t> out;
    out.reserve(len);
    bool clean = true;
    for (size_t i = 0; i < n_words; ++i) {
      auto w = read32_48(va + 4 * i);
      if (!w) return err(w.error());
      for (int b = 0; b < 4; ++b) out.push_back(uint8_t(*w >> (8 * b)));
      if (i + 1 < n_words) pace_read();
      if (retries_ != start_retries && pass < 2) {
        // A timeout/resync happened mid-block: redo the entire block so no stale reply can slip in.
        clean = false;
        break;
      }
    }
    if (clean) return out;
  }
  return err("USB block read could not complete cleanly at " + hex(va, 9));
}

Status S5Protocol::trigger66(int timeout_ms) {
  int normal = std::exchange(opt_.timeout_ms, timeout_ms);
  Status s = [&]() -> Status {
    auto r = xfer(0x08, 0x66, {0x01});
    return r ? Status{} : err(r.error());
  }();
  opt_.timeout_ms = normal;
  return s;
}

Status S5Protocol::write_block(uint64_t va, const std::vector<uint8_t>& data,
                               const std::function<void(size_t done, size_t total)>& progress) {
  if (data.size() & 1) return err("write_block needs an even length");
  auto base = s5::index_from_va(va);
  if (!base) return err(base.error());
  // Writes are idempotent and every reply before a timeout was in step, so after a retry (queue
  // drained, anchors checked, halfword sent again) the block simply carries on. Starting over
  // from byte 0 made a timeout late in a 2 KiB stage upload cost the whole upload again.
  for (size_t off = 0; off < data.size(); off += 2) {
    LB_TRY(write16_index(*base + uint32_t(off / 2), uint16_t(data[off] | data[off + 1] << 8)));
    if (progress) progress(off + 2, data.size());
    pace_write();
  }
  return {};
}

}  // namespace lb

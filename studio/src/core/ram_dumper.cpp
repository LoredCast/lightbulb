#include "core/ram_dumper.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <thread>
#include <utility>

#include "core/log.h"
#include "core/ram_dump_payloads.h"
#include "core/shutdown.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif !defined(__ANDROID__)
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace lb {

namespace {

constexpr uint32_t kRdmpMagic = 0x504D4452u;
constexpr uint32_t kRdmpRunning = 0x52554E31u;
constexpr uint32_t kRdmpDone = 0x44444444u;
constexpr uint32_t kRdmpFlags = 0x3u;  // skip empty chunks + write manifest

constexpr uint32_t kChunk4M = 4u * 1024u * 1024u;
constexpr uint32_t kSeg1G = 1024u * 1024u * 1024u;

constexpr DumpProfileInfo kProfiles[] = {
    {"smoke", "Smoke (4 MiB)", "Quick 4 MiB verification at 0x10F926000", 0x10F926000ull, 0x00400000ull, kChunk4M,
     kSeg1G},
    {"rtos", "RTOS (280 MiB)", "EEPROM mirror, RTOS, app, GUI & postboot (0x10F800000 + 280 MiB)", 0x10F800000ull,
     0x11800000ull, kChunk4M, kSeg1G},
    {"full1g", "Full 1 GiB", "0x100000000..0x13FFFFFFF (skips empty 4 MiB holes)", 0x100000000ull, 0x40000000ull,
     kChunk4M, kSeg1G},
    {"full4g", "Full 4 GiB", "Entire 0x100000000..0x1FFFFFFFF (1 GiB FAT32 segments, skips holes)", 0x100000000ull,
     0x100000000ull, kChunk4M, kSeg1G},
};

void put_u16_le(uint8_t* p, uint16_t v) {
  p[0] = static_cast<uint8_t>(v & 0xFFu);
  p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

void put_u32_le(uint8_t* p, uint32_t v) {
  for (int i = 0; i < 4; ++i) p[i] = static_cast<uint8_t>((v >> (8 * i)) & 0xFFu);
}

void put_u64_le(uint8_t* p, uint64_t v) {
  for (int i = 0; i < 8; ++i) p[i] = static_cast<uint8_t>((v >> (8 * i)) & 0xFFu);
}

uint32_t get_u32_le(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}

uint64_t get_u64_le(const uint8_t* p) {
  uint64_t v = 0;
  for (int i = 0; i < 8; ++i) v |= static_cast<uint64_t>(p[i]) << (8 * i);
  return v;
}

std::string hex_u64(uint64_t v, int width = 0) {
  std::ostringstream s;
  s << "0x" << std::hex;
  if (width > 0) s << std::setw(width) << std::setfill('0');
  s << v;
  return s.str();
}

std::string fmt_mib(uint64_t bytes) {
  char buf[48];
  if (bytes >= (1024ull << 20))
    std::snprintf(buf, sizeof buf, "%.2f GiB", static_cast<double>(bytes) / static_cast<double>(1024ull << 20));
  else if (bytes >= (1ull << 20))
    std::snprintf(buf, sizeof buf, "%.1f MiB", static_cast<double>(bytes) / static_cast<double>(1ull << 20));
  else if (bytes >= 1024ull)
    std::snprintf(buf, sizeof buf, "%.1f KiB", static_cast<double>(bytes) / 1024.0);
  else
    std::snprintf(buf, sizeof buf, "%llu B", static_cast<unsigned long long>(bytes));
  return buf;
}

bool report_progress(const DumpProgress& cb, const std::string& msg, float frac) {
  if (stopping()) return false;
  return !cb || cb(msg, frac);
}

void default_sleep(std::chrono::milliseconds d) { std::this_thread::sleep_for(d); }

// ---------------------------------------------------------------------------
// S5 II / S5 IIX Service Mode USB specifications
// ---------------------------------------------------------------------------
struct ServiceSpec {
  const char* name;
  uint64_t model_va;
  uint16_t model_exp;
  uint64_t fw_va;
  uint16_t fw_exp;
  uint64_t ident18_va;
  uint16_t ident18_exp;
  uint64_t ident1a_va;
  uint16_t ident1a_exp;
  uint64_t cave_base;
  uint64_t cave_end;
  uint64_t params_va;
  uint64_t status_va;
  uint64_t handler_va;
  uint32_t handler_stock;
  uint32_t handler_next;
  uint32_t handler_branch;
  uint64_t dfs_open_va;
  uint32_t dfs_open_insn;
  uint64_t dfs_write_va;
  uint32_t dfs_write_insn;
  uint64_t dfs_close_va;
  uint32_t dfs_close_insn;
  uint64_t vol_tbl_va;
  std::span<const uint8_t> payload;
};

const ServiceSpec& service_spec(DumpCamera cam) {
  static const ServiceSpec kS5II = {
      "DC-S5 II (FW 3.7)",
      0x10F93601Cull, 0x0157u,
      0x10F936008ull, 0x0374u,
      0x10F936018ull, 0x2018u,
      0x10F93601Aull, 0x0210u,
      0x11FC16400ull, 0x11FC17000ull,
      0x11FC16F80ull, 0x11FC16FC0ull,
      0x11FCF02D0ull, 0xAA0003E4u, 0x39401001u, 0x17FC984Cu,
      0x11CF325D0ull, 0xD10943FFu,
      0x11CF32A40ull, 0xD10983FFu,
      0x11CF32750ull, 0xD108C3FFu,
      0x115D48A38ull,
      lb::dump_payloads::kS5IIPayload,
  };
  static const ServiceSpec kS5IIX = {
      "DC-S5 IIX (FW 2.7)",
      0x10F93601Cull, 0x0160u,
      0x10F936008ull, 0x0274u,
      0x10F936018ull, 0x2019u,
      0x10F93601Aull, 0x0210u,
      0x11FC16400ull, 0x11FC17000ull,
      0x11FC16F80ull, 0x11FC16FC0ull,
      0x11FCEFD50ull, 0xAA0003E4u, 0x39401001u, 0x17FC99ACu,
      0x11CF35F90ull, 0xD10943FFu,
      0x11CF36400ull, 0xD10983FFu,
      0x11CF36110ull, 0xD108C3FFu,
      0x115D48B78ull,
      lb::dump_payloads::kS5IIXPayload,
  };
  return cam == DumpCamera::S5II ? kS5II : kS5IIX;
}

bool service_write_allowed(const ServiceSpec& sp, uint64_t va, size_t len) {
  if (len == 0 || (va & 1u) != 0 || (len & 1u) != 0) return false;
  if (va >= sp.cave_base && va + len <= sp.cave_end) return true;
  if (va == sp.handler_va && len == 4) return true;
  return false;
}

Result<uint16_t> proto_read16(S5Protocol& proto, uint64_t va) {
  auto idx = s5::index_from_va(va);
  if (!idx) return err(idx.error());
  auto value = proto.read16_index(*idx);
  if (value) proto.pace_read();
  return value;
}

// The wire protocol transfers two bytes per request. Bound the amount of
// work repeated by read_bytes75 after a timeout, independently of SD file sizes.
Result<std::vector<uint8_t>> service_read(S5Protocol& proto, uint64_t va, size_t size) {
  constexpr size_t window = 1024;
  std::vector<uint8_t> bytes;
  bytes.reserve(size);
  while (bytes.size() < size) {
    auto part = proto.read_bytes75(va + bytes.size(), std::min(window, size - bytes.size()));
    if (!part) return err(part.error());
    bytes.insert(bytes.end(), part->begin(), part->end());
    proto.pace_read();  // also space the last reply from the next request
  }
  return bytes;
}

Result<uint32_t> proto_read32(S5Protocol& proto, uint64_t va) {
  auto b = service_read(proto, va, 4);
  if (!b) return err(b.error());
  return get_u32_le(b->data());
}

Result<uint64_t> proto_read64(S5Protocol& proto, uint64_t va) {
  auto b = service_read(proto, va, 8);
  if (!b) return err(b.error());
  return get_u64_le(b->data());
}

Status safe_service_write_block(S5Protocol& proto, const ServiceSpec& sp, uint64_t va,
                                const std::vector<uint8_t>& data,
                                const std::function<void(size_t, size_t)>& progress = {}) {
  if (!service_write_allowed(sp, va, data.size())) {
    return err("Refusing write outside allowed RAM cave/handler: " + hex_u64(va) + " (" +
               std::to_string(data.size()) + " B)");
  }
  return proto.write_block(va, data, progress);
}

Status safe_service_write32(S5Protocol& proto, const ServiceSpec& sp, uint64_t va, uint32_t val) {
  std::vector<uint8_t> b(4);
  put_u32_le(b.data(), val);
  return safe_service_write_block(proto, sp, va, b);
}

void drain_usb_in(UsbPipe& pipe, int max_reads = 24) {
  for (int i = 0; i < max_reads && !pipe.gone() && !stopping(); ++i) {
    auto r = pipe.bulk_in(pipe.max_packet(), 25);
    if (!r || r->empty()) break;
  }
}

bool resync_service_anchors(S5Protocol& proto, const ServiceSpec& sp,
                            const std::function<void(std::chrono::milliseconds)>& sleep_fn) {
  for (int attempt = 0; attempt < 4 && !proto.pipe().gone() && !stopping(); ++attempt) {
    auto m = proto_read16(proto, sp.model_va);
    auto f = proto_read16(proto, sp.fw_va);
    if (m && f && *m == sp.model_exp && *f == sp.fw_exp) return true;
    drain_usb_in(proto.pipe(), 16);
    sleep_fn(std::chrono::milliseconds(40 * (attempt + 1)));
  }
  return false;
}

// ---------------------------------------------------------------------------
// S9 Service Mode USB (04DA:2370) console selector helpers
// ---------------------------------------------------------------------------
constexpr uint16_t kS9SelectorAddr = 0x9340u;
constexpr uint8_t kS9Bank10 = 0x10u;
constexpr uint8_t kS9Bank11 = 0x11u;
constexpr size_t kS9BankBytes = 8192u;
constexpr size_t kS9SelectorOffset = 0x680u;
constexpr std::array<uint8_t, 10> kS9Fw21Tag = {0x10, 0x02, 0x25, 0x08, 0x14, 0x03, 0x8C, 0x13, 0x00, 0x00};

Result<std::vector<uint8_t>> s9_short_cmd(UsbPipe& pipe, uint8_t cmd, std::span<const uint8_t> payload,
                                          const std::function<void(std::chrono::milliseconds)>& sleep_fn,
                                          int timeout_ms = 5000) {
  std::vector<uint8_t> pkt(16, 0);
  pkt[0] = 0x08;
  pkt[1] = 0x00;
  pkt[2] = 0xFF;
  pkt[3] = cmd;
  for (size_t i = 0; i < payload.size() && i < 10; ++i) pkt[4 + i] = payload[i];
  unsigned sum = 0;
  for (size_t i = 1; i < 14; ++i) sum += pkt[i];
  pkt[14] = static_cast<uint8_t>(sum & 0xFFu);
  pkt[15] = 0x00;

  LB_TRY(pipe.control(0, timeout_ms));
  LB_TRY(pipe.bulk_out(pkt, timeout_ms));
  sleep_fn(std::chrono::milliseconds(100));
  LB_TRY(pipe.control(1, timeout_ms));
  auto r = pipe.bulk_in(pipe.max_packet(), timeout_ms);
  if (!r) return err(r.error());
  if (r->size() == 1 && (*r)[0] == 0x08) {
    LB_TRY(pipe.control(1, timeout_ms));
    r = pipe.bulk_in(pipe.max_packet(), timeout_ms);
    if (!r) return err(r.error());
  }
  if (r->size() < 16 || (*r)[3] != cmd || !s5::checksum_ok(*r)) {
    return err("Unexpected S9 USB reply for command " + hex_u64(cmd, 2));
  }
  return *r;
}

Result<std::vector<uint8_t>> s9_read_cfg_bank(UsbPipe& pipe, uint8_t bank, bool live, int timeout_ms = 5000) {
  std::vector<uint8_t> cbw(31, 0);
  cbw[0] = 'U';
  cbw[1] = 'S';
  cbw[2] = 'B';
  cbw[3] = 'C';
  cbw[4] = 0x00;
  cbw[5] = 0x01;
  cbw[6] = 0x02;
  cbw[7] = 0x03;
  put_u32_le(&cbw[8], static_cast<uint32_t>(kS9BankBytes));
  cbw[12] = 0x80;
  cbw[13] = 0x00;
  cbw[14] = 0x0A;
  cbw[15] = 0x3E;
  cbw[18] = bank;
  cbw[19] = live ? 1u : 0u;
  cbw[22] = 0x20;  // 0x2000 = 8192

  LB_TRY(pipe.control(0, timeout_ms));
  LB_TRY(pipe.bulk_out(cbw, timeout_ms));
  LB_TRY(pipe.control(1, timeout_ms));

  std::vector<uint8_t> data;
  data.reserve(kS9BankBytes);
  const size_t mps = std::max<size_t>(64, pipe.max_packet());
  while (data.size() < kS9BankBytes) {
    size_t rem = kS9BankBytes - data.size();
    size_t req = ((rem + mps - 1) / mps) * mps;
    auto chunk = pipe.bulk_in(req, timeout_ms);
    if (!chunk) return err(chunk.error());
    if (chunk->empty()) break;
    data.insert(data.end(), chunk->begin(), chunk->end());
    if (chunk->size() < mps) break;
  }
  if (data.size() < kS9BankBytes) {
    return err("Short S9 configuration bank read (" + std::to_string(data.size()) + " B)");
  }
  data.resize(kS9BankBytes);

  auto csw = pipe.bulk_in(mps, timeout_ms);
  if (!csw) return err(csw.error());
  if (csw->size() != 13 || std::memcmp(csw->data(), "USBS\x00\x01\x02\x03", 8) != 0) {
    return err("Invalid S9 USB CSW signature");
  }
  uint32_t residue = get_u32_le(&(*csw)[8]);
  uint8_t status = (*csw)[12];
  if ((residue != 0u && residue != kS9BankBytes) || status != 0u) {
    return err("S9 USB CSW reported error (status=" + std::to_string(status) +
               ", residue=" + std::to_string(residue) + ")");
  }
  return data;
}

// ---------------------------------------------------------------------------
// S9 USB CDC Serial Console protocol helpers
// ---------------------------------------------------------------------------
constexpr uint64_t kS9DiagSlotVa = 0x11F60B908ull;
constexpr uint64_t kS9DiagStockFn = 0x11C758BE0ull;
constexpr uint64_t kS9CpuIdFn = 0x10F97C420ull;
constexpr uint64_t kS9DcacheFlushFn = 0x11CEF5AF0ull;
constexpr uint64_t kS9IcacheInvalFn = 0x11CEF5C10ull;

constexpr uint32_t kInsnMrsMpidr = 0xD53800A0u;     // mrs x0, mpidr_el1
constexpr uint32_t kInsnPushLr = 0xF81F0FFEu;       // str x30, [sp, #-16]!

constexpr uint64_t kS9CodeVa = 0x11E5AA400ull;
constexpr uint64_t kS9CodeEnd = 0x11E5AB600ull;     // 4,608 B code budget
constexpr uint64_t kS9ParamsVa = 0x11E5AB600ull;
constexpr uint64_t kS9StatusVa = 0x11E5AB640ull;
constexpr uint64_t kS9ScratchEnd = 0x11E5AB680ull;

bool s9_eq_allowed(uint64_t va, uint64_t val) {
  if ((va & 7ull) != 0) return false;
  if (va >= kS9CodeVa && va + 8 <= kS9ScratchEnd) return true;
  if (va == kS9DiagSlotVa && (val == kS9CodeVa || val == kS9DiagStockFn)) return true;
  return false;
}

std::string trim_ws(std::string_view sv) {
  size_t b = 0;
  while (b < sv.size() && std::isspace(static_cast<unsigned char>(sv[b]))) ++b;
  size_t e = sv.size();
  while (e > b && std::isspace(static_cast<unsigned char>(sv[e - 1]))) --e;
  return std::string(sv.substr(b, e - b));
}

bool ends_with_prompt(const std::string& buf) {
  // Trim trailing spaces/tabs/NULs and check for '>' prompt at line start or after whitespace.
  size_t end = buf.size();
  while (end > 0 && (buf[end - 1] == ' ' || buf[end - 1] == '\t' || buf[end - 1] == '\0')) --end;
  if (end == 0 || buf[end - 1] != '>') return false;
  size_t line_start = buf.rfind('\n', end - 1);
  size_t cr_start = buf.rfind('\r', end - 1);
  if (cr_start != std::string::npos && (line_start == std::string::npos || cr_start > line_start)) {
    line_start = cr_start;
  }
  size_t pos = (line_start == std::string::npos) ? 0 : line_start + 1;
  std::string tail = trim_ws(std::string_view(buf).substr(pos, end - pos));
  // Prompt is ">" or "something>" without spaces in the prompt token.
  return !tail.empty() && tail.back() == '>' && tail.find(' ') == std::string::npos;
}

class S9ConsoleSession {
 public:
  explicit S9ConsoleSession(std::unique_ptr<SerialConsolePort> port) : port_(std::move(port)) {}

  Status sync_prompt(int timeout_ms = 5000) {
    // Drain any buffered boot noise first.
    (void)drain(100);
    for (int i = 0; i < 4; ++i) {
      LB_TRY(send_raw("\r"));
      auto r = read_until_prompt(timeout_ms / 2);
      if (r) return {};
    }
    return err("No command prompt on S9 serial console (" + port_->describe() +
               "). Make sure the console selector is enabled and the camera is connected in normal USB mode.");
  }

  Result<std::vector<std::string>> exec_lines(const std::string& cmd, int timeout_ms = 10000) {
    if (stopping()) return err("Cancelled");
    LB_TRY(send_raw(cmd + "\r"));
    auto raw = read_until_prompt(timeout_ms);
    if (!raw) return err("Console timeout on '" + cmd + "': " + raw.error());

    std::vector<std::string> lines;
    std::string cur;
    for (char ch : *raw) {
      if (ch == '\r' || ch == '\n') {
        if (!cur.empty()) {
          lines.push_back(cur);
          cur.clear();
        }
      } else if (ch != '\0') {
        cur.push_back(ch);
      }
    }
    if (!cur.empty()) lines.push_back(cur);

    // Strip echoed command line if first line matches cmd.
    if (!lines.empty() && trim_ws(lines.front()) == trim_ws(cmd)) {
      lines.erase(lines.begin());
    }
    // Strip trailing prompt line.
    if (!lines.empty()) {
      std::string last = trim_ws(lines.back());
      if (!last.empty() && last.back() == '>' && last.find(' ') == std::string::npos) {
        lines.pop_back();
      }
    }
    return lines;
  }

  Result<std::vector<uint8_t>> read_mem(uint64_t va, size_t len) {
    if (len == 0) return std::vector<uint8_t>{};
    std::vector<uint8_t> out(len, 0);
    std::vector<bool> have(len, false);

    uint64_t cur = va;
    uint64_t end = va + len;
    while (cur < end) {
      // Align start down to 16-byte row boundary so req_start <= last_line always holds.
      uint64_t req_start = cur & ~0xFull;
      uint64_t chunk_end = std::min<uint64_t>(end, req_start + 512ull);
      uint64_t last_line = (chunk_end - 1ull) & ~0xFull;
      char cmd[64];
      std::snprintf(cmd, sizeof cmd, "dq %llx %llx", static_cast<unsigned long long>(req_start),
                    static_cast<unsigned long long>(last_line));
      auto lines = exec_lines(cmd, 15000);
      if (!lines) return err(lines.error());

      for (const auto& line : *lines) {
        auto colon = line.find(':');
        if (colon == std::string::npos) continue;
        std::string addr_tok = trim_ws(std::string_view(line).substr(0, colon));
        if (addr_tok.empty()) continue;
        char* ep = nullptr;
        uint64_t row_va = std::strtoull(addr_tok.c_str(), &ep, 16);
        if (!ep || *ep != '\0') continue;

        std::istringstream iss(line.substr(colon + 1));
        std::string tok;
        uint64_t col_va = row_va;
        while (iss >> tok) {
          // Stop at ASCII column or non-hex token.
          if (tok.size() < 1 || tok.size() > 16) break;
          bool all_hex = std::all_of(tok.begin(), tok.end(),
                                     [](unsigned char c) { return std::isxdigit(c) != 0; });
          if (!all_hex) break;
          // Expect 64-bit hex words (16 hex digits, or hex value from dq).
          if (tok.size() < 8) break;
          uint64_t q = std::strtoull(tok.c_str(), nullptr, 16);
          for (int b = 0; b < 8; ++b) {
            uint64_t byte_va = col_va + static_cast<uint64_t>(b);
            if (byte_va >= va && byte_va < end) {
              size_t idx = static_cast<size_t>(byte_va - va);
              out[idx] = static_cast<uint8_t>((q >> (8 * b)) & 0xFFu);
              have[idx] = true;
            }
          }
          col_va += 8;
        }
      }
      cur = chunk_end;
    }

    for (size_t i = 0; i < len; ++i) {
      if (!have[i]) {
        return err("Incomplete dq readback at " + hex_u64(va + i));
      }
    }
    return out;
  }

  Result<uint64_t> read_u64(uint64_t va) {
    auto b = read_mem(va, 8);
    if (!b) return err(b.error());
    return get_u64_le(b->data());
  }

  Result<uint32_t> read_u32(uint64_t va) {
    auto b = read_mem(va, 4);
    if (!b) return err(b.error());
    return get_u32_le(b->data());
  }

  Status write_u64(uint64_t va, uint64_t val) {
    if (!s9_eq_allowed(va, val)) {
      return err("Refusing S9 eq write outside allowed scratch/slot: " + hex_u64(va) + " = " + hex_u64(val));
    }
    char cmd[64];
    std::snprintf(cmd, sizeof cmd, "eq %llx %llx", static_cast<unsigned long long>(va),
                  static_cast<unsigned long long>(val));
    auto r = exec_lines(cmd, 10000);
    if (!r) return err(r.error());
    return {};
  }

  Status write_mem(uint64_t va, const std::vector<uint8_t>& data,
                   const std::function<bool(size_t, size_t)>& cb = {}) {
    if ((va & 7ull) != 0 || (data.size() & 7u) != 0) {
      return err("S9 write_mem requires 8-byte aligned address and length");
    }
    for (size_t off = 0; off < data.size(); off += 8) {
      uint64_t q = get_u64_le(&data[off]);
      LB_TRY(write_u64(va + off, q));
      if (cb && !cb(off + 8, data.size())) return err("Cancelled");
    }
    return {};
  }

  Result<uint64_t> call_fn(uint64_t fn_va, std::optional<uint64_t> arg0 = std::nullopt, int timeout_ms = 15000) {
    char cmd[80];
    if (arg0) {
      std::snprintf(cmd, sizeof cmd, "call %llx %llx", static_cast<unsigned long long>(fn_va),
                    static_cast<unsigned long long>(*arg0));
    } else {
      std::snprintf(cmd, sizeof cmd, "call %llx", static_cast<unsigned long long>(fn_va));
    }
    auto lines = exec_lines(cmd, timeout_ms);
    if (!lines) return err(lines.error());

    // Look for "ret = 0x..." or "return = 0x..." or last hex token.
    for (auto it = lines->rbegin(); it != lines->rend(); ++it) {
      std::string low = *it;
      for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      auto eq = low.find('=');
      if (eq != std::string::npos) {
        std::string rhs = trim_ws(std::string_view(low).substr(eq + 1));
        if (rhs.rfind("0x", 0) == 0) rhs.erase(0, 2);
        auto sp = rhs.find_first_of(" \t,;)");
        if (sp != std::string::npos) rhs.resize(sp);
        if (!rhs.empty() && std::all_of(rhs.begin(), rhs.end(),
                                        [](unsigned char c) { return std::isxdigit(c) != 0; })) {
          return static_cast<uint64_t>(std::strtoull(rhs.c_str(), nullptr, 16));
        }
      }
    }
    // Some console builds omit a return value for void functions like cache flush.
    return 0ull;
  }

  Status sync_caches(bool require_same_cpu) {
    auto cpu_a = call_fn(kS9CpuIdFn);
    if (!cpu_a) return err(cpu_a.error());
    LB_TRY(call_fn(kS9DcacheFlushFn, 0ull));
    LB_TRY(call_fn(kS9IcacheInvalFn, 0ull));
    auto cpu_b = call_fn(kS9CpuIdFn);
    if (!cpu_b) return err(cpu_b.error());
    if (require_same_cpu && ((*cpu_a & 0xFFull) != (*cpu_b & 0xFFull))) {
      return err("CPU core migrated during cache sync (" + hex_u64(*cpu_a & 0xFFull) + " -> " +
                 hex_u64(*cpu_b & 0xFFull) + "); aborting cleanly before execution");
    }
    return {};
  }

  Result<int> run_diag_probe(int timeout_ms = 15000) {
    auto r1 = exec_lines("avio_lut_read_test", timeout_ms);
    if (!r1) return err(r1.error());
    auto r2 = exec_lines("echo LB_S9_STAT_${_STAT}", 5000);
    if (!r2) return err(r2.error());
    for (const auto& line : *r2) {
      const std::string tag = "LB_S9_STAT_";
      auto pos = line.find(tag);
      if (pos == std::string::npos) continue;
      std::string num = trim_ws(std::string_view(line).substr(pos + tag.size()));
      if (num.empty()) continue;
      char* ep = nullptr;
      long v = std::strtol(num.c_str(), &ep, 10);
      if (ep && ep != num.c_str()) return static_cast<int>(v);
    }
    return err("Could not parse _STAT after avio_lut_read_test");
  }

 private:
  Status send_raw(const std::string& s) {
    return port_->write_bytes({reinterpret_cast<const uint8_t*>(s.data()), s.size()});
  }

  Status drain(int timeout_ms) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
      auto r = port_->read_some(512, 20);
      if (!r || r->empty()) break;
    }
    return {};
  }

  Result<std::string> read_until_prompt(int timeout_ms) {
    std::string buf;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
      if (stopping()) return err("Cancelled");
      auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
      int wait_ms = static_cast<int>(std::clamp<long long>(rem.count(), 10, 250));
      auto chunk = port_->read_some(1024, wait_ms);
      if (!chunk) return err(chunk.error());
      if (!chunk->empty()) {
        buf.append(reinterpret_cast<const char*>(chunk->data()), chunk->size());
        if (ends_with_prompt(buf)) return buf;
      }
    }
    return err("Timed out waiting for console prompt");
  }

  std::unique_ptr<SerialConsolePort> port_;
};

Result<int> parse_ow_value(const std::vector<std::string>& lines) {
  for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
    std::string s = trim_ws(*it);
    if (s.empty()) continue;
    // Try key=val or colon or last token.
    size_t pos = s.find_last_of("=:");
    std::string tok = (pos != std::string::npos) ? trim_ws(std::string_view(s).substr(pos + 1)) : s;
    // Take first token after '=' or ':' (or last space-separated token).
    if (pos == std::string::npos) {
      auto sp = tok.find_last_of(" \t");
      if (sp != std::string::npos) tok = tok.substr(sp + 1);
    } else {
      auto sp = tok.find_first_of(" \t");
      if (sp != std::string::npos) tok.resize(sp);
    }
    if (tok.empty()) continue;
    char* ep = nullptr;
    int base = (tok.rfind("0x", 0) == 0 || tok.rfind("0X", 0) == 0) ? 16 : 10;
    long v = std::strtol(tok.c_str(), &ep, base);
    if (ep && *ep == '\0') return static_cast<int>(v);
  }
  return err("Could not parse read_ow output");
}

// ---------------------------------------------------------------------------
// Native OS serial port implementations
// ---------------------------------------------------------------------------
#if !defined(_WIN32) && !defined(__ANDROID__)
class PosixSerialPort final : public SerialConsolePort {
 public:
  PosixSerialPort(int fd, std::string path) : fd_(fd), path_(std::move(path)) {}
  ~PosixSerialPort() override {
    if (fd_ >= 0) ::close(fd_);
  }

  Status write_bytes(std::span<const uint8_t> data) override {
    size_t off = 0;
    while (off < data.size()) {
      struct pollfd pfd {};
      pfd.fd = fd_;
      pfd.events = POLLOUT;
      int pr = ::poll(&pfd, 1, 2000);
      if (pr < 0) {
        if (errno == EINTR) continue;
        return err("Serial poll write failed: " + std::string(std::strerror(errno)));
      }
      if (pr == 0) return err("Serial write timed out on " + path_);
      ssize_t n = ::write(fd_, data.data() + off, data.size() - off);
      if (n < 0) {
        if (errno == EINTR || errno == EAGAIN) continue;
        return err("Serial write failed on " + path_ + ": " + std::string(std::strerror(errno)));
      }
      off += static_cast<size_t>(n);
    }
    return {};
  }

  Result<std::vector<uint8_t>> read_some(size_t max_len, int timeout_ms) override {
    struct pollfd pfd {};
    pfd.fd = fd_;
    pfd.events = POLLIN;
    int pr = ::poll(&pfd, 1, timeout_ms);
    if (pr < 0) {
      if (errno == EINTR) return std::vector<uint8_t>{};
      return err("Serial poll read failed: " + std::string(std::strerror(errno)));
    }
    if (pr == 0) return std::vector<uint8_t>{};
    if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
      return err("Serial port disconnected: " + path_);
    }
    std::vector<uint8_t> buf(max_len);
    ssize_t n = ::read(fd_, buf.data(), buf.size());
    if (n < 0) {
      if (errno == EAGAIN || errno == EINTR) return std::vector<uint8_t>{};
      return err("Serial read failed on " + path_ + ": " + std::string(std::strerror(errno)));
    }
    buf.resize(static_cast<size_t>(n));
    return buf;
  }

  std::string describe() const override { return path_; }

 private:
  int fd_ = -1;
  std::string path_;
};
#elif defined(_WIN32)
class Win32SerialPort final : public SerialConsolePort {
 public:
  Win32SerialPort(HANDLE h, std::string path) : h_(h), path_(std::move(path)) {}
  ~Win32SerialPort() override {
    if (h_ != INVALID_HANDLE_VALUE) CloseHandle(h_);
  }

  Status write_bytes(std::span<const uint8_t> data) override {
    size_t off = 0;
    while (off < data.size()) {
      DWORD written = 0;
      if (!WriteFile(h_, data.data() + off, static_cast<DWORD>(data.size() - off), &written, nullptr)) {
        return err("Serial write failed on " + path_);
      }
      if (written == 0) return err("Serial write timed out on " + path_);
      off += written;
    }
    return {};
  }

  Result<std::vector<uint8_t>> read_some(size_t max_len, int timeout_ms) override {
    COMMTIMEOUTS ct{};
    ct.ReadIntervalTimeout = 10;
    ct.ReadTotalTimeoutConstant = static_cast<DWORD>(std::max(1, timeout_ms));
    ct.ReadTotalTimeoutMultiplier = 0;
    ct.WriteTotalTimeoutConstant = 2000;
    ct.WriteTotalTimeoutMultiplier = 0;
    SetCommTimeouts(h_, &ct);

    std::vector<uint8_t> buf(max_len);
    DWORD got = 0;
    if (!ReadFile(h_, buf.data(), static_cast<DWORD>(buf.size()), &got, nullptr)) {
      return err("Serial read failed on " + path_);
    }
    buf.resize(got);
    return buf;
  }

  std::string describe() const override { return path_; }

 private:
  HANDLE h_ = INVALID_HANDLE_VALUE;
  std::string path_;
};
#endif

}  // namespace

const char* dump_camera_name(DumpCamera cam) {
  switch (cam) {
    case DumpCamera::S5II: return "DC-S5 II (FW 3.7)";
    case DumpCamera::S5IIX: return "DC-S5 IIX (FW 2.7)";
    case DumpCamera::S9: return "DC-S9 (FW 2.1)";
  }
  return "Unknown";
}

const DumpProfileInfo& dump_profile_info(DumpProfile profile) {
  int idx = std::clamp(static_cast<int>(profile), 0, static_cast<int>(std::size(kProfiles)) - 1);
  return kProfiles[idx];
}

const char* dump_step_name(uint16_t step) {
  switch (step) {
    case 0: return "ok";
    case 1: return "open";
    case 2: return "write";
    case 3: return "close";
    case 4: return "manifest";
    case 5: return "bad_params";
    case 6: return "backend_init";
    case 7: return "no_pages";
    default: return "unknown";
  }
}

std::vector<uint8_t> pack_ram_dump_params(uint64_t start_va, uint64_t total_len, uint32_t chunk_size,
                                          uint32_t seg_max_bytes, const std::string& dir_prefix,
                                          const std::string& range_base) {
  std::vector<uint8_t> b(64, 0);
  put_u32_le(&b[0], kRdmpMagic);
  put_u32_le(&b[4], kRdmpFlags);
  put_u64_le(&b[8], start_va);
  put_u64_le(&b[16], total_len);
  put_u32_le(&b[24], chunk_size);
  put_u32_le(&b[28], seg_max_bytes);
  size_t dn = std::min<size_t>(dir_prefix.size(), 15);
  std::memcpy(&b[32], dir_prefix.data(), dn);
  size_t rn = std::min<size_t>(range_base.size(), 7);
  std::memcpy(&b[48], range_base.data(), rn);
  return b;
}

Result<RamDumpStatus> unpack_ram_dump_status(std::span<const uint8_t> data) {
  if (data.size() < 48) return err("RAM dump status block too short");
  RamDumpStatus st;
  st.done = get_u32_le(&data[0]);
  st.status = get_u32_le(&data[4]);
  st.bytes_written = get_u64_le(&data[8]);
  st.current_va = get_u64_le(&data[16]);
  st.chunks_written = get_u32_le(&data[24]);
  st.chunks_skipped = get_u32_le(&data[28]);
  st.hole_pages = get_u32_le(&data[32]);
  st.files_created = get_u32_le(&data[36]);
  st.last_fnv = get_u32_le(&data[40]);
  st.manifest_bytes = get_u32_le(&data[44]);
  return st;
}

std::vector<SerialPortInfo> list_serial_ports() {
  std::vector<SerialPortInfo> out;
#if defined(__linux__) && !defined(__ANDROID__)
  namespace fs = std::filesystem;
  std::error_code ec;
  for (const auto& entry : fs::directory_iterator("/dev", ec)) {
    std::string name = entry.path().filename().string();
    if (name.rfind("ttyACM", 0) != 0 && name.rfind("ttyUSB", 0) != 0) continue;
    SerialPortInfo info;
    info.path = "/dev/" + name;
    info.label = info.path;
    // Check USB vendor ID via sysfs so Panasonic CDC ports bubble to the top.
    fs::path vid_path = fs::path("/sys/class/tty") / name / "device" / ".." / "idVendor";
    std::ifstream vf(vid_path);
    std::string vid;
    if (vf >> vid) {
      for (char& c : vid) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      if (vid == "04da") {
        info.likely_camera = true;
        info.label += " (Panasonic)";
      }
    }
    out.push_back(std::move(info));
  }
  std::sort(out.begin(), out.end(), [](const SerialPortInfo& a, const SerialPortInfo& b) {
    if (a.likely_camera != b.likely_camera) return a.likely_camera > b.likely_camera;
    return a.path < b.path;
  });
#elif defined(__APPLE__)
  namespace fs = std::filesystem;
  std::error_code ec;
  for (const auto& entry : fs::directory_iterator("/dev", ec)) {
    std::string name = entry.path().filename().string();
    if (name.rfind("cu.usbmodem", 0) != 0 && name.rfind("cu.usbserial", 0) != 0) continue;
    SerialPortInfo info;
    info.path = "/dev/" + name;
    info.label = info.path;
    info.likely_camera = name.rfind("cu.usbmodem", 0) == 0;
    out.push_back(std::move(info));
  }
  std::sort(out.begin(), out.end(), [](const SerialPortInfo& a, const SerialPortInfo& b) { return a.path < b.path; });
#elif defined(_WIN32)
  HKEY hkey = nullptr;
  if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "HARDWARE\\DEVICEMAP\\SERIALCOMM", 0, KEY_READ, &hkey) == ERROR_SUCCESS) {
    char name[256];
    char val[256];
    for (DWORD idx = 0;; ++idx) {
      DWORD nlen = sizeof(name);
      DWORD vlen = sizeof(val);
      DWORD type = 0;
      LONG rc = RegEnumValueA(hkey, idx, name, &nlen, nullptr, &type, reinterpret_cast<LPBYTE>(val), &vlen);
      if (rc != ERROR_SUCCESS) break;
      if (type == REG_SZ && vlen > 0) {
        SerialPortInfo info;
        info.path = val;
        info.label = info.path + " (" + std::string(name) + ")";
        out.push_back(std::move(info));
      }
    }
    RegCloseKey(hkey);
  }
  std::sort(out.begin(), out.end(), [](const SerialPortInfo& a, const SerialPortInfo& b) { return a.path < b.path; });
#endif
  return out;
}

Result<std::unique_ptr<SerialConsolePort>> open_system_serial_port(const std::string& port_path, int baud) {
  if (port_path.empty()) return err("Select a serial port first.");
#if defined(__ANDROID__)
  (void)baud;
  return err("USB serial console dumping for DC-S9 requires desktop Lightbulb Studio (Linux, macOS, or Windows).");
#elif defined(_WIN32)
  std::string win_path = port_path.rfind("\\\\.\\", 0) == 0 ? port_path : ("\\\\.\\" + port_path);
  HANDLE h = CreateFileA(win_path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    return err("Could not open serial port " + port_path + " (check Device Manager and close other terminals).");
  }
  DCB dcb{};
  dcb.DCBlength = sizeof(dcb);
  if (!GetCommState(h, &dcb)) {
    CloseHandle(h);
    return err("GetCommState failed on " + port_path);
  }
  dcb.BaudRate = static_cast<DWORD>(baud);
  dcb.ByteSize = 8;
  dcb.Parity = NOPARITY;
  dcb.StopBits = ONESTOPBIT;
  dcb.fDtrControl = DTR_CONTROL_ENABLE;
  dcb.fRtsControl = RTS_CONTROL_ENABLE;
  dcb.fOutX = FALSE;
  dcb.fInX = FALSE;
  dcb.fOutxCtsFlow = FALSE;
  dcb.fOutxDsrFlow = FALSE;
  if (!SetCommState(h, &dcb)) {
    CloseHandle(h);
    return err("SetCommState failed on " + port_path);
  }
  PurgeComm(h, PURGE_RXCLEAR | PURGE_TXCLEAR);
  return std::unique_ptr<SerialConsolePort>(new Win32SerialPort(h, port_path));
#else
  int fd = ::open(port_path.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
  if (fd < 0) {
    return err("Could not open serial port " + port_path + ": " + std::string(std::strerror(errno)) +
               " (check permissions / dialout or uucp group).");
  }
  struct termios tio {};
  if (::tcgetattr(fd, &tio) != 0) {
    int e = errno;
    ::close(fd);
    return err("tcgetattr failed on " + port_path + ": " + std::string(std::strerror(e)));
  }
  cfmakeraw(&tio);
  tio.c_cflag |= (CLOCAL | CREAD);
  tio.c_cflag &= ~static_cast<tcflag_t>(CSIZE | PARENB | CSTOPB);
  tio.c_cflag |= CS8;
#ifdef CRTSCTS
  tio.c_cflag &= ~static_cast<tcflag_t>(CRTSCTS);
#endif
  speed_t spd = B115200;
  if (baud == 9600) spd = B9600;
  else if (baud == 57600) spd = B57600;
  cfsetispeed(&tio, spd);
  cfsetospeed(&tio, spd);
  tio.c_cc[VMIN] = 0;
  tio.c_cc[VTIME] = 0;
  if (::tcsetattr(fd, TCSANOW, &tio) != 0) {
    int e = errno;
    ::close(fd);
    return err("tcsetattr failed on " + port_path + ": " + std::string(std::strerror(e)));
  }
  int mctrl = 0;
  if (::ioctl(fd, TIOCMGET, &mctrl) == 0) {
    mctrl |= (TIOCM_DTR | TIOCM_RTS);
    (void)::ioctl(fd, TIOCMSET, &mctrl);
  }
  ::tcflush(fd, TCIOFLUSH);
  return std::unique_ptr<SerialConsolePort>(new PosixSerialPort(fd, port_path));
#endif
}

// ---------------------------------------------------------------------------
// S5 II / S5 IIX Service Mode USB whole-RAM-to-SD dumper
// ---------------------------------------------------------------------------
Result<RamDumpResult> run_service_ram_dump(std::unique_ptr<UsbPipe> pipe, DumpCamera cam, DumpProfile profile,
                                           const DumpProgress& progress, RamDumpOptions opt) {
  if (cam != DumpCamera::S5II && cam != DumpCamera::S5IIX) {
    return err("Service Mode RAM dumper supports DC-S5 II and DC-S5 IIX; use the S9 console path for DC-S9.");
  }
  if (!dump_profile_available(cam, profile)) {
    return err("Full 4 GiB RAM capture is disabled on DC-S5 IIX: TTBR0_EL1 blanket-maps 512 MiB blocks so the scan "
               "crosses unbacked/bus-firewalled regions above RTOS. Use Smoke (4 MiB) or RTOS (280 MiB) instead.");
  }
  if (!pipe) return err("No USB connection.");

  const ServiceSpec& sp = service_spec(cam);
  const DumpProfileInfo& prof = dump_profile_info(profile);
  auto sleep_fn = opt.sleep ? opt.sleep : std::function<void(std::chrono::milliseconds)>(default_sleep);

  S5Protocol::Options po;
  po.timeout_ms = 500;
  const bool iix = cam == DumpCamera::S5IIX;
  po.write_pace_us = opt.write_pace_us >= 0 ? opt.write_pace_us : (iix ? 8000 : 1500);
  po.read_pace_us = opt.read_pace_us >= 0 ? opt.read_pace_us : (iix ? 8000 : 800);
  po.verify_anchors = false;  // We verify per-model anchors explicitly (supports both S5 II & S5 IIX).
  po.dram_reads_48 = false;
  po.sleep = opt.sleep;  // leave native microsecond pacing active in production
  log_info(std::string(sp.name) + " USB pacing, read " + std::to_string(po.read_pace_us) +
           " us, write " + std::to_string(po.write_pace_us) + " us, read window 1024 B");
  S5Protocol proto(std::move(pipe), po);

  if (!report_progress(progress, std::string("Verifying ") + sp.name + " anchors...", 0.02f)) return err("Cancelled");

  auto model = proto_read16(proto, sp.model_va);
  if (!model) return err(model.error());
  auto fw = proto_read16(proto, sp.fw_va);
  if (!fw) return err(fw.error());
  auto id18 = proto_read16(proto, sp.ident18_va);
  if (!id18) return err(id18.error());
  auto id1a = proto_read16(proto, sp.ident1a_va);
  if (!id1a) return err(id1a.error());

  if (*model != sp.model_exp || *fw != sp.fw_exp || *id18 != sp.ident18_exp || *id1a != sp.ident1a_exp) {
    return err(std::string("Camera identity mismatch for ") + sp.name + ": got model=" + hex_u64(*model, 4) +
               " fw=" + hex_u64(*fw, 4) + " (expected model=" + hex_u64(sp.model_exp, 4) +
               " fw=" + hex_u64(sp.fw_exp, 4) + "). Zero bytes written.");
  }

  auto h0 = proto_read32(proto, sp.handler_va);
  if (!h0) return err(h0.error());
  auto h1 = proto_read32(proto, sp.handler_va + 4);
  if (!h1) return err(h1.error());
  if (*h0 != sp.handler_stock || *h1 != sp.handler_next) {
    return err("Unexpected op 0x66 handler bytes at " + hex_u64(sp.handler_va) + ": got " + hex_u64(*h0, 8) + "/" +
               hex_u64(*h1, 8) + ". Power-cycle camera before retrying. Zero bytes written.");
  }

  auto d_open = proto_read32(proto, sp.dfs_open_va);
  if (!d_open) return err(d_open.error());
  auto d_write = proto_read32(proto, sp.dfs_write_va);
  if (!d_write) return err(d_write.error());
  auto d_close = proto_read32(proto, sp.dfs_close_va);
  if (!d_close) return err(d_close.error());
  if (*d_open != sp.dfs_open_insn || *d_write != sp.dfs_write_insn || *d_close != sp.dfs_close_insn) {
    return err("DFS anchor opcode mismatch — refusing to stage payload. Zero bytes written.");
  }

  if (iix) {
    // FW 2.7 read and write wrappers have identical prologues. Check the
    // command inside the selected wrapper as well, before touching RAM.
    auto command = proto_read32(proto, sp.dfs_write_va + 0x14C);
    if (!command) return err(command.error());
    if (*command != 0x52800180u)  // mov w0, #12 (DFS_Write)
      return err("S5 IIX SD write command mismatch. No changes were made to camera RAM.");
  }

  auto vol = proto_read64(proto, sp.vol_tbl_va);
  if (!vol) return err(vol.error());
  if (*vol == 0ull) {
    return err("SD Slot 1 volume handle is NULL. Insert a formatted SD card in Slot 1 and retry.");
  }

  // Prepare 2-byte-aligned payload image.
  std::vector<uint8_t> payload(sp.payload.begin(), sp.payload.end());
  if (payload.size() & 1u) payload.push_back(0);
  if (sp.cave_base + payload.size() > sp.params_va) {
    return err("Embedded dump payload exceeds RAM cave budget.");
  }

  if (!report_progress(progress, "Checking unused RAM cave is clean...", 0.06f)) return err("Cancelled");
  auto cave_now = service_read(proto, sp.cave_base, payload.size());
  if (!cave_now) return err(cave_now.error());
  auto ctrl_now = service_read(proto, sp.params_va, static_cast<size_t>(sp.cave_end - sp.params_va));
  if (!ctrl_now) return err(ctrl_now.error());
  auto nonzero = [](const std::vector<uint8_t>& v) {
    return std::any_of(v.begin(), v.end(), [](uint8_t x) { return x != 0; });
  };
  if (nonzero(*cave_now) || nonzero(*ctrl_now)) {
    return err("Target RAM cave is not all-zero (previous session or Lightbulb OS active). Power-cycle camera into "
               "clean Service Mode and retry.");
  }

  // RAII cleanup guard: restores handler if still patched and wipes cave/params/status.
  bool handler_armed = false;
  bool cave_touched = false;
  bool cleanup_ok = true;
  bool may_be_running = false;
  auto cleanup = [&] {
    if (!handler_armed && !cave_touched) return;
    // A missing trigger reply or a cancelled host job does not stop camera-side I/O.
    // Never clear active RAM, or write again over a link we cannot identify.
    if (may_be_running || proto.pipe().gone() || !resync_service_anchors(proto, sp, sleep_fn)) {
      cleanup_ok = false;
      log_warn("RAM cleanup skipped. Wait for card activity to stop, then power-cycle before retrying.");
      return;
    }
    if (handler_armed) {
      auto cur = proto_read32(proto, sp.handler_va);
      if (!cur || (*cur != sp.handler_stock && *cur != sp.handler_branch)) {
        cleanup_ok = false;
        log_warn("Unexpected handler state. RAM left untouched. Power-cycle before retrying.");
        return;
      }
      if (*cur != sp.handler_stock) {
        (void)safe_service_write32(proto, sp, sp.handler_va, sp.handler_stock);
        auto chk = proto_read32(proto, sp.handler_va);
        if (!chk || *chk != sp.handler_stock) {
          cleanup_ok = false;
          log_warn("Could not confirm stock handler. Power-cycle before retrying.");
          return;
        }
      }
      handler_armed = false;
    }
    if (cave_touched) {
      std::vector<uint8_t> zeros_ctrl(static_cast<size_t>(sp.cave_end - sp.params_va), 0);
      if (!safe_service_write_block(proto, sp, sp.params_va, zeros_ctrl)) cleanup_ok = false;
      std::vector<uint8_t> zeros_code(payload.size(), 0);
      if (!safe_service_write_block(proto, sp, sp.cave_base, zeros_code)) cleanup_ok = false;
      cave_touched = false;
    }
  };
  struct ScopeGuard {
    std::function<void()> fn;
    ~ScopeGuard() {
      if (fn) fn();
    }
  } guard{cleanup};

  if (!report_progress(progress, "Staging AArch64 dumper into RAM cave...", 0.10f)) return err("Cancelled");
  cave_touched = true;
  LB_TRY(safe_service_write_block(proto, sp, sp.cave_base, payload, [&](size_t done, size_t total) {
    float f = 0.10f + 0.12f * (total ? static_cast<float>(done) / static_cast<float>(total) : 1.0f);
    (void)report_progress(progress, "Staging payload (" + std::to_string(done) + "/" + std::to_string(total) + " B)", f);
  }));

  if (!report_progress(progress, "Verifying staged payload readback...", 0.23f)) return err("Cancelled");
  auto rb = service_read(proto, sp.cave_base, payload.size());
  if (!rb) return err(rb.error());
  if (*rb != payload) {
    return err("Staged payload readback mismatch — aborting before arming trigger.");
  }

  auto params = pack_ram_dump_params(prof.start_va, prof.total_len, prof.chunk_size, prof.seg_max_bytes, "\\", "ram");
  std::vector<uint8_t> zero_status(64, 0);
  LB_TRY(safe_service_write_block(proto, sp, sp.params_va, params));
  LB_TRY(safe_service_write_block(proto, sp, sp.status_va, zero_status));
  auto params_rb = service_read(proto, sp.params_va, params.size());
  if (!params_rb) return err(params_rb.error());
  if (*params_rb != params) {
    return err("Dump parameter block readback mismatch.");
  }

  if (!report_progress(progress, "Arming one-shot trigger...", 0.27f)) return err("Cancelled");
  handler_armed = true;
  LB_TRY(safe_service_write32(proto, sp, sp.handler_va, sp.handler_branch));
  auto armed_rb = proto_read32(proto, sp.handler_va);
  if (!armed_rb) return err(armed_rb.error());
  if (*armed_rb != sp.handler_branch) {
    return err("Could not verify armed branch word at op 0x66 handler.");
  }

  if (!report_progress(progress, std::string("Running ") + prof.label + " dump to SD card...", 0.30f)) {
    return err("Cancelled");
  }

  // Fire op 0x66 STRICTLY ONCE. For large dumps (RTOS / 1G / 4G), the reply can arrive
  // after trigger_timeout_ms; never re-trigger — drain and poll status instead.
  may_be_running = true;
  Status trig = proto.trigger66(opt.trigger_timeout_ms);
  if (!trig) {
    log_info("op 0x66 trigger reply timed out or deferred (" + trig.error() + "); polling camera dump status...");
    drain_usb_in(proto.pipe(), 24);
  }
  proto.pace_read();  // leave a gap before the first status poll

  auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(std::max(10, opt.timeout_sec));
  RamDumpStatus last_st{};
  bool saw_done = false;
  while (std::chrono::steady_clock::now() < deadline) {
    if (stopping()) return err("Host stopped. Wait for card activity to stop, then power-cycle the camera.");
    auto raw_st = service_read(proto, sp.status_va, 64);
    if (raw_st) {
      auto parsed = unpack_ram_dump_status(*raw_st);
      if (parsed) {
        last_st = *parsed;
        if (last_st.done == kRdmpDone) {
          may_be_running = false;
          saw_done = true;
          break;
        }
        if (last_st.done == kRdmpRunning) {
          double done_span = last_st.current_va >= prof.start_va ? static_cast<double>(last_st.current_va - prof.start_va)
                                                                 : static_cast<double>(last_st.bytes_written);
          float frac = 0.30f + 0.65f * static_cast<float>(std::clamp(done_span / static_cast<double>(prof.total_len), 0.0, 1.0));
          std::string msg = "Dumping to SD: " + fmt_mib(last_st.bytes_written) + " written, " +
                            std::to_string(last_st.chunks_written) + " chunks (VA " + hex_u64(last_st.current_va) + ")";
          if (!report_progress(progress, msg, frac))
            return err("Host cancelled. Wait for card activity to stop, then power-cycle the camera.");
        }
      }
    } else if (proto.pipe().gone()) {
      return err("Camera disconnected during RAM dump.");
    } else {
      drain_usb_in(proto.pipe(), 8);
    }
    sleep_fn(std::chrono::milliseconds(std::max(10, opt.poll_interval_ms)));
  }

  if (!saw_done) {
    return err("RAM dump timed out waiting for completion (last done=" + hex_u64(last_st.done, 8) + ", VA=" +
               hex_u64(last_st.current_va) + "). Wait for card activity to stop, then power-cycle before retrying.");
  }
  // Report the camera result separately. Cleanup is the last operation the
  // host performs even when a prior file operation failed.
  std::string failure;
  if (!last_st.ok()) {
    failure = std::string("Camera SD dump failed at step ") + dump_step_name(last_st.step()) +
              " (rc=" + hex_u64(last_st.rc(), 4) + ", completed=" + fmt_mib(last_st.bytes_written) +
              ", chunks=" + std::to_string(last_st.chunks_written) +
              ", files=" + std::to_string(last_st.files_created) + ").";
    log_warn(failure);
  }
  const bool proceed = report_progress(progress, failure.empty() ? "Cleaning up RAM cave and verifying stock handler..."
                                                               : "Camera dump failed. Restoring camera state...", 0.96f);
  cleanup();
  guard.fn = {};
  if (!failure.empty()) {
    const std::string step = std::string("Camera SD dump failed at step ") + dump_step_name(last_st.step());
    (void)report_progress(progress, step, 0.99f);
    return err(failure + (cleanup_ok ? " Camera cleanup completed." :
                                        " Cleanup incomplete. Power-cycle before retrying."));
  }
  if (!proceed) return err(cleanup_ok ? "Cancelled" : "Cancelled. Cleanup incomplete. Power-cycle before retrying.");

  RamDumpResult res;
  res.camera = cam;
  res.profile = profile;
  res.status = last_st;
  res.cleaned_up = cleanup_ok;
  res.summary = std::string(sp.name) + " " + prof.label + ": wrote " + fmt_mib(last_st.bytes_written) + " in " +
                std::to_string(last_st.files_created) + " file(s) (" + std::to_string(last_st.chunks_written) +
                " chunks, " + std::to_string(last_st.chunks_skipped) + " skipped, " +
                std::to_string(last_st.hole_pages) + " hole pages) to SD card root (RTDMP.TXT).";
  if (!cleanup_ok) res.summary += " Warning: cleanup incomplete — power-cycle camera.";
  (void)report_progress(progress, "Done", 1.0f);
  return res;
}

// ---------------------------------------------------------------------------
// S9 Step 1: Service Mode USB volatile RAM console selector (0x9340)
// ---------------------------------------------------------------------------
Result<S9SelectorResult> s9_set_console_selector(std::unique_ptr<UsbPipe> pipe, bool enable,
                                                 const DumpProgress& progress,
                                                 std::function<void(std::chrono::milliseconds)> sleep) {
  if (!pipe) return err("No USB connection.");
  auto sleep_fn = sleep ? std::move(sleep) : std::function<void(std::chrono::milliseconds)>(default_sleep);

  if (!report_progress(progress, "Verifying DC-S9 (FW 2.1) identity over Service Mode USB...", 0.15f)) {
    return err("Cancelled");
  }
  auto r_id = s9_short_cmd(*pipe, 0x02, {}, sleep_fn);
  if (!r_id) return err(r_id.error());
  if (std::memcmp(&(*r_id)[4], "DSCD641", 7) != 0) {
    return err("Connected camera did not identify as DC-S9 (DSCD641). Zero bytes written.");
  }

  auto r_fw = s9_short_cmd(*pipe, 0x73, {}, sleep_fn);
  if (!r_fw) return err(r_fw.error());
  if (std::memcmp(&(*r_fw)[4], kS9Fw21Tag.data(), kS9Fw21Tag.size()) != 0) {
    return err("Connected DC-S9 firmware does not match verified FW 2.1. Zero bytes written.");
  }

  if (!report_progress(progress, "Reading live RAM & saved EEPROM snapshots...", 0.35f)) return err("Cancelled");
  auto live_before = s9_read_cfg_bank(*pipe, kS9Bank10, true);
  if (!live_before) return err(live_before.error());
  auto ee10_before = s9_read_cfg_bank(*pipe, kS9Bank10, false);
  if (!ee10_before) return err(ee10_before.error());
  auto ee11_before = s9_read_cfg_bank(*pipe, kS9Bank11, false);
  if (!ee11_before) return err(ee11_before.error());

  const uint8_t before_val = (*live_before)[kS9SelectorOffset];
  const uint8_t target_val = enable ? 1u : 0u;
  if (before_val > 1u) {
    return err("Unexpected selector byte at offset 0x680: " + hex_u64(before_val, 2) + ". Refusing to write.");
  }

  S9SelectorResult res;
  res.before_val = before_val;
  res.after_val = target_val;
  if (before_val == target_val) {
    res.summary = enable ? "DC-S9 console selector (0x9340) is already 1 in RAM. Reconnect in normal USB mode and open the serial port."
                         : "DC-S9 console selector (0x9340) is already 0 in RAM.";
    (void)report_progress(progress, "Done", 1.0f);
    return res;
  }

  if (!report_progress(progress, enable ? "Setting volatile RAM console selector 0x9340 = 1..."
                                        : "Resetting volatile RAM console selector 0x9340 = 0...",
                       0.60f)) {
    return err("Cancelled");
  }
  std::array<uint8_t, 5> wr_payload{};
  put_u16_le(&wr_payload[0], kS9SelectorAddr);
  put_u16_le(&wr_payload[2], target_val);
  wr_payload[4] = kS9Bank10;
  LB_TRY(s9_short_cmd(*pipe, 0x34, wr_payload, sleep_fn));

  if (!report_progress(progress, "Verifying RAM change & EEPROM untouched...", 0.85f)) return err("Cancelled");
  auto live_after = s9_read_cfg_bank(*pipe, kS9Bank10, true);
  if (!live_after) return err(live_after.error());
  auto ee10_after = s9_read_cfg_bank(*pipe, kS9Bank10, false);
  if (!ee10_after) return err(ee10_after.error());
  auto ee11_after = s9_read_cfg_bank(*pipe, kS9Bank11, false);
  if (!ee11_after) return err(ee11_after.error());

  if (*ee10_after != *ee10_before || *ee11_after != *ee11_before) {
    return err("SAFETY ABORT: saved EEPROM bank snapshot changed unexpectedly.");
  }
  std::vector<size_t> diffs;
  for (size_t i = 0; i < kS9BankBytes; ++i) {
    if ((*live_after)[i] != (*live_before)[i]) diffs.push_back(i);
  }
  if (diffs.size() != 1 || diffs[0] != kS9SelectorOffset || (*live_after)[kS9SelectorOffset] != target_val) {
    return err("Unexpected diff in live RAM bank after setting 0x9340.");
  }

  res.after_val = (*live_after)[kS9SelectorOffset];
  res.summary = enable
                    ? "Enabled DC-S9 volatile console selector (0x9340: 0 -> 1; EEPROM untouched). Now exit Service Mode "
                      "(keep camera powered), reconnect USB in normal mode, refresh serial ports, and start the dump."
                    : "Reset DC-S9 volatile console selector (0x9340: 1 -> 0; EEPROM untouched).";
  (void)report_progress(progress, "Done", 1.0f);
  return res;
}

// ---------------------------------------------------------------------------
// S9 Step 2: USB CDC Serial Console whole-RAM-to-SD dumper
// ---------------------------------------------------------------------------
Result<RamDumpResult> run_s9_console_ram_dump(std::unique_ptr<SerialConsolePort> port, DumpProfile profile,
                                              const DumpProgress& progress, RamDumpOptions opt) {
  if (!port) return err("No serial port.");
  const DumpProfileInfo& prof = dump_profile_info(profile);
  S9ConsoleSession con(std::move(port));

  if (!report_progress(progress, "Syncing DC-S9 serial console prompt...", 0.03f)) return err("Cancelled");
  LB_TRY(con.sync_prompt());

  if (!report_progress(progress, "Verifying DC-S9 FW 2.1 version...", 0.06f)) return err("Cancelled");
  auto ver_lines = con.exec_lines("version");
  if (!ver_lines) return err(ver_lines.error());
  std::string model_name, fw_ver;
  for (const auto& line : *ver_lines) {
    auto sep = line.find_first_of(":=");
    if (sep == std::string::npos) continue;
    std::string k = trim_ws(std::string_view(line).substr(0, sep));
    std::string v = trim_ws(std::string_view(line).substr(sep + 1));
    std::string kl = k;
    for (char& c : kl) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (kl == "modelname" || kl == "model") model_name = v;
    else if (kl == "version" || kl == "fw") fw_ver = v;
  }
  if (model_name != "DC-S9" || fw_ver != "0210") {
    return err("Expected DC-S9 version 0210 on serial console, got model='" + model_name + "' version='" + fw_ver +
               "'. Zero bytes written.");
  }

  // Immediately restore volatile selector 0x9340 -> 0 so the camera stays clean on exit.
  if (!report_progress(progress, "Restoring console selector 0x9340 -> 0...", 0.09f)) return err("Cancelled");
  auto ow_before_lines = con.exec_lines("read_ow 9340");
  if (!ow_before_lines) return err(ow_before_lines.error());
  auto ow_before = parse_ow_value(*ow_before_lines);
  if (!ow_before || (*ow_before != 0 && *ow_before != 1)) {
    return err("Unexpected read_ow 9340 value; refusing to continue.");
  }
  if (*ow_before == 1) {
    LB_TRY(con.exec_lines("write_ow 9340 0"));
    auto ow_after_lines = con.exec_lines("read_ow 9340");
    if (!ow_after_lines) return err(ow_after_lines.error());
    auto ow_after = parse_ow_value(*ow_after_lines);
    if (!ow_after || *ow_after != 0) {
      return err("Failed to restore selector 0x9340 to 0.");
    }
  }

  if (!report_progress(progress, "Verifying S9 callback slot & architectural anchors...", 0.13f)) return err("Cancelled");
  auto slot = con.read_u64(kS9DiagSlotVa);
  if (!slot) return err(slot.error());
  if (*slot != kS9DiagStockFn) {
    return err("Diagnostic callback slot " + hex_u64(kS9DiagSlotVa) + " is " + hex_u64(*slot) + " (expected stock " +
               hex_u64(kS9DiagStockFn) + "). Power-cycle camera before retrying.");
  }

  auto op_cpu = con.read_u32(kS9CpuIdFn);
  auto op_dc = con.read_u32(kS9DcacheFlushFn);
  auto op_ic = con.read_u32(kS9IcacheInvalFn);
  if (!op_cpu || !op_dc || !op_ic) return err("Failed to read S9 cache/CPU helper opcodes.");
  if (*op_cpu != kInsnMrsMpidr || *op_dc != kInsnPushLr || *op_ic != kInsnPushLr) {
    return err("S9 helper instruction anchor mismatch — refusing to touch RAM.");
  }

  auto stock_rc = con.run_diag_probe();
  if (!stock_rc || *stock_rc != -10) {
    return err("Stock avio_lut_read_test did not return -10 (got " +
               (stock_rc ? std::to_string(*stock_rc) : stock_rc.error()) + ").");
  }

  // Pad payload to 8-byte boundary for eq writes.
  std::vector<uint8_t> payload(std::begin(lb::dump_payloads::kS9Payload), std::end(lb::dump_payloads::kS9Payload));
  while (payload.size() & 7u) payload.push_back(0);
  if (kS9CodeVa + payload.size() > kS9CodeEnd) {
    return err("Embedded S9 dump payload exceeds scratch code budget.");
  }

  // Double-read backup of code & control scratch regions so rollback is exact.
  if (!report_progress(progress, "Backing up scratch RAM (double-read)...", 0.18f)) return err("Cancelled");
  auto bak_code_1 = con.read_mem(kS9CodeVa, payload.size());
  auto bak_code_2 = con.read_mem(kS9CodeVa, payload.size());
  auto bak_ctrl_1 = con.read_mem(kS9ParamsVa, 128);
  auto bak_ctrl_2 = con.read_mem(kS9ParamsVa, 128);
  if (!bak_code_1 || !bak_code_2 || !bak_ctrl_1 || !bak_ctrl_2) {
    return err("Failed to back up S9 scratch RAM.");
  }
  if (*bak_code_1 != *bak_code_2 || *bak_ctrl_1 != *bak_ctrl_2) {
    return err("S9 scratch RAM changed between two reads — not idle; refusing to overwrite.");
  }

  bool slot_patched = false;
  bool scratch_dirty = false;
  bool cleanup_ok = true;
  auto rollback = [&] {
    if (!slot_patched && !scratch_dirty) return;
    if (slot_patched) {
      if (!con.write_u64(kS9DiagSlotVa, kS9DiagStockFn)) cleanup_ok = false;
      slot_patched = false;
    }
    if (scratch_dirty) {
      if (!con.write_mem(kS9ParamsVa, *bak_ctrl_1)) cleanup_ok = false;
      if (!con.write_mem(kS9CodeVa, *bak_code_1)) cleanup_ok = false;
      scratch_dirty = false;
    }
    if (!con.sync_caches(false)) cleanup_ok = false;
    auto chk = con.run_diag_probe();
    if (!chk || *chk != -10) cleanup_ok = false;
  };
  struct ScopeGuard {
    std::function<void()> fn;
    ~ScopeGuard() {
      if (fn) fn();
    }
  } guard{rollback};

  if (!report_progress(progress, "Uploading S9 AArch64 dumper payload...", 0.25f)) return err("Cancelled");
  scratch_dirty = true;
  LB_TRY(con.write_mem(kS9CodeVa, payload, [&](size_t done, size_t total) {
    float f = 0.25f + 0.30f * (total ? static_cast<float>(done) / static_cast<float>(total) : 1.0f);
    return report_progress(progress, "Uploading S9 payload (" + std::to_string(done) + "/" + std::to_string(total) + " B)", f);
  }));

  auto params = pack_ram_dump_params(prof.start_va, prof.total_len, prof.chunk_size, prof.seg_max_bytes, "A:\\", "ram");
  std::vector<uint8_t> ctrl(128, 0);
  std::memcpy(ctrl.data(), params.data(), 64);
  LB_TRY(con.write_mem(kS9ParamsVa, ctrl));

  if (!report_progress(progress, "Verifying uploaded S9 payload & params...", 0.58f)) return err("Cancelled");
  auto rb_code = con.read_mem(kS9CodeVa, payload.size());
  auto rb_ctrl = con.read_mem(kS9ParamsVa, 128);
  if (!rb_code || *rb_code != payload || !rb_ctrl || *rb_ctrl != ctrl) {
    return err("S9 payload/params readback mismatch — rolling back.");
  }

  if (!report_progress(progress, "Flushing CPU caches (CPU-migration checked)...", 0.64f)) return err("Cancelled");
  LB_TRY(con.sync_caches(true));

  if (!report_progress(progress, std::string("Running ") + prof.label + " dump on DC-S9 to SD card...", 0.70f)) {
    return err("Cancelled");
  }
  slot_patched = true;
  LB_TRY(con.write_u64(kS9DiagSlotVa, kS9CodeVa));
  auto slot_chk = con.read_u64(kS9DiagSlotVa);
  if (!slot_chk || *slot_chk != kS9CodeVa) {
    return err("Could not verify S9 diagnostic callback slot patch — rolling back.");
  }

  // Execute payload synchronously via avio_lut_read_test with full dump timeout.
  int exec_timeout_ms = std::max(30000, opt.timeout_sec * 1000);
  auto exec_r = con.exec_lines("avio_lut_read_test", exec_timeout_ms);
  (void)con.sync_caches(false);

  auto st_bytes = con.read_mem(kS9StatusVa, 64);

  if (!report_progress(progress, "Restoring S9 scratch RAM & callback slot...", 0.92f)) {
    // Still run rollback cleanly.
    return err("Cancelled");
  }
  rollback();
  guard.fn = {};

  if (!exec_r) return err("S9 dump execution failed: " + exec_r.error());
  if (!st_bytes) return err("Could not read S9 dump status block: " + st_bytes.error());
  auto st = unpack_ram_dump_status(*st_bytes);
  if (!st) return err(st.error());

  if (!st->ok()) {
    return err(std::string("DC-S9 dumper failed at step ") + dump_step_name(st->step()) + " (rc=" +
               hex_u64(st->rc(), 4) + ", done=" + hex_u64(st->done, 8) + ", bytes=" + fmt_mib(st->bytes_written) + ").");
  }

  RamDumpResult res;
  res.camera = DumpCamera::S9;
  res.profile = profile;
  res.status = *st;
  res.cleaned_up = cleanup_ok;
  res.summary = std::string("DC-S9 (FW 2.1) ") + prof.label + ": wrote " + fmt_mib(st->bytes_written) + " in " +
                std::to_string(st->files_created) + " file(s) (" + std::to_string(st->chunks_written) + " chunks, " +
                std::to_string(st->chunks_skipped) + " skipped, " + std::to_string(st->hole_pages) +
                " hole pages) to SD card root (RTDMP.TXT). Selector 0x9340=0 and scratch RAM restored.";
  if (!cleanup_ok) res.summary += " Warning: rollback check failed — power-cycle camera.";
  (void)report_progress(progress, "Done", 1.0f);
  return res;
}

}  // namespace lb

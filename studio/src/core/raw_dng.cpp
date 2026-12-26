// Direct Internal Bayer RAW (S5RV v1) decoder, DaVinci Resolve CinemaDNG 1.4
// exporter, and user-friendly SD card write speed report parser.
#include "core/raw_dng.h"
#include "core/raw_master.h"
#include "core/raw_movies.h"
#include "core/card_io.h"
#include "core/lj92.h"
#include "core/rcm_v8.h"
#include "s5raw2_codec.h"
#include "s5rv_planes.h"
#include "s5rv_cadence.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <thread>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <tuple>
#include <unordered_map>
#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif
#ifdef __ANDROID__
#include "platform/platform_android.h"
#endif

#include "nlohmann/json.hpp"

namespace lb {

namespace fs = std::filesystem;

namespace {

constexpr uint32_t kS5rvFileMagic  = 0x56523553U;  // "S5RV"
constexpr uint32_t kS5rvFrameMagic = 0x52463553U;  // "S5FR"
constexpr uint32_t kS5rvEndMagic   = 0x4E453553U;  // "S5EN"
constexpr uint32_t kS5rvAudioMagic = 0x55413553U;  // "S5AU"

uint16_t rd_u16(const uint8_t* p) {
  return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
}
uint32_t rd_u32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}
uint64_t rd_u64(const uint8_t* p) {
  return static_cast<uint64_t>(rd_u32(p)) | (static_cast<uint64_t>(rd_u32(p + 4)) << 32);
}

void wr_u16(std::vector<uint8_t>& b, uint16_t v) {
  b.push_back(static_cast<uint8_t>(v & 0xFFU));
  b.push_back(static_cast<uint8_t>((v >> 8) & 0xFFU));
}
void wr_u32(std::vector<uint8_t>& b, uint32_t v) {
  b.push_back(static_cast<uint8_t>(v & 0xFFU));
  b.push_back(static_cast<uint8_t>((v >> 8) & 0xFFU));
  b.push_back(static_cast<uint8_t>((v >> 16) & 0xFFU));
  b.push_back(static_cast<uint8_t>((v >> 24) & 0xFFU));
}
void wr_i32(std::vector<uint8_t>& b, int32_t v) { wr_u32(b, static_cast<uint32_t>(v)); }

uint32_t crc32_iso(const uint8_t* data, size_t len) {
  static const auto tbl = [] {
    std::array<uint32_t, 256> t{};
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t c = i;
      for (int b = 0; b < 8; ++b) c = (c >> 1) ^ (0xEDB88320U & -(c & 1U));
      t[i] = c;
    }
    return t;
  }();
  uint32_t crc = 0xFFFFFFFFU;
  for (size_t i = 0; i < len; ++i) crc = tbl[(crc ^ data[i]) & 0xFFU] ^ (crc >> 8);
  return ~crc;
}

const std::array<uint16_t, 256>& lut_8to12() {
  static const auto t = [] {
    std::array<uint16_t, 256> lut{};
    lut.fill(4095);
    constexpr std::pair<uint32_t, uint32_t> segs[5] = {
        {64, 1}, {192, 2}, {448, 3}, {1472, 4}, {4096, 5}};
    uint32_t code = 0, pos = 0;
    for (auto [end, sh] : segs) {
      uint32_t step = 1U << sh;
      uint32_t n = (end - pos) >> sh;
      for (uint32_t i = 0; i < n; ++i) {
        uint32_t rec = pos + i * step + (step > 1 ? (step >> 1) : 0);
        lut[code + i] = static_cast<uint16_t>(std::min<uint32_t>(4095, rec));
      }
      code += n;
      pos = end;
    }
    return lut;
  }();
  return t;
}

const std::array<uint16_t, 128>& lut_7to12() {
  static const auto t = [] {
    std::array<uint16_t, 128> lut{};
    lut.fill(4095);
    constexpr std::pair<uint32_t, uint32_t> segs[5] = {
        {64, 2}, {256, 3}, {512, 4}, {1536, 5}, {4096, 6}};
    uint32_t code = 0, pos = 0;
    for (auto [end, sh] : segs) {
      uint32_t step = 1U << sh;
      uint32_t n = (end - pos) >> sh;
      for (uint32_t i = 0; i < n; ++i) {
        uint32_t rec = pos + i * step + (step > 1 ? (step >> 1) : 0);
        lut[code + i] = static_cast<uint16_t>(std::min<uint32_t>(4095, rec));
      }
      code += n;
      pos = end;
    }
    return lut;
  }();
  return t;
}

const std::array<uint16_t, 64>& lut_6to12() {
  static const auto t = [] {
    std::array<uint16_t, 64> lut{};
    lut.fill(4095);
    constexpr std::pair<uint32_t, uint32_t> segs[5] = {
        {64, 3}, {256, 4}, {512, 5}, {1536, 6}, {4096, 7}};
    uint32_t code = 0, pos = 0;
    for (auto [end, sh] : segs) {
      uint32_t step = 1U << sh;
      uint32_t n = (end - pos) >> sh;
      for (uint32_t i = 0; i < n; ++i) {
        uint32_t rec = pos + i * step + (step > 1 ? (step >> 1) : 0);
        lut[code + i] = static_cast<uint16_t>(std::min<uint32_t>(4095, rec));
      }
      code += n;
      pos = end;
    }
    return lut;
  }();
  return t;
}

const std::array<uint16_t, 512>& lut_9to12() {
  static const auto t = [] {
    std::array<uint16_t, 512> lut{};
    lut.fill(4095);
    constexpr std::pair<uint32_t, uint32_t> segs[5] = {
        {64, 0}, {192, 1}, {448, 2}, {960, 3}, {4096, 4}};
    uint32_t code = 0, pos = 0;
    for (auto [end, sh] : segs) {
      uint32_t step = 1U << sh;
      uint32_t n = (end - pos) >> sh;
      for (uint32_t i = 0; i < n; ++i) {
        uint32_t rec = pos + i * step + (step > 1 ? (step >> 1) : 0);
        lut[code + i] = static_cast<uint16_t>(std::min<uint32_t>(4095, rec));
      }
      code += n;
      pos = end;
    }
    return lut;
  }();
  return t;
}

const std::array<uint16_t, 1024>& lut_10to12() {
  static const auto t = [] {
    std::array<uint16_t, 1024> lut{};
    lut.fill(4095);
    constexpr std::pair<uint32_t, uint32_t> segs[4] = {
        {256, 0}, {640, 1}, {1664, 2}, {4096, 3}};
    uint32_t code = 0, pos = 0;
    for (auto [end, sh] : segs) {
      uint32_t step = 1U << sh;
      uint32_t n = (end - pos) >> sh;
      for (uint32_t i = 0; i < n; ++i) {
        uint32_t rec = pos + i * step + (step > 1 ? (step >> 1) : 0);
        lut[code + i] = static_cast<uint16_t>(std::min<uint32_t>(4095, rec));
      }
      code += n;
      pos = end;
    }
    return lut;
  }();
  return t;
}

const char* codec_name_str(uint8_t id) {
  switch (id) {
    case 0:  return "RAW16";
    case 1:  return "RAW12P";
    case 2:  return "LOSSLESS12";
    case 3:  return "LOG8_DPCM";
    case 4:  return "LOG9_DPCM";
    case 5:  return "LOG8_RAW";
    case 6:  return "HW12P";
    case 7:  return "LOG7_DPCM";
    case 8:  return "LOG6_DPCM";
    case 9:  return "LOSSLESS10";
    case 10: return "S5R2_LL12";
    case 11: return "S5R2_HQ";
    case 12: return "S5R2_STD";
    case 13: return "S5R2_CMP";
    case 14: return "S5R2_V30";
    case 15: return "LOG7_RAW";
    case 16: return "LOG6_RAW";
    case 17: return "LOG10_RAW";
    case 18: return "HW_RCM12";
    case 19: return "HW_RCM14";
    case 20: return "RCM Balanced";
    case 21: return "RCM Compact";
    case 22: return "RCM Fine";
    case 23: return "RCM Economy";
    default: return "UNKNOWN";
  }
}

const char* cfa_name_str(uint8_t cfa) {
  switch (cfa) {
    case 0: return "RGGB";
    case 1: return "GRBG";
    case 2: return "GBRG";
    case 3: return "BGGR";
    default: return "RGGB";
  }
}

std::array<uint8_t, 4> cfa_pattern_bytes(uint8_t cfa) {
  switch (cfa) {
    case 1: return {1, 0, 2, 1};  // GRBG
    case 2: return {1, 2, 0, 1};  // GBRG
    case 3: return {2, 1, 1, 0};  // BGGR
    default: return {0, 1, 1, 2}; // RGGB
  }
}

}  // namespace

// ---------------------------------------------------------------------------
// SD Card Speed Test Parser & Plain-English Rating
// ---------------------------------------------------------------------------
SdBenchReport parse_sdbench_text(const std::string& text) {
  SdBenchReport r;
  std::istringstream iss(text);
  std::string line;
  uint32_t best_stall = 0;
  double sweep_best = 0.0;
  uint32_t sweep_best_kib = 0;

  while (std::getline(iss, line)) {
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
    if (line.empty()) continue;
    if (line == "# END_SDBENCH") break;
    if (line[0] == '#') continue;

    if (line.rfind("SWEEP ", 0) == 0) {
      std::istringstream ls(line);
      std::string tag, lbl;
      uint32_t cb = 0, bytes = 0, tot_ms = 0, min_ms = 0, avg_ms = 0, max_ms = 0;
      double mbps = 0.0;
      int rc = -1;
      if (ls >> tag >> lbl >> cb >> bytes >> tot_ms >> mbps >> min_ms >> avg_ms >> max_ms >> rc) {
        SdBenchSweep sw;
        sw.label = lbl;
        sw.chunk_bytes = cb;
        sw.mbps = mbps;
        sw.min_ms = min_ms;
        sw.avg_ms = avg_ms;
        sw.max_ms = max_ms;
        sw.rc = rc;
        r.sweeps.push_back(sw);
        if (rc == 0 && mbps >= sweep_best) {
          sweep_best = mbps;
          sweep_best_kib = cb / 1024U;
          best_stall = max_ms;
        }
      }
      continue;
    }

    auto eq = line.find('=');
    if (eq == std::string::npos) continue;
    std::string k = line.substr(0, eq);
    std::string v = line.substr(eq + 1);
    if (k == "SCHEMA") r.schema = v;
    else if (k == "SUSTAINED_MBPS") {
      try { r.best_mbps = std::stod(v); } catch (...) {}
    } else if (k == "BEST_CHUNK_KIB") {
      try { r.best_chunk_kib = static_cast<uint32_t>(std::stoul(v)); } catch (...) {}
    } else if (k == "MAX_CHUNK_MS") {
      try { r.max_stall_ms = static_cast<uint32_t>(std::stoul(v)); } catch (...) {}
    } else if (k == "SUSTAINED_64M_MBPS") {
      try { r.sustained_64m_mbps = std::stod(v); r.has_64m_endurance = (r.sustained_64m_mbps > 0.0); } catch (...) {}
    } else if (k == "SUSTAINED_TAIL_MBPS") {
      try { r.sustained_tail_mbps = std::stod(v); } catch (...) {}
    } else if (k == "SUSTAINED_MIN_CHUNK_MBPS") {
      try { r.sustained_min_chunk_mbps = std::stod(v); } catch (...) {}
    } else if (k == "SUSTAINED_MAX_MS") {
      try { r.sustained_max_ms = static_cast<uint32_t>(std::stoul(v)); } catch (...) {}
    }
  }

  if (r.best_mbps <= 0.0 && sweep_best > 0.0) {
    r.best_mbps = sweep_best;
    r.best_chunk_kib = sweep_best_kib;
  }
  if (r.has_64m_endurance && r.sustained_tail_mbps > 0.0 && sweep_best > 0.0) {
    r.slc_drop_detected = (sweep_best > r.sustained_tail_mbps * 1.18);
  }
  if (r.sustained_max_ms > r.max_stall_ms) r.max_stall_ms = r.sustained_max_ms;
  if (r.max_stall_ms == 0 && best_stall > 0) r.max_stall_ms = best_stall;
  r.exists = (r.best_mbps > 0.0 || !r.sweeps.empty());
  if (!r.exists) return r;

  // Stall health: for a 4 MiB write, > 350 ms means card is stuttering below ~11 MB/s
  r.stalls_ok = (r.max_stall_ms == 0 || r.max_stall_ms <= 350);

  if (r.best_mbps >= 105.0) {
    r.grade = SdCardGrade::ExcellentV90;
    r.grade_badge = "Excellent (V90+)";
    r.headline = "Card is fast enough for continuous 3K and 2K RAW video";
    r.advice = "Your card passed with high headroom. Continuous 2K Lossless and 3K Log-RAW are both supported.";
  } else if (r.best_mbps >= 50.0) {
    r.grade = SdCardGrade::GreatV60;
    r.grade_badge = "Great (V60+)";
    r.headline = "Card is ready for continuous 3K Lossy & 2K Lossless RAW";
    r.advice = "Great sustained speed. Use STREAM mode for 3K LOG6/LOG7 or 2K Lossless, and BURST for 3K HW12P.";
  } else if (r.best_mbps >= 32.0) {
    r.grade = SdCardGrade::GoodV30;
    r.grade_badge = "Good (V30 OK)";
    r.headline = "Card is OK for continuous 1080p / 2K / 3K Scope Lossy RAW + 3K bursts";
    r.advice = "Solid V30 speed with 4 MiB writes! Use 1080p or 2.39:1 Scope with LOG7 (5:1) / LOG6 (6:1) for smooth 24p.";
  } else if (r.best_mbps >= 20.0) {
    r.grade = SdCardGrade::FairBasic;
    r.grade_badge = "Fair (Basic)";
    r.headline = "Card can record 1080p / 2K Compact Lossy RAW and DDR bursts";
    r.advice = "Use 1080p or 2K 2.39:1 Scope with LOG6 (6:1) for continuous clips, or BURST mode for full Open Gate.";
  } else {
    r.grade = SdCardGrade::TooSlow;
    r.grade_badge = "Too slow";
    r.headline = "Card is too slow for continuous RAW streaming";
    r.advice = "DDR BURST mode still works on any card, or switch to a UHS-I V30 / UHS-II V60+ card for continuous RAW.";
  }
  if (r.slc_drop_detected) {
    r.advice += " Note: SLC cache drop detected during 64 MiB endurance test — rating uses honest post-cache speed.";
  }

  r.modes = {
      {"1080p LOG6 6:1 / LOG7 5:1 24p (17-21 MB/s)",    21.0, r.best_mbps >= 21.0},
      {"2K Open Gate LOG6 6:1 / LOG7 5:1 24p (22-27 MB/s)", 27.0, r.best_mbps >= 27.0},
      {"3K 2.39:1 Scope LOG6 6:1 24p (30 MB/s)",        30.0, r.best_mbps >= 30.0},
      {"3K 2.39:1 Scope LOG7 5:1 24p (37 MB/s)",        37.0, r.best_mbps >= 37.0},
      {"2K Open Gate Lossless 12-bit 24p (49 MB/s)",    49.0, r.best_mbps >= 49.0},
      {"3K Open Gate LOG6 / LOG7 24p (48-59 MB/s)",     59.0, r.best_mbps >= 59.0},
  };
  return r;
}

std::optional<SdBenchReport> read_sd_bench(const fs::path& sd_root) {
  if (auto* b = card_backend(sd_root)) {
    for (const char* rel : {"DATA/SDBENCH.TXT", "SDBENCH.TXT"}) {
      fs::path p = sd_root / rel;
      if (auto bytes = b->read(p.generic_string(), 64 * 1024)) {
        std::string txt(bytes->begin(), bytes->end());
        auto rep = parse_sdbench_text(txt);
        if (rep.exists) {
          rep.path = p;
          return rep;
        }
      }
    }
    return std::nullopt;
  }
  std::error_code ec;
  fs::path p = sd_root / "DATA" / "SDBENCH.TXT";
  if (!fs::is_regular_file(p, ec)) {
    p = sd_root / "SDBENCH.TXT";
    if (!fs::is_regular_file(p, ec)) return std::nullopt;
  }
  auto txt = read_text_file(p, 64 * 1024);
  if (!txt) return std::nullopt;
  auto rep = parse_sdbench_text(*txt);
  if (!rep.exists) return std::nullopt;
  rep.path = p;
  return rep;
}

// ---------------------------------------------------------------------------
// S5RV v1 Inspection & Native C++ Decoder (all 7 codecs)
// ---------------------------------------------------------------------------
std::pair<int32_t, int32_t> snap_cinema_fps(double fps) {
  if (fps <= 0.1) return {24, 1};
  constexpr std::pair<int32_t, int32_t> kStd[] = {
      {24000, 1001}, {24, 1}, {25, 1}, {30000, 1001},
      {30, 1}, {48, 1}, {50, 1}, {60000, 1001}, {60, 1}};
  std::pair<int32_t, int32_t> best = kStd[1];
  double best_err = 1e9;
  for (auto nd : kStd) {
    double v = static_cast<double>(nd.first) / static_cast<double>(nd.second);
    double e = std::abs(fps - v) / v;
    if (e < best_err) {
      best_err = e;
      best = nd;
    }
  }
  if (best_err <= 0.03) return best;
  return {std::max<int32_t>(1, static_cast<int32_t>(std::llround(fps * 1000.0))), 1000};
}

namespace {

class StreamReader final : public RawFileReader {
 public:
  explicit StreamReader(const fs::path& p) : f_(p, std::ios::binary | std::ios::ate) {
    if (f_) size_ = static_cast<uint64_t>(f_.tellg());
  }
  bool ok() const { return static_cast<bool>(f_); }
  uint64_t size() const override { return size_; }
  bool read_at(uint64_t off, void* dst, size_t n) override {
    if (off + n > size_) return false;
    f_.clear();
    f_.seekg(static_cast<std::streamoff>(off));
    return static_cast<bool>(f_.read(static_cast<char*>(dst), static_cast<std::streamsize>(n)));
  }

 private:
  std::ifstream f_;
  uint64_t size_ = 0;
};

#ifndef _WIN32
class FdReader final : public RawFileReader {
 public:
  FdReader(int fd, uint64_t size) : fd_(fd), size_(size) {}
  ~FdReader() override { ::close(fd_); }
  uint64_t size() const override { return size_; }
  bool read_at(uint64_t off, void* dst, size_t n) override {
    if (off + n > size_) return false;
    auto* p = static_cast<char*>(dst);
    while (n > 0) {
      ssize_t got = ::pread(fd_, p, n, static_cast<off_t>(off));
      if (got <= 0) return false;
      p += got;
      off += static_cast<uint64_t>(got);
      n -= static_cast<size_t>(got);
    }
    return true;
  }

 private:
  int fd_;
  uint64_t size_;
};
#endif

// Small text file next to a clip (normal folder or card backend).
std::optional<std::string> read_side_text(const fs::path& p, size_t max_bytes) {
  if (auto* b = card_backend(p)) {
    auto r = b->read(p.generic_string(), max_bytes);
    if (!r) return std::nullopt;
    return std::string(r->begin(), r->end());
  }
  std::error_code ec;
  if (!fs::is_regular_file(p, ec)) return std::nullopt;
  auto t = read_text_file(p, max_bytes);
  if (!t) return std::nullopt;
  return *t;
}

bool side_file_exists(const fs::path& p) {
  if (auto* b = card_backend(p)) {
    auto e = b->stat(p.generic_string());
    return e.exists && !e.dir;
  }
  std::error_code ec;
  return fs::is_regular_file(p, ec);
}

struct ClipWalk {
  RawClipInfo info;
  std::vector<RawFrameEntry> frames;
  std::vector<RawAudioChunk> audio;
  uint64_t total_payload = 0;
  double sum_enc_us = 0.0;
  uint32_t max_enc_us = 0;
};

static void resolve_clip_tap(RawClipInfo& info, const std::string* sidecar_txt) {
  uint8_t tid = static_cast<uint8_t>((info.file_flags & kS5rvFlagTapMask) >> kS5rvFlagTapShift);
  if (tid == 0 && sidecar_txt && !sidecar_txt->empty()) {
    if (sidecar_txt->find("TAP=SEN_6K3K") != std::string::npos) tid = 3;
    else if (sidecar_txt->find("TAP=SEN_1X1") != std::string::npos) tid = 2;
    else if (sidecar_txt->find("TAP=SRO0_BIN") != std::string::npos) tid = 1;
  }
  if (tid == 0) {
    // Deterministic fallback for older clips without header tap flags or local .TXT sidecar:
    // SEN 1x1 full readout is >=5000px wide; SEN 6K->3K oversampled is 2976px wide; SRO0 binned is 2984px wide.
    if (info.width >= 5000U) tid = 2;
    else if (info.width == 2976U) tid = 3;
    else if (info.width == 1920U && info.bits_in == 12U) tid = 2;
    else tid = 1;
  }
  info.tap_id = tid;
  switch (tid) {
    case 3:
      info.tap_name  = "6K -> 3K Oversampled";
      info.tap_short = "6K->3K";
      break;
    case 2:
      info.tap_name  = (info.width < 3000U) ? "1x1 Center Crop" : "6K Full Readout";
      info.tap_short = (info.width < 3000U) ? "1x1 Crop" : "6K 1x1";
      break;
    default:
      info.tap_name  = "3K Binned";
      info.tap_short = "3K Bin";
      break;
  }
}

// One pass over the record headers of a clip (never reads frame payloads):
// frames, S5AU audio chunks and the footer. keep_frames=false only counts frames.
Result<ClipWalk> walk_clip(const fs::path& clip_path, bool keep_frames,
                           const std::function<bool()>& interrupted = {}) {
  auto rd = RawFileReader::open(clip_path);
  if (!rd) return err(rd.error());
  RawFileReader& f = **rd;
  const uint64_t fsz = f.size();
  if (fsz < 64) return err("File smaller than 64-byte S5RV header");

  uint8_t hdr[64];
  if (!f.read_at(0, hdr, 64)) return err("Could not read S5RV header");
  uint32_t magic = rd_u32(hdr);
  uint16_t ver = rd_u16(hdr + 4);
  uint16_t hsz = rd_u16(hdr + 6);
  if (magic != kS5rvFileMagic || ver != 1 || hsz != 64) return err("Not an S5RV v1 RAW video clip");
  if (crc32_iso(hdr, 60) != rd_u32(hdr + 60)) return err("S5RV file header CRC mismatch");

  ClipWalk w;
  auto& info = w.info;
  info.path        = clip_path;
  info.name        = display_file_name(clip_path.filename().string());
  info.stem        = info.name.substr(0, info.name.rfind('.'));
  info.file_bytes  = fsz;
  if (is_raw_master(clip_path)) {
    std::error_code ec;
    auto stored = fs::file_size(clip_path, ec);
    if (!ec) info.file_bytes = stored;
  }
  info.width       = rd_u32(hdr + 8);
  info.height      = rd_u32(hdr + 12);
  info.bits_in     = rd_u16(hdr + 16);
  info.black_level = rd_u16(hdr + 18);
  info.cfa_phase   = hdr[20];
  info.codec_id    = hdr[21];
  info.rec_mode    = hdr[22];
  info.crop_id     = hdr[23];
  info.cntvct_hz   = rd_u32(hdr + 24);
  info.file_flags  = rd_u32(hdr + 36);
  if (info.cntvct_hz == 0) info.cntvct_hz = 24000000U;
  uint32_t hdr_fps_num = rd_u32(hdr + 48);
  uint32_t hdr_fps_den = rd_u32(hdr + 52);
  uint32_t hdr_smeta   = rd_u32(hdr + 56);
  if (hdr_smeta != 0U) {
    info.sensor_hz   = static_cast<double>(hdr_smeta & 0x00FFFFFFU) / 100.0;
    info.segment_idx = static_cast<uint8_t>((hdr_smeta >> 24) & 0xFFU);
  }
  info.codec_name  = codec_name_str(info.codec_id);
  if (info.codec_id == 6 && (info.file_flags & S5RV_FLAG_SEN_PLANES)) info.codec_name = "HW12P · Dual plane";
  info.cfa_name    = cfa_name_str(info.cfa_phase);
  info.mode_name   = (info.rec_mode == 1) ? "BURST" : "STREAM";
  resolve_clip_tap(info, nullptr);

  // Older clips: matching audio sidecar (RAWnnn.WAV / RAWnnn.wav) beside the clip.
  {
    fs::path w1 = clip_path; w1.replace_extension(".WAV");
    fs::path w2 = clip_path; w2.replace_extension(".wav");
    if (side_file_exists(w1)) info.audio_wav_path = w1;
    else if (side_file_exists(w2)) info.audio_wav_path = w2;
  }

  uint64_t pos = 64;
  s5rv_cadence_t cadence{};
  uint64_t first_ticks = 0, last_ticks = 0, prev_ticks = 0;
  uint8_t rec[32];
  while (pos + 32 <= fsz) {
    if (interrupted && interrupted()) return err("Clip scan interrupted");
    if (!f.read_at(pos, rec, 32)) {
      info.truncated = true;
      break;
    }
    uint32_t m = rd_u32(rec);
    if (m == kS5rvEndMagic) {
      if (crc32_iso(rec, 28) == rd_u32(rec + 28)) {
        info.has_footer = true;
        info.dropped = rd_u32(rec + 24);
      }
      break;
    }
    if ((m != kS5rvFrameMagic && m != kS5rvAudioMagic) || crc32_iso(rec, 28) != rd_u32(rec + 28)) {
      info.truncated = true;
      break;
    }
    uint32_t plen = rd_u32(rec + 16);
    if (pos + 32 + plen > fsz) {
      info.truncated = true;
      break;
    }
    if (m == kS5rvAudioMagic) {
      RawAudioChunk ac;
      ac.payload_offset = pos + 32;
      ac.payload_bytes  = plen & ~3U;
      ac.first_sample   = rd_u32(rec + 20);
      ac.flags          = rd_u16(rec + 26);
      if (!info.audio_in_clip) {
        info.audio_in_clip      = true;
        info.audio_start_ticks  = rd_u64(rec + 8);
        info.audio_block_frames = rd_u16(rec + 24);
        info.audio_first_sample = ac.first_sample;
      }
      info.audio_chunks++;
      if (ac.flags & 1U) info.audio_gaps++;
      info.audio_end_sample = std::max<uint64_t>(info.audio_end_sample, uint64_t(ac.first_sample) + ac.payload_bytes / 4U);
      w.audio.push_back(ac);
      pos += 32 + plen;
      continue;
    }
    uint64_t ticks = rd_u64(rec + 8);
    if (info.frame_count == 0) first_ticks = ticks;
    else s5rv_cadence_add(&cadence, ticks - prev_ticks, info.cntvct_hz);
    last_ticks = ticks;
    info.frame_count++;
    const auto flags = rd_u16(rec + 26);
    if (flags & 0x0F00U) info.auto_quality = true;
    if (s5rv_frame_codec(info, flags) == S5RV_CODEC_S5R2_LL12) ++info.ll12_frames;
    if (keep_frames) {
      RawFrameEntry fe;
      fe.seq            = rd_u32(rec + 4);
      fe.ticks          = ticks;
      fe.payload_bytes  = plen;
      fe.payload_crc32  = rd_u32(rec + 20);
      fe.encode_us      = rd_u16(rec + 24);
      fe.flags          = rd_u16(rec + 26);
      fe.payload_offset = pos + 32;
      if (!w.frames.empty() && fe.ticks > prev_ticks) {
        fe.dt_ms = static_cast<float>(static_cast<double>(fe.ticks - prev_ticks) * 1000.0 /
                                      static_cast<double>(info.cntvct_hz));
      }
      w.total_payload += fe.payload_bytes;
      w.sum_enc_us += static_cast<double>(fe.encode_us);
      w.max_enc_us = std::max<uint32_t>(w.max_enc_us, fe.encode_us);
      w.frames.push_back(fe);
    }
    prev_ticks = ticks;
    pos += 32 + plen;
  }
  if (info.truncated && is_raw_master(clip_path)) return err("Damaged RAW master record");
  std::sort(w.audio.begin(), w.audio.end(),
            [](const RawAudioChunk& a, const RawAudioChunk& b) { return a.first_sample < b.first_sample; });

  if (info.codec_id == S5RV_CODEC_S5R2_LL12 && info.auto_quality) {
    info.codec_name = "AUTO " + std::to_string(info.ll12_frames) + "/" +
                      std::to_string(info.frame_count) + " LL12";
  }
  if (info.frame_count >= 2 && last_ticks > first_ticks) {
    double dt = static_cast<double>(last_ticks - first_ticks) / static_cast<double>(info.cntvct_hz);
    if (dt > 0.0) info.fps_measured = static_cast<double>(info.frame_count - 1) / dt;
  }
  if (s5rv_cadence_resolve(&cadence, info.cntvct_hz, &hdr_fps_num, &hdr_fps_den))
    info.sensor_hz = static_cast<double>(hdr_fps_num) / hdr_fps_den;
  if (hdr_fps_num > 0 && hdr_fps_den > 0) {
    info.fps_num = static_cast<int32_t>(hdr_fps_num);
    info.fps_den = static_cast<int32_t>(hdr_fps_den);
  } else {
    auto [fn, fd] = snap_cinema_fps(info.fps_measured);
    info.fps_num = fn;
    info.fps_den = fd;
  }
  return w;
}

}  // namespace

static Result<std::unique_ptr<RawFileReader>> open_physical(const fs::path& p) {
#ifdef __ANDROID__
  {
    std::string ps = p.generic_string();
    if (ps.rfind("content://", 0) == 0) {
      int fd = platform::android_open_content_fd(ps);
      if (fd < 0) return err("Could not open selected Android file");
      struct stat fs_st {};
      uint64_t size = 0;
      if (::fstat(fd, &fs_st) == 0 && fs_st.st_size > 0) size = static_cast<uint64_t>(fs_st.st_size);
      return std::unique_ptr<RawFileReader>(std::make_unique<FdReader>(fd, size));
    }
  }
#endif
  if (auto* b = card_backend(p)) {
#ifndef _WIN32
    auto st = b->stat(p.generic_string());
    int fd = b->open_read_fd(p.generic_string());
    if (fd < 0) return err("Could not open " + p.filename().string() + " on the card");
    struct stat fs_st {};
    uint64_t size = st.size;
    if (::fstat(fd, &fs_st) == 0 && fs_st.st_size > 0) size = static_cast<uint64_t>(fs_st.st_size);
    return std::unique_ptr<RawFileReader>(std::make_unique<FdReader>(fd, size));
#else
    (void)b;
    return err("Card backends are not supported here");
#endif
  }
  auto r = std::make_unique<StreamReader>(p);
  if (!r->ok()) return err("Could not open " + p.string());
  return std::unique_ptr<RawFileReader>(std::move(r));
}

uint32_t raw_crc32(const uint8_t* p, size_t n) { return crc32_iso(p, n); }

Result<std::unique_ptr<RawFileReader>> RawFileReader::open(const fs::path& p) {
  auto file = open_physical(p);
  if (!file || !is_raw_master(p)) return file;
  return open_raw_master(std::move(*file));
}

Result<RawClipInfo> inspect_s5rv_clip(const fs::path& clip_path) {
  auto w = walk_clip(clip_path, false);
  if (!w) return err(w.error());
  return std::move(w->info);
}

double raw_audio_sample_at_ticks(const RawClipInfo& info, uint64_t ticks) {
  double hz = info.cntvct_hz ? static_cast<double>(info.cntvct_hz) : 24e6;
  double dt = (static_cast<double>(ticks) - static_cast<double>(info.audio_start_ticks)) / hz;
  return dt * kRawAudioRate + info.audio_block_frames;
}

bool read_clip_audio(const RawClipDetail& clip, RawFileReader& reader, int64_t first, size_t n, int16_t* out_lr) {
  std::fill(out_lr, out_lr + n * 2, int16_t{0});
  if (clip.audio.empty() || n == 0) return true;
  const int64_t last = first + static_cast<int64_t>(n);
  // First chunk that could overlap: the last one starting at or before `first`.
  auto it = std::upper_bound(clip.audio.begin(), clip.audio.end(), first,
                             [](int64_t v, const RawAudioChunk& c) { return v < static_cast<int64_t>(c.first_sample); });
  if (it != clip.audio.begin()) --it;
  std::vector<uint8_t> buf;
  for (; it != clip.audio.end() && static_cast<int64_t>(it->first_sample) < last; ++it) {
    int64_t c0 = it->first_sample, c1 = c0 + it->payload_bytes / 4;
    int64_t a = std::max(first, c0), b = std::min(last, c1);
    if (b <= a) continue;
    buf.resize(static_cast<size_t>(b - a) * 4);
    if (!reader.read_at(it->payload_offset + static_cast<uint64_t>(a - c0) * 4, buf.data(), buf.size())) return false;
    int16_t* dst = out_lr + (a - first) * 2;
    for (size_t i = 0; i < static_cast<size_t>(b - a) * 2; ++i)
      dst[i] = static_cast<int16_t>(rd_u16(buf.data() + i * 2));
  }
  return true;
}

Status write_wav_s16(const fs::path& path, const int16_t* samples, size_t frames, uint16_t channels, uint32_t rate) {
  std::vector<uint8_t> h;
  uint32_t data_bytes = static_cast<uint32_t>(frames * channels * 2);
  auto u32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) h.push_back(uint8_t(v >> (8 * i))); };
  auto u16 = [&](uint16_t v) { h.push_back(uint8_t(v)); h.push_back(uint8_t(v >> 8)); };
  h.insert(h.end(), {'R', 'I', 'F', 'F'}); u32(36 + data_bytes);
  h.insert(h.end(), {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '}); u32(16); u16(1); u16(channels);
  u32(rate); u32(rate * channels * 2); u16(uint16_t(channels * 2)); u16(16);
  h.insert(h.end(), {'d', 'a', 't', 'a'}); u32(data_bytes);
  std::vector<uint8_t> all(h);
  all.reserve(h.size() + data_bytes);
  for (size_t i = 0; i < frames * channels; ++i) {
    uint16_t v = static_cast<uint16_t>(samples[i]);
    all.push_back(uint8_t(v));
    all.push_back(uint8_t(v >> 8));
  }
  if (auto* b = card_backend(path)) return b->write(path.generic_string(), all);
  std::ofstream fo(path, std::ios::binary | std::ios::trunc);
  if (!fo) return err("Could not create " + path.string());
  fo.write(reinterpret_cast<const char*>(all.data()), static_cast<std::streamsize>(all.size()));
  if (!fo) return err("Write failed for " + path.string());
  return {};
}

namespace {
struct CachedClipMeta {
  uint64_t size = 0;
  int64_t  mtime_ns = 0;
  std::string wav_path;
  RawClipInfo info;
};
std::mutex g_clip_cache_mu;
std::unordered_map<std::string, CachedClipMeta> g_clip_cache;
}  // namespace

std::string display_file_name(const std::string& raw) {
  auto hex = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  };
  std::string d;
  d.reserve(raw.size());
  for (size_t i = 0; i < raw.size(); ++i) {
    int hi, lo;
    if (raw[i] == '%' && i + 2 < raw.size() &&
        (hi = hex(raw[i + 1])) >= 0 && (lo = hex(raw[i + 2])) >= 0) {
      d.push_back(static_cast<char>(hi * 16 + lo));
      i += 2;
    } else {
      d.push_back(raw[i]);
    }
  }
  size_t cut = d.find_last_of("/:");
  std::string name = cut == std::string::npos ? d : d.substr(cut + 1);
  return name.empty() ? raw : name;
}

void forget_raw_clip_cache() {
  std::lock_guard<std::mutex> lk(g_clip_cache_mu);
  g_clip_cache.clear();
}

std::vector<RawClipInfo> scan_sd_raw_clips(const fs::path& sd_root,
                                           const std::function<bool()>& interrupted) {
  std::vector<RawClipInfo> out;
  fs::path data_dir = sd_root / "DATA";

  // Every file in DATA as (path, size, mtime), from the folder or the card backend.
  struct Ent { fs::path path; uint64_t size; int64_t mtime; };
  std::vector<Ent> ents;
  std::vector<std::string> names_upper;
  if (auto* b = card_backend(data_dir)) {
    fs::path scan_dir = data_dir;
    auto listed = b->list(scan_dir.generic_string());
    if (listed.empty()) {
      // Fallback when Android OEM blocked card root and user selected DATA folder directly
      scan_dir = sd_root;
      listed = b->list(scan_dir.generic_string());
    }
    for (auto& e : listed) {
      if (e.dir) continue;
      ents.push_back({scan_dir / e.name, e.size, e.mtime_ms});
    }
  } else {
    std::error_code ec;
    fs::path scan_dir = fs::is_directory(data_dir, ec) ? data_dir : sd_root;
    if (!fs::is_directory(scan_dir, ec)) return out;
    for (auto& ent : fs::directory_iterator(scan_dir, ec)) {
      std::error_code sec;
      if (interrupted && interrupted()) return {};
      if (!ent.is_regular_file(sec)) continue;
      uint64_t fsz = ent.file_size(sec);
      auto mtime = ent.last_write_time(sec);
      ents.push_back({ent.path(), fsz, sec ? 0 : static_cast<int64_t>(mtime.time_since_epoch().count())});
    }
  }
  auto upper = [](std::string v) {
    for (auto& ch : v) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    return v;
  };
  for (auto& e : ents) names_upper.push_back(upper(e.path.filename().string()));

  for (size_t i = 0; i < ents.size(); ++i) {
    if (interrupted && interrupted()) return {};
    const std::string& up = names_upper[i];
    if ((up.rfind("RAW", 0) != 0 && up.rfind("COMPFS", 0) != 0 && up.rfind("COMPHD", 0) != 0) ||
        up.size() < 8 || (up.substr(up.size() - 4) != ".BIN" && !is_raw_master(ents[i].path))) continue;
    // Stat-keyed cache: avoid re-reading every clip's headers on each 2-second card poll.
    std::string wav_up = up.substr(0, up.size() - 4) + ".WAV";
    std::string wav_cur;
    for (size_t k = 0; k < ents.size(); ++k)
      if (names_upper[k] == wav_up) wav_cur = ents[k].path.string();

    const std::string key = ents[i].path.string();
    {
      std::lock_guard<std::mutex> lk(g_clip_cache_mu);
      auto it = g_clip_cache.find(key);
      if (it != g_clip_cache.end() && it->second.size == ents[i].size &&
          it->second.mtime_ns == ents[i].mtime && it->second.wav_path == wav_cur) {
        if (it->second.info.frame_count > 0) out.push_back(it->second.info);
        continue;
      }
    }
    auto clip = walk_clip(ents[i].path, false, interrupted);
    if (interrupted && interrupted()) return {};
    if (clip) {
      auto* info = &clip->info;
      {
        std::lock_guard<std::mutex> lk(g_clip_cache_mu);
        g_clip_cache[key] = CachedClipMeta{ents[i].size, ents[i].mtime, wav_cur, *info};
      }
      if (info->frame_count > 0) out.push_back(std::move(*info));
    }
  }
  std::sort(out.begin(), out.end(), [](const RawClipInfo& a, const RawClipInfo& b) {
    return a.name > b.name;  // newest recorded clip first (RAW020.BIN -> RAW000.BIN)
  });
  return out;
}

std::vector<RawClipInfo> scan_raw_clips_in_folder(
    const fs::path& folder,
    const std::function<bool()>& interrupted,
    const std::function<void(size_t done, size_t total, size_t found)>& on_progress) {
  std::vector<RawClipInfo> out;
  auto collect_dir = [&](const fs::path& dir) {
    struct Ent { fs::path path; uint64_t size; int64_t mtime; };
    std::vector<Ent> ents;
    std::vector<std::string> names_upper;
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return;
    for (auto& ent : fs::directory_iterator(dir, ec)) {
      std::error_code sec;
      if (interrupted && interrupted()) return;
      if (!ent.is_regular_file(sec)) continue;
      uint64_t fsz = ent.file_size(sec);
      auto mtime = ent.last_write_time(sec);
      ents.push_back({ent.path(), fsz, sec ? 0 : static_cast<int64_t>(mtime.time_since_epoch().count())});
    }
    auto upper = [](std::string v) {
      for (auto& ch : v) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
      return v;
    };
    for (auto& e : ents) names_upper.push_back(upper(e.path.filename().string()));
    std::vector<size_t> cands;
    cands.reserve(ents.size());
    for (size_t i = 0; i < ents.size(); ++i) {
      const std::string& up = names_upper[i];
      if (up.size() >= 5 && (up.substr(up.size() - 4) == ".BIN" || is_raw_master(ents[i].path)))
        cands.push_back(i);
    }
    const size_t total = cands.size();
    if (on_progress) on_progress(0, total, out.size());
    for (size_t ci = 0; ci < total; ++ci) {
      if (interrupted && interrupted()) { out.clear(); return; }
      const size_t i = cands[ci];
      const std::string& up = names_upper[i];
      std::string wav_up = up.substr(0, up.size() - 4) + ".WAV";
      std::string wav_cur;
      for (size_t k = 0; k < ents.size(); ++k)
        if (names_upper[k] == wav_up) wav_cur = ents[k].path.string();
      const std::string key = ents[i].path.string();
      bool cache_hit = false;
      {
        std::lock_guard<std::mutex> lk(g_clip_cache_mu);
        auto it = g_clip_cache.find(key);
        if (it != g_clip_cache.end() && it->second.size == ents[i].size &&
            it->second.mtime_ns == ents[i].mtime && it->second.wav_path == wav_cur) {
          if (it->second.info.frame_count > 0) out.push_back(it->second.info);
          cache_hit = true;
        }
      }
      if (!cache_hit) {
        auto clip = walk_clip(ents[i].path, false, interrupted);
        if (interrupted && interrupted()) { out.clear(); return; }
        if (clip) {
          auto* info = &clip->info;
          {
            std::lock_guard<std::mutex> lk(g_clip_cache_mu);
            g_clip_cache[key] = CachedClipMeta{ents[i].size, ents[i].mtime, wav_cur, *info};
          }
          if (info->frame_count > 0) out.push_back(std::move(*info));
        }
      }
      if (on_progress) on_progress(ci + 1, total, out.size());
    }
  };
  collect_dir(folder);
  if (out.empty()) {
    std::error_code ec;
    fs::path data_dir = folder / "DATA";
    if (fs::is_directory(data_dir, ec)) collect_dir(data_dir);
  }
  std::sort(out.begin(), out.end(), [](const RawClipInfo& a, const RawClipInfo& b) {
    return a.name > b.name;
  });
  return out;
}

namespace {
Status decode_hw_rcm_into(uint8_t codec_id, const uint8_t* payload, size_t len,
                          uint32_t width, uint32_t height,
                          std::vector<uint16_t>& out, int threads) {
  if (len < 8) return err("HW RCM payload too short");
  const size_t npix = static_cast<size_t>(width) * static_cast<size_t>(height);
  if (out.size() != npix) out.resize(npix);
  const uint32_t bits = rd_u32(payload);
  const uint8_t profile = payload[4];
  const uint16_t huff_clip = rd_u16(payload + 6);
  const bool modern_v1 = profile >= 8 && profile <= 15;
  const bool modern_v2 = profile >= 16 && profile <= 23;
  const bool modern_hi = profile >= 24 && profile <= 31;
  const bool modern = modern_v1 || modern_v2 || modern_hi;
  const unsigned curve_set = modern_hi ? 2U : modern_v2 ? 1U : 0U;
  const unsigned quality = s5rv_gm_index(codec_id);
  const uint16_t gm_expected_clip = ((modern_v2 || modern_hi) && quality == 3U) ? 255U : 511U;
  if (modern && (quality != (profile & 3U) || payload[5] != 4 || huff_clip != gm_expected_clip))
    return err("RCM curve and codec disagree");
  const auto entropy = (modern_v2 || modern_hi)
      ? (quality == 3U ? lb::rcm::Profile::GmTight : lb::rcm::Profile::Gm5_1)
      : (quality >= 2U ? lb::rcm::Profile::Sparse12 : lb::rcm::Profile::Bounded12);
  const bool is_pair = profile == 2 || profile == 3 || profile == 6 || profile == 7 ||
                       (modern_v1 && profile >= 12) || (modern_v2 && profile >= 20) ||
                       (modern_hi && profile >= 28);
  if (is_pair) {
    static_assert(sizeof(s5rv_rcm_pair_t) == 24);
    s5rv_rcm_pair_t pair{};
    const bool is_gm = modern || profile == 6 || profile == 7;
    const uint8_t want_codec = modern ? s5rv_gm_codecs[profile & 3U] : (profile == 6) ? 20U : (profile == 7) ? 21U : 18U;
    const uint16_t want_clip = is_gm ? gm_expected_clip : 4095U;
    if (codec_id != want_codec || width < 64 || width > 5952 || (width & 1U) ||
        height < 64 || height > 3968 || (height & 1U) || len < sizeof(pair))
      return err("Unexpected two-stripe RCM geometry");
    memcpy(&pair, payload, sizeof(pair));
    if (pair.magic != S5RV_RCM_PAIR_MAGIC || pair.reserved || pair.clip != want_clip || pair.in_sft != 4 ||
        pair.skip < sizeof(pair) || pair.skip > 256U * 1024U ||
        pair.split < 16 || pair.split >= width || (pair.split & 15))
      return err("Invalid two-stripe RCM header");
    const auto rcm_prof = modern ? entropy : (profile == 6)   ? lb::rcm::Profile::Gm5_1
                          : (profile == 7) ? lb::rcm::Profile::Gm8_1
                          : (profile == 3) ? lb::rcm::Profile::Bounded12High
                                           : lb::rcm::Profile::Bounded12;
    const uint32_t min_bpp = profile == 3 ? 5U
                           : ((modern_v1 && quality >= 2U) || ((modern_v2 || modern_hi) && quality == 3U)) ? 1U
                           : 2U;
    size_t offset = pair.skip, start[2];
    for (unsigned side = 0; side < 2; ++side) {
      const unsigned w = side ? width - pair.split : pair.split;
      const uint32_t n = side ? pair.right_bits : pair.left_bits;
      if (n < min_bpp * w * height || n > 16U * w * height || offset + s5rv_rcm_span(n) > len)
        return err("Invalid RCM stripe length");
      start[side] = offset;
      offset += s5rv_rcm_span(n);
    }
    if (offset != len) return err("Unexpected trailing RCM data");
    Status st[2];
    lb::rcm::DecodeDiag diag[2]{};
    auto stripe = [&](unsigned side) {
      const unsigned x = side ? pair.split : 0;
      const unsigned w = side ? width - x : pair.split;
      const uint32_t n = side ? pair.right_bits : pair.left_bits;
      st[side] = lb::rcm::decode(std::span<const uint8_t>(payload + start[side], (n + 7U) / 8U), n,
                                 rcm_prof, std::span<uint16_t>(out).subspan(x),
                                 width, w, height, -1, is_gm ? 0U : 4U, &diag[side]);
      if (st[side].ok() && is_gm) {
        st[side] = lb::rcm::apply_gm_inverse(std::span<uint16_t>(out).subspan(x), width, w, height,
                                             quality, curve_set);
      }
    };
    if (threads == 1) {
      stripe(0);
      stripe(1);
    } else {
      std::thread right(stripe, 1U);
      stripe(0);
      right.join();
    }
    for (unsigned side = 0; side < 2; ++side) {
      if (!st[side].ok()) {
        const uint32_t n = side ? pair.right_bits : pair.left_bits;
        char detail[192];
        std::snprintf(detail, sizeof(detail),
                      "%s (%s stripe p%u, x=%u, y=%u, val=%d, bit=%llu/%u, off=+%zu)",
                      st[side].error().c_str(), side ? "right" : "left", unsigned(profile),
                      diag[side].x, diag[side].y, diag[side].value,
                      static_cast<unsigned long long>(diag[side].bit_pos), n,
                      start[side] + static_cast<size_t>(diag[side].bit_pos / 8ULL));
        return err(detail);
      }
    }
    return {};
  }
  const bool valid_single = modern || (profile == 0 && codec_id == 18) ||
                            (profile == 1 && codec_id == 19) || (profile == 4 && codec_id == 20) ||
                            (profile == 5 && codec_id == 21);
  const bool is_gm = modern || profile == 4 || profile == 5;
  const uint32_t single_min_bpp = ((modern_v1 && quality >= 2U) || ((modern_v2 || modern_hi) && quality == 3U)) ? 1U : 2U;
  if (modern && (bits < npix * single_min_bpp || bits > npix * 16U ||
                 len != 8 + (uint64_t(bits) + 7ULL) / 8ULL))
    return err("Invalid live RCM bit count");
  if (!valid_single || bits == 0 || len < 8 + (uint64_t(bits) + 7ULL) / 8ULL ||
      huff_clip == 0 || (is_gm && (payload[5] != 4 || huff_clip != gm_expected_clip)))
    return err("Invalid HW RCM frame header");
  const auto prof = modern ? entropy : (profile == 4)   ? lb::rcm::Profile::Gm5_1
                    : (profile == 5) ? lb::rcm::Profile::Gm8_1
                    : (profile == 1) ? lb::rcm::Profile::Still14
                                     : lb::rcm::Profile::Bounded12;
  const unsigned sh = is_gm ? 0U : (profile == 1 ? 2U : 4U);
  lb::rcm::DecodeDiag diag{};
  auto st = lb::rcm::decode(std::span<const uint8_t>(payload + 8, len - 8), bits, prof,
                            out, width, width, height, is_gm ? -1 : static_cast<int>(huff_clip), sh, &diag);
  if (st.ok() && is_gm) {
    st = lb::rcm::apply_gm_inverse(out, width, width, height, quality, curve_set);
  }
  if (!st.ok()) {
    char detail[192];
    std::snprintf(detail, sizeof(detail), "%s (p%u, x=%u, y=%u, val=%d, bit=%llu/%u)",
                  st.error().c_str(), unsigned(profile), diag.x, diag.y, diag.value,
                  static_cast<unsigned long long>(diag.bit_pos), bits);
    return err(detail);
  }
  return {};
}
}  // namespace

Result<std::vector<uint16_t>> decode_s5rv_payload(uint8_t codec_id,
                                                  const uint8_t* payload, size_t len,
                                                  uint32_t width, uint32_t height,
                                                  uint32_t file_flags,
                                                  uint32_t* curve_out) {
  const bool xblk = (file_flags & kS5rvFlagDpcmXblk) != 0;
  if (curve_out) *curve_out = codec_id;
  if (!payload || width < 16 || height < 2 || (width & 1U) || (height & 1U)) {
    return err("Invalid S5RV frame geometry");
  }
  const size_t npix = static_cast<size_t>(width) * static_cast<size_t>(height);
  std::vector<uint16_t> out(npix);

  if (codec_id == 0) {  // RAW16
    if (len != npix * 2) return err("RAW16 payload length mismatch");
    for (size_t i = 0; i < npix; ++i) out[i] = rd_u16(payload + i * 2);
    return out;
  }

  if (codec_id == 6 && (file_flags & S5RV_FLAG_SEN_PLANES)) {
    if (s5rv_decode_planes(payload, len, out.data(), width, height))
      return err("Invalid dual-plane HW12P frame or seam descriptor");
    return out;
  }

  if (codec_id == 1 || codec_id == 6) {  // RAW12P / HW12P (standard LE 12-bit packed)
    if (len != (npix * 3) / 2) return err("RAW12P/HW12P payload length mismatch");
    const uint8_t* p = payload;
    for (size_t i = 0; i < npix; i += 2) {
      uint32_t b0 = p[0], b1 = p[1], b2 = p[2];
      p += 3;
      uint32_t a = b0 | ((b1 & 0x0FU) << 8);
      uint32_t c = (b1 >> 4) | (b2 << 4);
      out[i]     = static_cast<uint16_t>(a << 4);
      out[i + 1] = static_cast<uint16_t>(c << 4);
    }
    return out;
  }

  if (codec_id == 5) {  // LOG8_RAW (no DPCM)
    if (len != npix) return err("LOG8_RAW payload length mismatch");
    const auto& l8 = lut_8to12();
    for (size_t i = 0; i < npix; ++i) out[i] = static_cast<uint16_t>(l8[payload[i]] << 4);
    return out;
  }

  if (codec_id == 15) {  // LOG7_RAW (7-bit LE packed per row, no DPCM)
    const size_t row_bytes = (static_cast<size_t>(width) * 7U + 7U) / 8U;
    if (len != row_bytes * height) return err("LOG7_RAW payload length mismatch");
    const auto& l7 = lut_7to12();
    for (uint32_t y = 0; y < height; ++y) {
      const uint8_t* p = payload + static_cast<size_t>(y) * row_bytes;
      uint16_t* d = out.data() + static_cast<size_t>(y) * width;
      uint32_t x = 0;
      for (; x + 8U <= width; x += 8U, p += 7U) {
        uint64_t acc = static_cast<uint64_t>(p[0])
                     | (static_cast<uint64_t>(p[1]) << 8)
                     | (static_cast<uint64_t>(p[2]) << 16)
                     | (static_cast<uint64_t>(p[3]) << 24)
                     | (static_cast<uint64_t>(p[4]) << 32)
                     | (static_cast<uint64_t>(p[5]) << 40)
                     | (static_cast<uint64_t>(p[6]) << 48);
        d[x + 0U] = static_cast<uint16_t>(l7[(acc      ) & 0x7FU] << 4);
        d[x + 1U] = static_cast<uint16_t>(l7[(acc >>  7) & 0x7FU] << 4);
        d[x + 2U] = static_cast<uint16_t>(l7[(acc >> 14) & 0x7FU] << 4);
        d[x + 3U] = static_cast<uint16_t>(l7[(acc >> 21) & 0x7FU] << 4);
        d[x + 4U] = static_cast<uint16_t>(l7[(acc >> 28) & 0x7FU] << 4);
        d[x + 5U] = static_cast<uint16_t>(l7[(acc >> 35) & 0x7FU] << 4);
        d[x + 6U] = static_cast<uint16_t>(l7[(acc >> 42) & 0x7FU] << 4);
        d[x + 7U] = static_cast<uint16_t>(l7[(acc >> 49) & 0x7FU] << 4);
      }
      if (x < width) {
        const uint32_t rem = width - x;
        const uint32_t nb = (rem * 7U + 7U) >> 3;
        uint64_t acc = 0;
        for (uint32_t i = 0; i < nb; ++i) acc |= static_cast<uint64_t>(p[i]) << (i * 8U);
        for (uint32_t i = 0; i < rem; ++i) {
          d[x + i] = static_cast<uint16_t>(l7[(acc >> (i * 7U)) & 0x7FU] << 4);
        }
      }
    }
    return out;
  }

  if (codec_id == 16) {  // LOG6_RAW (6-bit LE packed per row, no DPCM)
    const size_t row_bytes = (static_cast<size_t>(width) * 6U + 7U) / 8U;
    if (len != row_bytes * height) return err("LOG6_RAW payload length mismatch");
    const auto& l6 = lut_6to12();
    for (uint32_t y = 0; y < height; ++y) {
      const uint8_t* p = payload + static_cast<size_t>(y) * row_bytes;
      uint16_t* d = out.data() + static_cast<size_t>(y) * width;
      uint32_t x = 0;
      for (; x + 4U <= width; x += 4U, p += 3U) {
        uint32_t acc = static_cast<uint32_t>(p[0])
                     | (static_cast<uint32_t>(p[1]) << 8)
                     | (static_cast<uint32_t>(p[2]) << 16);
        d[x + 0U] = static_cast<uint16_t>(l6[(acc      ) & 0x3FU] << 4);
        d[x + 1U] = static_cast<uint16_t>(l6[(acc >>  6) & 0x3FU] << 4);
        d[x + 2U] = static_cast<uint16_t>(l6[(acc >> 12) & 0x3FU] << 4);
        d[x + 3U] = static_cast<uint16_t>(l6[(acc >> 18) & 0x3FU] << 4);
      }
      if (x < width) {
        const uint32_t rem = width - x;
        const uint32_t nb = (rem * 6U + 7U) >> 3;
        uint32_t acc = 0;
        for (uint32_t i = 0; i < nb; ++i) acc |= static_cast<uint32_t>(p[i]) << (i * 8U);
        for (uint32_t i = 0; i < rem; ++i) {
          d[x + i] = static_cast<uint16_t>(l6[(acc >> (i * 6U)) & 0x3FU] << 4);
        }
      }
    }
    return out;
  }

  if (codec_id == 17) {  // LOG10_RAW (10-bit LE packed per row, 4 px -> 5 B, no DPCM)
    const size_t row_bytes = (static_cast<size_t>(width) * 10U + 7U) / 8U;
    if (len != row_bytes * height) return err("LOG10_RAW payload length mismatch");
    const auto& l10 = lut_10to12();
    for (uint32_t y = 0; y < height; ++y) {
      const uint8_t* p = payload + static_cast<size_t>(y) * row_bytes;
      uint16_t* d = out.data() + static_cast<size_t>(y) * width;
      uint32_t x = 0;
      for (; x + 4U <= width; x += 4U, p += 5U) {
        uint64_t acc = static_cast<uint64_t>(p[0])
                     | (static_cast<uint64_t>(p[1]) << 8)
                     | (static_cast<uint64_t>(p[2]) << 16)
                     | (static_cast<uint64_t>(p[3]) << 24)
                     | (static_cast<uint64_t>(p[4]) << 32);
        d[x + 0U] = static_cast<uint16_t>(l10[(acc      ) & 0x3FFU] << 4);
        d[x + 1U] = static_cast<uint16_t>(l10[(acc >> 10) & 0x3FFU] << 4);
        d[x + 2U] = static_cast<uint16_t>(l10[(acc >> 20) & 0x3FFU] << 4);
        d[x + 3U] = static_cast<uint16_t>(l10[(acc >> 30) & 0x3FFU] << 4);
      }
      if (x < width) {
        const uint32_t rem = width - x;
        const uint32_t nb = (rem * 10U + 7U) >> 3;
        uint64_t acc = 0;
        for (uint32_t i = 0; i < nb; ++i) acc |= static_cast<uint64_t>(p[i]) << (i * 8U);
        for (uint32_t i = 0; i < rem; ++i) {
          d[x + i] = static_cast<uint16_t>(l10[(acc >> (i * 10U)) & 0x3FFU] << 4);
        }
      }
    }
    return out;
  }

  if (codec_id >= 18 && codec_id <= 23) {
    auto st = decode_hw_rcm_into(codec_id, payload, len, width, height, out, 0);
    if (!st.ok()) return err(st.error());
    return out;
  }

  if (codec_id >= 9 && codec_id <= 14) {
    s5r2_codec_init();
    s5r2_slice_info_t slices[128];
    int ns = s5r2_index_slices(payload, len, height, slices, 128);
    if (ns <= 0) return err("Malformed or truncated S5RAW2 slice payload");
    if (curve_out) {
      // The k of a noise-matched frame (AUTO steps it); every slice of a frame shares it.
      const s5r2_slice_hdr_t& h = slices[0].hdr;
      if (h.k_x1000 && (h.flags & (S5R2_SLICE_FLAG_NOISE_V3 | S5R2_SLICE_FLAG_NOISE_ISO)))
        *curve_out = codec_id | (static_cast<uint32_t>(h.k_x1000) << 8) | kS5rvCurveV3 |
                     (static_cast<uint32_t>(slices[0].noise_model) << kS5rvCurveModelShift);
      else if (h.k_x1000 && (h.flags & S5R2_SLICE_FLAG_NOISE_V2))
        *curve_out = codec_id | (static_cast<uint32_t>(h.k_x1000) << 8);
    }
    unsigned hw = std::thread::hardware_concurrency();
    int nthreads = (ns >= 4 && hw >= 2) ? static_cast<int>(std::min<unsigned>(4U, hw)) : 1;
    if (nthreads <= 1) {
      for (int i = 0; i < ns; ++i) {
        if (s5r2_decode_slice(payload, len, &slices[i], out.data(), width) != 0)
          return err("S5RAW2 slice decode error");
      }
    } else {
      std::atomic<int> next{0};
      std::atomic<int> bad{0};
      std::vector<std::thread> pool;
      pool.reserve(static_cast<size_t>(nthreads));
      for (int t = 0; t < nthreads; ++t) {
        pool.emplace_back([&] {
          for (int idx; (idx = next.fetch_add(1)) < ns;) {
            if (bad.load(std::memory_order_relaxed)) break;
            if (s5r2_decode_slice(payload, len, &slices[idx], out.data(), width) != 0) {
              bad.store(1, std::memory_order_relaxed);
              break;
            }
          }
        });
      }
      for (auto& th : pool) th.join();
      if (bad.load()) return err("S5RAW2 slice decode error");
    }
    return out;
  }

  if (codec_id != 2 && codec_id != 3 && codec_id != 4 && codec_id != 7 && codec_id != 8) {
    return err("Unsupported S5RV codec ID " + std::to_string(codec_id));
  }

  const uint32_t bits = (codec_id == 3) ? 8U :
                        ((codec_id == 4) ? 9U :
                        ((codec_id == 7) ? 7U :
                        ((codec_id == 8) ? 6U : 12U)));
  const uint32_t max_code = (1U << bits) - 1U;
  const uint32_t mid = 1U << (bits - 1U);
  const uint32_t nb = (width + 15U) / 16U;
  const uint32_t hb = (nb + 1U) / 2U;
  const auto& l8 = lut_8to12();
  const auto& l7 = lut_7to12();
  const auto& l6 = lut_6to12();
  const auto& l9 = lut_9to12();

  size_t pos = 0;
  for (uint32_t y = 0; y < height; ++y) {
    if (pos + hb > len) return err("Truncated S5RV row header");
    const uint8_t* hdr = payload + pos;
    pos += hb;

    uint64_t acc = 0;
    uint32_t nbits = 0;
    auto get_bits = [&](uint32_t k, uint32_t& val_out) -> bool {
      if (k == 0U) { val_out = 0U; return true; }
      while (nbits < k) {
        if (pos >= len) return false;
        acc |= static_cast<uint64_t>(payload[pos++]) << nbits;
        nbits += 8U;
      }
      val_out = static_cast<uint32_t>(acc & ((1ULL << k) - 1ULL));
      acc >>= k;
      nbits -= k;
      return true;
    };

    uint16_t* row = out.data() + static_cast<size_t>(y) * width;
    uint32_t pv0 = mid, pv1 = mid;  // cross-block DPCM: the previous block's last two codes
    for (uint32_t b = 0; b < nb; ++b) {
      uint32_t x0 = b * 16U;
      uint32_t z = std::min<uint32_t>(16U, width - x0);
      uint32_t h = (b & 1U) ? (hdr[b >> 1] >> 4) : (hdr[b >> 1] & 0x0FU);
      uint32_t v[16];

      if (h == 15U) {
        for (uint32_t i = 0; i < z; ++i) {
          if (!get_bits(bits, v[i])) return err("Truncated S5RV raw block");
        }
      } else {
        if (h > bits + 1U) return err("Invalid S5RV residual width");
        uint32_t first = 2U;
        if (xblk) {
          first = 0U;  // all 16 values are residuals; the first two predict from the last block
        } else if (!get_bits(bits, v[0]) || !get_bits(bits, v[1])) {
          return err("Truncated S5RV block literals");
        }
        for (uint32_t i = first; i < z; ++i) {
          uint32_t u = 0;
          if (!get_bits(h, u)) return err("Truncated S5RV residual");
          int32_t d = static_cast<int32_t>((u >> 1) ^ static_cast<uint32_t>(-static_cast<int32_t>(u & 1U)));
          uint32_t pred = (i >= 2U) ? v[i - 2U] : (i == 0U ? pv0 : pv1);
          int32_t s = static_cast<int32_t>(pred) + d;
          if (s < 0 || static_cast<uint32_t>(s) > max_code) {
            return err("S5RV DPCM sample out of range");
          }
          v[i] = static_cast<uint32_t>(s);
        }
      }

      if (z >= 2U) { pv0 = v[z - 2U]; pv1 = v[z - 1U]; }

      if (codec_id == 3) {
        for (uint32_t i = 0; i < z; ++i) row[x0 + i] = static_cast<uint16_t>(l8[v[i] & 0xFFU] << 4);
      } else if (codec_id == 7) {
        for (uint32_t i = 0; i < z; ++i) row[x0 + i] = static_cast<uint16_t>(l7[v[i] & 0x7FU] << 4);
      } else if (codec_id == 8) {
        for (uint32_t i = 0; i < z; ++i) row[x0 + i] = static_cast<uint16_t>(l6[v[i] & 0x3FU] << 4);
      } else if (codec_id == 4) {
        for (uint32_t i = 0; i < z; ++i) row[x0 + i] = static_cast<uint16_t>(l9[v[i] & 0x1FFU] << 4);
      } else {
        for (uint32_t i = 0; i < z; ++i) row[x0 + i] = static_cast<uint16_t>(v[i] << 4);
      }
    }

    uint32_t drop = nbits & 7U;
    acc >>= drop;
    nbits -= drop;
    pos -= (nbits >> 3);
  }

  if (pos != len) return err("S5RV trailing payload bytes");
  return out;
}

// ---------------------------------------------------------------------------
// Calibration: white level, LOG quantisation bins, colour
// ---------------------------------------------------------------------------
namespace {
// The bins of a LOG codec: each code covers [lo, hi] of the 12-bit linear range and decodes to
// the middle of it. Built from the decode LUT, whose bins are contiguous from 0.
struct LogBins {
  std::array<uint16_t, 4096> lo{}, hi{};    // by 12-bit reconstruction value
  std::array<int16_t, 4096> code{};         // by 12-bit reconstruction value, -1 = not a code
  std::array<uint16_t, 4096> nearest{};     // every 12-bit value -> nearest code (safe after PDAF repair)
  std::vector<uint16_t> rec;                // code -> 12-bit reconstruction
};

template <size_t N>
LogBins build_bins(const std::array<uint16_t, N>& lut) {
  LogBins b;
  b.code.fill(-1);
  b.rec.assign(lut.begin(), lut.end());
  uint32_t start = 0;
  for (size_t c = 0; c < N && start < 4096U; ++c) {
    uint32_t r = lut[c];
    uint32_t step = (r == start) ? 1U : 2U * (r - start);
    uint32_t end = std::min<uint32_t>(4096U, start + step);
    b.lo[r] = static_cast<uint16_t>(start);
    b.hi[r] = static_cast<uint16_t>(end - 1U);
    if (b.code[r] < 0) b.code[r] = static_cast<int16_t>(c);
    for (uint32_t v = start; v < end; ++v) b.nearest[v] = static_cast<uint16_t>(c);
    start = end;
  }
  return b;
}

// k: the frame's k (noise model v2), 0 = the codec's default.
LogBins build_s5r2_bins(s5rv_codec_t codec, uint16_t k = 0) {
  LogBins b;
  b.code.fill(-1);
  if (codec == S5RV_CODEC_LOSSLESS10) {
    b.rec.resize(1024);
    for (uint32_t c = 0; c < 1024U; ++c) {
      uint32_t r = c * 4U;
      b.rec[c] = static_cast<uint16_t>(r);
      b.lo[r] = static_cast<uint16_t>(r);
      b.hi[r] = static_cast<uint16_t>(r + 3U);
      b.code[r] = static_cast<int16_t>(c);
    }
    return b;
  }
  if (k == 0U) k = s5r2_v2_default_k_x1000(codec);
  if (k == 0U) return b;
  uint16_t enc[4096], dec[1024];
  uint32_t nc = s5r2_build_noise_lut(k, enc, dec, nullptr);
  b.rec.assign(dec, dec + nc);
  for (uint32_t c = 0; c < nc; ++c) {
    uint32_t lo = 4096U, hi = 0U;
    for (uint32_t v = 0; v < 4096U; ++v) {
      if (enc[v] == c) {
        if (v < lo) lo = v;
        if (v > hi) hi = v;
      }
    }
    if (lo <= hi) {
      uint32_t r = dec[c];
      b.lo[r] = static_cast<uint16_t>(lo);
      b.hi[r] = static_cast<uint16_t>(hi);
      if (b.code[r] < 0) b.code[r] = static_cast<int16_t>(c);
    }
  }
  return b;
}

const LogBins* log_bins(uint32_t curve) {
  if (curve & kS5rvCurveV3) return nullptr;  // see V3Bins
  const uint8_t codec_id = s5rv_curve_codec(curve);
  if (const uint16_t k = static_cast<uint16_t>(curve >> 8); k && codec_id >= 11 && codec_id <= 14) {
    // A noise model v2 frame at a k of its own (AUTO): built once per k.
    static std::mutex mu;
    static std::map<uint16_t, std::unique_ptr<LogBins>> by_k;
    std::lock_guard lk(mu);
    auto& slot = by_k[k];
    if (!slot) slot = std::make_unique<LogBins>(build_s5r2_bins(static_cast<s5rv_codec_t>(codec_id), k));
    return slot.get();
  }
  static const LogBins b8 = build_bins(lut_8to12());
  static const LogBins b7 = build_bins(lut_7to12());
  static const LogBins b6 = build_bins(lut_6to12());
  static const LogBins b9 = build_bins(lut_9to12());
  static const LogBins b10 = build_bins(lut_10to12());
  static const LogBins b_ll10 = build_s5r2_bins(S5RV_CODEC_LOSSLESS10);
  static const LogBins b_hq   = build_s5r2_bins(S5RV_CODEC_S5R2_HQ);
  static const LogBins b_std  = build_s5r2_bins(S5RV_CODEC_S5R2_STD);
  static const LogBins b_cmp  = build_s5r2_bins(S5RV_CODEC_S5R2_CMP);
  static const LogBins b_v30  = build_s5r2_bins(S5RV_CODEC_S5R2_V30);
  switch (codec_id) {
    case 3: case 5: return &b8;
    case 4: return &b9;
    case 7: case 15: return &b7;
    case 8: case 16: return &b6;
    case 9: return &b_ll10;
    case 11: return &b_hq;
    case 12: return &b_std;
    case 13: return &b_cmp;
    case 14: return &b_v30;
    case 17: return &b10;
    default: return nullptr;
  }
}

// The bins of a noise model v3 or ISO model frame, in 16-bit units: code c covers
// [lo[c], lo[c + 1] - 1] and decodes to rec[c]; enc maps v >> 2 to its code.
struct V3Bins {
  std::vector<uint16_t> enc, lo, rec;
  uint32_t n = 0;
  // The bin of a decoded value v as [lo, hi], or false if v is not a reconstruction value.
  bool bin(uint16_t v, uint32_t& blo, uint32_t& bhi) const {
    uint32_t c = enc[v >> 2];
    if (c >= n || rec[c] != v) return false;
    blo = lo[c];
    bhi = (c + 1U < n) ? lo[c + 1U] - 1U : 65535U;
    return true;
  }
};

// The bins of a curve key (its k and noise model).
const V3Bins& v3_bins(uint32_t curve) {
  const uint16_t k = static_cast<uint16_t>(curve >> 8);
  const uint8_t model = s5rv_curve_noise_model(curve);
  static std::mutex mu;
  static std::map<uint32_t, std::unique_ptr<V3Bins>> by_key;
  std::lock_guard lk(mu);
  auto& slot = by_key[(static_cast<uint32_t>(model) << 16) | k];
  if (!slot) {
    auto b = std::make_unique<V3Bins>();
    b->enc.resize(S5R2_V3_LUT_SIZE);
    b->lo.resize(S5R2_V3_MAX_CODES);
    b->rec.resize(S5R2_V3_MAX_CODES);
    b->n = s5r2_build_model_lut(model, k, b->enc.data(), b->rec.data(), b->lo.data(), nullptr);
    slot = std::move(b);
  }
  return *slot;
}

// Sensor noise (16-bit units) at a 16-bit value, sigma^2 = A + B * (v - black): an ISO model's
// (B = ISO / 4000), or model v3's for model 0.
double model_sigma(uint8_t model, double v) {
  const double x = std::max(0.0, v - S5R2_V3_BLACK);
  if (const uint32_t iso = s5r2_iso_of_model(model))
    return std::sqrt(S5R2_ISO_A_X1000 / 1000.0 + x * static_cast<double>(iso) / 4000.0);
  return std::sqrt((S5R2_V3_A_X1000 + S5R2_V3_B_X1000 * x) / 1000.0);
}

// The 12-bit and 10-bit DNG curves: every code is the same fraction of the sensor noise wide,
// the fraction picked so the codes just fill the depth (12-bit about 0.2 sigma: nothing a grade can
// find; 10-bit about 0.8 sigma, still under the noise). lin is the LinearizationTable.
struct ExportCurve {
  std::vector<uint16_t> lin;   // code -> 16-bit linear (middle of its range)
  std::vector<uint16_t> enc;   // 16-bit value -> code
};

// Built for the clip's noise model (0 = model v3), so the codes stay the same fraction of its
// noise. The table always has exactly 4096 (1024) entries, whatever the model: Virtual DNG sizes
// files from the codec alone.
const ExportCurve& export_curve(uint8_t bits, uint8_t model) {
  auto build = [model](uint32_t max_codes) {
    auto count = [model](double s, std::vector<uint32_t>* edges) {
      uint32_t n = 0, pos = 0;
      double ideal = 0.0;
      while (pos < 65536U) {
        ideal += std::max(1.0, s * model_sigma(model, ideal));
        uint32_t end = std::min<uint32_t>(65536U, std::max<uint32_t>(pos + 1U, static_cast<uint32_t>(std::lround(ideal))));
        if (edges) edges->push_back(pos);
        pos = end;
        ++n;
      }
      return n;
    };
    double lo = 0.01, hi = 4.0;   // count falls as s grows
    for (int i = 0; i < 60; ++i) {
      double mid = 0.5 * (lo + hi);
      (count(mid, nullptr) > max_codes ? lo : hi) = mid;
    }
    std::vector<uint32_t> edges;
    count(hi, &edges);
    ExportCurve c;
    c.enc.resize(65536);
    c.lin.resize(edges.size());
    for (size_t i = 0; i < edges.size(); ++i) {
      uint32_t a = edges[i], b = (i + 1 < edges.size()) ? edges[i + 1] : 65536U;
      c.lin[i] = static_cast<uint16_t>((a + b - 1U) / 2U);
      for (uint32_t v = a; v < b; ++v) c.enc[v] = static_cast<uint16_t>(i);
    }
    c.lin.resize(max_codes, c.lin.back());  // unused top codes: the same size for every model
    return c;
  };
  const uint32_t max_codes = bits == 10 ? 1024U : 4096U;
  static std::mutex mu;
  static std::map<uint32_t, std::unique_ptr<ExportCurve>> curves;
  std::lock_guard lk(mu);
  auto& slot = curves[(max_codes << 8) | model];
  if (!slot) slot = std::make_unique<ExportCurve>(build(max_codes));
  return *slot;
}

// The S5II sensor saturates at ~63995 of 65535 in the live tap (3999 in the codecs' 12-bit domain).
constexpr uint32_t kSensorClip12 = 3999U;

// Panasonic DC-S5M2 XYZ(D65) -> camera matrix x 10000, as used by LibRaw/dcraw (Adobe's D65 matrix):
// https://github.com/LibRaw/LibRaw/blob/master/src/tables/colordata.cpp
// Standard Light A calibration for DC-S5M2, dnglab rawler/data/cameras/panasonic/s5m2.toml (#14).
constexpr int32_t kS5M2XyzToCamA[9] = {13022, -8170, 1348, -3478, 10901, 2974, 31, 471, 7057};
constexpr int32_t kS5M2XyzToCam[9] = {10308, -4206, -783, -4088, 12102, 2229, -125, 1051, 5912};

using M3 = std::array<double, 9>;
M3 m3_mul(const M3& a, const M3& b) {
  M3 r{};
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j)
      for (int k = 0; k < 3; ++k) r[i * 3 + j] += a[i * 3 + k] * b[k * 3 + j];
  return r;
}
M3 m3_inv(const M3& m) {
  const double a = m[0], b = m[1], c = m[2], d = m[3], e = m[4], f = m[5], g = m[6], h = m[7], i = m[8];
  const double A = e * i - f * h, B = -(d * i - f * g), C = d * h - e * g;
  const double det = a * A + b * B + c * C;
  const double k = (std::fabs(det) > 1e-12) ? 1.0 / det : 0.0;
  return {A * k, -(b * i - c * h) * k, (b * f - c * e) * k,
          B * k, (a * i - c * g) * k, -(a * f - c * d) * k,
          C * k, -(a * h - b * g) * k, (a * e - b * d) * k};
}
// RGB -> XYZ for primaries (x, y) with a D65 white.
M3 rgb_to_xyz(double xr, double yr, double xg, double yg, double xb, double yb) {
  auto col = [](double x, double y) { return std::array<double, 3>{x / y, 1.0, (1.0 - x - y) / y}; };
  auto R = col(xr, yr), G = col(xg, yg), B = col(xb, yb);
  M3 p = {R[0], G[0], B[0], R[1], G[1], B[1], R[2], G[2], B[2]};
  auto W = col(0.3127, 0.3290);
  M3 pi = m3_inv(p);
  double s[3];
  for (int i = 0; i < 3; ++i) s[i] = pi[i * 3] * W[0] + pi[i * 3 + 1] * W[1] + pi[i * 3 + 2] * W[2];
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 3; ++c) p[r * 3 + c] *= s[c];
  return p;
}
M3 xyz_to_cam() {
  M3 m{};
  for (int i = 0; i < 9; ++i) m[i] = kS5M2XyzToCam[i] / 10000.0;
  return m;
}
// White-balanced camera RGB -> output RGB (rows sum to 1, so camera white stays white).
M3 cam_to_rgb(const M3& rgb_xyz) {
  M3 cam_rgb = m3_mul(xyz_to_cam(), rgb_xyz);
  for (int r = 0; r < 3; ++r) {
    double s = cam_rgb[r * 3] + cam_rgb[r * 3 + 1] + cam_rgb[r * 3 + 2];
    for (int c = 0; c < 3; ++c) cam_rgb[r * 3 + c] /= s;
  }
  return m3_inv(cam_rgb);
}
// Camera R and B gains (G = 1) that make a white surface under this light neutral.
std::pair<float, float> neutral_gains(double X, double Y, double Z) {
  M3 m = xyz_to_cam();
  double r = m[0] * X + m[1] * Y + m[2] * Z;
  double g = m[3] * X + m[4] * Y + m[5] * Z;
  double b = m[6] * X + m[7] * Y + m[8] * Z;
  return {static_cast<float>(g / r), static_cast<float>(g / b)};
}
}  // namespace

uint16_t s5rv_white_level(uint32_t curve) {
  const uint8_t codec_id = s5rv_curve_codec(curve);
  const uint16_t k = static_cast<uint16_t>(curve >> 8);
  if (curve & kS5rvCurveV3) return s5r2_white_level_model(s5rv_curve_noise_model(curve), k);
  if (codec_id >= 9 && codec_id <= 14) {
    auto c = static_cast<s5rv_codec_t>(codec_id);
    return s5r2_white_level(c, k ? k : s5r2_v2_default_k_x1000(c));
  }
  if (const LogBins* b = log_bins(codec_id)) {
    for (uint32_t r = 0; r < 4096U; ++r) {
      if (b->code[r] >= 0 && b->lo[r] <= kSensorClip12 && kSensorClip12 <= b->hi[r]) {
        return static_cast<uint16_t>(r << 4);
      }
    }
  }
  if (codec_id >= 18 && codec_id <= 23) return 63480U;  // optical-black-subtracted (3999 - 32) << 4
  return static_cast<uint16_t>(kSensorClip12 << 4);
}

std::pair<float, float> s5m2_daylight_gains() {
  static const auto g = neutral_gains(0.95047, 1.0, 1.08883);   // D65
  return g;
}
std::pair<float, float> s5m2_tungsten_gains() {
  static const auto g = neutral_gains(1.09850, 1.0, 0.35585);   // illuminant A (2856 K)
  return g;
}

void s5rv_deband(uint16_t* px, uint32_t curve, uint32_t width, uint32_t height, int threads) {
  const bool v3 = (curve & kS5rvCurveV3) != 0;
  const LogBins* bins = v3 ? nullptr : log_bins(curve);
  const V3Bins* vb = v3 ? &v3_bins(curve) : nullptr;
  const uint8_t model = s5rv_curve_noise_model(curve);
  if ((!bins && !vb) || !px || width < 8 || height < 8) return;
  const uint16_t white = s5rv_white_level(curve);
  // The bin [lo, hi] (16-bit) of a decoded value, false if it is not one.
  auto bin_of = [&](uint16_t v, double& lo, double& hi) {
    if (vb) {
      uint32_t a, b;
      if (!vb->bin(v, a, b)) return false;
      lo = a; hi = b;
      return true;
    }
    uint32_t r12 = v >> 4;
    if (bins->code[r12] < 0) return false;
    lo = bins->lo[r12] * 16.0; hi = bins->hi[r12] * 16.0 + 15.0;
    return true;
  };
  // Each CFA colour is its own plane; window sums come from integral images of the values and
  // their squares. A window whose spread is at most about half a code step holds no more than
  // one step of the curve: the step is quantisation, not detail, and the window's mean is a
  // better estimate. Each pixel takes the mean of the largest such window (17x17, 5x5 or 3x3
  // same-colour pixels); real detail fails all three and is left as it is, and so is a pixel
  // whose code most of its 3x3 neighbours do not share (a hair, a thin line, grain). The result
  // stays inside the pixel's own code bin, so it never disagrees with the recording.
  const uint32_t pw = width / 2U, ph = height / 2U;
  constexpr int kRadii[3] = {8, 2, 1};
  const size_t IW = pw + 1U;
  auto plane = [&](uint32_t oy, uint32_t ox) {
      std::vector<uint64_t> integ(IW * (ph + 1U)), integ2(IW * (ph + 1U));
      std::vector<uint16_t> out(static_cast<size_t>(pw) * ph);
      auto at = [&](uint32_t x, uint32_t y) -> uint16_t& {
        return px[static_cast<size_t>(y * 2U + oy) * width + x * 2U + ox];
      };
      for (uint32_t x = 0; x <= pw; ++x) integ[x] = integ2[x] = 0;
      for (uint32_t y = 0; y < ph; ++y) {
        uint64_t row = 0, row2 = 0;
        uint64_t* dst = integ.data() + static_cast<size_t>(y + 1U) * IW;
        uint64_t* dst2 = integ2.data() + static_cast<size_t>(y + 1U) * IW;
        dst[0] = dst2[0] = 0;
        for (uint32_t x = 0; x < pw; ++x) {
          uint64_t v = at(x, y);
          row += v;
          row2 += v * v;
          dst[x + 1U] = dst[x + 1U - IW] + row;
          dst2[x + 1U] = dst2[x + 1U - IW] + row2;
        }
      }
      struct Win { double mean, var; };
      auto box = [&](int x, int y, int r, bool want_var) -> Win {
        int x0 = std::max(0, x - r), x1 = std::min<int>(static_cast<int>(pw) - 1, x + r);
        int y0 = std::max(0, y - r), y1 = std::min<int>(static_cast<int>(ph) - 1, y + r);
        auto sum = [&](const std::vector<uint64_t>& I) {
          return I[static_cast<size_t>(y1 + 1) * IW + (x1 + 1)] - I[static_cast<size_t>(y0) * IW + (x1 + 1)] -
                 I[static_cast<size_t>(y1 + 1) * IW + x0] + I[static_cast<size_t>(y0) * IW + x0];
        };
        const double n = static_cast<double>((x1 - x0 + 1) * (y1 - y0 + 1));
        const double m = static_cast<double>(sum(integ)) / n;
        return {m, want_var ? std::max(0.0, static_cast<double>(sum(integ2)) / n - m * m) : 0.0};
      };
      for (uint32_t y = 0; y < ph; ++y) {
        for (uint32_t x = 0; x < pw; ++x) {
          uint16_t v = at(x, y);
          size_t o = static_cast<size_t>(y) * pw + x;
          out[o] = v;
          double lo = 0, hi = 0;
          if (v >= white || !bin_of(v, lo, hi)) continue;
          const double step = hi - lo + 1.0;
          // Fine bins: the noise already hides them. Model v3 bins are a known fraction of the
          // noise; older curves keep the fixed limit they were tuned with.
          if (vb ? (step <= 1.5 * model_sigma(model, lo)) : (step < 48.0)) continue;
          const int xi = static_cast<int>(x), yi = static_cast<int>(y);
          int same = 0, seen = 0;
          for (int dy = -1; dy <= 1; ++dy) {
            int yy = yi + dy;
            if (yy < 0 || yy >= static_cast<int>(ph)) continue;
            for (int dx = -1; dx <= 1; ++dx) {
              int xx = xi + dx;
              if (xx < 0 || xx >= static_cast<int>(pw)) continue;
              ++seen;
              same += at(static_cast<uint32_t>(xx), static_cast<uint32_t>(yy)) == v;
            }
          }
          if (same * 2 <= seen) continue;  // a minority code here: detail, keep it
          const double max_var = (0.6 * step) * (0.6 * step);
          for (int r : kRadii) {
            Win w = box(xi, yi, r, true);
            if (w.var <= max_var) {
              out[o] = static_cast<uint16_t>(std::lround(std::clamp(w.mean, lo, hi)));
              break;
            }
          }
        }
      }
      for (uint32_t y = 0; y < ph; ++y)
        for (uint32_t x = 0; x < pw; ++x) at(x, y) = out[static_cast<size_t>(y) * pw + x];
  };
  if (threads <= 1) {
    for (uint32_t k = 0; k < 4U; ++k) plane(k >> 1, k & 1U);
    return;
  }
  // Planes touch disjoint pixels (different CFA positions), so they can run at once.
  std::vector<std::thread> pool;
  std::atomic<uint32_t> next{0};
  for (int t = 0; t < std::min(threads, 4); ++t) {
    pool.emplace_back([&] {
      for (uint32_t k; (k = next.fetch_add(1)) < 4U;) plane(k >> 1, k & 1U);
    });
  }
  for (auto& t : pool) t.join();
}

// ---------------------------------------------------------------------------
// DaVinci Resolve-ready Adobe CinemaDNG 1.1 / DNG 1.4 writer
// ---------------------------------------------------------------------------
namespace {
struct DngLayout {
  unsigned body_id = 0;
  uint32_t width = 0, height = 0;
  uint16_t black = 512;
  uint8_t cfa_phase = 0;
  int32_t fps_num = 24, fps_den = 1;
  float wb_gain_r = 0, wb_gain_b = 0;
  uint8_t bits = 16;                     // 16, 12, 10, or 8 (12/10/8: codes + LinearizationTable)
  bool lj92 = false;                     // true -> TIFF Compression = 7 (Lossless JPEG)
  uint32_t strip_bytes = 0;              // explicit byte count when lj92 == true
  uint32_t white = 63984;                // in linearised units
  const std::vector<uint16_t>* lin = nullptr;  // code -> 16-bit linear (LinearizationTable), none = linear
  int64_t timecode_frame = -1;           // SMPTE TimeCodes tag (frames from 00:00:00:00), -1 = none
  bool timecode_drop_frame = false;      // SMPTE 12M drop-frame flag (bit 6 of frame BCD byte)
  std::string reel;                      // CinemaDNG ReelName
  uint32_t iso = 0;                      // ISOSpeedRatings (IFD0 per TIFF/EP, and an EXIF IFD); 0 = none
  uint64_t pixel_bytes() const { return lj92 ? uint64_t(strip_bytes) : (uint64_t(width) * height * bits / 8U); }
};

// Everything of a CinemaDNG file before the pixels.
std::vector<uint8_t> cinemadng_header(const DngLayout& L) {
  struct IfdEntry { uint16_t tag, type; uint32_t count, val; bool rel; };
  std::vector<IfdEntry> entries;
  entries.reserve(40);
  std::vector<uint8_t> extra;
  extra.reserve(1024);

  auto add_extra = [&](const std::vector<uint8_t>& blob) -> uint32_t {
    uint32_t off = static_cast<uint32_t>(extra.size());
    extra.insert(extra.end(), blob.begin(), blob.end());
    if (extra.size() & 1U) extra.push_back(0);
    return off;
  };
  auto put_blob = [&](uint16_t tag, uint16_t type, uint32_t count, const std::vector<uint8_t>& b) {
    if (b.size() <= 4) {
      uint32_t v = 0;
      for (size_t i = 0; i < b.size(); ++i) v |= static_cast<uint32_t>(b[i]) << (8 * i);
      entries.push_back({tag, type, count, v, false});
    } else {
      entries.push_back({tag, type, count, add_extra(b), true});
    }
  };
  auto put_str = [&](uint16_t tag, const std::string& s) {
    std::vector<uint8_t> b(s.begin(), s.end());
    b.push_back(0);
    put_blob(tag, 2, static_cast<uint32_t>(b.size()), b);
  };
  auto put_u16 = [&](uint16_t tag, uint16_t v) { entries.push_back({tag, 3, 1, v, false}); };
  auto put_u32 = [&](uint16_t tag, uint32_t v) { entries.push_back({tag, 4, 1, v, false}); };
  auto put_rational = [&](uint16_t tag, uint16_t type, const std::vector<std::pair<int32_t, int32_t>>& v) {
    std::vector<uint8_t> b;
    for (auto [n, d] : v) { wr_i32(b, n); wr_i32(b, d); }
    put_blob(tag, type, static_cast<uint32_t>(v.size()), b);
  };

  auto cfa = cfa_pattern_bytes(L.cfa_phase);
  auto pack4b = [](uint8_t a, uint8_t b, uint8_t c, uint8_t d) -> uint32_t {
    return static_cast<uint32_t>(a) | (static_cast<uint32_t>(b) << 8) |
           (static_cast<uint32_t>(c) << 16) | (static_cast<uint32_t>(d) << 24);
  };

  // Strictly ascending tag order:
  put_u32(254, 0);                        // NewSubfileType = full-res RAW
  put_u32(256, L.width);                  // ImageWidth
  put_u32(257, L.height);                 // ImageLength
  put_u16(258, L.bits);                   // BitsPerSample
  put_u16(259, L.lj92 ? 7 : 1);           // Compression: 7 = Lossless JPEG (LJ92), 1 = Uncompressed
  put_u16(262, 32803);                    // PhotometricInterpretation = CFA
  put_str(271, "Panasonic");              // Make
  put_str(272, lb_raw_product(L.body_id));  // Model
  const size_t strip_idx = entries.size();
  put_u32(273, 0);                        // StripOffsets (patched below)
  put_u16(274, 1);                        // Orientation = TopLeft
  put_u16(277, 1);                        // SamplesPerPixel = 1
  put_u32(278, L.height);                 // RowsPerStrip
  put_u32(279, static_cast<uint32_t>(L.pixel_bytes()));  // StripByteCounts
  put_str(305, "Lightbulb Studio CinemaDNG"); // Software
  entries.push_back({33421, 3, 2, 0x00020002U, false});  // CFARepeatPatternDim = 2x2
  entries.push_back({33422, 1, 4, pack4b(cfa[0], cfa[1], cfa[2], cfa[3]), false});  // CFAPattern
  if (L.iso > 0) {
    // The camera cannot report it yet: the value comes from the export settings. Both places,
    // since readers differ in where they look (LibRaw takes IFD0, most tools the EXIF IFD).
    const uint16_t iso16 = static_cast<uint16_t>(std::min<uint32_t>(L.iso, 65535U));
    std::vector<uint8_t> exif;
    wr_u16(exif, 1);                                  // one entry
    wr_u16(exif, 34855); wr_u16(exif, 3); wr_u32(exif, 1); wr_u16(exif, iso16); wr_u16(exif, 0);
    wr_u32(exif, 0);                                  // no next IFD
    entries.push_back({34665, 4, 1, add_extra(exif), true});  // ExifIFD
    put_u16(34855, iso16);                                     // ISOSpeedRatings (TIFF/EP)
  }
  entries.push_back({50706, 1, 4, pack4b(1, 4, 0, 0), false});  // DNGVersion = 1.4.0.0
  entries.push_back({50707, 1, 4, pack4b(1, 4, 0, 0), false});  // DNGBackwardVersion = 1.4.0.0
  put_str(50708, std::string("Panasonic ") + lb_raw_product(L.body_id));    // UniqueCameraModel
  entries.push_back({50710, 1, 3, pack4b(0, 1, 2, 0), false});  // CFAPlaneColor = RGB
  put_u16(50711, 1);                      // CFALayout = Rectangular
  if (L.lin && !L.lin->empty()) {
    std::vector<uint8_t> t;
    for (uint16_t v : *L.lin) wr_u16(t, v);
    put_blob(50712, 3, static_cast<uint32_t>(L.lin->size()), t);  // LinearizationTable
  }
  entries.push_back({50713, 3, 2, 0x00020002U, false});  // BlackLevelRepeatDim = 2x2
  {
    std::vector<uint8_t> bl;
    for (int i = 0; i < 4; ++i) wr_u32(bl, L.black);
    put_blob(50714, 4, 4, bl);                           // BlackLevel
  }
  put_u32(50717, L.white);                // WhiteLevel: the sensor's clip point after decoding
  {
    std::vector<uint8_t> co; wr_u32(co, 0); wr_u32(co, 0);
    put_blob(50719, 4, 2, co);                           // DefaultCropOrigin
  }
  {
    std::vector<uint8_t> cs; wr_u32(cs, L.width); wr_u32(cs, L.height);
    put_blob(50720, 4, 2, cs);                           // DefaultCropSize
  }
  {
    std::vector<std::pair<int32_t, int32_t>> cm;
    for (auto v : kS5M2XyzToCamA) cm.push_back({v, 10000});
    put_rational(50721, 10, cm);  // ColorMatrix1 (Standard Light A)
    cm.clear();
    for (auto v : kS5M2XyzToCam) cm.push_back({v, 10000});
    put_rational(50722, 10, cm);  // ColorMatrix2 (D65)
  }
  {
    // AsShotNeutral is the camera-space colour of white: 1/gain per channel (G = 1).
    auto day = s5m2_daylight_gains();
    auto neutral = [](float gain) {
      return static_cast<int32_t>(std::lround(10000.0 / std::clamp(static_cast<double>(gain), 0.25, 8.0)));
    };
    put_rational(50728, 5, {{neutral(L.wb_gain_r > 0 ? L.wb_gain_r : day.first), 10000},
                            {10000, 10000},
                            {neutral(L.wb_gain_b > 0 ? L.wb_gain_b : day.second), 10000}});  // AsShotNeutral
  }
  put_rational(50730, 10, {{0, 100}});    // BaselineExposure = 0.0 EV
  put_u16(50778, 17);  // Standard Light A
  put_u16(50779, 21);  // D65
  {
    std::vector<uint8_t> aa; wr_u32(aa, 0); wr_u32(aa, 0); wr_u32(aa, L.height); wr_u32(aa, L.width);
    put_blob(50829, 4, 4, aa);                           // ActiveArea [T, L, B, R]
  }
  if (L.timecode_frame >= 0) {
    // SMPTE 12M time code, BCD: frames, seconds, minutes, hours, then 4 bytes of user bits.
    const int32_t base = std::max<int32_t>(1, static_cast<int32_t>(
        std::lround(static_cast<double>(L.fps_num) / std::max<int32_t>(1, L.fps_den))));
    uint8_t hh = 0, mm = 0, ss = 0, ff = 0;
    ltc::frame_number_to_smpte(L.timecode_frame, base, L.timecode_drop_frame && base == 30, hh, mm, ss, ff);
    auto bcd = [](uint8_t v) { return static_cast<uint8_t>(((v / 10) << 4) | (v % 10)); };
    uint8_t fbyte = bcd(ff);
    if (L.timecode_drop_frame && base == 30) fbyte |= 0x40U;
    std::vector<uint8_t> tc = {fbyte, bcd(ss), bcd(mm), bcd(hh), 0, 0, 0, 0};
    put_blob(51043, 1, 8, tc);                           // TimeCodes
  }
  put_rational(51044, 10, {{L.fps_num, L.fps_den > 0 ? L.fps_den : 1}});  // FrameRate
  if (!L.reel.empty()) put_str(51081, L.reel);           // ReelName

  constexpr uint32_t kIfdOff = 8;
  const uint32_t extra_base = kIfdOff + 2 + static_cast<uint32_t>(entries.size()) * 12 + 4;
  const uint32_t pixel_off = extra_base + static_cast<uint32_t>(extra.size());
  entries[strip_idx].val = pixel_off;

  std::vector<uint8_t> hdr;
  hdr.reserve(pixel_off);
  hdr.push_back('I'); hdr.push_back('I');
  wr_u16(hdr, 42);
  wr_u32(hdr, kIfdOff);
  wr_u16(hdr, static_cast<uint16_t>(entries.size()));
  for (const auto& e : entries) {
    wr_u16(hdr, e.tag);
    wr_u16(hdr, e.type);
    wr_u32(hdr, e.count);
    wr_u32(hdr, e.rel ? e.val + extra_base : e.val);
  }
  wr_u32(hdr, 0);  // next IFD
  hdr.insert(hdr.end(), extra.begin(), extra.end());
  return hdr;
}

// How a frame's 16-bit pixels become DNG samples.
enum class DngCoding { Linear16, Linear10, Curve, Log8 };
struct DngDepth {
  DngCoding coding = DngCoding::Linear16;
  const ExportCurve* curve = nullptr;  // DngCoding::Curve
  const LogBins* bins = nullptr;       // DngCoding::Log8
  std::vector<uint16_t> lin8;          // DngCoding::Log8 table
};

// Settles the depth for a frame: sets L.bits, L.lin, and black and white in the samples' units.
// Depends only on the codec, the requested depth, LJ92 and debanding, never on a frame's k, so
// every frame of a clip has the same header size (Virtual DNG sizes files before decoding them).
void settle_depth(DngLayout& L, uint32_t curve, bool debanded, DngDepth& d) {
  const uint8_t codec = s5rv_curve_codec(curve);
  if (L.bits == 8) {
    // 8-bit stores the LOG codes themselves; the S5RAW2 codecs have too many codes.
    const LogBins* bins = (codec >= 9 && codec <= 14) ? nullptr : log_bins(codec);
    if (bins && !bins->rec.empty() && bins->rec.size() <= 256) {
      d.coding = DngCoding::Log8;
      d.bins = bins;
      for (uint16_t r : bins->rec) d.lin8.push_back(static_cast<uint16_t>(r << 4));
      L.lin = &d.lin8;
      return;
    }
    L.bits = 12;
  }
  if (L.bits == 10 && !L.lj92) L.bits = 12;  // 10-bit is LJ92 only; uncompressed falls back to 12-bit
  if (L.bits == 10 && codec == S5RV_CODEC_LOSSLESS10 && !debanded) {
    // A LOSSLESS10 recording is already on the 10-bit linear grid: stored exactly as recorded.
    d.coding = DngCoding::Linear10;
    L.black = static_cast<uint16_t>(L.black >> 6);
    L.white >>= 6;
    return;
  }
  if (L.bits == 10 && codec == S5RV_CODEC_LOG10_RAW && !debanded) {
    // Preserve exact 10-bit PWL Log-RAW codes with a 1024-entry DNG LinearizationTable
    // (zero double-quantization; PDAF-repaired pixels map smoothly via bins->nearest).
    const LogBins* bins = log_bins(codec);
    if (bins && !bins->rec.empty() && bins->rec.size() <= 1024) {
      d.coding = DngCoding::Log8;
      d.bins = bins;
      d.lin8.reserve(1024);
      for (uint16_t r : bins->rec) d.lin8.push_back(static_cast<uint16_t>(r << 4));
      while (d.lin8.size() < 1024) d.lin8.push_back(static_cast<uint16_t>(4095U << 4));
      L.lin = &d.lin8;
      return;
    }
  }
  if (L.bits == 12 || L.bits == 10) {
    d.coding = DngCoding::Curve;
    d.curve = &export_curve(L.bits, s5rv_curve_noise_model(curve));
    L.lin = &d.curve->lin;
    // Black and white stay in linear units (DNG applies them after the table); a clipped pixel
    // reads back as its code's value.
    L.white = d.curve->lin[d.curve->enc[std::min<uint32_t>(L.white, 65535U)]];
    return;
  }
  L.bits = 16;
  d.coding = DngCoding::Linear16;
}

uint16_t dng_sample(const DngDepth& d, uint16_t v) {
  switch (d.coding) {
    case DngCoding::Linear10: return static_cast<uint16_t>(v >> 6);
    case DngCoding::Curve: return d.curve->enc[v];
    case DngCoding::Log8: {
      return d.bins->nearest[v >> 4];
    }
    default: return v;
  }
}

// A whole DNG file, uncompressed (16-bit LE, 12-bit packed MSB-first, 8-bit) or LJ92
// (L.lj92 == true, TIFF Compression = 7, ITU-T T.81 Lossless JPEG as Blackmagic CinemaDNG uses).
Result<std::vector<uint8_t>> build_dng(DngLayout L, const uint16_t* px, uint32_t curve, bool debanded,
                                       uint8_t* bits_out = nullptr) {
  DngDepth d;
  settle_depth(L, curve, debanded, d);
  if (bits_out) *bits_out = L.bits;

  const size_t n = static_cast<size_t>(L.width) * L.height;
  if (L.lj92) {
    std::vector<uint16_t> tmp;
    const uint16_t* src = px;
    if (d.coding != DngCoding::Linear16) {
      tmp.resize(n);
      for (size_t i = 0; i < n; ++i) tmp[i] = dng_sample(d, px[i]);
      src = tmp.data();
    }
    auto jpeg = lj92_encode_bayer(src, L.width, L.height, L.bits);
    if (!jpeg) return err(jpeg.error());
    L.strip_bytes = static_cast<uint32_t>(jpeg->size());
    auto out = cinemadng_header(L);
    out.insert(out.end(), jpeg->begin(), jpeg->end());
    return out;
  }

  auto out = cinemadng_header(L);
  const size_t h = out.size();
  out.resize(h + static_cast<size_t>(L.pixel_bytes()));
  uint8_t* o = out.data() + h;
  if (L.bits == 16) {
    std::memcpy(o, px, n * 2);
  } else if (L.bits == 12) {
    for (size_t i = 0; i + 1 < n; i += 2) {
      uint32_t a = dng_sample(d, px[i]), b = dng_sample(d, px[i + 1]);
      o[0] = static_cast<uint8_t>(a >> 4);
      o[1] = static_cast<uint8_t>(((a & 0xFU) << 4) | (b >> 8));
      o[2] = static_cast<uint8_t>(b & 0xFFU);
      o += 3;
    }
  } else {
    for (size_t i = 0; i < n; ++i) o[i] = static_cast<uint8_t>(dng_sample(d, px[i]));
  }
  return out;
}

DngLayout layout_from_params(const DngFrameParams& p) {
  DngLayout L;
  L.width = p.width; L.height = p.height;
  L.black = p.black_level; L.cfa_phase = p.cfa_phase;
  L.fps_num = p.fps_num; L.fps_den = p.fps_den;
  L.wb_gain_r = p.wb_gain_r; L.wb_gain_b = p.wb_gain_b;
  L.bits = p.dng_bits; L.lj92 = p.dng_lj92;
  L.white = p.white_level ? p.white_level : s5rv_white_level(p.codec_id);
  L.timecode_frame = p.timecode_frame;
  L.timecode_drop_frame = p.timecode_drop_frame;
  L.reel = p.reel;
  L.iso = p.iso;
  L.body_id = p.body_id;
  return L;
}

Status write_file_bytes(const fs::path& path, const std::vector<uint8_t>& bytes) {
  if (auto* b = card_backend(path)) return b->write(path.generic_string(), bytes);
  std::error_code ec;
  fs::create_directories(path.parent_path(), ec);
  std::ofstream fo(path, std::ios::binary | std::ios::trunc);
  if (!fo) return err("Could not create " + path.string());
  fo.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  if (!fo) return err("Write failed for " + path.string());
  return {};
}
}  // namespace

uint64_t cinemadng_uncompressed_size(const DngFrameParams& p) {
  DngLayout L = layout_from_params(p);
  L.lj92 = false;
  DngDepth d;
  settle_depth(L, p.codec_id, p.debanded, d);
  return static_cast<uint64_t>(cinemadng_header(L).size()) + L.pixel_bytes();
}

Result<std::vector<uint8_t>> build_cinemadng_frame(const DngFrameParams& p,
                                                   const uint16_t* pixels_u16le,
                                                   uint8_t* bits_used_out) {
  if (!pixels_u16le || p.width < 2 || p.height < 2) return err("Invalid DNG dimensions");
  return build_dng(layout_from_params(p), pixels_u16le, p.codec_id, p.debanded, bits_used_out);
}

std::vector<uint8_t> build_bwf_wav_header(uint64_t stereo_frames,
                                          uint32_t sample_rate,
                                          uint64_t time_reference_samples,
                                          const std::string& description, unsigned body_id) {
  // EBU Tech 3285 Broadcast WAV (RIFF WAVE + 602-byte bext + 16-byte fmt + data header)
  constexpr uint32_t kBextSize = 602;
  uint64_t max_data = 0xFFFFFFFFull - (4 + 8 + kBextSize + 8 + 16 + 8);
  uint32_t data_bytes = static_cast<uint32_t>(std::min<uint64_t>(stereo_frames * 4ULL, max_data));
  uint32_t riff_size = 4 + (8 + kBextSize) + (8 + 16) + (8 + data_bytes);

  std::vector<uint8_t> buf;
  buf.reserve(12 + 8 + kBextSize + 24 + 8);
  auto put_str = [&](const std::string& s, size_t field_len) {
    size_t n = std::min(s.size(), field_len);
    buf.insert(buf.end(), s.begin(), s.begin() + static_cast<std::ptrdiff_t>(n));
    buf.insert(buf.end(), field_len - n, 0);
  };
  buf.insert(buf.end(), {'R', 'I', 'F', 'F'}); wr_u32(buf, riff_size);
  buf.insert(buf.end(), {'W', 'A', 'V', 'E'});

  // 'bext' chunk (602 bytes: 256 Description, 32 Originator, 32 OriginatorRef,
  // 10 OriginationDate, 8 OriginationTime, 8 TimeReference, 2 Version, 64 UMID, 190 Reserved)
  buf.insert(buf.end(), {'b', 'e', 'x', 't'}); wr_u32(buf, kBextSize);
  put_str(description.empty() ? "Lightbulb RAW Audio" : description, 256);
  put_str("Lumix Lightbulb Studio", 32);
  put_str(lb_raw_product(body_id), 32);
  put_str("2026-01-01", 10);
  put_str("00:00:00", 8);
  wr_u32(buf, static_cast<uint32_t>(time_reference_samples & 0xFFFFFFFFULL));
  wr_u32(buf, static_cast<uint32_t>(time_reference_samples >> 32));
  wr_u16(buf, 1);  // BWF Version 1
  buf.insert(buf.end(), 64 + 190, 0);

  // 'fmt ' chunk (PCM 16-bit stereo)
  buf.insert(buf.end(), {'f', 'm', 't', ' '}); wr_u32(buf, 16);
  wr_u16(buf, 1);  // PCM
  wr_u16(buf, 2);  // stereo
  wr_u32(buf, sample_rate);
  wr_u32(buf, sample_rate * 4);
  wr_u16(buf, 4);
  wr_u16(buf, 16);

  // 'data' chunk header
  buf.insert(buf.end(), {'d', 'a', 't', 'a'}); wr_u32(buf, data_bytes);
  return buf;
}

Status write_cinemadng_16bit(const fs::path& path,
                             const uint16_t* pixels_u16le,
                             uint32_t width, uint32_t height,
                             uint16_t black_level,
                             uint8_t cfa_phase,
                             int32_t fps_num, int32_t fps_den,
                             float wb_gain_r, float wb_gain_b,
                             uint16_t white_level) {
  if (!pixels_u16le || width < 2 || height < 2) return err("Invalid DNG dimensions");
  DngLayout L;
  L.width = width; L.height = height; L.black = black_level; L.cfa_phase = cfa_phase;
  L.fps_num = fps_num; L.fps_den = fps_den; L.wb_gain_r = wb_gain_r; L.wb_gain_b = wb_gain_b;
  L.white = white_level ? white_level : s5rv_white_level(0);
  auto bytes = build_dng(L, pixels_u16le, 0, false);
  if (!bytes) return err(bytes.error());
  return write_file_bytes(path, *bytes);
}

Status write_cinemadng_lj92(const fs::path& path,
                            const uint16_t* pixels_u16le,
                            uint32_t width, uint32_t height,
                            uint16_t black_level,
                            uint8_t cfa_phase,
                            int32_t fps_num, int32_t fps_den,
                            uint8_t precision,
                            float wb_gain_r, float wb_gain_b,
                            uint16_t white_level) {
  if (!pixels_u16le || width < 2 || height < 2) return err("Invalid DNG dimensions");
  DngLayout L;
  L.width = width; L.height = height; L.black = black_level; L.cfa_phase = cfa_phase;
  L.fps_num = fps_num; L.fps_den = fps_den; L.wb_gain_r = wb_gain_r; L.wb_gain_b = wb_gain_b;
  L.bits = (precision == 10 || precision == 12 || precision == 16) ? precision : 12;
  L.lj92 = true;
  L.white = white_level ? white_level : s5rv_white_level(0);
  auto bytes = build_dng(L, pixels_u16le, 0, false);
  if (!bytes) return err(bytes.error());
  return write_file_bytes(path, *bytes);
}

Result<RawClipDetail> inspect_s5rv_clip_detailed(const fs::path& clip_path) {
  auto w = walk_clip(clip_path, true);
  if (!w) return err(w.error());
  RawClipDetail det;
  det.info   = std::move(w->info);
  det.frames = std::move(w->frames);
  det.audio  = std::move(w->audio);
  auto& info = det.info;
  if (!det.frames.empty()) {
    det.avg_encode_ms = (w->sum_enc_us / static_cast<double>(det.frames.size())) / 1000.0;
    det.max_encode_ms = static_cast<double>(w->max_enc_us) / 1000.0;
    double raw16_total = static_cast<double>(info.width) * static_cast<double>(info.height) * 2.0 *
                         static_cast<double>(det.frames.size());
    double raw12_total = static_cast<double>(info.width) * static_cast<double>(info.height) * 1.5 *
                         static_cast<double>(det.frames.size());
    if (w->total_payload > 0) {
      det.compression_ratio     = raw16_total / static_cast<double>(w->total_payload);
      det.compression_ratio_12b = raw12_total / static_cast<double>(w->total_payload);
    }
    if (det.frames.size() >= 2 && det.frames.back().ticks > det.frames.front().ticks) {
      double dur_s = static_cast<double>(det.frames.back().ticks - det.frames.front().ticks) /
                     static_cast<double>(info.cntvct_hz);
      if (dur_s > 0.0) det.avg_mbps = (static_cast<double>(w->total_payload) / 1e6) / dur_s;
    }
  }
  // Optional sidecar RAWnnn.TXT next to RAWnnn.BIN
  fs::path txt_path = clip_path;
  txt_path.replace_extension(".TXT");
  if (!side_file_exists(txt_path)) txt_path.replace_extension(".txt");
  auto parse_txt_val = [](const std::string& txt, const char* key) -> std::string {
    const std::string k = std::string(key) + "=";
    size_t pos = 0;
    while (pos < txt.size()) {
      size_t nl = txt.find('\n', pos);
      size_t end = (nl == std::string::npos) ? txt.size() : nl;
      std::string line = txt.substr(pos, end - pos);
      if (!line.empty() && line.back() == '\r') line.pop_back();
      if (line.rfind(k, 0) == 0) return line.substr(k.size());
      pos = (nl == std::string::npos) ? txt.size() : nl + 1;
    }
    return {};
  };
  if (auto txt = read_side_text(txt_path, 32 * 1024)) {
    det.sidecar_txt = *txt;
    resolve_clip_tap(det.info, &det.sidecar_txt);
    if (det.iso == 0) {
      std::string iso_s = parse_txt_val(det.sidecar_txt, "ISO");
      if (!iso_s.empty()) {
        int v = std::atoi(iso_s.c_str());
        if (v > 0 && v <= 204800) det.iso = static_cast<uint32_t>(v);
      }
    }
  }
  // The ISO: the first frame's first slice names its ISO noise model (16 B header + 4 B extension).
  if (!det.frames.empty() && info.codec_id >= 9 && info.codec_id <= 14 && det.frames[0].payload_bytes >= 20) {
    if (auto rd = RawFileReader::open(info.path)) {
      uint8_t h[20];
      if ((*rd)->read_at(det.frames[0].payload_offset, h, sizeof(h)) &&
          rd_u32(h) == S5R2_SLICE_MAGIC && (h[9] & S5R2_SLICE_FLAG_NOISE_ISO))
        det.iso = s5r2_iso_of_model(h[16]);
    }
  }
  // The manual noise model may differ from actual exposure (e.g. RAW429).
  // Never substitute the end-of-take Auto ISO for the starting value.
  const std::string start_iso = parse_txt_val(det.sidecar_txt, "CAMERA_ISO_START");
  if (!start_iso.empty() && start_iso.size() <= 6 && start_iso.find_first_not_of("0123456789") == std::string::npos) {
    unsigned iso = unsigned(std::atoi(start_iso.c_str()));
    if (iso && iso <= 204800) det.iso = iso;
  }
  // Issue #15: S5 II 6K 1x1 full-readout measured lens-cap black level sits slightly below the
  // nominal 512 header value (505 at ISO 640-4000, 499 at ISO 12800, 495 at ISO 25600).
  if (info.tap_id == 2 && info.black_level == 512 && det.iso > 0) {
    if (det.iso > 16000U) info.black_level = 495;
    else if (det.iso > 6400U) info.black_level = 499;
    else info.black_level = 505;
  }
  // Auto-detect SMPTE 12M audio LTC from first ~2.5 s of in-clip S5AU audio or sidecar WAV.
  if (info.audio_in_clip && !det.audio.empty() && !det.frames.empty()) {
    if (auto rd = RawFileReader::open(info.path)) {
      const int64_t scan_s0 = static_cast<int64_t>(det.audio.front().first_sample);
      const uint64_t avail = info.audio_end_sample > info.audio_first_sample
                                 ? (info.audio_end_sample - info.audio_first_sample)
                                 : 0ULL;
      const size_t scan_n = static_cast<size_t>(std::min<uint64_t>(avail, kRawAudioRate * 3ULL));
      if (scan_n >= 2048U) {
        std::vector<int16_t> pcm(scan_n * 2U);
        if (read_clip_audio(det, **rd, scan_s0, scan_n, pcm.data())) {
          auto ltc = ltc::decode_pcm_stereo(pcm.data(), scan_n, kRawAudioRate, info.fps_num, info.fps_den);
          if (ltc.valid) {
            ltc.scan_first_sample = scan_s0;
            const double f0_samp = raw_audio_sample_at_ticks(info, det.frames.front().ticks);
            const int64_t f0_tc = ltc::frame_number_at_sample(ltc, f0_samp, kRawAudioRate);
            det.ltc = ltc;
            det.ltc_start_tc = ltc::format_frame_number(f0_tc, ltc.fps_base, ltc.drop_frame);
          }
        }
      }
    }
  } else if (!info.audio_wav_path.empty() && !card_backend(info.audio_wav_path)) {
    auto ltc = ltc::decode_wav_file(info.audio_wav_path, 3.0, info.fps_num, info.fps_den);
    if (ltc.valid) {
      const int64_t f0_tc = ltc::frame_number_at_sample(ltc, 0.0, kRawAudioRate);
      det.ltc = ltc;
      det.ltc_start_tc = ltc::format_frame_number(f0_tc, ltc.fps_base, ltc.drop_frame);
    }
  }
  // Fallback to camera-recorded sidecar TIMECODE_START / AUDIO_LTC_START (TOD, Jam-Sync, Record Run).
  if (det.ltc_start_tc.empty() && !det.sidecar_txt.empty()) {
    std::string tc = parse_txt_val(det.sidecar_txt, "TIMECODE_START");
    if (tc.empty()) tc = parse_txt_val(det.sidecar_txt, "AUDIO_LTC_START");
    if (tc.size() == 11 && tc[2] == ':' && tc[5] == ':' && (tc[8] == ':' || tc[8] == ';')) {
      det.ltc_start_tc = tc;
    }
  }
  return det;
}

int s5rv_correct_pdaf_rows(uint16_t* px, uint32_t width, uint32_t height,
                           uint16_t black_level, uint8_t cfa_phase, uint32_t file_flags) {
  if (!px || width < 64 || height < 48 || (width & 1U) || (height & 1U)) return -1;
  const auto cfa = cfa_pattern_bytes(cfa_phase);
  uint32_t b_row = 1, b_col = 1;
  for (uint32_t k = 0; k < 4U; ++k) {
    if (cfa[k] == 2U) { b_row = k >> 1; b_col = k & 1U; break; }
  }

  // The recorder centers the 1x1 window on 3968 active rows. The
  // downsampler in kern_raw_rec.c skips absolute Blue row 5 mod 12.
  // Never infer this geometry from a legacy file's dimensions alone.
  const unsigned tap = (file_flags & kS5rvFlagTapMask) >> kS5rvFlagTapShift;
  if (tap == 1 || tap == 3) return -1;
  const bool centered = tap == 2 && cfa_phase == 0 &&
      ((width == 5952 && (height == 3968 || height == 3348 || height == 2496)) ||
       (width == 5120 && height == 2144) ||
       (width == 4096 && (height == 2160 || height == 1712)) ||
       (width == 1920 && height == 1080));
  uint32_t y_mod;
  if (centered) {
    y_mod = (5U + 12U - ((3968U - height) / 2U) % 12U) % 12U;
  } else {
    // Legacy files lack geometry. Compare mean Blue signal over all rows
    // of each phase against the median. Accept dark and negative offsets,
    // but leave ambiguous periodic detail alone.
    double mean[6]{};
    unsigned count[6]{};
    for (uint32_t y = b_row + 12; y + 12 < height; y += 2) {
      unsigned p = (y % 12) / 2;
      for (uint32_t x = b_col + 8; x + 8 < width; x += 8) {
        mean[p] += px[size_t(y) * width + x];
        ++count[p];
      }
    }
    std::array<double, 6> sorted{};
    for (unsigned p = 0; p < 6; ++p) {
      if (count[p] < 32) return -1;
      sorted[p] = mean[p] = mean[p] / count[p] - black_level;
    }
    std::sort(sorted.begin(), sorted.end());
    double mid = (sorted[2] + sorted[3]) * .5;
    double best = 0, next = 0;
    y_mod = 0;
    for (unsigned p = 0; p < 6; ++p) {
      double excess = std::abs(mean[p] - mid);
      if (excess > best) {
        next = best;
        best = excess;
        y_mod = 2 * p + b_row;
      } else next = std::max(next, excess);
    }
    if (best < std::max(16., .08 * std::abs(mid)) || best < 3 * next) return -1;
  }
  for (uint32_t y = y_mod; y < height; y += 12U) {
    uint16_t* row_c = px + static_cast<size_t>(y) * width;
    if (y >= 2U && y + 2U < height) {
      const uint16_t* row_u = px + static_cast<size_t>(y - 2U) * width;
      const uint16_t* row_d = px + static_cast<size_t>(y + 2U) * width;
      for (uint32_t x = b_col; x < width; x += 2U) {
        row_c[x] = static_cast<uint16_t>((static_cast<uint32_t>(row_u[x]) + static_cast<uint32_t>(row_d[x]) + 1U) >> 1);
      }
    } else if (y + 2U < height) {
      const uint16_t* row_d = px + static_cast<size_t>(y + 2U) * width;
      for (uint32_t x = b_col; x < width; x += 2U) row_c[x] = row_d[x];
    } else if (y >= 2U) {
      const uint16_t* row_u = px + static_cast<size_t>(y - 2U) * width;
      for (uint32_t x = b_col; x < width; x += 2U) row_c[x] = row_u[x];
    }
  }
  return static_cast<int>(y_mod);
}

size_t s5rv_correct_hot_pixels(uint16_t* px, uint32_t width, uint32_t height,
                               uint16_t black_level, uint32_t file_flags, int threads) {
  if (!px || width < 64 || height < 48 || (width & 1U) || (height & 1U)) return 0;
  const unsigned tap = (file_flags & kS5rvFlagTapMask) >> kS5rvFlagTapShift;
  // The binned tap already has hardware DPC. Only correct strong residual
  // outliers there. Always work after decompression, in linear sensor units.

  if (threads <= 0) {
    threads = static_cast<int>(std::thread::hardware_concurrency());
    if (threads > 4) threads = 4;
  }
  if (threads < 1) threads = 1;
  if (static_cast<uint32_t>(threads) > (height - 6U) / 8U) {
    threads = std::max(1, static_cast<int>((height - 6U) / 8U));
  }

  struct Fix {
    size_t idx;
    uint16_t val;
  };
  std::vector<std::vector<Fix>> per_thread(static_cast<size_t>(threads));

  auto worker = [&](int tid) {
    const uint32_t y0 = 3U + ((height - 6U) * static_cast<uint32_t>(tid)) / static_cast<uint32_t>(threads);
    const uint32_t y1 = 3U + ((height - 6U) * static_cast<uint32_t>(tid + 1)) / static_cast<uint32_t>(threads);
    auto& out = per_thread[static_cast<size_t>(tid)];
    const int kAbsFloor = tap == 1 ? 512 : 176;
    const uint16_t kFloor16 = static_cast<uint16_t>(kAbsFloor);
    const uint32_t x_end = width - 3U;

    auto inspect_pixel = [&](uint32_t y, uint32_t cx,
                             const uint16_t* ru, const uint16_t* rc, const uint16_t* rd) {
      const int vi = rc[cx];
      const int li = rc[cx - 2];
      const int ri = rc[cx + 2];
      const bool cand_hot  = (vi > li + kAbsFloor) && (vi > ri + kAbsFloor);
      const bool cand_dead = !cand_hot && (vi + kAbsFloor < li) && (vi + kAbsFloor < ri);
      if (!cand_hot && !cand_dead) return;

      const int ui = ru[cx];
      const int di = rd[cx];
      if (cand_hot) {
        if (vi <= ui + kAbsFloor || vi <= di + kAbsFloor) return;
      } else {
        if (vi + kAbsFloor >= ui || vi + kAbsFloor >= di) return;
      }

      const int ul = ru[cx - 2], ur = ru[cx + 2], dl = rd[cx - 2], dr = rd[cx + 2];
      const int mx = std::max({li, ri, ui, di, ul, ur, dl, dr});
      const int mn = std::min({li, ri, ui, di, ul, ur, dl, dr});
      const int rng = mx - mn;
      const int sig = std::max(0, (cand_hot ? mx : mn) - static_cast<int>(black_level));
      const int diff = cand_hot ? (vi - mx) : (mn - vi);
      const int thr = cand_hot
          ? std::max({kAbsFloor, (rng * 5) >> 2, sig >> 2})
          : std::max({kAbsFloor * 2, rng * 2, sig >> 2});
      if (diff <= thr) return;

      // Cross-channel optical-PSF guard: a real pinpoint highlight or sharp edge also
      // lifts the 4 immediate orthogonal neighbors above their outer ring (distance 3);
      // a single defective photodiode leaves its adjacent cross-channel sites flat.
      const uint16_t* r1u = px + static_cast<size_t>(y - 1U) * width;
      const uint16_t* r1d = px + static_cast<size_t>(y + 1U) * width;
      const uint16_t* r3u = px + static_cast<size_t>(y - 3U) * width;
      const uint16_t* r3d = px + static_cast<size_t>(y + 3U) * width;
      const int c_in  = static_cast<int>(r1u[cx]) + static_cast<int>(r1d[cx]) +
                        static_cast<int>(rc[cx - 1]) + static_cast<int>(rc[cx + 1]);
      const int c_out = static_cast<int>(r3u[cx]) + static_cast<int>(r3d[cx]) +
                        static_cast<int>(rc[cx - 3]) + static_cast<int>(rc[cx + 3]);
      const int cross_spike = (c_in - c_out) >> 2;
      if (cand_hot && (cross_spike > 160 || (cross_spike > diff / 12 && cross_spike > 96))) return;
      if (cand_dead && (-cross_spike > 160 || (-cross_spike > diff / 12 && -cross_spike > 96))) return;

      // Edge-directed same-color interpolation along the smoother axis.
      const int dh = std::abs(li - ri);
      const int dv = std::abs(ui - di);
      int rep;
      if (dh * 2 < dv)      rep = (li + ri + 1) >> 1;
      else if (dv * 2 < dh) rep = (ui + di + 1) >> 1;
      else                  rep = (li + ri + ui + di + 2) >> 2;
      out.push_back({static_cast<size_t>(y) * width + cx, static_cast<uint16_t>(rep)});
    };

    for (uint32_t y = y0; y < y1; ++y) {
      const uint16_t* ru = px + static_cast<size_t>(y - 2U) * width;
      const uint16_t* rc = px + static_cast<size_t>(y) * width;
      const uint16_t* rd = px + static_cast<size_t>(y + 2U) * width;
      uint32_t x = 3U;
      // Branchless 16-pixel prefilter (auto-vectorizes on SSE2/AVX2/NEON).
      for (; x + 16U <= x_end; x += 16U) {
        const uint16_t* p  = rc + x;
        const uint16_t* pl = rc + x - 2U;
        const uint16_t* pr = rc + x + 2U;
        uint16_t hit = 0;
        for (int k = 0; k < 16; ++k) {
          const uint16_t v = p[k], l = pl[k], r = pr[k];
          const uint16_t mx = l > r ? l : r;
          const uint16_t mn = l < r ? l : r;
          const uint16_t v_sub  = v > kFloor16 ? static_cast<uint16_t>(v - kFloor16) : uint16_t(0);
          const uint16_t mn_sub = mn > kFloor16 ? static_cast<uint16_t>(mn - kFloor16) : uint16_t(0);
          hit |= static_cast<uint16_t>((v_sub > mx) | (mn_sub > v));
        }
        if (!hit) continue;
        for (int k = 0; k < 16; ++k) inspect_pixel(y, x + static_cast<uint32_t>(k), ru, rc, rd);
      }
      for (; x < x_end; ++x) inspect_pixel(y, x, ru, rc, rd);
    }
  };

  if (threads == 1) {
    worker(0);
  } else {
    std::vector<std::thread> pool;
    pool.reserve(static_cast<size_t>(threads - 1));
    for (int t = 1; t < threads; ++t) pool.emplace_back(worker, t);
    worker(0);
    for (auto& th : pool) th.join();
  }

  size_t total = 0;
  for (const auto& v : per_thread) {
    total += v.size();
    for (const auto& f : v) px[f.idx] = f.val;
  }
  return total;
}

Status decode_s5rv_frame_into(const RawClipDetail& clip, size_t frame_idx,
                              RawFileReader* reader, RawDecodeScratch& scratch,
                              uint32_t* curve_out, int threads) {
  if (frame_idx >= clip.frames.size()) return err("Frame index out of range");
  const auto& fe = clip.frames[frame_idx];
  std::unique_ptr<RawFileReader> own;
  if (!reader) {
    auto r = RawFileReader::open(clip.info.path);
    if (!r) return err(r.error());
    own = std::move(*r);
    reader = own.get();
  }
  if (scratch.payload.size() < fe.payload_bytes) scratch.payload.resize(fe.payload_bytes);
  if (!reader->read_at(fe.payload_offset, scratch.payload.data(), fe.payload_bytes)) {
    return err("Could not read frame payload");
  }
  if ((fe.flags & 1U) && crc32_iso(scratch.payload.data(), fe.payload_bytes) != fe.payload_crc32) {
    return err("Frame payload CRC mismatch");
  }
  const uint8_t codec_id = s5rv_frame_codec(clip.info, fe.flags);
  if (codec_id >= 18 && codec_id <= 23) {
    if (curve_out) *curve_out = codec_id;
    auto st = decode_hw_rcm_into(codec_id, scratch.payload.data(), fe.payload_bytes,
                                 clip.info.width, clip.info.height, scratch.bayer, threads);
    if (!st.ok()) return st;
  } else {
    auto pix = decode_s5rv_payload(codec_id, scratch.payload.data(), fe.payload_bytes,
                                   clip.info.width, clip.info.height, clip.info.file_flags, curve_out);
    if (!pix) return err(pix.error());
    scratch.bayer = std::move(*pix);
  }
  (void)s5rv_correct_pdaf_rows(scratch.bayer.data(), clip.info.width, clip.info.height,
                               clip.info.black_level, clip.info.cfa_phase, clip.info.file_flags);
  (void)s5rv_correct_hot_pixels(scratch.bayer.data(), clip.info.width, clip.info.height,
                                clip.info.black_level, clip.info.file_flags, threads);
  return {};
}

Result<std::vector<uint16_t>> decode_s5rv_frame_at(const RawClipDetail& clip, size_t frame_idx, RawFileReader* reader,
                                                   uint32_t* curve_out) {
  RawDecodeScratch scratch;
  auto st = decode_s5rv_frame_into(clip, frame_idx, reader, scratch, curve_out, 0);
  if (!st.ok()) return err(st.error());
  return std::move(scratch.bayer);
}

RawPreviewImage demosaic_bayer_preview(const uint16_t* pixels_u16le,
                                       uint32_t width, uint32_t height,
                                       uint16_t black_level,
                                       uint8_t cfa_phase,
                                       float exposure_ev,
                                       int wb_preset,
                                       int view_mode,
                                       uint16_t white_level,
                                       bool full_res,
                                       int threads,
                                       int downsample,
                                       std::vector<uint8_t>* reuse_rgba) {
  RawPreviewImage img;
  if (!pixels_u16le || width < 4 || height < 4) return img;
  if (reuse_rgba) {
    img.rgba = std::move(*reuse_rgba);
    reuse_rgba->clear();
  }
  const bool qtr = !full_res && downsample >= 2 && width >= 8 && height >= 8;
  uint32_t pw = qtr ? (width / 4U) : (width / 2U);
  uint32_t ph = qtr ? (height / 4U) : (height / 2U);
  img.width = full_res ? width : pw;
  img.height = full_res ? height : ph;
  const size_t need_bytes = static_cast<size_t>(img.width) * img.height * 4U;
  if (img.rgba.size() != need_bytes) img.rgba.resize(need_bytes);

  const float blk = static_cast<float>(black_level);
  const uint16_t white = white_level ? white_level : s5rv_white_level(0);
  const float inv_range = 1.0f / std::max(1.0f, static_cast<float>(white) - blk);

  // CFA channel index inside a 2x2 Bayer cell [tl, tr, bl, br]: 0=R, 1=G, 2=B
  auto pat = cfa_pattern_bytes(cfa_phase);
  int r_idx = 0, g0_idx = 1, g1_idx = 2, b_idx = 3;
  bool found_g0 = false;
  for (int k = 0; k < 4; ++k) {
    if (pat[k] == 0) r_idx = k;
    else if (pat[k] == 2) b_idx = k;
    else if (!found_g0) { g0_idx = k; found_g0 = true; }
    else g1_idx = k;
  }

  float wb_r = s5m2_daylight_gains().first, wb_b = s5m2_daylight_gains().second;  // DNG default
  const float wb_g = 1.0f;
  if (wb_preset == 1) {  // Tungsten
    std::tie(wb_r, wb_b) = s5m2_tungsten_gains();
  } else if (wb_preset == 2) {  // Auto Gray-World sampled on a 32x32 grid
    double sr = 1e-3, sg = 1e-3, sb = 1e-3;
    uint32_t sy_step = std::max<uint32_t>(1U, ph / 32U);
    uint32_t sx_step = std::max<uint32_t>(1U, pw / 32U);
    for (uint32_t y = 0; y < ph; y += sy_step) {
      const uint16_t* r0 = pixels_u16le + static_cast<size_t>(y * 2U) * width;
      const uint16_t* r1 = r0 + width;
      for (uint32_t x = 0; x < pw; x += sx_step) {
        float c[4] = {
            std::max(0.0f, static_cast<float>(r0[x * 2U]) - blk),
            std::max(0.0f, static_cast<float>(r0[x * 2U + 1U]) - blk),
            std::max(0.0f, static_cast<float>(r1[x * 2U]) - blk),
            std::max(0.0f, static_cast<float>(r1[x * 2U + 1U]) - blk),
        };
        if (r0[x * 2U] >= white || r0[x * 2U + 1U] >= white || r1[x * 2U] >= white || r1[x * 2U + 1U] >= white)
          continue;  // clipped cells are not grey
        sr += c[r_idx];
        sg += 0.5 * (c[g0_idx] + c[g1_idx]);
        sb += c[b_idx];
      }
    }
    wb_r = std::clamp(static_cast<float>(sg / sr), 0.7f, 3.2f);
    wb_b = std::clamp(static_cast<float>(sg / sb), 0.7f, 3.2f);
  }

  const float ev_gain = std::pow(2.0f, exposure_ev);
  // After white balance every channel clips at the same level, so clipped highlights stay white
  // instead of turning pink (the lowest gain, normally G's 1.0, sets it).
  const float clip_lvl = std::min({wb_r, wb_g, wb_b});
  // All views put the sensor's clip point at scene-linear 5.76 (V-Log's own scale), so 18% grey
  // sits about 5 stops under clip and EV means the same thing in each.
  // LUT view: extended Reinhard to a display white at that clip point, then the sRGB curve:
  // 18% grey lands near 43% like a V-Log to Rec.709 LUT, highlights roll off instead of clipping.
  static const auto srgb_lut = [] {
    std::array<uint8_t, 4096> t{};
    constexpr float kClip = 5.76f;
    for (size_t i = 0; i < 4096; ++i) {
      float lin = (static_cast<float>(i) / 4095.0f) * kClip;
      float v = lin * (1.0f + lin / (kClip * kClip)) / (1.0f + lin);
      float s = (v <= 0.0031308f) ? (12.92f * v) : (1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f);
      t[i] = static_cast<uint8_t>(std::clamp(s * 255.0f + 0.5f, 0.0f, 255.0f));
    }
    return t;
  }();

  // Official Panasonic V-Log OETF LUT (4096 entries; 0..1 sensor scaled to 5.76 linear
  // so 18% grey ~5 stops below clip maps to 42.3% IRE and sensor clip maps to ~78.2% IRE).
  static const auto vlog_lut = [] {
    std::array<uint8_t, 4096> t{};
    for (size_t i = 0; i < 4096; ++i) {
      float lin = (static_cast<float>(i) / 4095.0f) * 5.76f;
      float vl = (lin < 0.01f) ? (5.6f * lin + 0.125f)
                               : (0.241514f * std::log10(lin + 0.00873f) + 0.598206f);
      t[i] = static_cast<uint8_t>(std::clamp(vl * 255.0f + 0.5f, 0.0f, 255.0f));
    }
    return t;
  }();

  const auto& tone_lut = view_mode == 1 ? vlog_lut : srgb_lut;

  // Convert the same white-balanced camera RGB to each view’s corresponding primaries.
  static const M3 k709 = cam_to_rgb(rgb_to_xyz(0.640, 0.330, 0.300, 0.600, 0.150, 0.060));
  static const M3 kVGamut = cam_to_rgb(rgb_to_xyz(0.730, 0.280, 0.165, 0.840, 0.100, -0.030));
  const M3& cm = view_mode == 1 ? kVGamut : k709;
  const float m00 = float(cm[0]), m01 = float(cm[1]), m02 = float(cm[2]);
  const float m10 = float(cm[3]), m11 = float(cm[4]), m12 = float(cm[5]);
  const float m20 = float(cm[6]), m21 = float(cm[7]), m22 = float(cm[8]);

  const unsigned nt_full = threads > 0 ? static_cast<unsigned>(std::clamp(threads, 1, 8))
                                       : std::clamp(std::thread::hardware_concurrency(), 1U, 8U);
  if (full_res) {
    // Bilinear: each colour is the 1-2-1 weighted mean of its own sites in the 3x3 around the
    // pixel, which is the site itself where it has that colour (edges mirror).
    const int chan_of[4] = {pat[0], pat[1], pat[2], pat[3]};  // 0=R 1=G 2=B per 2x2 position
    const float wbg[3] = {wb_r, wb_g, wb_b};
    const unsigned nt = nt_full;
    std::vector<std::array<uint32_t, 64>> hists(nt);
    std::vector<uint64_t> clips(nt, 0);
    auto band = [&](unsigned t) {
      auto& hist = hists[t];
      hist.fill(0);
      const uint32_t y0 = height * t / nt, y1 = height * (t + 1) / nt;
      for (uint32_t y = y0; y < y1; ++y) {
        const uint32_t ys[3] = {y ? y - 1 : 1U, y, y + 1 < height ? y + 1 : height - 2};
        uint8_t* d = img.rgba.data() + static_cast<size_t>(y) * width * 4U;
        for (uint32_t x = 0; x < width; ++x) {
          const uint32_t xs[3] = {x ? x - 1 : 1U, x, x + 1 < width ? x + 1 : width - 2};
          float sum[3] = {0, 0, 0}, wsum[3] = {0, 0, 0};
          for (int j = 0; j < 3; ++j) {
            const uint16_t* row = pixels_u16le + static_cast<size_t>(ys[j]) * width;
            for (int i = 0; i < 3; ++i) {
              const int ch = chan_of[((ys[j] & 1U) << 1) | (xs[i] & 1U)];
              const float w = float((j == 1 ? 2 : 1) * (i == 1 ? 2 : 1));
              sum[ch] += w * std::max(0.0f, static_cast<float>(row[xs[i]]) - blk);
              wsum[ch] += w;
            }
          }
          const uint16_t own = pixels_u16le[static_cast<size_t>(y) * width + x];
          if (own >= white) ++clips[t];
          float c3[3];
          for (int k = 0; k < 3; ++k)
            c3[k] = std::min(sum[k] / wsum[k] * inv_range * wbg[k], clip_lvl) * ev_gain;
          float sr = std::clamp(m00 * c3[0] + m01 * c3[1] + m02 * c3[2], 0.0f, 1.0f);
          float sg = std::clamp(m10 * c3[0] + m11 * c3[1] + m12 * c3[2], 0.0f, 1.0f);
          float sb = std::clamp(m20 * c3[0] + m21 * c3[1] + m22 * c3[2], 0.0f, 1.0f);
          uint8_t R = tone_lut[static_cast<size_t>(sr * 4095.0f)];
          uint8_t G = tone_lut[static_cast<size_t>(sg * 4095.0f)];
          uint8_t B = tone_lut[static_cast<size_t>(sb * 4095.0f)];
          d[0] = R; d[1] = G; d[2] = B; d[3] = 255;
          d += 4;
          hist[std::min<size_t>(63U, ((77U * R + 150U * G + 29U * B) >> 8) >> 2)]++;
        }
      }
    };
    std::vector<std::thread> th;
    for (unsigned t = 1; t < nt; ++t) th.emplace_back(band, t);
    band(0);
    for (auto& t : th) t.join();
    uint64_t clipped_all = 0;
    for (unsigned t = 0; t < nt; ++t) {
      clipped_all += clips[t];
      for (size_t i = 0; i < 64; ++i) img.hist_luma[i] += hists[t][i];
    }
    img.clipped_pct = 100.0f * static_cast<float>(clipped_all) / static_cast<float>(static_cast<size_t>(width) * height);
    img.wb_gain_r = wb_r;
    img.wb_gain_b = wb_b;
    return img;
  }

  // Bands of rows on several threads, each with its own histogram and clip count.
  const unsigned nt = nt_full;
  const float sc_r = inv_range * wb_r;
  const float sc_g = 0.5f * inv_range * wb_g;
  const float sc_b = inv_range * wb_b;
  const float m00e = m00 * ev_gain, m01e = m01 * ev_gain, m02e = m02 * ev_gain;
  const float m10e = m10 * ev_gain, m11e = m11 * ev_gain, m12e = m12 * ev_gain;
  const float m20e = m20 * ev_gain, m21e = m21 * ev_gain, m22e = m22 * ev_gain;
  const int blk_i = static_cast<int>(black_level);
  const uint32_t step_y = qtr ? 4U : 2U;
  const uint32_t step_x = qtr ? 4U : 2U;
  std::vector<std::array<uint32_t, 64>> hists(nt);
  std::vector<uint64_t> clips(nt, 0);
  auto band = [&](unsigned t) {
    auto& hist = hists[t];
    hist.fill(0);
    uint64_t clipped = 0;
    const uint32_t y0 = ph * t / nt, y1 = ph * (t + 1) / nt;
    uint8_t* dst = img.rgba.data() + static_cast<size_t>(y0) * pw * 4U;
    for (uint32_t y = y0; y < y1; ++y) {
      const uint16_t* r0 = pixels_u16le + static_cast<size_t>(y * step_y) * width;
      const uint16_t* r1 = r0 + width;
      for (uint32_t x = 0; x < pw; ++x) {
        const size_t sx = static_cast<size_t>(x) * step_x;
        const uint16_t p0 = r0[sx], p1 = r0[sx + 1U], p2 = r1[sx], p3 = r1[sx + 1U];
        if ((p0 | p1 | p2 | p3) >= white) {
          if (p0 >= white || p1 >= white || p2 >= white || p3 >= white) ++clipped;
        }
        const uint16_t qv[4] = {p0, p1, p2, p3};
        const float ir = static_cast<float>(std::max(0, int(qv[r_idx]) - blk_i)) * sc_r;
        const float ig = static_cast<float>(std::max(0, int(qv[g0_idx]) - blk_i) +
                                            std::max(0, int(qv[g1_idx]) - blk_i)) * sc_g;
        const float ib = static_cast<float>(std::max(0, int(qv[b_idx]) - blk_i)) * sc_b;
        const float cr = std::min(ir, clip_lvl);
        const float cg = std::min(ig, clip_lvl);
        const float cb = std::min(ib, clip_lvl);

        const float sr = std::clamp(m00e * cr + m01e * cg + m02e * cb, 0.0f, 1.0f);
        const float sg = std::clamp(m10e * cr + m11e * cg + m12e * cb, 0.0f, 1.0f);
        const float sb = std::clamp(m20e * cr + m21e * cg + m22e * cb, 0.0f, 1.0f);

        const uint8_t R = tone_lut[static_cast<size_t>(sr * 4095.0f)];
        const uint8_t G = tone_lut[static_cast<size_t>(sg * 4095.0f)];
        const uint8_t B = tone_lut[static_cast<size_t>(sb * 4095.0f)];
        dst[0] = R; dst[1] = G; dst[2] = B; dst[3] = 255;
        dst += 4;

        const uint32_t luma = (77U * R + 150U * G + 29U * B) >> 8;
        hist[luma >> 2]++;
      }
    }
    clips[t] = clipped;
  };
  if (nt == 1) {
    band(0);
  } else {
    std::vector<std::thread> th;
    for (unsigned t = 1; t < nt; ++t) th.emplace_back(band, t);
    band(0);
    for (auto& t : th) t.join();
  }
  uint64_t clipped = 0;
  for (unsigned t = 0; t < nt; ++t) {
    clipped += clips[t];
    for (size_t i = 0; i < 64; ++i) img.hist_luma[i] += hists[t][i];
  }
  img.clipped_pct = 100.0f * static_cast<float>(clipped) / static_cast<float>(static_cast<size_t>(pw) * ph);
  img.wb_gain_r = wb_r;
  img.wb_gain_b = wb_b;
  return img;
}

namespace {
// Streams a stereo 16-bit WAV to a local file, or collects it for a card backend.
class WavSink {
 public:
  explicit WavSink(fs::path p) : path_(std::move(p)), backend_(card_backend(path_)) {}
  Status begin(uint64_t frames, uint64_t time_ref_samples = 0, const std::string& desc = "", unsigned body_id = 0) {
    frames_ = frames;
    auto hdr = build_bwf_wav_header(frames, kRawAudioRate, time_ref_samples, desc, body_id);
    hdr_bytes_ = hdr.size();
    buf_.insert(buf_.end(), hdr.begin(), hdr.end());
    if (!backend_) {
      fo_.open(path_, std::ios::binary | std::ios::trunc);
      if (!fo_) return err("Could not create " + path_.string());
    }
    return flush_local();
  }
  Status add(const int16_t* lr, size_t frames) {
    for (size_t i = 0; i < frames * 2; ++i) {
      uint16_t v = static_cast<uint16_t>(lr[i]);
      buf_.push_back(uint8_t(v));
      buf_.push_back(uint8_t(v >> 8));
    }
    return flush_local();
  }
  Status finish() {
    if (backend_) return backend_->write(path_.generic_string(), buf_);
    fo_.close();
    if (!fo_) return err("Write failed for " + path_.string());
    return {};
  }
  uint64_t bytes() const { return hdr_bytes_ + frames_ * 4; }

 private:
  Status flush_local() {
    if (backend_ || buf_.empty()) return {};
    fo_.write(reinterpret_cast<const char*>(buf_.data()), static_cast<std::streamsize>(buf_.size()));
    buf_.clear();
    if (!fo_) return err("Write failed for " + path_.string());
    return {};
  }
  fs::path path_;
  CardBackend* backend_;
  std::ofstream fo_;
  std::vector<uint8_t> buf_;
  uint64_t frames_ = 0;
  uint64_t hdr_bytes_ = 44;
};

Status write_bytes(const fs::path& p, const std::vector<uint8_t>& bytes) {
  if (auto* b = card_backend(p)) return b->write(p.generic_string(), bytes);
  std::ofstream fo(p, std::ios::binary | std::ios::trunc);
  if (!fo) return err("Could not create " + p.string());
  fo.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  if (!fo) return err("Write failed for " + p.string());
  return {};
}
}  // namespace

std::string cinemadng_folder_name(const std::string& tmpl, const std::string& clip_stem) {
  std::string t = tmpl.empty() ? std::string("{clip}_CinemaDNG") : tmpl;
  std::string out;
  for (size_t i = 0; i < t.size();) {
    if (t.compare(i, 6, "{clip}") == 0) {
      out += clip_stem;
      i += 6;
      continue;
    }
    unsigned char ch = static_cast<unsigned char>(t[i++]);
    bool bad = ch < 32 || std::strchr("<>:\"/\\|?*", ch) != nullptr;
    out += bad ? '_' : static_cast<char>(ch);
  }
  while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();  // Windows drops them
  size_t lead = out.find_first_not_of(' ');
  out = lead == std::string::npos ? std::string() : out.substr(lead);
  if (out.empty()) out = clip_stem + "_CinemaDNG";
  return out;
}

fs::path unused_folder(const fs::path& parent, const std::string& name) {
  std::error_code ec;
  fs::path p = parent / name;
  for (int n = 2; fs::exists(p, ec) && n < 10000; ++n) p = parent / (name + "_" + std::to_string(n));
  return p;
}

namespace {
// Same camera calibration and exposure convention as the player. Keep floating
// point RGB through the matrix and a 16-bit pipe all the way to FFmpeg.
void movie_rgb(const uint16_t* px, const RawClipInfo& c, const RawExportOptions& opt, uint32_t curve,
               bool vlog, std::vector<uint16_t>& rgb) {
  const auto w = c.width, h = c.height;
  rgb.resize(size_t(w) * h * 3);
  const auto phase = cfa_pattern_bytes(c.cfa_phase);
  const auto daylight = s5m2_daylight_gains();
  const float gain[] = {opt.wb_gain_r > 0 ? opt.wb_gain_r : daylight.first, 1.f,
                        opt.wb_gain_b > 0 ? opt.wb_gain_b : daylight.second};
  const float clip = std::min({gain[0], gain[1], gain[2]});
  const float norm = 1.f / std::max(1.f, float(s5rv_white_level(curve)) - c.black_level);
  const float exposure = std::exp2(opt.exposure_ev);
  const auto matrix = cam_to_rgb(vlog ? rgb_to_xyz(.730, .280, .165, .840, .100, -.030)
                                      : rgb_to_xyz(.640, .330, .300, .600, .150, .060));
  static const auto tables = [] {
    std::array<std::array<uint16_t, 65536>, 2> t{};
    for (size_t i = 0; i < 65536; ++i) {
      double lin = i * (5.76 / 65535.);
      double v = lin * (1. + lin / (5.76 * 5.76)) / (1. + lin);
      double film = v <= .0031308 ? 12.92 * v : 1.055 * std::pow(v, 1. / 2.4) - .055;
      double log = lin < .01 ? 5.6 * lin + .125 : .241514 * std::log10(lin + .00873) + .598206;
      t[0][i] = uint16_t(std::lround(65535 * film));
      t[1][i] = uint16_t(std::lround(65535 * log));
    }
    return t;
  }();
  const auto& lut = tables[vlog];
  const unsigned nt = std::clamp(std::thread::hardware_concurrency(), 1U, 8U);
  auto band = [&](unsigned t) {
    for (uint32_t y = h * t / nt; y < h * (t + 1) / nt; ++y) {
      auto* row = px + size_t(y) * w;
      auto* up = y ? row - w : row + w;
      auto* down = y + 1 < h ? row + w : row - w;
      auto* dst = rgb.data() + size_t(y) * w * 3;
      for (uint32_t x = 0; x < w; ++x) {
        uint32_t l = x ? x - 1 : 1, r = x + 1 < w ? x + 1 : x - 1;
        unsigned site = (y & 1) * 2 + (x & 1), own = phase[site];
        float v[3];
        v[own] = row[x];
        if (own == 1) {
          v[phase[site ^ 1]] = .5f * (row[l] + row[r]);
          v[phase[site ^ 2]] = .5f * (up[x] + down[x]);
        } else {
          v[1] = .25f * (row[l] + row[r] + up[x] + down[x]);
          v[2 - own] = .25f * (up[l] + up[r] + down[l] + down[r]);
        }
        for (int k = 0; k < 3; ++k)
          v[k] = std::clamp((v[k] - c.black_level) * norm * gain[k], 0.f, clip) * exposure;
        for (int k = 0; k < 9; k += 3) {
          double val = matrix[k] * v[0] + matrix[k + 1] * v[1] + matrix[k + 2] * v[2];
          *dst++ = lut[size_t(std::clamp(val, 0., 1.) * 65535. + .5)];
        }
      }
    }
  };
  std::vector<std::thread> threads;
  for (unsigned i = 1; i < nt; ++i) threads.emplace_back(band, i);
  band(0);
  for (auto& thread : threads) thread.join();
}
}  // namespace

std::vector<uint16_t> render_s5rv_rgb16(const uint16_t* pixels, const RawClipInfo& info) {
  std::vector<uint16_t> rgb;
  if (pixels && info.width >= 2 && info.height >= 2 && !((info.width | info.height) & 1U) &&
      info.width <= 16384 && info.height <= 16384)
    movie_rgb(pixels, info, RawExportOptions{}, info.codec_id, false, rgb);
  return rgb;
}

Result<RawExportReport> export_s5rv_to_cinemadng(const fs::path& clip_path,
                                                 const fs::path& out_parent_dir,
                                                 const Progress& progress,
                                                 const RawExportOptions& opt) {
  auto det = inspect_s5rv_clip_detailed(clip_path);
  if (!det) return err(det.error());
  const RawClipInfo* info = &det->info;
  const auto& frames = det->frames;
  if (frames.empty()) return err("Clip contains 0 valid frames");
  const uint32_t nframes = static_cast<uint32_t>(frames.size());

  uint32_t start_f = std::min(opt.start_frame, nframes - 1U);
  uint32_t end_f   = (opt.end_frame > 0 && opt.end_frame <= nframes) ? opt.end_frame : nframes;
  if (end_f <= start_f) end_f = nframes;
  uint32_t total_out = end_f - start_f;

  int32_t use_fps_num = (opt.fps_num > 0 && opt.fps_den > 0) ? opt.fps_num : info->fps_num;
  int32_t use_fps_den = (opt.fps_num > 0 && opt.fps_den > 0) ? opt.fps_den : info->fps_den;

  const bool to_card = card_backend(out_parent_dir) != nullptr;
  if (opt.movies() && (info->width < 2 || info->height < 2 || (info->width | info->height) & 1 ||
                       info->width > 16384 || info->height > 16384))
    return err("Invalid Bayer frame dimensions for ProRes");
  if (!opt.cinema_dng && !opt.movies()) return err("Choose at least one deliverable");
  if (opt.movies() &&
      (to_card || !opt.movie_writer || !opt.timecode || use_fps_num <= 0 || use_fps_den <= 0 ||
       opt.proxy > 1 || (opt.prores >= 0 && (opt.prores < 3 || opt.prores > 5))))
    return err("ProRes requires desktop FFmpeg, valid profiles, frame rate and timecode");
  const std::string folder = cinemadng_folder_name(opt.folder_name, info->stem);
  // Card-backed folders (Android Downloads) cannot be looked into: those keep the plain name.
  fs::path seq_dir = (opt.new_folder_if_exists || opt.movies()) && !to_card
                         ? unused_folder(out_parent_dir, folder)
                         : out_parent_dir / folder;
  std::error_code ec;
  if (!to_card) {
    if (!fs::create_directories(seq_dir, ec) && opt.movies())
      return err("Could not create a new export folder");
    if (ec) return err("Could not create output folder " + seq_dir.string());
  }

  auto rd = RawFileReader::open(clip_path);
  if (!rd) return err(rd.error());

  RawExportReport rep;
  rep.out_dir    = seq_dir;
  rep.width      = info->width;
  rep.height     = info->height;
  rep.fps_num    = use_fps_num;
  rep.fps_den    = use_fps_den;
  rep.codec_name = info->codec_name;

  nlohmann::json j_frames = nlohmann::json::array();
  std::vector<uint8_t> payload;

  // Frames the camera could not keep (VSYNC overruns) leave gaps in the frame timestamps. Filling each
  // gap with the previous frame keeps the sequence at real time at the sensor's rate, so the audio,
  // which runs in real time, stays in sync. Each DNG needs its own timecode.
  const double period_ticks = (info->fps_num > 0 && info->fps_den > 0 && info->cntvct_hz > 0)
                                  ? static_cast<double>(info->cntvct_hz) * info->fps_den / info->fps_num
                                  : 0.0;
  constexpr int64_t kMaxRepeat = 240;  // a longer gap means broken timestamps, not lost frames
  std::vector<unsigned> copies(total_out, 1);
  uint32_t sequence_frames = total_out;
  if (opt.fill_gaps && period_ticks > 0) {
    for (uint32_t i = start_f + 1; i < end_f; ++i) {
      if (frames[i].ticks <= frames[i-1].ticks) continue;
      auto gap = std::llround(double(frames[i].ticks - frames[i-1].ticks) / period_ticks) - 1;
      unsigned repeat = unsigned(std::clamp<int64_t>(gap, 0, kMaxRepeat));
      copies[i-start_f-1] += repeat;
      sequence_frames += repeat;
    }
  }
  uint32_t out_idx = 0;
  const uint8_t dng_bits = (opt.dng_bits == 8 || opt.dng_bits == 10 || opt.dng_bits == 12) ? opt.dng_bits : 16;
  const bool dng_lj92 = opt.dng_lj92;
  const bool deband = opt.deband && (!opt.cinema_dng || dng_bits != 8);
  const uint8_t antialias = (!opt.cinema_dng || dng_bits != 8) && opt.antialias <= kBayerLowPass ? opt.antialias : kAntiAliasOff;
  const bool reworked = deband || antialias != kAntiAliasOff;  // pixels are no longer the codes
  const int deband_threads = static_cast<int>(std::clamp(std::thread::hardware_concurrency(), 1U, 4U));
  std::map<uint32_t, uint32_t> bits_used;  // depth -> frames
  auto dng_name = [&](uint32_t idx) {
    char suffix[24];
    std::snprintf(suffix, sizeof(suffix), "_%06u.dng", static_cast<unsigned>(idx));
    return info->stem + suffix;
  };
  // Resolve starting SMPTE timecode: use decoded audio LTC (sample-aligned to frames[start_f])
  // when enabled and available, otherwise fall back to 00:00:00:00 + start_f.
  int64_t tc_base_frame = static_cast<int64_t>(start_f);
  bool tc_drop_frame = false;
  int ltc_channel = -1;
  if (opt.timecode && opt.use_audio_ltc) {
    ltc::LtcResult active_ltc = det->ltc;
    if (!opt.audio_wav_path.empty() && !card_backend(opt.audio_wav_path)) {
      auto ext_ltc = ltc::decode_wav_file(opt.audio_wav_path, 3.0, use_fps_num, use_fps_den);
      if (ext_ltc.valid) active_ltc = ext_ltc;
    }
    if (active_ltc.valid) {
      ltc_channel = active_ltc.channel;
      tc_drop_frame = active_ltc.drop_frame;
      if (info->audio_in_clip && opt.audio_wav_path.empty()) {
        const double f_samp = raw_audio_sample_at_ticks(*info, frames[start_f].ticks);
        tc_base_frame = ltc::frame_number_at_sample(active_ltc, f_samp, kRawAudioRate);
      } else {
        const double dt_s = std::max(0.0, double(frames[start_f].ticks) - double(frames.front().ticks)) /
                            std::max<double>(1.0, info->cntvct_hz);
        tc_base_frame = ltc::frame_number_at_sample(active_ltc, dt_s * kRawAudioRate, kRawAudioRate);
      }
    }
  }
  // Writes one DNG; returns its size, 0 on failure (err_out says why).
  std::string err_out;
  auto write_dng = [&](const fs::path& p, const uint16_t* px, uint32_t curve, uint32_t seq_no) -> uint64_t {
    DngLayout L;
    L.body_id = lb_raw_id(info->file_flags);
    L.width = info->width; L.height = info->height; L.black = info->black_level; L.cfa_phase = info->cfa_phase;
    L.fps_num = use_fps_num; L.fps_den = use_fps_den;
    L.wb_gain_r = opt.wb_gain_r; L.wb_gain_b = opt.wb_gain_b;
    L.iso = opt.iso ? opt.iso : det->iso;  // the setting, else what Lightbulb recorded
    L.bits = dng_bits;
    L.lj92 = dng_lj92;
    L.white = s5rv_white_level(curve);
    if (opt.timecode) {
      L.timecode_frame = tc_base_frame + static_cast<int64_t>(seq_no);
      L.timecode_drop_frame = tc_drop_frame;
      L.reel = info->stem;
    }
    uint8_t bps = 16;  // the depth used: 8-bit falls back to 12 for codecs with more than 256 codes
    auto bytes = build_dng(L, px, curve, reworked, &bps);
    if (!bytes) { err_out = bytes.error(); return 0; }
    auto st = write_file_bytes(p, *bytes);
    if (!st) { err_out = st.error(); return 0; }
    bits_used[bps]++;
    return bytes->size();
  };

  // Audio: the clip's own S5AU chunks are cut to exactly the exported range (sample-aligned to the
  // first exported frame and as long as the DNG sequence plays at the clip's rate); older clips copy
  // their WAV sidecar as recorded.
  std::string wav_out_name;
  if (opt.write_audio && opt.audio_wav_path.empty() && info->audio_in_clip && !det->audio.empty()) {
    if (progress && !progress("Writing audio...", 0.0f)) return err("Export cancelled");
    wav_out_name = info->stem + ".wav";
    const double first_s = raw_audio_sample_at_ticks(*info, frames[start_f].ticks);
    double len_sec = 0.0;
    if (opt.fill_gaps && info->fps_num > 0) {
      len_sec = static_cast<double>(sequence_frames) * info->fps_den / info->fps_num;
    } else {
      uint64_t span = frames[end_f - 1].ticks - frames[start_f].ticks;
      len_sec = static_cast<double>(span) / info->cntvct_hz + (period_ticks > 0 ? period_ticks / info->cntvct_hz : 0.0);
    }
    const int64_t s0 = std::llround(first_s);
    const uint64_t n = static_cast<uint64_t>(std::max(0.0, std::round(len_sec * kRawAudioRate)));
    const uint64_t tc_samples = opt.timecode && use_fps_num > 0 && tc_base_frame >= 0
        ? static_cast<uint64_t>(std::llround(static_cast<double>(tc_base_frame) * use_fps_den / use_fps_num * kRawAudioRate))
        : 0ULL;
    WavSink sink(seq_dir / wav_out_name);
    auto st = sink.begin(n, tc_samples, info->stem + " (" + info->codec_name + ")", lb_raw_id(info->file_flags));
    std::vector<int16_t> blk;
    const bool mute_ltc = opt.strip_ltc_audio && (ltc_channel == 0 || ltc_channel == 1);
    for (uint64_t done = 0; st && done < n;) {
      if (progress && !progress("Writing audio...", 0.0f)) return err("Export cancelled");
      size_t take = static_cast<size_t>(std::min<uint64_t>(n - done, kRawAudioRate));
      blk.resize(take * 2);
      if (!read_clip_audio(*det, **rd, s0 + static_cast<int64_t>(done), take, blk.data()))
        return err("Could not read RAW audio. Check the source file.");
      if (mute_ltc) {
        const size_t clean = static_cast<size_t>(1 - ltc_channel);
        const size_t dirty = static_cast<size_t>(ltc_channel);
        for (size_t i = 0; i < take; ++i) blk[i * 2U + dirty] = blk[i * 2U + clean];
      }
      st = sink.add(blk.data(), take);
      done += take;
    }
    if (st) st = sink.finish();
    if (st) {
      rep.audio_copied = true;
      rep.audio_samples = n;
      rep.bytes_written += sink.bytes();
    } else {
      if (opt.movies()) return err(st.error());
      wav_out_name.clear();
    }
  } else if (opt.write_audio) {
    fs::path wav_src = !opt.audio_wav_path.empty() ? opt.audio_wav_path : info->audio_wav_path;
    if (!wav_src.empty()) {
      wav_out_name = info->stem + ".wav";
      fs::path wav_dst = seq_dir / wav_out_name;
      bool ok = false;
      if (card_backend(wav_src) || to_card) {
        std::vector<uint8_t> bytes;
        if (auto* b = card_backend(wav_src)) {
          if (auto r = b->read(wav_src.generic_string(), size_t(1) << 31)) bytes.assign(r->begin(), r->end());
        } else if (auto r2 = RawFileReader::open(wav_src)) {
          bytes.resize(static_cast<size_t>((*r2)->size()));
          if (!(*r2)->read_at(0, bytes.data(), bytes.size())) bytes.clear();
        }
        ok = !bytes.empty() && write_bytes(wav_dst, bytes);
        if (ok) rep.bytes_written += bytes.size();
      } else {
        fs::copy_file(wav_src, wav_dst, fs::copy_options::overwrite_existing, ec);
        ok = !ec;
        if (ok) rep.bytes_written += fs::file_size(wav_dst, ec);
      }
      if (ok) rep.audio_copied = true;
      else if (opt.movies()) return err("Could not copy audio sidecar");
      else wav_out_name.clear();
    }
  }

  const int base = std::max(1, int(std::lround(double(use_fps_num)/std::max(1,use_fps_den))));
  const std::string tc = ltc::format_frame_number(tc_base_frame, base, tc_drop_frame && base == 30);
  std::vector<std::unique_ptr<MovieWriter>> movies;
  std::vector<MovieSpec> specs;
  std::vector<uint16_t> rgb;
  nlohmann::json mov_info = nlohmann::json::array();
  for (int profile : {opt.prores, opt.proxy}) {
    if (profile < 0) continue;
    const bool proxy = profile <= 1;
    const auto dir = seq_dir / (proxy ? "Proxy" : "ProRes");
    if (!fs::create_directory(dir, ec)) return err("Could not create " + dir.string());
    const uint32_t w = proxy ? std::min(2048U, info->width) : info->width;
    const uint32_t h = std::max(2U, uint32_t(std::lround(double(info->height) * w / info->width / 2)) * 2);
    const double native = double(info->fps_num) / std::max(1, info->fps_den);
    const double speed = native > 0 ? (double(use_fps_num) / use_fps_den) / native : 1.;
    const bool embedded = info->audio_in_clip && opt.audio_wav_path.empty();
    const double offset =
        embedded
            ? 0.
            : std::max(0., double(frames[start_f].ticks) - double(frames.front().ticks)) / info->cntvct_hz;
    MovieSpec spec{dir / (info->stem + ".mov"),
                   wav_out_name.empty() ? fs::path{} : seq_dir / wav_out_name,
                   proxy ? opt.proxy_cube : fs::path{},
                   info->stem,
                   tc,
                   info->width,
                   info->height,
                   w,
                   h,
                   use_fps_num,
                   use_fps_den,
                   profile,
                   offset,
                   speed,
                   std::llround(double(sequence_frames) * 48000 * use_fps_den / use_fps_num),
                   info->product()};
    auto writer = opt.movie_writer(spec);
    if (!writer) return err(writer.error());
    movies.push_back(std::move(*writer));
    specs.push_back(spec);
    mov_info.push_back({{"file", spec.path.lexically_relative(seq_dir).generic_string()},
                        {"profile", profile},
                        {"width", w},
                        {"height", h},
                        {"reel", info->stem},
                        {"timecode", tc},
                        {"frames", sequence_frames},
                        {"exposure_ev", opt.exposure_ev},
                        {"look", proxy ? (spec.cube.empty() ? "Studio filmic" : spec.cube.filename().string())
                                       : "V-Log / V-Gamut"}});
  }

  for (uint32_t i = start_f; i < end_f; ++i) {
    const auto& fe = frames[i];
    const uint32_t src_idx = i - start_f;
    if (progress) {
      std::string st = "Exporting frame " + std::to_string(src_idx + 1) + " of " + std::to_string(total_out);
      if (!progress(st, 0.97f * static_cast<float>(src_idx) / static_cast<float>(total_out))) {
        return err("Export cancelled");
      }
    }
    payload.resize(fe.payload_bytes);
    if (!(*rd)->read_at(fe.payload_offset, payload.data(), payload.size())) {
      return err("Truncated payload on frame " + std::to_string(fe.seq));
    }
    if ((fe.flags & 1U) && crc32_iso(payload.data(), payload.size()) != fe.payload_crc32) {
      return err("Payload CRC mismatch on frame " + std::to_string(fe.seq));
    }
    const uint8_t fcodec = s5rv_frame_codec(*info, fe.flags);
    uint32_t fcurve = fcodec;
    auto pix = decode_s5rv_payload(fcodec, payload.data(), payload.size(),
                                   info->width, info->height, info->file_flags, &fcurve);
    if (!pix) {
      char fbuf[128];
      std::snprintf(fbuf, sizeof(fbuf), "Frame %u (file off 0x%llx): ",
                    fe.seq, static_cast<unsigned long long>(fe.payload_offset));
      return err(std::string(fbuf) + pix.error());
    }
    (void)s5rv_correct_pdaf_rows(pix->data(), info->width, info->height, info->black_level, info->cfa_phase, info->file_flags);
    (void)s5rv_correct_hot_pixels(pix->data(), info->width, info->height, info->black_level, info->file_flags, deband_threads);
    if (deband) s5rv_deband(pix->data(), fcurve, info->width, info->height, deband_threads);
    if (antialias != kAntiAliasOff)
      s5rv_antialias(pix->data(), fcurve, info->width, info->height, info->black_level, info->cfa_phase,
                     antialias, deband_threads);

    const auto cancelled = [&] {
      return progress && !progress("Encoding ProRes frame " + std::to_string(src_idx + 1) + " of " +
                                       std::to_string(total_out),
                                   .97f * src_idx / total_out);
    };
    bool have_log = false;
    for (size_t m = 0; m < movies.size(); ++m) {
      bool vlog = specs[m].profile >= 3 || !specs[m].cube.empty();
      if (!have_log || !vlog) movie_rgb(pix->data(), *info, opt, fcurve, vlog, rgb);
      have_log = vlog;
      for (unsigned k = 0; k < copies[src_idx]; ++k) LB_TRY(movies[m]->frame(rgb, cancelled));
    }
    for (unsigned k = 0; k < copies[src_idx]; ++k) {
      if (k && progress && !progress("Filling dropped frames", .97f * src_idx / total_out))
        return err("Export cancelled");
      nlohmann::json entry = {
          {"seq", out_idx}, {"source_seq", fe.seq}, {"ticks", fe.ticks}, {"payload_bytes", fe.payload_bytes}};
      if (opt.cinema_dng) {
        auto name = dng_name(out_idx);
        uint64_t nbytes = write_dng(seq_dir / name, pix->data(), fcurve, out_idx);
        if (!nbytes) return err(err_out);
        rep.bytes_written += nbytes;
        entry["file"] = name;
        if (k) entry["repeat_of"] = dng_name(out_idx - k);
      }
      if (k) ++rep.frames_repeated;
      j_frames.push_back(std::move(entry));
      ++out_idx;
    }
    ++rep.frames_exported;
  }
  for (size_t i = 0; i < movies.size(); ++i) {
    LB_TRY(movies[i]->finish([&] { return progress && !progress("Finalizing ProRes", .99f); }));
    auto bytes = fs::file_size(specs[i].path, ec);
    if (ec || !bytes) return err("Missing ProRes output");
    rep.bytes_written += bytes;
  }

  nlohmann::json manifest = {
      {"source", clip_path.filename().string()},
      {"cinema_dng", opt.cinema_dng},
      {"movies", mov_info},
      {"camera", std::string("Panasonic ") + info->product()},
      {"width", info->width},
      {"height", info->height},
      {"black_level", info->black_level},
      {"cfa", info->cfa_name},
      {"codec", info->codec_name},
      {"fps_num", use_fps_num},
      {"fps_den", use_fps_den},
      {"fps_measured", info->fps_measured},
      {"sensor_hz", info->sensor_hz},
      {"audio_wav", wav_out_name},
      {"audio_samples", rep.audio_samples},
      {"frame_count", rep.frames_exported},
      {"frames_repeated", rep.frames_repeated},
      {"wb_gain_r", opt.wb_gain_r > 0 ? opt.wb_gain_r : s5m2_daylight_gains().first},
      {"wb_gain_b", opt.wb_gain_b > 0 ? opt.wb_gain_b : s5m2_daylight_gains().second},
      {"white_level", s5rv_white_level(info->codec_id)},
      {"dng_bits", dng_bits},
      {"dng_lj92", dng_lj92},
      {"deband", deband},
      {"antialias", antialias_name(antialias)},
      {"auto_quality", info->auto_quality},
      {"frames", j_frames},
  };
  {
    nlohmann::json bu = nlohmann::json::object();
    for (auto [b, n] : bits_used) bu[std::to_string(b)] = n;
    manifest["dng_bits_used"] = bu;
  }
  {
    std::string js = manifest.dump(2) + "\n";
    LB_TRY(write_bytes(seq_dir / "manifest.json", std::vector<uint8_t>(js.begin(), js.end())));
  }
  if (progress) progress("Done", 1.0f);
  return rep;
}


// ---- Anti-alias ------------------------------------------------------------------------------
namespace {

inline int reflect101(int i, int n) {
  if (n <= 1) return 0;
  while (i < 0 || i >= n) {
    if (i < 0) i = -i;
    if (i >= n) i = 2 * n - 2 - i;
  }
  return i;
}

// Separable filter of a rows x w float buffer (reflect101 at every edge), taps -r..r.
void sep_filter(const float* in, float* tmp, float* out, int rows, int w, const float* k, int r) {
  for (int y = 0; y < rows; ++y) {
    const float* s = in + static_cast<size_t>(y) * w;
    float* d = tmp + static_cast<size_t>(y) * w;
    for (int x = 0; x < w; ++x) {
      float acc = 0;
      if (x >= r && x + r < w) {
        for (int t = -r; t <= r; ++t) acc += k[t + r] * s[x + t];
      } else {
        for (int t = -r; t <= r; ++t) acc += k[t + r] * s[reflect101(x + t, w)];
      }
      d[x] = acc;
    }
  }
  for (int y = 0; y < rows; ++y) {
    float* d = out + static_cast<size_t>(y) * w;
    for (int x = 0; x < w; ++x) d[x] = 0;
    for (int t = -r; t <= r; ++t) {
      const float* s = tmp + static_cast<size_t>(reflect101(y + t, rows)) * w;
      const float kk = k[t + r];
      for (int x = 0; x < w; ++x) d[x] += kk * s[x];
    }
  }
}

struct AaParams {
  float luma_a;       // 3-tap [a, 1-2a, a] per axis: light passes half at the Bayer limit, strong none
  float noise_mabs;   // mean |G - lowpass(G)| of pure noise, in sigma
};

}  // namespace

const char* antialias_name(uint8_t strength) {
  if (strength == kBayerLowPass) return "lowpass";
  return strength == kAntiAliasStrong ? "strong" : strength == kAntiAliasLight ? "light" : "off";
}

// Separable [1 6 1]/8 on each CFA lattice, including separate green sites.
// Mirror same-colour samples at the edges. Keep three unrounded horizontal
// sums so the in-place vertical pass never feeds back into the next row.
static void bayer_low_pass(uint16_t* px, unsigned width, unsigned height) {
  std::vector<uint32_t> lines(3U * width);
  auto horizontal = [width](const uint16_t* src, uint32_t* dst) {
    for (unsigned x = 0; x < width; ++x) {
      unsigned l = x < 2 ? x+2 : x-2;
      unsigned r = x+2 < width ? x+2 : x-2;
      dst[x] = src[l] + 6U*src[x] + src[r];
    }
  };
  for (unsigned phase = 0; phase < 2; ++phase) {
    uint32_t* prev = lines.data();
    uint32_t* cur = prev + width;
    uint32_t* next = cur + width;
    horizontal(px + phase*width, cur);
    for (unsigned y = phase; y < height; y += 2) {
      auto* dst = px + size_t(y)*width;
      if (y+2 < height) horizontal(dst + 2U*width, next);
      const auto* above = y < 2 ? next : prev;
      const auto* below = y+2 < height ? next : prev;
      for (unsigned x = 0; x < width; ++x)
        dst[x] = uint16_t((above[x] + 6U*cur[x] + below[x] + 32U) >> 6);
      std::swap(prev, cur);
      std::swap(cur, next);
    }
  }
}

void s5rv_antialias(uint16_t* px, uint32_t curve, uint32_t width, uint32_t height,
                    uint16_t black_level, uint8_t cfa_phase, uint8_t strength, int threads) {
  if (!px || strength == kAntiAliasOff || width < 16 || height < 16) return;
  if (strength == kBayerLowPass) return bayer_low_pass(px, width, height);
  const AaParams P = strength == kAntiAliasStrong ? AaParams{0.25f, 0.64f} : AaParams{0.125f, 0.38f};
  const int W = static_cast<int>(width), H = static_cast<int>(height);
  const int ox = cfa_phase & 1, oy = (cfa_phase >> 1) & 1;
  const uint8_t model = s5rv_curve_noise_model(curve);
  const float black = static_cast<float>(black_level);
  const uint16_t white = s5rv_white_level(curve);
  const uint16_t clip_at = static_cast<uint16_t>(white - std::max(1, (white - black_level) / 64));
  constexpr float kEps = 60.0f;   // keeps the colour ratios steady near black (16-bit units)
  constexpr int kHalo = 10;       // >= demosaic 2 + low-pass 1 + Gaussian 3, and the clip guard 6
  constexpr int kStrip = 64;      // even: strips keep the CFA phase
  constexpr int kGuard = 6;
  const float lk[3] = {P.luma_a, 1.0f - 2.0f * P.luma_a, P.luma_a};
  float gk[7];
  {
    float sum = 0;
    for (int t = -3; t <= 3; ++t) sum += gk[t + 3] = std::exp(-0.5f * static_cast<float>(t * t));
    for (float& v : gk) v /= sum;
  }
  // sigma of the noise per 16-bit level, tabulated every 64 codes
  std::vector<float> sig(1025);
  for (size_t i = 0; i < sig.size(); ++i)
    sig[i] = static_cast<float>(model_sigma(model, static_cast<double>(i * 64)));

  std::vector<uint16_t> orig(px, px + static_cast<size_t>(W) * H);
  const int nstrips = (H + kStrip - 1) / kStrip;
  std::atomic<int> next{0};

  auto work = [&]() {
    const int rows = kStrip + 2 * kHalo;
    const size_t n = static_cast<size_t>(rows) * W;
    std::vector<float> src(n), R(n), G(n), B(n), Rl(n), Gl(n), Bl(n), tmp(n), a(n), b(n), c(n), d(n);
    std::vector<uint8_t> clip(n);
    std::vector<int> col(static_cast<size_t>(W) + 1);
    for (int s; (s = next.fetch_add(1)) < nstrips;) {
      const int y0 = s * kStrip;
      const int nout = std::min(kStrip, H - y0);
      for (int r = 0; r < rows; ++r) {
        const int gy = reflect101(y0 - kHalo + r, H);
        const uint16_t* srow = orig.data() + static_cast<size_t>(gy) * W;
        float* drow = src.data() + static_cast<size_t>(r) * W;
        uint8_t* crow = clip.data() + static_cast<size_t>(r) * W;
        for (int x = 0; x < W; ++x) { drow[x] = srow[x] - black; crow[x] = srow[x] >= clip_at; }
      }
      // Malvar-He-Cutler demosaic. Strips start on even rows, so a buffer row's parity is the
      // image row's (reflect101 keeps parity too).
      auto at = [&](int x, int y) { return src[static_cast<size_t>(reflect101(y, rows)) * W + reflect101(x, W)]; };
      for (int y = 0; y < rows; ++y) {
        const int cy = (y + oy) & 1;
        for (int x = 0; x < W; ++x) {
          const int cx = (x + ox) & 1;
          const size_t i = static_cast<size_t>(y) * W + x;
          const float c0 = src[i];
          const float N = at(x, y - 1), S = at(x, y + 1), E = at(x + 1, y), Wv = at(x - 1, y);
          const float N2 = at(x, y - 2), S2 = at(x, y + 2), E2 = at(x + 2, y), W2 = at(x - 2, y);
          const float diag = at(x - 1, y - 1) + at(x + 1, y - 1) + at(x - 1, y + 1) + at(x + 1, y + 1);
          const float far4 = N2 + S2 + E2 + W2;
          if (cx == cy) {   // R (0,0) or B (1,1)
            const float g = (4 * c0 + 2 * (N + S + E + Wv) - far4) * 0.125f;
            const float o = (6 * c0 + 2 * diag - 1.5f * far4) * 0.125f;
            G[i] = g;
            if (cx == 0) { R[i] = c0; B[i] = o; } else { B[i] = c0; R[i] = o; }
          } else {          // G: its row's colour left/right, the other colour above/below
            const float hz = (5 * c0 + 4 * (E + Wv) - (E2 + W2) - diag + 0.5f * (N2 + S2)) * 0.125f;
            const float vt = (5 * c0 + 4 * (N + S) - (N2 + S2) - diag + 0.5f * (E2 + W2)) * 0.125f;
            G[i] = c0;
            if (cy == 0) { R[i] = hz; B[i] = vt; } else { B[i] = hz; R[i] = vt; }
          }
        }
      }
      sep_filter(R.data(), tmp.data(), Rl.data(), rows, W, lk, 1);
      sep_filter(G.data(), tmp.data(), Gl.data(), rows, W, lk, 1);
      sep_filter(B.data(), tmp.data(), Bl.data(), rows, W, lk, 1);
      // colour ratios over a Gaussian (sigma 1), and the detail above the low-pass
      for (size_t i = 0; i < n; ++i) {
        a[i] = std::max(Gl[i], 0.0f) + kEps;
        R[i] = std::max(Rl[i], 0.0f) + kEps;
        B[i] = std::max(Bl[i], 0.0f) + kEps;
        c[i] = std::fabs(G[i] - Gl[i]);
      }
      sep_filter(a.data(), tmp.data(), b.data(), rows, W, gk, 3);    // b = blur(G)
      sep_filter(R.data(), tmp.data(), a.data(), rows, W, gk, 3);    // a = blur(R)
      sep_filter(B.data(), tmp.data(), R.data(), rows, W, gk, 3);    // R = blur(B)
      sep_filter(c.data(), tmp.data(), d.data(), rows, W, gk, 3);    // d = detail
      // clip guard: any clipped pixel within kGuard (separable box via prefix counts)
      for (int y = 0; y < rows; ++y) {
        const uint8_t* cr = clip.data() + static_cast<size_t>(y) * W;
        col[0] = 0;
        for (int x = 0; x < W; ++x) col[x + 1] = col[x] + cr[x];
        float* t = tmp.data() + static_cast<size_t>(y) * W;
        for (int x = 0; x < W; ++x)
          t[x] = static_cast<float>(col[std::min(W, x + kGuard + 1)] - col[std::max(0, x - kGuard)]);
      }
      for (int r = kHalo; r < kHalo + nout; ++r) {
        const int cy = (r + oy) & 1;
        uint16_t* out = px + static_cast<size_t>(y0 + r - kHalo) * W;
        for (int x = 0; x < W; ++x) {
          bool near_clip = false;
          for (int t = -kGuard; t <= kGuard && !near_clip; ++t)
            near_clip = tmp[static_cast<size_t>(r + t) * W + x] > 0;
          if (near_clip) continue;
          const size_t i = static_cast<size_t>(r) * W + x;
          const int cx = (x + ox) & 1;
          const float gl = Gl[i];
          float f;
          if (cx != cy) f = gl;
          else if (cx == 0) f = (gl + kEps) * a[i] / b[i] - kEps;
          else f = (gl + kEps) * R[i] / b[i] - kEps;
          const float level = std::clamp(gl + black, 0.0f, 65535.0f);
          const float sg = sig[static_cast<size_t>(level) >> 6] * P.noise_mabs;
          // none at 1.5x the noise's own detail, all from 3x
          const float wgt = std::clamp((d[i] / std::max(sg, 1e-3f) - 1.5f) / 1.5f, 0.0f, 1.0f);
          const float v = src[i] + wgt * (f - src[i]) + black;
          out[x] = static_cast<uint16_t>(std::lround(std::clamp(v, 0.0f, static_cast<float>(white))));
        }
      }
    }
  };
  const int nt = std::clamp(threads, 1, 16);
  std::vector<std::thread> pool;
  for (int t = 1; t < nt; ++t) pool.emplace_back(work);
  work();
  for (auto& t : pool) t.join();
}

}  // namespace lb

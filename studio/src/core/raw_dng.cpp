// Direct Internal Bayer RAW (S5RV v1) decoder, DaVinci Resolve CinemaDNG 1.4
// exporter, and user-friendly SD card write speed report parser.
#include "core/raw_dng.h"
#include "core/card_io.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <sstream>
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

const char* codec_name_str(uint8_t id) {
  switch (id) {
    case 0: return "RAW16";
    case 1: return "RAW12P";
    case 2: return "LOSSLESS12";
    case 3: return "LOG8_DPCM";
    case 4: return "LOG9_DPCM";
    case 5: return "LOG8_RAW";
    case 6: return "HW12P";
    case 7: return "LOG7_DPCM";
    case 8: return "LOG6_DPCM";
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

// One pass over the record headers of a clip (never reads frame payloads):
// frames, S5AU audio chunks and the footer. keep_frames=false only counts frames.
Result<ClipWalk> walk_clip(const fs::path& clip_path, bool keep_frames) {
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
  info.name        = clip_path.filename().string();
  info.stem        = clip_path.stem().string();
  info.file_bytes  = fsz;
  info.width       = rd_u32(hdr + 8);
  info.height      = rd_u32(hdr + 12);
  info.bits_in     = rd_u16(hdr + 16);
  info.black_level = rd_u16(hdr + 18);
  info.cfa_phase   = hdr[20];
  info.codec_id    = hdr[21];
  info.rec_mode    = hdr[22];
  info.crop_id     = hdr[23];
  info.cntvct_hz   = rd_u32(hdr + 24);
  if (info.cntvct_hz == 0) info.cntvct_hz = 24000000U;
  uint32_t hdr_fps_num = rd_u32(hdr + 48);
  uint32_t hdr_fps_den = rd_u32(hdr + 52);
  uint32_t hdr_smeta   = rd_u32(hdr + 56);
  if (hdr_smeta != 0U) {
    info.sensor_hz   = static_cast<double>(hdr_smeta & 0x00FFFFFFU) / 100.0;
    info.segment_idx = static_cast<uint8_t>((hdr_smeta >> 24) & 0xFFU);
  }
  info.codec_name  = codec_name_str(info.codec_id);
  info.cfa_name    = cfa_name_str(info.cfa_phase);
  info.mode_name   = (info.rec_mode == 1) ? "BURST" : "STREAM";

  // Older clips: matching audio sidecar (RAWnnn.WAV / RAWnnn.wav) beside the clip.
  {
    fs::path w1 = clip_path; w1.replace_extension(".WAV");
    fs::path w2 = clip_path; w2.replace_extension(".wav");
    if (side_file_exists(w1)) info.audio_wav_path = w1;
    else if (side_file_exists(w2)) info.audio_wav_path = w2;
  }

  uint64_t pos = 64;
  uint64_t first_ticks = 0, last_ticks = 0, prev_ticks = 0;
  uint8_t rec[32];
  while (pos + 32 <= fsz) {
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
    last_ticks = ticks;
    info.frame_count++;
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
  std::sort(w.audio.begin(), w.audio.end(),
            [](const RawAudioChunk& a, const RawAudioChunk& b) { return a.first_sample < b.first_sample; });

  if (info.frame_count >= 2 && last_ticks > first_ticks) {
    double dt = static_cast<double>(last_ticks - first_ticks) / static_cast<double>(info.cntvct_hz);
    if (dt > 0.0) info.fps_measured = static_cast<double>(info.frame_count - 1) / dt;
  }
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

Result<std::unique_ptr<RawFileReader>> RawFileReader::open(const fs::path& p) {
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
    return err("Card backends are not supported here");
#endif
  }
  auto r = std::make_unique<StreamReader>(p);
  if (!r->ok()) return err("Could not open " + p.string());
  return std::unique_ptr<RawFileReader>(std::move(r));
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

void read_clip_audio(const RawClipDetail& clip, RawFileReader& reader, int64_t first, size_t n, int16_t* out_lr) {
  std::fill(out_lr, out_lr + n * 2, int16_t{0});
  if (clip.audio.empty() || n == 0) return;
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
    if (!reader.read_at(it->payload_offset + static_cast<uint64_t>(a - c0) * 4, buf.data(), buf.size())) continue;
    int16_t* dst = out_lr + (a - first) * 2;
    for (size_t i = 0; i < static_cast<size_t>(b - a) * 2; ++i)
      dst[i] = static_cast<int16_t>(rd_u16(buf.data() + i * 2));
  }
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

std::vector<RawClipInfo> scan_sd_raw_clips(const fs::path& sd_root) {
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
    const std::string& up = names_upper[i];
    if (up.rfind("RAW", 0) != 0 || up.size() < 8 || up.substr(up.size() - 4) != ".BIN") continue;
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
    if (auto info = inspect_s5rv_clip(ents[i].path)) {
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

Result<std::vector<uint16_t>> decode_s5rv_payload(uint8_t codec_id,
                                                  const uint8_t* payload, size_t len,
                                                  uint32_t width, uint32_t height) {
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

  if (codec_id != 2 && codec_id != 3 && codec_id != 4 && codec_id != 7 && codec_id != 8) {
    return err("Unsupported S5RV codec ID " + std::to_string(codec_id));
  }

  const uint32_t bits = (codec_id == 3) ? 8U :
                        ((codec_id == 4) ? 9U :
                        ((codec_id == 7) ? 7U :
                        ((codec_id == 8) ? 6U : 12U)));
  const uint32_t max_code = (1U << bits) - 1U;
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
        if (!get_bits(bits, v[0]) || !get_bits(bits, v[1])) {
          return err("Truncated S5RV block literals");
        }
        for (uint32_t i = 2U; i < z; ++i) {
          uint32_t u = 0;
          if (!get_bits(h, u)) return err("Truncated S5RV residual");
          int32_t d = static_cast<int32_t>((u >> 1) ^ static_cast<uint32_t>(-static_cast<int32_t>(u & 1U)));
          int32_t s = static_cast<int32_t>(v[i - 2U]) + d;
          if (s < 0 || static_cast<uint32_t>(s) > max_code) {
            return err("S5RV DPCM sample out of range");
          }
          v[i] = static_cast<uint32_t>(s);
        }
      }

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
// DaVinci Resolve-Ready Adobe CinemaDNG 1.1 / DNG 1.4 Writer (34 sorted tags)
// ---------------------------------------------------------------------------
namespace {
// Everything of a CinemaDNG file before the 16-bit pixels.
std::vector<uint8_t> cinemadng_header(uint32_t width, uint32_t height, uint16_t black_level, uint8_t cfa_phase,
                                      int32_t fps_num, int32_t fps_den, float wb_gain_r, float wb_gain_b) {
  const uint32_t pixel_bytes = width * height * 2U;

  struct IfdEntry { uint16_t tag, type; uint32_t count, val; };
  std::vector<IfdEntry> entries;
  entries.reserve(34);
  std::vector<uint8_t> extra;
  extra.reserve(512);

  constexpr uint32_t kIfdOff = 8;
  constexpr uint32_t kNumEntries = 34;
  constexpr uint32_t kExtraBase = kIfdOff + 2 + kNumEntries * 12 + 4;

  auto add_extra = [&](const std::vector<uint8_t>& blob) -> uint32_t {
    uint32_t off = kExtraBase + static_cast<uint32_t>(extra.size());
    extra.insert(extra.end(), blob.begin(), blob.end());
    if (extra.size() & 1U) extra.push_back(0);
    return off;
  };
  auto put_str = [&](uint16_t tag, const char* s) {
    size_t n = std::strlen(s) + 1;
    std::vector<uint8_t> b(s, s + n);
    entries.push_back({tag, 2, static_cast<uint32_t>(n), add_extra(b)});
  };
  auto put_u16 = [&](uint16_t tag, uint16_t v) { entries.push_back({tag, 3, 1, v}); };
  auto put_u32 = [&](uint16_t tag, uint32_t v) { entries.push_back({tag, 4, 1, v}); };

  auto cfa = cfa_pattern_bytes(cfa_phase);
  auto pack4b = [](uint8_t a, uint8_t b, uint8_t c, uint8_t d) -> uint32_t {
    return static_cast<uint32_t>(a) | (static_cast<uint32_t>(b) << 8) |
           (static_cast<uint32_t>(c) << 16) | (static_cast<uint32_t>(d) << 24);
  };

  // Strictly ascending TIFF/CinemaDNG tag order:
  put_u32(254, 0);                        // NewSubfileType = full-res RAW
  put_u32(256, width);                    // ImageWidth
  put_u32(257, height);                   // ImageLength
  put_u16(258, 16);                       // BitsPerSample = 16
  put_u16(259, 1);                        // Compression = Uncompressed
  put_u16(262, 32803);                    // PhotometricInterpretation = CFA
  put_str(271, "Panasonic");              // Make
  put_str(272, "DC-S5M2");                // Model
  const size_t strip_idx = entries.size();
  put_u32(273, 0);                        // StripOffsets (patched below)
  put_u16(274, 1);                        // Orientation = TopLeft
  put_u16(277, 1);                        // SamplesPerPixel = 1
  put_u32(278, height);                   // RowsPerStrip
  put_u32(279, pixel_bytes);              // StripByteCounts
  put_str(305, "Lightbulb Studio CinemaDNG"); // Software
  entries.push_back({33421, 3, 2, 0x00020002U});  // CFARepeatPatternDim = 2x2
  entries.push_back({33422, 1, 4, pack4b(cfa[0], cfa[1], cfa[2], cfa[3])});  // CFAPattern
  entries.push_back({50706, 1, 4, pack4b(1, 4, 0, 0)});  // DNGVersion = 1.4.0.0
  entries.push_back({50707, 1, 4, pack4b(1, 4, 0, 0)});  // DNGBackwardVersion = 1.4.0.0
  put_str(50708, "Panasonic DC-S5M2");    // UniqueCameraModel
  entries.push_back({50710, 1, 3, pack4b(0, 1, 2, 0)});  // CFAPlaneColor = RGB
  put_u16(50711, 1);                      // CFALayout = Rectangular
  entries.push_back({50713, 3, 2, 0x00020002U});  // BlackLevelRepeatDim = 2x2
  {
    std::vector<uint8_t> bl;
    for (int i = 0; i < 4; ++i) wr_u32(bl, black_level);
    entries.push_back({50714, 4, 4, add_extra(bl)});     // BlackLevel
  }
  put_u32(50717, 65535U);                 // WhiteLevel (16-bit full scale)
  {
    std::vector<uint8_t> co; wr_u32(co, 0); wr_u32(co, 0);
    entries.push_back({50719, 4, 2, add_extra(co)});     // DefaultCropOrigin
  }
  {
    std::vector<uint8_t> cs; wr_u32(cs, width); wr_u32(cs, height);
    entries.push_back({50720, 4, 2, add_extra(cs)});     // DefaultCropSize
  }
  // Dual-illuminant Panasonic DC-S5M2 / IMX410 ColorMatrix1 (StdA) & ColorMatrix2 (D65)
  auto put_matrix = [&](uint16_t tag, const int32_t m[9]) {
    std::vector<uint8_t> b;
    for (int i = 0; i < 9; ++i) { wr_i32(b, m[i]); wr_i32(b, 10000); }
    entries.push_back({tag, 10, 9, add_extra(b)});
  };
  static constexpr int32_t kCm1StdA[9] = {8242, -2698, -823, -4531, 12485, 2294, -982, 2058, 6182};
  static constexpr int32_t kCm2D65[9]  = {7362, -2125, -674, -4328, 12286, 2298, -864, 1894, 6512};
  put_matrix(50721, kCm1StdA);
  put_matrix(50722, kCm2D65);
  {
    // AsShotNeutral is the camera-space colour of white: 1/gain per channel (G = 1).
    auto neutral = [](float gain) {
      return static_cast<uint32_t>(std::lround(10000.0 / std::clamp(static_cast<double>(gain), 0.25, 8.0)));
    };
    std::vector<uint8_t> wb;
    wr_u32(wb, neutral(wb_gain_r > 0 ? wb_gain_r : 2.0f)); wr_u32(wb, 10000);
    wr_u32(wb, 10000); wr_u32(wb, 10000);
    wr_u32(wb, neutral(wb_gain_b > 0 ? wb_gain_b : 1.6f)); wr_u32(wb, 10000);
    entries.push_back({50728, 5, 3, add_extra(wb)});     // AsShotNeutral
  }
  {
    std::vector<uint8_t> be; wr_i32(be, 0); wr_i32(be, 100);
    entries.push_back({50730, 10, 1, add_extra(be)});    // BaselineExposure = 0.0 EV
  }
  put_u16(50778, 17);                     // CalibrationIlluminant1 = StdA
  put_u16(50779, 21);                     // CalibrationIlluminant2 = D65
  {
    std::vector<uint8_t> aa; wr_u32(aa, 0); wr_u32(aa, 0); wr_u32(aa, height); wr_u32(aa, width);
    entries.push_back({50829, 4, 4, add_extra(aa)});     // ActiveArea [T, L, B, R]
  }
  {
    std::vector<uint8_t> fr; wr_i32(fr, fps_num); wr_i32(fr, fps_den > 0 ? fps_den : 1);
    entries.push_back({51044, 10, 1, add_extra(fr)});    // CinemaDNG FrameRate (DaVinci Resolve!)
  }

  const uint32_t pixel_off = kExtraBase + static_cast<uint32_t>(extra.size());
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
    wr_u32(hdr, e.val);
  }
  wr_u32(hdr, 0);  // next IFD
  hdr.insert(hdr.end(), extra.begin(), extra.end());
  return hdr;
}
}  // namespace

Status write_cinemadng_16bit(const fs::path& path,
                             const uint16_t* pixels_u16le,
                             uint32_t width, uint32_t height,
                             uint16_t black_level,
                             uint8_t cfa_phase,
                             int32_t fps_num, int32_t fps_den,
                             float wb_gain_r, float wb_gain_b) {
  if (!pixels_u16le || width < 2 || height < 2) return err("Invalid DNG dimensions");
  const uint32_t pixel_bytes = width * height * 2U;
  auto hdr = cinemadng_header(width, height, black_level, cfa_phase, fps_num, fps_den, wb_gain_r, wb_gain_b);
  if (auto* b = card_backend(path)) {
    std::vector<uint8_t> all(hdr);
    all.resize(hdr.size() + pixel_bytes);
    std::memcpy(all.data() + hdr.size(), pixels_u16le, pixel_bytes);
    return b->write(path.generic_string(), all);
  }
  std::error_code ec;
  fs::create_directories(path.parent_path(), ec);
  std::ofstream fo(path, std::ios::binary | std::ios::trunc);
  if (!fo) return err("Could not create " + path.string());
  fo.write(reinterpret_cast<const char*>(hdr.data()), static_cast<std::streamsize>(hdr.size()));
  fo.write(reinterpret_cast<const char*>(pixels_u16le), static_cast<std::streamsize>(pixel_bytes));
  if (!fo) return err("Write failed for " + path.string());
  return {};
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
    if (w->total_payload > 0) det.compression_ratio = raw16_total / static_cast<double>(w->total_payload);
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
  if (auto txt = read_side_text(txt_path, 32 * 1024)) det.sidecar_txt = *txt;
  return det;
}

Result<std::vector<uint16_t>> decode_s5rv_frame_at(const RawClipDetail& clip, size_t frame_idx, RawFileReader* reader) {
  if (frame_idx >= clip.frames.size()) return err("Frame index out of range");
  const auto& fe = clip.frames[frame_idx];
  std::unique_ptr<RawFileReader> own;
  if (!reader) {
    auto r = RawFileReader::open(clip.info.path);
    if (!r) return err(r.error());
    own = std::move(*r);
    reader = own.get();
  }
  std::vector<uint8_t> payload(fe.payload_bytes);
  if (!reader->read_at(fe.payload_offset, payload.data(), payload.size())) {
    return err("Could not read frame payload");
  }
  if ((fe.flags & 1U) && crc32_iso(payload.data(), payload.size()) != fe.payload_crc32) {
    return err("Frame payload CRC mismatch");
  }
  return decode_s5rv_payload(clip.info.codec_id, payload.data(), payload.size(),
                             clip.info.width, clip.info.height);
}

RawPreviewImage demosaic_bayer_preview(const uint16_t* pixels_u16le,
                                       uint32_t width, uint32_t height,
                                       uint16_t black_level,
                                       uint8_t cfa_phase,
                                       float exposure_ev,
                                       int wb_preset,
                                       int view_mode) {
  RawPreviewImage img;
  if (!pixels_u16le || width < 4 || height < 4) return img;
  uint32_t pw = width / 2U;
  uint32_t ph = height / 2U;
  img.width = pw;
  img.height = ph;
  img.rgba.resize(static_cast<size_t>(pw) * ph * 4U);

  const float blk = static_cast<float>(black_level);
  const float inv_range = 1.0f / std::max(1.0f, 65535.0f - blk);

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

  float wb_r = 2.0f, wb_g = 1.0f, wb_b = 1.6f;  // Daylight: the inverse of the DNG's default AsShotNeutral
  if (wb_preset == 1) {  // Tungsten 3200K
    wb_r = 1.38f; wb_g = 1.0f; wb_b = 2.35f;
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
        sr += c[r_idx];
        sg += 0.5 * (c[g0_idx] + c[g1_idx]);
        sb += c[b_idx];
      }
    }
    wb_r = std::clamp(static_cast<float>(sg / sr), 0.7f, 3.2f);
    wb_b = std::clamp(static_cast<float>(sg / sb), 0.7f, 3.2f);
  }

  const float gain = std::pow(2.0f, exposure_ev) * inv_range;
  // Both views put the sensor's clip point at scene-linear 5.76 (V-Log's own scale), so 18% grey
  // sits about 5 stops under clip in both and EV means the same thing in each.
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

  const bool is_vlog = (view_mode == 1);
  const auto& tone_lut = is_vlog ? vlog_lut : srgb_lut;

  // Panasonic DC-S5M2 Camera RGB -> Rec.709/sRGB matrix (LUT) vs wide-gamut V-Gamut-style matrix (V-Log)
  const float m00 = is_vlog ?  1.23f :  1.58f, m01 = is_vlog ? -0.19f : -0.48f, m02 = is_vlog ? -0.04f : -0.10f;
  const float m10 = is_vlog ? -0.09f : -0.22f, m11 = is_vlog ?  1.15f :  1.38f, m12 = is_vlog ? -0.06f : -0.16f;
  const float m20 = is_vlog ?  0.01f :  0.02f, m21 = is_vlog ? -0.18f : -0.44f, m22 = is_vlog ?  1.17f :  1.42f;

  uint64_t clipped = 0;
  uint8_t* dst = img.rgba.data();
  for (uint32_t y = 0; y < ph; ++y) {
    const uint16_t* r0 = pixels_u16le + static_cast<size_t>(y * 2U) * width;
    const uint16_t* r1 = r0 + width;
    for (uint32_t x = 0; x < pw; ++x) {
      uint16_t p0 = r0[x * 2U], p1 = r0[x * 2U + 1U], p2 = r1[x * 2U], p3 = r1[x * 2U + 1U];
      if (p0 >= 64800U || p1 >= 64800U || p2 >= 64800U || p3 >= 64800U) ++clipped;
      float c[4] = {
          std::max(0.0f, static_cast<float>(p0) - blk) * gain,
          std::max(0.0f, static_cast<float>(p1) - blk) * gain,
          std::max(0.0f, static_cast<float>(p2) - blk) * gain,
          std::max(0.0f, static_cast<float>(p3) - blk) * gain,
      };
      float cr = c[r_idx] * wb_r;
      float cg = 0.5f * (c[g0_idx] + c[g1_idx]) * wb_g;
      float cb = c[b_idx] * wb_b;

      float sr = std::clamp(m00 * cr + m01 * cg + m02 * cb, 0.0f, 1.0f);
      float sg = std::clamp(m10 * cr + m11 * cg + m12 * cb, 0.0f, 1.0f);
      float sb = std::clamp(m20 * cr + m21 * cg + m22 * cb, 0.0f, 1.0f);

      uint8_t R = tone_lut[static_cast<size_t>(sr * 4095.0f)];
      uint8_t G = tone_lut[static_cast<size_t>(sg * 4095.0f)];
      uint8_t B = tone_lut[static_cast<size_t>(sb * 4095.0f)];
      dst[0] = R; dst[1] = G; dst[2] = B; dst[3] = 255;
      dst += 4;

      uint32_t luma = (77U * R + 150U * G + 29U * B) >> 8;
      img.hist_luma[std::min<size_t>(63U, luma >> 2)]++;
    }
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
  Status begin(uint64_t frames) {
    frames_ = frames;
    uint32_t data_bytes = static_cast<uint32_t>(std::min<uint64_t>(frames * 4, 0xFFFFFFFFull - 36));
    auto u32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) buf_.push_back(uint8_t(v >> (8 * i))); };
    auto u16 = [&](uint16_t v) { buf_.push_back(uint8_t(v)); buf_.push_back(uint8_t(v >> 8)); };
    buf_.insert(buf_.end(), {'R', 'I', 'F', 'F'}); u32(36 + data_bytes);
    buf_.insert(buf_.end(), {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '}); u32(16); u16(1); u16(2);
    u32(kRawAudioRate); u32(kRawAudioRate * 4); u16(4); u16(16);
    buf_.insert(buf_.end(), {'d', 'a', 't', 'a'}); u32(data_bytes);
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
  uint64_t bytes() const { return 44 + frames_ * 4; }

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
  fs::path seq_dir = out_parent_dir / (info->stem + "_CinemaDNG");
  std::error_code ec;
  if (!to_card) {
    fs::create_directories(seq_dir, ec);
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
  // which runs in real time, stays in sync. A hard link costs no space; a copy is the fallback.
  const double period_ticks = (info->fps_num > 0 && info->fps_den > 0 && info->cntvct_hz > 0)
                                  ? static_cast<double>(info->cntvct_hz) * info->fps_den / info->fps_num
                                  : 0.0;
  constexpr int64_t kMaxRepeat = 240;  // a longer gap means broken timestamps, not lost frames
  uint64_t prev_ticks = 0;
  fs::path prev_dng;
  std::vector<uint16_t> prev_pix;  // card folders cannot hard-link: rewrite the last frame
  uint32_t out_idx = 0;
  const uint64_t dng_bytes_each = [&] {
    auto h = cinemadng_header(info->width, info->height, info->black_level, info->cfa_phase, use_fps_num,
                              use_fps_den, opt.wb_gain_r, opt.wb_gain_b);
    return static_cast<uint64_t>(h.size()) + uint64_t(info->width) * info->height * 2U;
  }();
  auto dng_name = [&](uint32_t idx) {
    char fname[64];
    std::snprintf(fname, sizeof(fname), "%s_%06u.dng", info->stem.c_str(), static_cast<unsigned>(idx));
    return std::string(fname);
  };
  auto write_dng = [&](const fs::path& p, const uint16_t* px) {
    return write_cinemadng_16bit(p, px, info->width, info->height, info->black_level, info->cfa_phase,
                                 use_fps_num, use_fps_den, opt.wb_gain_r, opt.wb_gain_b);
  };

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
    auto pix = decode_s5rv_payload(info->codec_id, payload.data(), payload.size(), info->width, info->height);
    if (!pix) return err(pix.error());

    if (opt.fill_gaps && period_ticks > 0 && !prev_dng.empty() && fe.ticks > prev_ticks) {
      int64_t missing = std::llround(static_cast<double>(fe.ticks - prev_ticks) / period_ticks) - 1;
      missing = std::clamp<int64_t>(missing, 0, kMaxRepeat);
      for (int64_t k = 0; k < missing; ++k) {
        std::string rname = dng_name(out_idx);
        fs::path rpath = seq_dir / rname;
        bool linked = false;
        if (!to_card) {
          fs::remove(rpath, ec);
          fs::create_hard_link(prev_dng, rpath, ec);
          linked = !ec;
          ec.clear();
        }
        if (!linked) {
          auto st = write_dng(rpath, prev_pix.data());
          if (!st) return err(st.error());
          rep.bytes_written += dng_bytes_each;
        }
        j_frames.push_back({{"seq", out_idx}, {"repeat_of", prev_dng.filename().string()}, {"file", rname}});
        ++out_idx;
        rep.frames_repeated++;
      }
    }

    std::string fname = dng_name(out_idx);
    fs::path dng_path = seq_dir / fname;
    auto st = write_dng(dng_path, pix->data());
    if (!st) return err(st.error());

    rep.frames_exported++;
    rep.bytes_written += dng_bytes_each;
    j_frames.push_back({{"seq", out_idx}, {"source_seq", fe.seq}, {"ticks", fe.ticks},
                        {"payload_bytes", fe.payload_bytes}, {"file", fname}});
    ++out_idx;
    prev_ticks = fe.ticks;
    prev_dng = dng_path;
    if (to_card && opt.fill_gaps) prev_pix = std::move(*pix);
  }

  // Audio: the clip's own S5AU chunks are cut to exactly the exported range (sample-aligned to the
  // first exported frame and as long as the DNG sequence plays at the clip's rate); older clips copy
  // their WAV sidecar as recorded.
  std::string wav_out_name;
  if (opt.write_audio && opt.audio_wav_path.empty() && info->audio_in_clip && !det->audio.empty()) {
    if (progress) progress("Writing audio...", 0.98f);
    wav_out_name = info->stem + ".wav";
    const double first_s = raw_audio_sample_at_ticks(*info, frames[start_f].ticks);
    double len_sec = 0.0;
    if (opt.fill_gaps && info->fps_num > 0) {
      len_sec = static_cast<double>(out_idx) * info->fps_den / info->fps_num;
    } else {
      uint64_t span = frames[end_f - 1].ticks - frames[start_f].ticks;
      len_sec = static_cast<double>(span) / info->cntvct_hz + (period_ticks > 0 ? period_ticks / info->cntvct_hz : 0.0);
    }
    const int64_t s0 = std::llround(first_s);
    const uint64_t n = static_cast<uint64_t>(std::max(0.0, std::round(len_sec * kRawAudioRate)));
    WavSink sink(seq_dir / wav_out_name);
    auto st = sink.begin(n);
    std::vector<int16_t> blk;
    for (uint64_t done = 0; st && done < n;) {
      size_t take = static_cast<size_t>(std::min<uint64_t>(n - done, kRawAudioRate));
      blk.resize(take * 2);
      read_clip_audio(*det, **rd, s0 + static_cast<int64_t>(done), take, blk.data());
      st = sink.add(blk.data(), take);
      done += take;
    }
    if (st) st = sink.finish();
    if (st) {
      rep.audio_copied = true;
      rep.audio_samples = n;
      rep.bytes_written += sink.bytes();
    } else {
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
      else wav_out_name.clear();
    }
  }

  nlohmann::json manifest = {
      {"source", clip_path.filename().string()},
      {"camera", "Panasonic DC-S5M2"},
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
      {"wb_gain_r", opt.wb_gain_r > 0 ? opt.wb_gain_r : 2.0f},
      {"wb_gain_b", opt.wb_gain_b > 0 ? opt.wb_gain_b : 1.6f},
      {"frames", j_frames},
  };
  {
    std::string js = manifest.dump(2) + "\n";
    (void)write_bytes(seq_dir / "manifest.json", std::vector<uint8_t>(js.begin(), js.end()));
  }
  if (progress) progress("Done", 1.0f);
  return rep;
}

}  // namespace lb

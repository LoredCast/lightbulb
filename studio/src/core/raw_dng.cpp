// Direct Internal Bayer RAW (S5RV v1) decoder, DaVinci Resolve CinemaDNG 1.4
// exporter, and user-friendly SD card write speed report parser.
#include "core/raw_dng.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>

#include "nlohmann/json.hpp"

namespace lb {

namespace fs = std::filesystem;

namespace {

constexpr uint32_t kS5rvFileMagic  = 0x56523553U;  // "S5RV"
constexpr uint32_t kS5rvFrameMagic = 0x52463553U;  // "S5FR"
constexpr uint32_t kS5rvEndMagic   = 0x4E453553U;  // "S5EN"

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
    }
  }

  if (r.best_mbps <= 0.0 && sweep_best > 0.0) {
    r.best_mbps = sweep_best;
    r.best_chunk_kib = sweep_best_kib;
  }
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
    r.headline = "Card is ready for continuous 2K Open Gate Lossless RAW";
    r.advice = "Great sustained speed. Use STREAM mode for 2K Lossless/Log-RAW, and BURST mode for 3K Open Gate.";
  } else if (r.best_mbps >= 32.0) {
    r.grade = SdCardGrade::GoodV30;
    r.grade_badge = "Good (V30 OK)";
    r.headline = "Card is OK for continuous 2K RAW + 3K Open Gate bursts";
    r.advice = "Beats V30 spec with 4 MiB writes! Use 2K 2.39:1 Lossless, 2K Open Gate LOG8_DPCM, or 3K BURST mode.";
  } else if (r.best_mbps >= 20.0) {
    r.grade = SdCardGrade::FairBasic;
    r.grade_badge = "Fair (Basic)";
    r.headline = "Card can record 2K 2.39:1 RAW and DDR bursts";
    r.advice = "Use 2K 2.39:1 Scope with LOG8_DPCM for continuous clips, or BURST mode for full Open Gate.";
  } else {
    r.grade = SdCardGrade::TooSlow;
    r.grade_badge = "Too slow";
    r.headline = "Card is too slow for continuous RAW streaming";
    r.advice = "DDR BURST mode still works on any card, or switch to a UHS-I V30 / UHS-II V60+ card for continuous RAW.";
  }

  r.modes = {
      {"2K 2.39:1 Scope LOG8 24p (21 MB/s)",         21.0, r.best_mbps >= 21.0},
      {"2K 2.39:1 Scope Lossless 12-bit 24p (30 MB/s)", 30.5, r.best_mbps >= 30.5},
      {"2K Open Gate LOG8 24p (33 MB/s)",            33.0, r.best_mbps >= 33.0},
      {"2K Open Gate Lossless 12-bit 24p (48 MB/s)", 49.0, r.best_mbps >= 49.0},
      {"3K Open Gate LOG8 24p (72 MB/s)",            73.0, r.best_mbps >= 73.0},
      {"3K Open Gate Lossless 12-bit 24p (104 MB/s)", 105.0, r.best_mbps >= 105.0},
  };
  return r;
}

std::optional<SdBenchReport> read_sd_bench(const fs::path& sd_root) {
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

Result<RawClipInfo> inspect_s5rv_clip(const fs::path& clip_path) {
  std::ifstream f(clip_path, std::ios::binary | std::ios::ate);
  if (!f) return err("Could not open " + clip_path.string());
  auto fsz = static_cast<uint64_t>(f.tellg());
  if (fsz < 64) return err("File smaller than 64-byte S5RV header");
  f.seekg(0);

  uint8_t hdr[64];
  if (!f.read(reinterpret_cast<char*>(hdr), 64)) return err("Could not read S5RV header");
  uint32_t magic = rd_u32(hdr);
  uint16_t ver = rd_u16(hdr + 4);
  uint16_t hsz = rd_u16(hdr + 6);
  if (magic != kS5rvFileMagic || ver != 1 || hsz != 64) {
    return err("Not an S5RV v1 RAW video clip");
  }
  if (crc32_iso(hdr, 60) != rd_u32(hdr + 60)) {
    return err("S5RV file header CRC mismatch");
  }

  RawClipInfo info;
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
  info.codec_name  = codec_name_str(info.codec_id);
  info.cfa_name    = cfa_name_str(info.cfa_phase);
  info.mode_name   = (info.rec_mode == 1) ? "BURST" : "STREAM";

  // Fast header-only seek scan across frames (never loads pixel payloads!)
  uint64_t pos = 64;
  uint64_t first_ticks = 0, last_ticks = 0;
  uint8_t rec[32];
  while (pos + 32 <= fsz) {
    f.seekg(static_cast<std::streamoff>(pos));
    if (!f.read(reinterpret_cast<char*>(rec), 32)) {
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
    if (m != kS5rvFrameMagic || crc32_iso(rec, 28) != rd_u32(rec + 28)) {
      info.truncated = true;
      break;
    }
    uint64_t ticks = rd_u64(rec + 8);
    uint32_t plen  = rd_u32(rec + 16);
    if (pos + 32 + plen > fsz) {
      info.truncated = true;
      break;
    }
    if (info.frame_count == 0) first_ticks = ticks;
    last_ticks = ticks;
    info.frame_count++;
    pos += 32 + plen;
  }

  if (info.frame_count >= 2 && last_ticks > first_ticks) {
    double dt = static_cast<double>(last_ticks - first_ticks) / static_cast<double>(info.cntvct_hz);
    if (dt > 0.0) info.fps_measured = static_cast<double>(info.frame_count - 1) / dt;
  }
  auto [fn, fd] = snap_cinema_fps(info.fps_measured);
  info.fps_num = fn;
  info.fps_den = fd;
  return info;
}

std::vector<RawClipInfo> scan_sd_raw_clips(const fs::path& sd_root) {
  std::vector<RawClipInfo> out;
  std::error_code ec;
  fs::path data_dir = sd_root / "DATA";
  if (!fs::is_directory(data_dir, ec)) return out;

  for (auto& ent : fs::directory_iterator(data_dir, ec)) {
    if (!ent.is_regular_file(ec)) continue;
    std::string nm = ent.path().filename().string();
    std::string up = nm;
    for (auto& ch : up) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    if (up.rfind("RAW", 0) != 0 || up.size() < 8 || up.substr(up.size() - 4) != ".BIN") continue;
    if (auto info = inspect_s5rv_clip(ent.path())) {
      if (info->frame_count > 0) out.push_back(std::move(*info));
    }
  }
  std::sort(out.begin(), out.end(), [](const RawClipInfo& a, const RawClipInfo& b) {
    return a.name < b.name;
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

  if (codec_id != 2 && codec_id != 3 && codec_id != 4) {
    return err("Unsupported S5RV codec ID " + std::to_string(codec_id));
  }

  const uint32_t bits = (codec_id == 3) ? 8U : ((codec_id == 4) ? 9U : 12U);
  const uint32_t max_code = (1U << bits) - 1U;
  const uint32_t nb = (width + 15U) / 16U;
  const uint32_t hb = (nb + 1U) / 2U;
  const auto& l8 = lut_8to12();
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
Status write_cinemadng_16bit(const fs::path& path,
                             const uint16_t* pixels_u16le,
                             uint32_t width, uint32_t height,
                             uint16_t black_level,
                             uint8_t cfa_phase,
                             int32_t fps_num, int32_t fps_den) {
  if (!pixels_u16le || width < 2 || height < 2) return err("Invalid DNG dimensions");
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
    std::vector<uint8_t> wb;
    wr_u32(wb, 5000); wr_u32(wb, 10000);
    wr_u32(wb, 10000); wr_u32(wb, 10000);
    wr_u32(wb, 6200); wr_u32(wb, 10000);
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

  std::error_code ec;
  fs::create_directories(path.parent_path(), ec);
  std::ofstream fo(path, std::ios::binary | std::ios::trunc);
  if (!fo) return err("Could not create " + path.string());
  fo.write(reinterpret_cast<const char*>(hdr.data()), static_cast<std::streamsize>(hdr.size()));
  fo.write(reinterpret_cast<const char*>(pixels_u16le), static_cast<std::streamsize>(pixel_bytes));
  if (!fo) return err("Write failed for " + path.string());
  return {};
}

Result<RawExportReport> export_s5rv_to_cinemadng(const fs::path& clip_path,
                                                 const fs::path& out_parent_dir,
                                                 const Progress& progress) {
  auto info = inspect_s5rv_clip(clip_path);
  if (!info) return err(info.error());
  if (info->frame_count == 0) return err("Clip contains 0 valid frames");

  fs::path seq_dir = out_parent_dir / (info->stem + "_CinemaDNG");
  std::error_code ec;
  fs::create_directories(seq_dir, ec);
  if (ec) return err("Could not create output folder " + seq_dir.string());

  std::ifstream f(clip_path, std::ios::binary);
  if (!f) return err("Could not open " + clip_path.string());
  f.seekg(64);

  RawExportReport rep;
  rep.out_dir    = seq_dir;
  rep.width      = info->width;
  rep.height     = info->height;
  rep.fps_num    = info->fps_num;
  rep.fps_den    = info->fps_den;
  rep.codec_name = info->codec_name;

  nlohmann::json j_frames = nlohmann::json::array();
  std::vector<uint8_t> payload;
  uint8_t rec[32];

  for (uint32_t i = 0; i < info->frame_count; ++i) {
    if (progress) {
      std::string st = "Exporting frame " + std::to_string(i + 1) + " of " + std::to_string(info->frame_count);
      if (!progress(st, static_cast<float>(i) / static_cast<float>(info->frame_count))) {
        return err("Export cancelled");
      }
    }
    if (!f.read(reinterpret_cast<char*>(rec), 32)) break;
    uint32_t m = rd_u32(rec);
    if (m != kS5rvFrameMagic || crc32_iso(rec, 28) != rd_u32(rec + 28)) break;

    uint32_t seq   = rd_u32(rec + 4);
    uint64_t ticks = rd_u64(rec + 8);
    uint32_t plen  = rd_u32(rec + 16);
    uint32_t pcrc  = rd_u32(rec + 20);
    uint16_t flgs  = rd_u16(rec + 26);

    payload.resize(plen);
    if (!f.read(reinterpret_cast<char*>(payload.data()), static_cast<std::streamsize>(plen))) {
      return err("Truncated payload on frame " + std::to_string(seq));
    }
    if ((flgs & 1U) && crc32_iso(payload.data(), plen) != pcrc) {
      return err("Payload CRC mismatch on frame " + std::to_string(seq));
    }

    auto pix = decode_s5rv_payload(info->codec_id, payload.data(), plen, info->width, info->height);
    if (!pix) return err(pix.error());

    char fname[64];
    std::snprintf(fname, sizeof(fname), "%s_%06u.dng", info->stem.c_str(), static_cast<unsigned>(seq));
    fs::path dng_path = seq_dir / fname;
    auto st = write_cinemadng_16bit(dng_path, pix->data(), info->width, info->height,
                                    info->black_level, info->cfa_phase, info->fps_num, info->fps_den);
    if (!st) return err(st.error());

    rep.frames_exported++;
    rep.bytes_written += fs::file_size(dng_path, ec);
    j_frames.push_back({{"seq", seq}, {"ticks", ticks}, {"payload_bytes", plen}, {"file", fname}});
  }

  nlohmann::json manifest = {
      {"source", clip_path.filename().string()},
      {"camera", "Panasonic DC-S5M2"},
      {"width", info->width},
      {"height", info->height},
      {"black_level", info->black_level},
      {"cfa", info->cfa_name},
      {"codec", info->codec_name},
      {"fps_num", info->fps_num},
      {"fps_den", info->fps_den},
      {"fps_measured", info->fps_measured},
      {"frame_count", rep.frames_exported},
      {"frames", j_frames},
  };
  {
    std::ofstream mf(seq_dir / "manifest.json", std::ios::trunc);
    mf << manifest.dump(2) << "\n";
  }
  if (progress) progress("Done", 1.0f);
  return rep;
}

}  // namespace lb

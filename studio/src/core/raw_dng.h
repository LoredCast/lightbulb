// Direct Internal Bayer RAW (S5RV v1) decoder, DaVinci Resolve CinemaDNG 1.4
// exporter, and user-friendly SD card write speed report parser.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/result.h"
#include "core/sd_card.h"

namespace lb {

// ---------------------------------------------------------------------------
// SD Card Write Speed Benchmark (DATA/SDBENCH.TXT) & User-Friendly Card Grade
// ---------------------------------------------------------------------------
enum class SdCardGrade {
  Unknown = 0,
  TooSlow,     // < 20 MB/s: burst only / upgrade card
  FairBasic,   // 20..31.9 MB/s: 2K 2.39:1 continuous + DDR burst
  GoodV30,     // 32..49.9 MB/s: 2K Open Gate Log-RAW continuous + 3K burst
  GreatV60,    // 50..104.9 MB/s: 2K Open Gate Lossless 12-bit continuous
  ExcellentV90 // >= 105 MB/s: 3K & 2K continuous RAW ready
};

struct SdBenchSweep {
  std::string label;        // "64K", "256K", "1M", "4M"
  uint32_t chunk_bytes = 0;
  double mbps = 0.0;
  uint32_t min_ms = 0, avg_ms = 0, max_ms = 0;
  int rc = 0;
};

struct SdModeCompat {
  std::string label;
  double needed_mbps = 0.0;
  bool continuous_ok = false;  // true = streams continuously; false = DDR Burst only
};

struct SdBenchReport {
  bool exists = false;
  std::filesystem::path path;
  std::string schema;
  double best_mbps = 0.0;
  uint32_t best_chunk_kib = 0;
  uint32_t max_stall_ms = 0;
  bool stalls_ok = true;
  std::vector<SdBenchSweep> sweeps;
  SdCardGrade grade = SdCardGrade::Unknown;
  std::string grade_badge;     // e.g. "Good (V30 OK)"
  std::string headline;        // plain-English summary
  std::string advice;          // actionable guidance for the user
  std::vector<SdModeCompat> modes;
};

SdBenchReport parse_sdbench_text(const std::string& text);
std::optional<SdBenchReport> read_sd_bench(const std::filesystem::path& sd_root);

// ---------------------------------------------------------------------------
// S5RV v1 Direct Bayer RAW Clip Inspector & DaVinci Resolve CinemaDNG Export
// ---------------------------------------------------------------------------
struct RawClipInfo {
  std::filesystem::path path;
  std::string name;            // e.g. "RAW001.BIN"
  std::string stem;            // e.g. "RAW001"
  uint64_t file_bytes = 0;
  uint32_t width = 0, height = 0;
  uint16_t bits_in = 16;
  uint16_t black_level = 512;
  uint8_t cfa_phase = 0;       // 0=RGGB, 1=GRBG, 2=GBRG, 3=BGGR
  uint8_t codec_id = 0;        // 0..6
  uint8_t rec_mode = 0;        // 0=STREAM, 1=BURST
  uint8_t crop_id = 0;
  uint32_t cntvct_hz = 24000000;
  uint32_t frame_count = 0;
  uint32_t dropped = 0;
  double fps_measured = 0.0;
  int32_t fps_num = 24, fps_den = 1;
  bool has_footer = false;
  bool truncated = false;
  std::string codec_name;
  std::string cfa_name;
  std::string mode_name;
};

struct RawExportReport {
  std::filesystem::path out_dir;
  uint32_t frames_exported = 0;
  uint64_t bytes_written = 0;
  uint32_t width = 0, height = 0;
  int32_t fps_num = 24, fps_den = 1;
  std::string codec_name;
};

std::pair<int32_t, int32_t> snap_cinema_fps(double fps);
Result<RawClipInfo> inspect_s5rv_clip(const std::filesystem::path& clip_path);
std::vector<RawClipInfo> scan_sd_raw_clips(const std::filesystem::path& sd_root);

// Decode a single S5RV compressed frame payload into tightly-packed 16-bit LE Bayer pixels.
Result<std::vector<uint16_t>> decode_s5rv_payload(uint8_t codec_id,
                                                  const uint8_t* payload, size_t len,
                                                  uint32_t width, uint32_t height);

// Write a single DaVinci Resolve-ready Adobe CinemaDNG 1.1 / DNG 1.4 16-bit CFA file.
Status write_cinemadng_16bit(const std::filesystem::path& path,
                             const uint16_t* pixels_u16le,
                             uint32_t width, uint32_t height,
                             uint16_t black_level,
                             uint8_t cfa_phase,
                             int32_t fps_num, int32_t fps_den);

// Export an entire S5RV .BIN clip into <out_dir>/<STEM>_CinemaDNG/<STEM>_000000.dng ... + manifest.json
Result<RawExportReport> export_s5rv_to_cinemadng(const std::filesystem::path& clip_path,
                                                 const std::filesystem::path& out_parent_dir,
                                                 const Progress& progress = nullptr);

}  // namespace lb

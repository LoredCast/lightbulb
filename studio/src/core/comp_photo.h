#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "core/raw_dng.h"
#include "core/result.h"

namespace lb {

struct FocusStackOptions {
  bool align = true;           // Bayer-phase-preserving (+/-16 px, even steps) translation alignment
  int smooth_radius = 4;       // Focus energy smoothing radius in Bayer superpixels (2x2)
  float sharpness_power = 4.0f; // Weight exponent (higher = crisper winner-take-all, lower = smoother)
};

struct HdrMergeOptions {
  bool align = true;              // Bayer-phase-preserving (+/-16 px, even steps) translation alignment
  float highlight_rolloff = 0.75f; // 0.0 = linear clip, 1.0 = strong Filmic highlight compression into 16-bit
  float exposure_bias_ev = 0.0f;  // Output exposure bias in EV
};

struct CompPhotoReport {
  uint32_t width = 0;
  uint32_t height = 0;
  size_t frames_merged = 0;
  std::vector<std::pair<int, int>> shifts;  // (dx, dy) applied per input frame
  std::vector<float> ev_offsets;            // Estimated relative EV per frame (HDR mode)
  std::filesystem::path output_dng;
  std::filesystem::path output_tiff;
};

// Pure-core Bayer Focus Stacking over N >= 2 16-bit linear Bayer frames (same width x height).
Result<std::vector<uint16_t>> focus_stack_bayer(const std::vector<const uint16_t*>& frames,
                                                uint32_t width, uint32_t height,
                                                uint16_t black_level, uint8_t cfa_phase,
                                                const FocusStackOptions& opt = {},
                                                std::vector<std::pair<int, int>>* shifts_out = nullptr);

// Pure-core Bayer HDR Exposure Merging over N >= 2 bracketed 16-bit linear Bayer frames.
Result<std::vector<uint16_t>> hdr_merge_bayer(const std::vector<const uint16_t*>& frames,
                                              uint32_t width, uint32_t height,
                                              uint16_t black_level, uint8_t cfa_phase,
                                              const HdrMergeOptions& opt = {},
                                              std::vector<std::pair<int, int>>* shifts_out = nullptr,
                                              std::vector<float>* ev_offsets_out = nullptr);

// Write an uncompressed 16-bit RGB TIFF (standard TIFF 6.0, opens in Resolve / Lightroom / Photoshop).
Status write_tiff_rgb16(const std::filesystem::path& path,
                        const uint16_t* rgb16, uint32_t width, uint32_t height);

// High-level S5RV clip runner: decodes frames [first_frame, last_frame] inclusive, runs Focus Stacking
// or HDR Merging, and writes a 16-bit CinemaDNG (and optional 16-bit RGB TIFF) to out_dir.
Result<CompPhotoReport> run_comp_photo_clip(const RawClipDetail& clip,
                                            bool hdr_mode,
                                            size_t first_frame, size_t last_frame,
                                            const std::filesystem::path& out_dir,
                                            const FocusStackOptions& fs_opt,
                                            const HdrMergeOptions& hdr_opt,
                                            bool also_write_tiff,
                                            std::function<void(float, const std::string&)> progress = {});

}  // namespace lb

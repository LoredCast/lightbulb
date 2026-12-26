#pragma once
#include "core/raw_dng.h"

namespace lb {
// Adapter supplied by the desktop app. The core and Virtual DNG do not depend on SDL.
struct MovieSpec {
  std::filesystem::path path, audio, cube;
  std::string reel, timecode;
  uint32_t width, height, output_width, output_height;
  int fps_num, fps_den, profile;
  double audio_offset, audio_speed;
  int64_t audio_samples;
  std::string product;
};
struct MovieWriter {
  virtual ~MovieWriter() = default;
  virtual Status frame(const std::vector<uint16_t>& rgb, const std::function<bool()>& cancel) = 0;
  virtual Status finish(const std::function<bool()>& cancel) = 0;
};
Result<std::unique_ptr<MovieWriter>> start_ffmpeg(const MovieSpec& spec);
}  // namespace lb

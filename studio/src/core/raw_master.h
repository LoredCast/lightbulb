#pragma once
#include "core/raw_dng.h"

namespace lb {
// LBR1 is a seekable, byte-exact image of one S5RV file.
unsigned master_sample_bits(uint8_t codec);
bool is_raw_master(const std::filesystem::path& path);
Result<std::unique_ptr<RawFileReader>> open_raw_master(std::unique_ptr<RawFileReader> file);
struct MasterReport {
  std::filesystem::path path;
  uint64_t source_bytes, output_bytes;
};
// BIN -> LBR, or LBR -> BIN. Always the complete clip in a new directory.
Result<MasterReport> convert_raw_master(const std::filesystem::path& source,
                                        const std::filesystem::path& parent, const Progress& progress);
uint32_t raw_crc32(const uint8_t* data, size_t len);
}  // namespace lb

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>

#include "core/result.h"

namespace lb {

class Sha256 {
 public:
  Sha256();
  void update(const void* data, size_t len);
  std::array<uint8_t, 32> finish();
  static std::string to_hex(const std::array<uint8_t, 32>& d);
  static std::string hex_of(std::span<const unsigned char> data);

 private:
  void block(const uint8_t* p);
  uint32_t h_[8];
  uint8_t buf_[64];
  size_t buf_len_ = 0;
  uint64_t total_ = 0;
};

// Hash a file in chunks. `progress(done, total)` may return false to cancel.
Result<std::string> sha256_file(const std::filesystem::path& p,
                                const std::function<bool(uint64_t, uint64_t)>& progress = {});

}  // namespace lb

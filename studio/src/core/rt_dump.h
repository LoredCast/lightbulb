#pragma once
#include <filesystem>
#include <functional>

#include "core/result.h"

namespace lb {
class Camera;
using DumpProgress = std::function<bool(const std::string&, float)>;
struct DumpReport {
  std::filesystem::path folder;
  uint64_t bytes = 0;
  std::string sha256;
  unsigned mismatches = 0;
  std::string camera_summary;
};
// Empty destination asks Lightbulb OS to export to the camera's card.
Result<DumpReport> capture_rt_dump(Camera& camera, const std::filesystem::path& destination,
                                   const DumpProgress& progress = {});
Result<DumpReport> import_rt_dump(const std::filesystem::path& source, const std::filesystem::path& destination,
                                  const DumpProgress& progress = {}, bool recover_legacy = false,
                                  bool inspect_profiles = false);
}  // namespace lb

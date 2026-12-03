#pragma once

#include <filesystem>
#include <optional>

#include "core/camera.h"
#include "core/result.h"
#include "core/settings.h"

namespace lb {

// Writes lightbulb_support_<utc>.json (camera status, RAM log, SD config + logs,
// local build info and the app's activity log) into the exports folder.
Result<std::filesystem::path> export_support_bundle(Camera* cam, const Settings& s,
                                                    const std::optional<std::filesystem::path>& sd_root,
                                                    const std::filesystem::path& out_dir);

}  // namespace lb

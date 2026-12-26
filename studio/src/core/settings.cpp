#include "core/settings.h"

#include <algorithm>
#include <fstream>

#include "core/log.h"
#include "core/updates.h"
#include "nlohmann/json.hpp"
#include "platform/platform.h"

namespace lb {

namespace fs = std::filesystem;
using nlohmann::json;

fs::path os_dir(const fs::path& repo) {
  std::error_code ec;
  fs::path old = repo / "s5ii_lantern";  // the folder's name in older checkouts
  return !fs::is_directory(repo / "s5ii_os", ec) && fs::is_directory(old, ec) ? old : repo / "s5ii_os";
}

fs::path Settings::lantern_dir() const { return repo_root.empty() ? fs::path{} : os_dir(repo_root); }

fs::path Settings::bulb_path(fw::TargetKind target) const {
  const auto& file = preferences(target).bulb_override;
  if (!file.empty()) return file;
  std::error_code ec;
  fs::path built;
  if (!repo_root.empty()) {
    built = target == fw::TargetKind::S5IIX ? (lantern_dir() / "build_s5iix" / "BULBX.TXT")
                                            : (lantern_dir() / "build" / "BULB.TXT");
  }
  if (!built.empty() && fs::exists(built, ec)) return built;
  fs::path dl = downloaded_os_file(target);
  return fs::exists(dl, ec) ? dl : built;
}

fs::path Settings::file() { return platform::config_dir() / "settings.json"; }

Settings Settings::load() {
  Settings s;
  s.python = platform::default_python();
  std::ifstream f(file());
  if (!f) return s;
  try {
    json j = json::parse(f);
    s.repo_root = j.value("repo_root", "");
    s.s5ii.bulb_override = j.value("bulb_override", "");
    s.python = j.value("python", s.python);
    s.demo_mode = j.value("demo", false);  // "demo_mode" was saved as true by default before 2.3
    s.s5ii.modes = j.value("modes", std::vector<std::string>{});
    s.warm_boot = j.value("warm_boot", false);
    s.python_usb = j.value("python_usb", false);
    s.manual_sd_paths = j.value("manual_sd_paths", std::vector<std::string>{});
    s.last_sd = j.value("last_sd", "");
    s.s5ii.patch_selection = j.value("patch_selection", std::map<std::string, int>{});
    s.auto_update = j.value("auto_update", true);
    s.ui_scale = j.value("ui_scale", 0.f);
    s.accent_kelvin = j.value("accent_kelvin", 6500.f);
    s.raw_export_audio = j.value("raw_export_audio", true);
    s.raw_export_fill_gaps = j.value("raw_export_fill_gaps", true);
    s.raw_export_dng_bits = j.value("raw_export_dng_bits", 12);
    if (s.raw_export_dng_bits != 8 && s.raw_export_dng_bits != 10 && s.raw_export_dng_bits != 12 &&
        s.raw_export_dng_bits != 16)
      s.raw_export_dng_bits = 12;
    s.raw_export_dng_lj92 = j.value("raw_export_dng_lj92", true);
    s.raw_export_iso = std::clamp(j.value("raw_export_iso", 0), 0, 409600);
    s.raw_export_antialias = std::clamp(j.value("raw_export_antialias", 0), 0, 3);
    s.raw_export_folder = j.value("raw_export_folder", std::string("{clip}_CinemaDNG"));
    s.raw_deband = j.value("raw_deband", true);
    s.developer_mode = j.value("developer_mode", false);
    s.experimental_cameras = j.value("experimental_cameras", false);
    s.show_stability_testing = j.value("show_stability_testing", false);
    s.s5iix.bulb_override = j.value("bulb_override_s5iix", "");
    s.s5iix.modes = j.value("modes_s5iix", std::vector<std::string>{});
    s.s5iix.patch_selection = j.value("patch_selection_s5iix", std::map<std::string, int>{});
    s.camera_target = s.experimental_cameras && j.value("camera_target", 0) == 1 ? 1 : 0;
  } catch (const std::exception& e) {
    s.experimental_cameras = false;
    log_warn(std::string("Settings file was unreadable and has been reset: ") + e.what());
  }
  return s;
}

Status Settings::save() const {
  json j{{"repo_root", repo_root},       {"bulb_override", s5ii.bulb_override}, {"python", python},
         {"demo", demo_mode}, {"modes", s5ii.modes},       {"warm_boot", warm_boot}, {"python_usb", python_usb},         {"manual_sd_paths", manual_sd_paths},
         {"last_sd", last_sd},           {"patch_selection", s5ii.patch_selection}, {"ui_scale", ui_scale}, {"auto_update", auto_update}, {"accent_kelvin", accent_kelvin},
         {"raw_export_audio", raw_export_audio}, {"raw_export_fill_gaps", raw_export_fill_gaps},
         {"raw_export_dng_bits", raw_export_dng_bits}, {"raw_export_dng_lj92", raw_export_dng_lj92}, {"raw_export_iso", raw_export_iso},
         {"raw_export_antialias", raw_export_antialias}, {"raw_export_folder", raw_export_folder},
         {"raw_deband", raw_deband},
         {"bulb_override_s5iix", s5iix.bulb_override}, {"modes_s5iix", s5iix.modes},
         {"patch_selection_s5iix", s5iix.patch_selection},
         {"developer_mode", developer_mode}, {"experimental_cameras", experimental_cameras},
         {"show_stability_testing", show_stability_testing}, {"camera_target", camera_target}};
  std::error_code ec;
  fs::create_directories(file().parent_path(), ec);
  fs::path tmp = file();
  tmp += ".tmp";
  {
    std::ofstream f(tmp, std::ios::trunc);
    if (!f) return err("Cannot write " + tmp.string());
    f << j.dump(2);
    if (!f.flush()) return err("Cannot write " + tmp.string());
  }
  return platform::atomic_replace(tmp, file());
}

SettingsWriter::SettingsWriter() : thread_([this] { loop(); }) {}

SettingsWriter::~SettingsWriter() {
  {
    std::lock_guard lk(mu_);
    stop_ = true;
  }
  cv_.notify_all();
  thread_.join();
}

void SettingsWriter::save(Settings s) {
  {
    std::lock_guard lk(mu_);
    pending_ = std::move(s);
  }
  cv_.notify_one();
}

void SettingsWriter::loop() {
  std::unique_lock lk(mu_);
  for (;;) {
    cv_.wait(lk, [&] { return stop_ || pending_; });
    if (!pending_) return;  // stopping, and nothing left to write
    Settings s = std::move(*pending_);
    pending_.reset();
    lk.unlock();
    try {
      if (auto st = s.save(); !st) log_warn("Could not save settings: " + st.error());
    } catch (const std::exception& e) {
      log_warn(std::string("Could not save settings: ") + e.what());
    }
    lk.lock();
  }
}

}  // namespace lb

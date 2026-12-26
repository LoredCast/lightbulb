// New versions from GitHub: Lightbulb OS is downloaded by itself, the app asks first.
#include <SDL3/SDL.h>

#include "core/log.h"
#include "imgui.h"
#include "platform/platform.h"
#include "ui/app.h"
#include "ui/theme.h"
#include "ui/widgets.h"

namespace lb::ui {

namespace fs = std::filesystem;

void App::check_updates() {
  checking_updates_ = updates_checked_ = true;
  last_update_check_ = Clock::now();
  net_.submit("Checking for updates", [this](JobContext& ctx) -> Status {
    auto r = check_releases(platform::http_download, platform::data_dir());
    std::string have = downloaded_os_version(fw::TargetKind::S5II);
    std::string have_x = downloaded_os_version(fw::TargetKind::S5IIX);
    ctx.post([this, r, have, have_x]() mutable {
      checking_updates_ = false;
      os_version_ = have;
      os_version_s5iix_ = have_x;
      update_error_ = r ? "" : r.error();
      if (!r) return;
      releases_ = *r;
      bool newer = releases_.studio && version_newer(releases_.studio->version, LB_VERSION);
      if (app_update_ == AppUpdate::None && newer) {
        app_update_ = AppUpdate::Available;
        log_info("Lightbulb Studio " + releases_.studio->version + " is available");
      }
      if (!settings_.demo_mode) fetch_os();
    });
    return {};  // being offline is not a failure
  }, true);
}

// Gets the newest Lightbulb OS for the active target when it is newer than the downloaded one.
void App::fetch_os() {
  const auto target = active_target();
  const auto& rel_opt = releases_.os_for(target);
  const std::string& cur_ver = target == fw::TargetKind::S5IIX ? os_version_s5iix_ : os_version_;
  if (os_busy_ || !rel_opt || (!cur_ver.empty() && !version_newer(rel_opt->version, cur_ver))) return;
  os_busy_ = true;
  net_.submit("Downloading Lightbulb OS", [this, rel = *rel_opt, target](JobContext& ctx) -> Status {
    Status s = download_os(rel, platform::http_download, target);
    const std::string label = std::string(fw::target_layout(target).name) + " (" + fw::target_layout(target).sd_bin_name + ")";
    if (s) log_ok("Lightbulb OS " + rel.version + " for " + label + " downloaded and checked");
    else log_warn("Lightbulb OS download: " + s.error());
    ctx.post([this, s, v = rel.version, target] {
      os_busy_ = false;
      update_error_ = s ? "" : s.error();
      if (s) {
        if (target == fw::TargetKind::S5IIX) os_version_s5iix_ = v;
        else os_version_ = v;
      }
      if (target == active_target()) scan_cards(true);
      else if (settings_.auto_update && !settings_.demo_mode) fetch_os();
    });
    return {};
  }, false);
}

// The button: prefer the release over a hand-picked file, and get it if needed.
void App::use_downloaded_os() {
  if (!settings_.preferences(active_target()).bulb_override.empty()) {
    settings_.preferences(active_target()).bulb_override.clear();
    bulb_buf_[0] = 0;
    save_settings();
  }
  update_error_.clear();
  const auto target = active_target();
  if (releases_.os_for(target)) fetch_os();
  else if (!checking_updates_) {
    checking_updates_ = true;
    net_.submit("Checking for updates ", [this, target](JobContext& ctx) -> Status {
      auto r = check_releases(platform::http_download, platform::data_dir());
      ctx.post([this, r, target]() mutable {
        checking_updates_ = false;
        update_error_ = !r ? r.error() : r->os_for(target) ? "" : "No release on GitHub yet.";
        if (r) releases_ = *r;
        fetch_os();
      });
      return {};
    }, true);
  }
  scan_cards(true);
}

void App::update_app() {
  if (!releases_.studio || app_update_ == AppUpdate::Installing) return;
#ifdef LB_SELF_UPDATE
  app_update_ = AppUpdate::Installing;
  net_.submit("Updating Lightbulb Studio", [this, rel = *releases_.studio](JobContext& ctx) -> Status {
    fs::path file = platform::update_file();
    Status s = download_release(rel, file, platform::http_download);
    if (s) s = platform::install_update(file, rel.version);
    ctx.post([this, s] {
      update_error_ = s ? "" : s.error();
#ifdef __ANDROID__
      app_update_ = AppUpdate::Available;  // Android takes over; it may still be declined
#else
      app_update_ = s ? AppUpdate::Ready : AppUpdate::Available;
#endif
    });
    return s;
  });
#else
  SDL_OpenURL(kReleasesPage);  // your own build: never overwritten
#endif
}

void App::draw_update_bar() {
  if (app_update_ == AppUpdate::None || update_hidden_) return;
  float sc = ImGui::GetStyle().FontScaleDpi;
  ImGui::SetCursorScreenPos({col_x_, ImGui::GetCursorScreenPos().y});
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {16 * sc, 8 * sc});
  ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 12 * sc);
  ImGui::BeginChild("##update", {col_w_, 0},
                    ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding);
  std::string v = releases_.studio ? releases_.studio->version : "";
  bool installing = app_update_ == AppUpdate::Installing, ready = app_update_ == AppUpdate::Ready;
#ifdef _WIN32
  const char* ready_text = " is downloaded";  // the setup installs it after Studio closes
#else
  const char* ready_text = " is installed";
#endif
  std::string text = installing ? "Updating to " + v : ready ? "Version " + v + ready_text : "Version " + v + " is available";
  ImGui::AlignTextToFramePadding();
  if (installing) {
    Spinner(7);
    ImGui::SameLine(0, 10 * sc);
  }
  ImGui::TextUnformatted(text.c_str());
#ifdef LB_SELF_UPDATE
#ifdef _WIN32
  const char* action = ready ? "Install and restart" : "Update";
#else
  const char* action = ready ? "Restart now" : "Update";
#endif
#else
  const char* action = "Open download page";
#endif
  if (!installing) {
    float w = ButtonWidth(action) + ButtonWidth("Later") + ImGui::GetStyle().ItemSpacing.x;
    if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + w <= RightEdge()) {
      ImGui::SameLine();
      RightAlign(w);
    }
    if (PrimaryButton(action)) {
      if (!ready) update_app();
      else if (request_quit()) {
        platform::prepare_restart();
        quit_now_ = true;
      }
    }
    ImGui::SameLine();
    if (SecondaryButton("Later")) update_hidden_ = true;
  }
  if (!update_error_.empty()) TextSmallWrappedDim("%s", update_error_.c_str());
  ImGui::EndChild();
  ImGui::PopStyleVar(2);
  VSpace(10);
}

void App::draw_update_settings() {
  SectionLabel("UPDATES");
  bool on = settings_.auto_update;
  if (SwitchRow("Check GitHub for updates", &on)) {
    settings_.auto_update = on;
    if (on) updates_checked_ = false;
    save_settings();
  }
  TextSmallWrappedDim("Downloads new Lightbulb OS versions by itself. App updates and SD cards wait for you.");
  const auto& version = active_target() == fw::TargetKind::S5IIX ? os_version_s5iix_ : os_version_;
  TextSmallWrappedDim("Lightbulb Studio %s%s%s%s", LB_VERSION, nightly_build() ? " (nightly)" : "",
                      version.empty() ? "" : ", Lightbulb OS ", version.c_str());
  if (nightly_build()) TextSmallWrappedDim("Nightly build: Lightbulb OS also comes from nightly builds. Not for recordings that matter.");
  if (checking_updates_) TextSmallDim("Checking");
  else if (!update_error_.empty()) TextSmallWrappedDim("%s", update_error_.c_str());
  else if (app_update_ == AppUpdate::Available) TextSmallDim("A new version is available.");
  else if (updates_checked_) TextSmallDim("Nothing newer found.");
  if (SecondaryButton("Check now", {0, 0}, !checking_updates_, "Checking")) {
    update_hidden_ = false;
    check_updates();
  }
}

}  // namespace lb::ui

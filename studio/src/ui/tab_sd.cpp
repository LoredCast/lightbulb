// Tab 1: put Lightbulb on the SD card (install / update), then eject.
#include <algorithm>
#include "core/log.h"
#include "imgui.h"
#include "platform/platform.h"
#ifdef __ANDROID__
#include "platform/platform_android.h"
#endif
#include "ui/app.h"
#include "ui/theme.h"
#include "ui/widgets.h"

namespace lb::ui {

namespace fs = std::filesystem;

void App::draw_card_row(const SdCard& c) {
  float sc = ImGui::GetStyle().FontScaleDpi;
  bool sel = c.vol.mount.string() == sel_card_;
  ImGui::PushID(c.vol.mount.string().c_str());

  // status badge text first: it decides whether it fits beside the name or goes below
  const char* badge;
  ImU32 bc;
  if (c.vol.read_only) { badge = "Read-only"; bc = col::Bad; }
  else if (!c.has_bulb) { badge = c.looks_like_camera_card ? "Not installed" : "Not a camera card?"; bc = col::TextDim; }
  else if (build_.exists && c.bulb_sha256 == build_.sha256) { badge = "Up to date"; bc = col::Ok; }
  else if (build_.exists) { badge = "Update available"; bc = col::Accent; }
  else { badge = "Lightbulb installed"; bc = col::TextDim; }
  ImGui::PushFont(fonts().bold, size::Small);
  ImVec2 bts = ImGui::CalcTextSize(badge);
  ImGui::PopFont();

  ImVec2 p = ImGui::GetCursorScreenPos();
  float w = ImGui::GetContentRegionAvail().x;
  bool badge_below = narrow_;
  float h = (badge_below ? 92 : 66) * sc;
  if (ImGui::InvisibleButton("row", {w, h})) {
    sel_card_ = c.vol.mount.string();
    last_deploy_.reset();
    ejected_label_.clear();
  }
  bool hov = ImGui::IsItemHovered();
  if (hov && c.vol.mount.generic_string().rfind("/saf/", 0) != 0) Tooltip("%s", c.vol.mount.string().c_str());
  auto* dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(p, {p.x + w, p.y + h}, hov ? col::SurfaceHi : col::Surface, 14 * sc);
  dl->AddRect(p, {p.x + w, p.y + h}, sel ? col::Accent : col::Line, 14 * sc, 0, sel ? 1.5f * sc : 1.f);

  ImVec2 rc{p.x + 24 * sc, p.y + 24 * sc};
  if (!badge_below) rc.y = p.y + h * 0.5f;
  dl->AddCircle(rc, 8 * sc, sel ? col::Accent : IM_COL32(80, 80, 80, 255), 0, 1.5f * sc);
  if (sel) dl->AddCircleFilled(rc, 4.5f * sc, col::Accent);

  float x = p.x + 46 * sc;
  float text_right = badge_below ? p.x + w - 16 * sc : p.x + w - bts.x - 50 * sc;
  dl->PushClipRect({x, p.y}, {text_right, p.y + h}, true);
  ImGui::PushFont(fonts().bold, size::Body);
  std::string name = c.vol.label.empty() ? c.vol.mount.string() : c.vol.label;
  dl->AddText({x, p.y + 13 * sc}, col::Text, name.c_str());
  ImGui::PopFont();
  ImGui::PushFont(fonts().body, size::Small);
  bool saf = c.vol.mount.generic_string().rfind("/saf/", 0) == 0;
  std::string sub = c.total_bytes ? human_bytes(c.free_bytes) + " free of " + human_bytes(c.total_bytes) : "";
  if (!c.vol.fs_type.empty()) sub += "   " + c.vol.fs_type;
  if (!compact_ && !saf) sub = c.vol.mount.string() + "   " + sub;
  dl->AddText({x, p.y + 38 * sc}, col::TextDim, sub.c_str());
  ImGui::PopFont();
  dl->PopClipRect();

  ImGui::PushFont(fonts().bold, size::Small);
  float bx = badge_below ? x + 10 * sc : p.x + w - bts.x - 34 * sc;
  float by = badge_below ? p.y + 64 * sc : p.y + (h - bts.y) * 0.5f;
  dl->AddRectFilled({bx - 10 * sc, by - 5 * sc}, {bx + bts.x + 10 * sc, by + bts.y + 5 * sc}, (bc & 0x00FFFFFF) | (34u << 24), 100);
  dl->AddText({bx, by}, bc, badge);
  ImGui::PopFont();
  ImGui::PopID();
}

void App::eject_button(float w) {
  ImVec2 size{w, 48 * ImGui::GetStyle().FontScaleDpi};
  if (platform::can_eject() || settings_.demo_mode) {
    if (PrimaryButton("Eject card", size, !busy(), "Busy")) eject();
  } else if (PrimaryButton("Open storage settings", {ButtonWidth("Open storage settings"), size.y})) {
    jobs_.submit("Opening settings", [](JobContext&) { return platform::eject_volume({}); }, true);
  }
}

void App::tab_sd() {
  float sc = ImGui::GetStyle().FontScaleDpi;
  Hero("SD card");
#ifdef __ANDROID__
  TextWrappedDim("Connect the camera's SD card (a USB-C card reader works), choose it, then install or update Lightbulb.");
#else
  TextWrappedDim("Put the camera's SD card in this computer, pick it, then install or update Lightbulb.");
#endif
  VSpace(10);

  // ---------------------------------------------------------------- card list
#ifdef __ANDROID__
  constexpr bool phone = true;
#else
  constexpr bool phone = false;
#endif
  SectionLabel("CARD");
  ImGui::SameLine();
  const char* choose = phone ? "Choose card" : compact_ ? "Folder" : "Choose folder";
  float lw = ImGui::CalcTextSize("Rescan").x + ImGui::CalcTextSize(choose).x + 24 * sc;
  RightAlign(lw);
  if (LinkButton("Rescan")) scan_cards(false);
  ImGui::SameLine(0, 24 * sc);
  if (LinkButton(choose)) add_folder_dialog();

  if (!cards_scanned_) {
    Spinner();
    ImGui::SameLine();
    TextDim("Looking for cards");
  } else if (cards_.empty()) {
    BeginCard("##nocard");
    Title("No SD card found");
    if (phone) {
#ifdef __ANDROID__
      if (platform::android_needs_card_permission()) {
        TextWrappedDim("Android blocks the card's top folder, where BULB.TXT must go. Turn on \"All files access\" for this app; "
                       "it is only used for the camera's card.");
        if (PrimaryButton("Allow card access")) platform::android_ask_card_permission();
      } else {
        TextWrappedDim("Insert the card. It shows up here by itself.");
      }
      TextSmallWrappedDim("Using a USB card reader and nothing shows up? Pick the card's top folder by hand.");
      if (SecondaryButton("Choose card by hand")) add_folder_dialog();
#endif
    } else {
      TextWrappedDim("Insert the card (a USB card reader works too). It shows up here automatically. "
                     "If your system mounts it somewhere unusual, use Choose folder.");
    }
    EndCard();
  } else {
    for (auto& c : cards_) {
      draw_card_row(c);
    }
  }
  VSpace(8);

  // ---------------------------------------------------------------- action
  const SdCard* c = selected_card();
  auto v = jobs_.view();
  bool deploying = v.busy && v.title.rfind("Installing Lightbulb", 0) == 0;
  bool done_here = last_deploy_ && c && last_deploy_->dst.parent_path() == c->vol.mount;

  BeginCard("##action", {0, 0}, c && !deploying);
  if (!ejected_label_.empty()) {
    Hero("Safe to remove", col::Ok);
    TextWrappedDim("%s is ejected. Put it in the camera, connect USB and open the Camera tab.", ejected_label_.c_str());
    VSpace(4);
    if (SecondaryButton("Go to Camera")) go_to_tab(TabStart);
  } else if (deploying) {
    Title("Installing Lightbulb");
    TextDim("%s", v.stage.empty() ? "Preparing" : v.stage.c_str());
    VSpace(4);
    Progress(v.fraction, {0, 8 * sc});
    VSpace(6);
    TextSmallDim("Don't remove the card. If anything fails, the card keeps its previous BULB.TXT.");
    if (SecondaryButton("Cancel")) jobs_.cancel();
  } else if (done_here) {
    Hero("Installed and verified", col::Ok);
    TextWrappedDim("%s written to %s and checked byte for byte.", human_bytes(last_deploy_->bytes).c_str(),
                   c->vol.label.c_str());
    if (!last_deploy_->backup.empty()) TextSmallDim("The previous version is kept as BULB.BAK.");
    VSpace(6);
    float big = std::min(200 * sc, ImGui::GetContentRegionAvail().x);
    eject_button(big);
    Flow(ButtonWidth("Go to Camera"));
    if (SecondaryButton("Go to Camera", {0, 48 * sc})) go_to_tab(TabStart);
  } else if (!c) {
    Title("Pick a card");
    TextWrappedDim("Select the SD card above to install or update Lightbulb.");
  } else {
    bool up_to_date = c->has_bulb && build_.exists && c->bulb_sha256 == build_.sha256;
    const char* action = !c->has_bulb ? "Install Lightbulb" : up_to_date ? "Reinstall" : "Update Lightbulb";
    if (!build_.exists) Title("No Lightbulb build found");
    else if (!c->has_bulb) Title("Lightbulb is not on this card yet");
    else if (up_to_date) Title("This card is up to date");
    else Title("A different build is ready to install");
    if (c->has_bulb && !up_to_date)
      TextSmallWrappedDim("On card: %s, sha256 %.12s", human_bytes(c->bulb_size).c_str(), c->bulb_sha256.c_str());
    if (up_to_date) TextWrappedDim("%s", phone ? "Eject it in Android's storage settings, then put it in the camera." : "Eject it and put it in the camera.");
    else TextWrappedDim("Copies BULB.TXT to the card root, verifies it, and keeps the old one as BULB.BAK.");
    VSpace(6);

    const char* why = nullptr;
    if (busy()) why = "Busy with another task";
    else if (c->vol.read_only) why = "The card is read-only (check the lock switch)";
    else if (!build_.exists) why = "No BULB.TXT build found";
    else if (c->free_bytes && c->free_bytes < build_.size + 1024 * 1024) why = "Not enough free space on the card";
    bool primary = !up_to_date;
    float avail = ImGui::GetContentRegionAvail().x;
    float bw = std::min((primary ? 240 : 200) * sc, avail);
    bool clicked = primary ? PrimaryButton(action, {bw, 48 * sc}, !why, why)
                           : SecondaryButton(action, {bw, 48 * sc}, !why, why);
    if (clicked) deploy();
    if (!build_.exists) {
      Flow(ButtonWidth("Choose BULB.TXT"));
      if (SecondaryButton("Choose BULB.TXT", {0, 48 * sc})) pick_build();
      if (!phone) {
        Flow(ButtonWidth("Open Settings"));
        if (SecondaryButton("Open Settings", {0, 48 * sc})) open_settings();
      }
    }
    if (up_to_date) {
      Flow(std::min(200 * sc, avail));
      eject_button(std::min(200 * sc, avail));
    }
    if (why) TextSmallWrappedDim("%s", why);
  }
  EndCard();
  draw_tool_out();
  VSpace(8);

  // ---------------------------------------------------------------- build
  SectionLabel(phone ? "LIGHTBULB BUILD ON THIS PHONE" : "LIGHTBULB BUILD ON THIS COMPUTER");
  BeginCard("##build");
  if (build_.exists) {
    ImGui::PushFont(fonts().bold, 0);
    ImGui::TextUnformatted("BULB.TXT");
    ImGui::PopFont();
    std::string meta = human_bytes(build_.size) + "   built " + build_.mtime.substr(0, 10);
    Flow(ImGui::CalcTextSize(meta.c_str()).x);
    TextDim("%s", meta.c_str());
    if (!os_version_.empty() && build_.path == downloaded_os_file()) TextSmallWrappedDim("Lightbulb OS %s, downloaded from GitHub", os_version_.c_str());
    else TextSmallWrappedDim("%s", build_.path.string().c_str());
    TextSmallWrappedDim("sha256 %s", build_.sha256.c_str());
  } else if (build_.path.empty()) {
    TextColored(col::Warn, "No build selected");
    if (os_busy_) TextWrappedDim("Downloading it from GitHub");
    else if (phone) TextWrappedDim("Download it from GitHub, or choose a BULB.TXT on this phone.");
    else TextWrappedDim("Download it from GitHub, choose a BULB.TXT, or set your Lightbulb folder in Settings.");
  } else {
    TextColored(col::Warn, "BULB.TXT not found");
    TextSmallWrappedDim("%s", build_.path.string().c_str());
  }
  if (!settings_.demo_mode) {
    VSpace(2);
    if (os_busy_) {
      Spinner();
      ImGui::SameLine();
      TextDim("Downloading Lightbulb OS");
    } else if (build_.path != downloaded_os_file() || !build_.exists) {
      if (SecondaryButton("Use newest from GitHub")) use_downloaded_os();
      if (!update_error_.empty()) TextSmallWrappedDim("%s", update_error_.c_str());
    }
    if (SecondaryButton(build_.exists ? "Choose another BULB.TXT" : "Choose BULB.TXT", {0, 0}, !busy(), "Busy")) pick_build();
  }
  if (!phone && !settings_.demo_mode && !settings_.repo_root.empty()) {
    Flow(ButtonWidth("Rebuild from source"));
    if (SecondaryButton("Rebuild from source", {0, 0}, !busy(), "Busy")) rebuild();
  }
  EndCard();

  // ---------------------------------------------------------------- RAW clips (DaVinci Resolve)
  if (c) {
    auto clip_it = card_raw_clips_.find(c->vol.mount.string());
    bool exporting_raw = v.busy && v.title.rfind("Exporting CinemaDNG", 0) == 0;
    if (exporting_raw || last_raw_export_ || (clip_it != card_raw_clips_.end() && !clip_it->second.empty())) {
      VSpace(8);
      SectionLabel("DIRECT RAW VIDEO CLIPS (DAVINCI RESOLVE)");
      BeginCard("##rawclips");
      if (exporting_raw) {
        Title(v.title.c_str());
        TextDim("%s", v.stage.empty() ? "Decoding Bayer frames..." : v.stage.c_str());
        VSpace(4);
        Progress(v.fraction, {0, 8 * sc});
        VSpace(6);
        if (SecondaryButton("Cancel")) jobs_.cancel();
      } else if (last_raw_export_) {
        Hero("Ready for DaVinci Resolve", col::Ok);
        TextWrappedDim("%u CinemaDNG 1.4 frames (%ux%u, %d/%d fps, %s, %s) exported.",
                       last_raw_export_->frames_exported, last_raw_export_->width, last_raw_export_->height,
                       last_raw_export_->fps_num, last_raw_export_->fps_den,
                       last_raw_export_->codec_name.c_str(), human_bytes(last_raw_export_->bytes_written).c_str());
        TextSmallWrappedDim("Folder: %s", last_raw_export_->out_dir.string().c_str());
        TextSmallWrappedDim("Drag this folder into DaVinci Resolve's Media Pool to edit as native Panasonic DC-S5M2 CinemaDNG.");
        VSpace(4);
        if (SecondaryButton("Copy folder path")) copy_text(last_raw_export_->out_dir.string(), "folder path");
        Flow(ButtonWidth("Dismiss"));
        if (SecondaryButton("Dismiss")) last_raw_export_.reset();
      }
      if (clip_it != card_raw_clips_.end() && !clip_it->second.empty()) {
        if (exporting_raw || last_raw_export_) VSpace(6);
        for (size_t i = 0; i < clip_it->second.size(); ++i) {
          const auto& cl = clip_it->second[i];
          ImGui::PushID(static_cast<int>(i));
          ImGui::PushFont(fonts().bold, 0);
          ImGui::TextUnformatted(cl.name.c_str());
          ImGui::PopFont();
          char meta[192];
          std::snprintf(meta, sizeof(meta), "%ux%u  •  %u frames  •  %.1f fps  •  %s (%s)  •  %s",
                        cl.width, cl.height, cl.frame_count,
                        cl.fps_measured > 0.1 ? cl.fps_measured : static_cast<double>(cl.fps_num) / cl.fps_den,
                        cl.codec_name.c_str(), cl.mode_name.c_str(), human_bytes(cl.file_bytes).c_str());
          TextSmallWrappedDim("%s", meta);
          if (cl.truncated) TextColored(col::Warn, "Clip ended without footer (all complete frames can still be recovered).");
          if (PrimaryButton("Inspect & Play in RAW tab", {0, 0}, !busy(), "Busy")) {
            open_raw_clip(cl.path);
            go_to_tab(TabRaw);
          }
          Flow(ButtonWidth("Export CinemaDNG"));
          if (SecondaryButton("Export CinemaDNG", {0, 0}, !busy(), "Busy")) {
            export_raw_clip(cl);
          }
          if (i + 1 < clip_it->second.size()) {
            VSpace(6);
            ImGui::Separator();
            VSpace(6);
          }
          ImGui::PopID();
        }
      }
      EndCard();
    }

    // ---------------------------------------------------------------- SD card speed test report
    auto bench_it = card_sdbench_.find(c->vol.mount.string());
    VSpace(8);
    SectionLabel("SD CARD SPEED TEST (RAW VIDEO READINESS)");
    BeginCard("##sdbench");
    if (bench_it != card_sdbench_.end() && bench_it->second.exists) {
      const auto& b = bench_it->second;
      ImU32 gcol = (b.grade == SdCardGrade::ExcellentV90 || b.grade == SdCardGrade::GreatV60 || b.grade == SdCardGrade::GoodV30)
                       ? col::Ok
                       : (b.grade == SdCardGrade::FairBasic ? col::Warn : col::Bad);
      ImGui::PushFont(fonts().bold, size::Title);
      TextColored(gcol, "%s  —  %.1f MB/s", b.grade_badge.c_str(), b.best_mbps);
      ImGui::PopFont();
      Title(b.headline.c_str());
      TextSmallWrappedDim("%s", b.advice.c_str());
      if (b.has_64m_endurance) {
        TextSmallWrappedDim("64 MiB endurance test: avg %.1f MB/s, post-SLC tail %.1f MB/s, worst chunk %.1f MB/s (%u ms)%s.",
                            b.sustained_64m_mbps, b.sustained_tail_mbps, b.sustained_min_chunk_mbps,
                            b.sustained_max_ms, b.slc_drop_detected ? " — SLC cache drop detected" : "");
      } else if (b.max_stall_ms > 0) {
        TextSmallWrappedDim("%s (worst chunk write: %u ms at %u KiB chunks).",
                            b.stalls_ok ? "Write latency looks stable with no stalls" : "Warning: write stalls detected",
                            b.max_stall_ms, b.best_chunk_kib);
      }

      if (!b.sweeps.empty()) {
        VSpace(6);
        TextSmallDim("Measured write throughput by chunk size:");
        for (const auto& sw : b.sweeps) {
          float frac = static_cast<float>(std::min(1.0, sw.mbps / 100.0));
          char lbl[64];
          std::snprintf(lbl, sizeof(lbl), "%-4s  %5.1f MB/s  (max %ums)", sw.label.c_str(), sw.mbps, sw.max_ms);
          ImGui::PushFont(fonts().mono, size::Small);
          ImGui::TextUnformatted(lbl);
          ImGui::PopFont();
          Progress(frac, {0, 6 * sc});
        }
      }

      if (!b.modes.empty()) {
        VSpace(6);
        TextSmallDim("What this card can record:");
        for (const auto& m : b.modes) {
          ImU32 mc = m.continuous_ok ? col::Ok : col::TextDim;
          TextColored(mc, "%s  %s", m.continuous_ok ? "[OK]" : "[Burst]", m.label.c_str());
        }
      }
    } else {
      TextWrappedDim("No speed test found on this card yet. On camera, open Lightbulb OS -> RAW VIDEO tab -> SD Card Speed & 64M Endurance Test, then click Rescan to check continuous RAW readiness.");
    }
    EndCard();

    // ---------------------------------------------------------------- config on card
    auto it = card_cfg_.find(c->vol.mount.string());
    if (it != card_cfg_.end() && it->second.exists) {
      VSpace(8);
      if (ImGui::CollapsingHeader("Settings stored on this card (DATA/BULBCFG.TXT)")) {
        ImGui::PushFont(fonts().mono, size::Small);
        for (auto& [k, val] : it->second.values) ImGui::Text(compact_ ? "%s = %lld" : "%-28s %lld", k.c_str(), val);
        ImGui::PopFont();
        TextSmallDim("Edit patch choices in the Patches tab with 'Save to SD card'.");
      }
    }
  }
}

}  // namespace lb::ui

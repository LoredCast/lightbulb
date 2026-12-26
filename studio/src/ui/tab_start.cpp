// Tab 2: start Lightbulb OS on the camera and control it.
#include <SDL3/SDL.h>
#include <algorithm>
#include <cstdio>

#include "core/camera_consts.h"
#include "core/log.h"
#include "imgui.h"
#include "nlohmann/json.hpp"
#include "platform/platform.h"
#include "platform/usb/usb.h"
#include "ui/app.h"
#include "ui/theme.h"
#include "ui/widgets.h"

namespace lb::ui {

static std::string uptime(uint32_t ms) {
  uint32_t s = ms / 1000;
  char buf[32];
  if (s < 60) std::snprintf(buf, sizeof buf, "%us", s);
  else if (s < 3600) std::snprintf(buf, sizeof buf, "%um %02us", s / 60, s % 60);
  else std::snprintf(buf, sizeof buf, "%uh %02um", s / 3600, (s / 60) % 60);
  return buf;
}

static void kv(const char* k, const std::string& v, ImU32 vc = col::Text) {
  ImGui::TableNextRow();
  ImGui::TableNextColumn();
  TextDim("%s", k);
  ImGui::TableNextColumn();
  ImGui::PushStyleColor(ImGuiCol_Text, vc);
  ImGui::TextWrapped("%s", v.c_str());
  ImGui::PopStyleColor();
}

void App::tab_start() {
  float sc = ImGui::GetStyle().FontScaleDpi;
  bool b = busy();

  // ---------------------------------------------------------------- hero
  BeginCard("##hero", {0, 0}, cam_connected_ && cam_.pre.ok);
  if (!cam_checked_) {
    ImGui::PushFont(fonts().bold, size::Hero);
    Spinner(10);
    ImGui::PopFont();
    ImGui::SameLine(0, 12 * sc);
    Hero("Looking for the camera");
    // The first check can take a few seconds (USB open, then reading status): say which step.
    auto v = jobs_.view();
    if (v.busy && !v.stage.empty()) {
      std::string tm = busy_timing(v, false);
      TextSmallWrappedDim("%s%s", v.stage.c_str(), tm.empty() ? "" : ("  " + tm).c_str());
    }
  } else if (!cam_connected_) {
    Hero("Connect your camera");
    TextWrappedDim("Connect your Lumix with a USB cable and switch it on.");
    if (!cam_error_.empty()) {
      VSpace(2);
      TextSmallWrappedDim("%s", cam_error_.c_str());  // a sentence for people, not a log line
    }
    VSpace(6);
    // The empty state's action is the screen's primary one, as on the SD card tab.
    bool need_setup = !settings_.demo_mode && !platform::native_usb_available() && settings_.repo_root.empty();
    if (need_setup) {
      if (PrimaryButton("Set up USB in Settings")) open_settings();
      Flow(ButtonWidth("Try again"));
      if (SecondaryButton("Try again", {0, 0}, !b, "Busy")) reset_camera();
    } else if (PrimaryButton("Try again", {0, 0}, !b, "Busy")) {
      reset_camera();
    }
  } else if (cam_.pre.body() && !cam_.pre.has_os_layout()) {
    Hero((std::string(cam_.pre.body()->name) + " sensor monitor").c_str(), col::Ok);
    TextWrappedDim("%s", cam_.pre.explain().c_str());
    VSpace(6);
    if (SecondaryButton("Diagnostics")) go_to_tab(TabDiag);
    Flow(180 * sc);
    if (settings_.developer_mode) {
      if (SecondaryButton("Developer tools")) go_to_tab(TabDev);
    } else if (SecondaryButton("Settings")) open_settings();
  } else if (!cam_.pre.ok) {
    Hero("This camera can't run Lightbulb", col::Bad);
    TextWrappedDim("%s", cam_.pre.explain().c_str());
  } else {
    if (cam_.os_running) {
      Hero("Lightbulb is running", col::Ok);
      TextDim("Up %s   heartbeat %u", uptime(cam_.uptime_ms).c_str(), cam_.heartbeat);
    } else {
      if (cam_.modes_active) {
        Hero("Recording modes are active", col::Warn);
        TextWrappedDim("Turn the camera off, remove the battery for 5 seconds, then reconnect and start Lightbulb before applying patches over USB. Your SD settings stay saved.");
      } else Hero("Ready to start");
      TextWrappedDim("%s, firmware %s. Lightbulb OS starts from %s on the SD card.",
                     active_layout().name, active_layout().version, active_layout().sd_bin_name);
      if (cam_.os_state == CameraStatus::OsState::Error)
        TextColored(col::Bad, "The last Lightbulb session stopped with an error (%u errors logged). See Diagnostics, Camera log.",
                    cam_.err_count);
      else if (cam_.os_state == CameraStatus::OsState::CleanExit)
        TextSmallWrappedDim("The last Lightbulb session exited cleanly.");
    }
    VSpace(8);

    if (!cam_.os_running) {
      if (PrimaryButton("Start Lightbulb", {std::min(260 * sc, ImGui::GetContentRegionAvail().x), 56 * sc}, !b && !cam_.modes_active, cam_.modes_active ? "Clear active recording modes first" : "Busy")) boot(false);
      Flow(200 * sc);
      ImGui::BeginGroup();
      ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 4 * sc);
      if (Check("Warm start", &settings_.warm_boot)) save_settings();
      if (ImGui::IsItemHovered()) Tooltip("Skips uploading the loader when it is already in the camera");
      if (LinkButton("Check without starting")) { if (!b) boot(true); }
      if (ImGui::IsItemHovered()) Tooltip("Dry run: checks everything, boots nothing");
      ImGui::EndGroup();
    } else {
      SectionLabel("OPEN ON CAMERA");
      struct M { const char* name; const char* sub; RigAction a; };
      M mods[] = {{"Patches", "Patch menu on camera", RigAction::LaunchPatches},
                  {"Workbench", "Tools and tests", RigAction::LaunchWorkbench},
                  {"Settings", "Lightbulb settings", RigAction::LaunchSettings},
                  {"Doom", "Yes, really", RigAction::LaunchDoom}};
      // 4 across on wide windows, 2x2 when narrow, one per row on phone-sized windows.
      int cols = compact_ ? 1 : narrow_ ? 2 : 4;
      float gap = ImGui::GetStyle().ItemSpacing.x;
      float tw = (ImGui::GetContentRegionAvail().x - gap * (cols - 1)) / cols;
      for (int i = 0; i < 4; ++i) {
        if (i % cols) ImGui::SameLine();
        ImGui::PushID(i);
        ImVec2 p = ImGui::GetCursorScreenPos();
        float th = (compact_ ? 58 : 70) * sc;
        if (ImGui::InvisibleButton("mod", {tw, th}) && !b) rig(mods[i].a);
        bool hov = ImGui::IsItemHovered();
        auto* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(p, {p.x + tw, p.y + th}, hov ? IM_COL32(30, 30, 30, 255) : IM_COL32(18, 18, 18, 255), 12 * sc);
        ImGui::PushFont(fonts().bold, size::Body);
        dl->AddText({p.x + 16 * sc, p.y + 14 * sc}, col::Text, mods[i].name);
        if (hov && b) Tooltip("Busy");
        ImGui::PopFont();
        ImGui::PushFont(fonts().body, size::Small);
        dl->AddText({p.x + 16 * sc, p.y + th - 30 * sc}, col::TextDim, mods[i].sub);
        ImGui::PopFont();
        ImGui::PopID();
      }
      VSpace(6);
      const char* rec = compact_ ? "Back to REC" : "Back to REC, keep patches";
      if (PrimaryButton(rec, {compact_ ? ImGui::GetContentRegionAvail().x : 0, 48 * sc}, !b, "Busy")) unload_rec();
      if (ImGui::IsItemHovered()) Tooltip("Keeps patches active for recording. Starting again may require a full power cycle.");
      // On a phone: the main action full width, the two others in equal halves below it.
      float half = compact_ ? (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f : 0.f;
      if (!compact_) Flow(ButtonWidth("Stop module"));
      if (SecondaryButton("Stop module", {half, 48 * sc}, !b, "Busy")) rig(RigAction::StopModule);
      if (compact_) ImGui::SameLine();
      else Flow(ButtonWidth("Quit Lightbulb"));
      if (DangerButton("Quit Lightbulb", {half, 48 * sc}, !b, "Busy"))
        confirm_ = Confirm{"Quit Lightbulb?", "Stops Lightbulb on the camera. To keep recording with patches active, use Back to REC instead.",
                           "Quit Lightbulb", [this] { rig(RigAction::Quit); }};
    }
  }
  EndCard();
  draw_busy_card();

  // ---------------------------------------------------------------- camera facts
  if (cam_connected_) {
    VSpace(8);
    BeginCard("##facts");
    if (ImGui::BeginTable("facts", narrow_ ? 2 : 4, ImGuiTableFlags_SizingStretchSame)) {
      auto cell = [](const char* k, const std::string& v, ImU32 c = col::Text) {
        ImGui::TableNextColumn();  // wraps to a new row automatically after the last column
        TextSmallDim("%s", k);
        ImGui::PushStyleColor(ImGuiCol_Text, c);
        ImGui::TextUnformatted(v.c_str());
        ImGui::PopStyleColor();
      };
      auto* body = cam_.pre.body();
      cell("CAMERA", body ? body->name : hex(cam_.pre.model, 4));
      cell("FIRMWARE", body ? body->version : hex(cam_.pre.fw16, 4), body ? col::Text : col::Bad);
      cell("SENSOR MODE", cam_.imx_label);
      if (cam_.pre.has_os_layout())
        cell(compact_ ? "BOOT HOOK" : "AF-ON + DISP BOOT", cam_.boot_hook_armed ? "Armed" : "Not armed",
             cam_.boot_hook_armed ? col::Ok : col::TextDim);
      else
        cell("ACTIVE CROP", cam_.crop_w && cam_.crop_h ?
             std::to_string(cam_.crop_w) + " x " + std::to_string(cam_.crop_h) : "Unavailable");
      ImGui::EndTable();
    }
    EndCard();
  }

  draw_tool_out();
}

void App::tab_diagnostics() {
  float sc = ImGui::GetStyle().FontScaleDpi;
  PageTitle("Diagnostics");
  TextWrappedDim("Logs and low-level details for troubleshooting.");
  if (settings_.developer_mode) {
    VSpace(6);
    BeginCard("##rtos");
    if (DisclosureRow("Firmware dump", &dump_open_)) {
      VSpace(6);
      const bool live = cam_connected_ && cam_.os_running && !settings_.demo_mode &&
                        cam_.pre.has_os_layout();
      if (dump_mode_ < 0) dump_mode_ = live ? 0 : 2;
      if (Segmented("##rt_dest", {"Camera SD", "USB file", "Import"}, &dump_mode_, -1)) { dump_result_.clear(); dump_recover_ = false; }
      VSpace(6);
      if (dump_mode_ == 2) {
        TextWrappedDim("Open an existing RTOS dump from any model. Choose a card or archive folder. No camera connection needed.");
        auto source = dump_source_;
        if (source.empty() && selected_card()) source = selected_card()->vol.mount;
        if (!source.empty()) TextSmallWrappedDim("%s", source.string().c_str());
        if (SecondaryButton("Choose source", {0, 0}, !busy()))
          folder_picked([](App& a, std::string p) {
            if (p.empty()) return;
            a.dump_source_ = p;
            a.dump_result_.clear();
            a.dump_recover_ = false;
          });
        VSpace(4);
        SwitchRow("Recover unverified blocks", &dump_recover_);
        if (dump_recover_) TextSmallWrappedDim("Live memory can change during capture. Recovered blocks remain unverified. Missing or truncated files still fail.");
      } else {
        TextWrappedDim("Live capture requires Lightbulb OS on a supported camera. Leave the camera idle at Home.");
        if (dump_mode_ == 0)
          TextSmallWrappedDim("Fastest. Saves the RTOS snapshot in DATA on the camera card. Allow 300 MB free.");
        else
          TextSmallWrappedDim("Transfers over USB without writing the card. This can take many hours.");
        TextSmallWrappedDim("Includes running code and data. Excludes flash partitions.");
      }
      VSpace(4);
      TextSmallWrappedDim("Memory may contain private data. Dumps stay out of support bundles.");
      VSpace(8);
      bool enabled = !busy() && (dump_mode_ == 2 ? (selected_card() || !dump_source_.empty()) :
                                 live);
      const char* why = busy() ? "Busy" : dump_mode_ == 2 ? "Choose a source first" : "Connect a camera running Lightbulb OS";
      if (PrimaryButton(dump_mode_ == 0 ? "Save to camera SD" : "Choose destination", {0, 0}, enabled, why)) {
        if (dump_mode_ == 0) start_dump(0, {});
        else folder_picked([mode = dump_mode_](App& a, std::string p) { a.start_dump(mode, p); });
      }
      if (!dump_result_.empty()) TextSmallWrappedDim("%s", dump_result_.c_str());
      if (cam_connected_ && cam_.pre.body() && !cam_.pre.has_os_layout()) {
        VSpace(6);
        if (LinkButton("Open standalone dumper")) go_to_tab(TabDev);
      } else if (!live) {
        VSpace(6);
        TextSmallWrappedDim("Stock cameras have no verified live export here. Panasonic provides firmware update files by model.");
        if (LinkButton("Panasonic firmware downloads"))
          SDL_OpenURL("https://av.jpn.support.panasonic.com/support/global/cs/dsc/download/index4.html");
      }
    }
    EndCard();
    VSpace(6);
  }
  VSpace(6);
  int prev = diag_tab_;
  if (compact_) Segmented("diag", {"Camera", "Card", "ISP", "Details"}, &diag_tab_, -1);
  else Segmented("diag", {"Camera log", "Card logs", "ISP audit", "Details"}, &diag_tab_);
  if (diag_tab_ != prev && diag_tab_ == 1) last_scan_ = {};
  const char* exp = narrow_ ? "Export bundle" : "Export support bundle";
  float ew = ButtonWidth(exp);
  float right_edge = RightEdge();
  if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + ew <= right_edge) {
    ImGui::SameLine();
    RightAlign(ew);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 4 * sc);
  }
  if (SecondaryButton(exp, {0, 0}, !busy(), "Busy")) export_bundle();
  if (ImGui::IsItemHovered()) Tooltip("Collects Studio logs, SD card logs, and camera status (works offline too)");
  if (last_bundle_) {
#ifdef __ANDROID__
    if (LinkButton("Save the bundle to the phone")) save_bundle_copy();
    if (false) {
#else
    TextSmallWrappedDim("Saved %s", last_bundle_->string().c_str());
    if (LinkButton("Show in folder")) {
#endif
      // Can wait a few seconds for the file manager, so not on the UI thread.
      jobs_.submit("Opening folder", [p = *last_bundle_](JobContext&) -> Status {
        platform::reveal_in_file_manager(p);
        return {};
      }, true);
    }
  }
  draw_busy_card();
  VSpace(4);

  bool b = busy();
  if (cam_connected_ && !cam_.pre.has_os_layout() && diag_tab_ != 1) {
    TextWrappedDim("%s", cam_.pre.explain().c_str());
    if (auto* body = cam_.pre.body()) {
      TextDim("%s   FW %s   %s", body->product, body->version, cam_.imx_label.c_str());
      if (cam_.crop_w && cam_.crop_h) TextDim("Active crop %u x %u", cam_.crop_w, cam_.crop_h);
    }
    return;
  }
  switch (diag_tab_) {
    case 0: {
      if (!cam_connected_) {
        BeginCard("##diag_off");
        Title("Camera not connected");
        TextWrappedDim("Connect your camera in Service Mode over USB to inspect live RAM logs and ISP pipeline registers.");
        TextSmallWrappedDim("Card logs and Export support bundle both work offline — switch to Card logs above or click Export support bundle anytime.");
        EndCard();
        break;
      }
      // Load it once by itself; after a failure, wait for Refresh instead of retrying every frame.
      if (prev != 0) ram_log_tried_ = false;
      const bool offline_import = settings_.developer_mode && dump_open_ && dump_mode_ == 2;
      if (!b && !offline_import && !ram_log_loaded_ && !ram_log_tried_) read_ram_log();
      if (SecondaryButton("Refresh", {0, 0}, !b)) read_ram_log();
      ImGui::SameLine();
      bool copied = Clock::now() - copied_at_ < std::chrono::seconds(2) && copied_what_ == "ramlog";
      if (SecondaryButton(copied ? "Copied" : "Copy", {0, 0}, !ram_log_.empty(), "Nothing read yet")) copy_text(ram_log_, "ramlog");
      TextSmallWrappedDim("Boot hook magic %s, k19 hits %u, stage-1 bytes %u, main rc %s", hex(ram_diag_.btn[1]).c_str(),
                   ram_diag_.btn[2], ram_diag_.stage1[4], hex(ram_diag_.stage1[5]).c_str());
      ImGui::PushFont(fonts().mono, size::Small);
      ImGui::InputTextMultiline("##ramlog", ram_log_.data(), ram_log_.size() + 1, {-1, 260 * sc}, ImGuiInputTextFlags_ReadOnly);
      ImGui::PopFont();
      break;
    }
    case 1: {
      const SdCard* c = selected_card();
      if (!c) { TextDim("Pick an SD card in the SD card tab to read its logs."); break; }
      if (prev != 1 || sd_logs_card_ != sel_card_) load_sd_logs();
      if (SecondaryButton("Refresh", {0, 0}, !b)) load_sd_logs();
      ImGui::SameLine();
      bool copied = Clock::now() - copied_at_ < std::chrono::seconds(2) && copied_what_ == "sdlog";
      if (SecondaryButton(copied ? "Copied" : "Copy", {0, 0}, !sd_log_text_.empty(), "Pick a log file first"))
        copy_text(sd_log_text_, "sdlog");
      TextSmallDim("%s/DATA", c->vol.label.c_str());
      if (sd_logs_.empty()) { TextDim("No log files on the card."); break; }
      // Side by side on wide windows, stacked when narrow.
      ImGui::BeginChild("##files", {narrow_ ? -1 : 240 * sc, narrow_ ? 140 * sc : 280 * sc}, ImGuiChildFlags_Borders);
      for (auto& f : sd_logs_) {
        if (ImGui::Selectable(f.name.c_str(), f.name == sd_log_name_)) open_sd_log(f);
        if (ImGui::IsItemHovered()) Tooltip("%s, %s", human_bytes(f.size).c_str(), f.mtime.c_str());
      }
      ImGui::EndChild();
      if (!narrow_) ImGui::SameLine();
      ImGui::PushFont(fonts().mono, size::Small);
      ImGui::InputTextMultiline("##sdlog", sd_log_text_.data(), sd_log_text_.size() + 1, {-1, 280 * sc}, ImGuiInputTextFlags_ReadOnly);
      ImGui::PopFont();
      break;
    }
    case 2: {
      if (!cam_connected_) { TextDim("Connect the camera to audit the image pipeline."); break; }
      if (SecondaryButton("Run audit", {0, 0}, !b)) isp_audit();
      if (isp_raw_.empty()) break;
      // b22_isp_pipeline_audit.py writes {"decoded": {"stages": [...]}, ...}
      if (isp_parsed_from_ != isp_raw_) {
        auto full = nlohmann::json::parse(isp_raw_, nullptr, false);
        isp_json_ = (!full.is_discarded() && full.is_object() && full.contains("decoded")) ? nlohmann::json(full["decoded"]) : full;
        isp_parsed_from_ = isp_raw_;
      }
      const auto& j = isp_json_;
      if (!j.is_discarded() && j.is_object() && j.contains("stages") && j["stages"].is_array()) {
        int active = 0;
        for (auto& s : j["stages"]) active += s.is_object() && (s.contains("active") && s["active"].is_boolean() && s["active"].get<bool>());
        TextDim("%d of %d stages active", active, int(j["stages"].size()));
        if (ImGui::BeginTable("isp", narrow_ ? 2 : 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
          for (auto& s : j["stages"]) {
            if (!s.is_object()) continue;
            const char* dk = s.contains("detail") ? "detail" : "summary";  // demo data / real audit
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            bool known = s.contains("active") && s["active"].is_boolean();
            bool on = known && s["active"].get<bool>();
            Dot(!known ? col::TextFaint : on ? col::Warn : col::Ok, 4, false);
            ImGui::SameLine();
            ImGui::TextWrapped("%s", (s.contains("name") && s["name"].is_string() ? s["name"].get<std::string>() : std::string()).c_str());
            if (narrow_ && s.contains(dk) && s[dk].is_string()) {
              ImGui::PushFont(fonts().mono, size::Small);
              ImGui::PushStyleColor(ImGuiCol_Text, col::TextDim);
              ImGui::TextWrapped("%s", s[dk].get<std::string>().c_str());
              ImGui::PopStyleColor();
              ImGui::PopFont();
            }
            ImGui::TableNextColumn();
            TextDim("%s", !known ? "unknown" : on ? "active" : "off");
            if (!narrow_) {
              ImGui::TableNextColumn();
              ImGui::PushFont(fonts().mono, size::Small);
              std::string d = s.contains(dk) ? (s[dk].is_string() ? s[dk].get<std::string>() : s[dk].dump()) : "";
              ImGui::TextWrapped("%s", d.c_str());
              ImGui::PopFont();
            }
          }
          ImGui::EndTable();
        }
      } else {
        std::string dump = j.is_discarded() ? isp_raw_ : j.dump(2);
        ImGui::PushFont(fonts().mono, size::Small);
        ImGui::InputTextMultiline("##isp", dump.data(), dump.size() + 1, {-1, 280 * sc}, ImGuiInputTextFlags_ReadOnly);
        ImGui::PopFont();
      }
      break;
    }
    case 3: {
      if (!cam_connected_) { TextDim("Not connected."); break; }
      if (SecondaryButton(compact_ ? "RIG! audit" : "Run on-camera audit (RIG! audit)", {0, 0}, !b && cam_.os_running, "Lightbulb must be running"))
        rig(RigAction::Audit);
      if (ImGui::BeginTable("details", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
        kv("Link", cam_.link_name);
        kv("Model / FW / NR10", hex(cam_.pre.model, 4) + " / " + hex(cam_.pre.fw16, 4) + " / " + hex(cam_.pre.nr10, 4),
           cam_.pre.ok ? col::Text : col::Bad);
        kv("op66", hex(cam_.op66) + (cam_.op66_stock ? "  stock" : "  patched"));
        kv("Site A", hex(cam_.sitea) + (cam_.sitea_stock ? "  stock" : "  hooked"));
        kv("Site B", hex(cam_.siteb) + (cam_.siteb_stock ? "  stock" : "  hooked"));
        kv("Status page", hex(cam_.status_magic) + (cam_.os_running ? "  running" : ""));
        kv("Uptime / heartbeat", std::to_string(cam_.uptime_ms) + " ms / " + std::to_string(cam_.heartbeat));
        kv("Active module / loaded", std::to_string(cam_.active_mod_id) + " / " + std::to_string(cam_.loaded_size) + " B");
        kv("Boot hook", "busy " + std::to_string(cam_.btn[0]) + "  magic " + hex(cam_.btn[1]) + "  k19 " +
                            std::to_string(cam_.btn[2]) + "  trig " + std::to_string(cam_.btn[3]) + "  open " +
                            hex(cam_.btn[4], 4) + "  read " + std::to_string(cam_.btn[5]) + "  rc " + hex(cam_.btn[6]));
        kv("Stage-1", "done " + hex(cam_.stage1[0]) + "  open " + hex(cam_.stage1[1], 4) + "  read " +
                          hex(cam_.stage1[2], 4) + "  close " + hex(cam_.stage1[3], 4) + "  bytes " +
                          std::to_string(cam_.stage1[4]) + "  rc " + hex(cam_.stage1[5]));
        kv("IMX410", cam_.imx_label + "  (#" + std::to_string(cam_.imx_idx) + ", " + hex(cam_.imx_ptr, 9) + ")");
        ImGui::EndTable();
      }
      break;
    }
  }
  draw_tool_out();
}

}  // namespace lb::ui

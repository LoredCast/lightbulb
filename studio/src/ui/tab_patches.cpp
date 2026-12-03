// Tab 3: pick patches and apply them to the camera now or save them to the card.
#include <algorithm>
#include <cctype>
#include <cstring>

#include "core/log.h"
#include "imgui.h"
#include "ui/app.h"
#include "ui/theme.h"
#include "ui/widgets.h"

namespace lb::ui {

static const char* friendly_group(const std::string& g) {
  if (g == "NR OFF") return "NOISE REDUCTION";
  if (g == "SHARP OFF") return "SHARPENING";
  if (g == "REC MODES") return "RECORDING MODES AND BITRATES";
  if (g == "SENSOR LAB") return "SENSOR LAB (EXPERIMENTAL)";
  return g.c_str();
}

static std::string clean_name(std::string n) {
  for (const char* tag : {" [EXP]", "[EXP]"})
    if (auto p = n.find(tag); p != std::string::npos) n.erase(p, std::strlen(tag));
  return n;
}

void App::tab_patches() {
  float sc = ImGui::GetStyle().FontScaleDpi;
  const auto& cat = builtin_catalog();
  bool b = busy();
  bool live = cam_connected_ && cam_.pre.ok;
  const SdCard* card = selected_card();

  Hero("Patches");
  TextWrappedDim("Choose a setting for each patch. Apply it to the camera right now (until it powers off), "
                 "or save it to the SD card so Lightbulb applies it on every boot.");
  VSpace(10);

  // ---------------------------------------------------------------- target + actions
  BeginCard("##ptop", {0, 0}, true);
  if (compact_) Segmented("target", {"Camera now", "SD card"}, &patch_target_);
  else Segmented("target", {"Apply to camera now", "Save to SD card"}, &patch_target_);
  VSpace(4);

  auto changes = pending_changes();
  bool action_visible = true;
  int n_changes = int(changes.size());
  if (patch_target_ == 0) {
    const char* why = nullptr;
    if (b) why = "Busy";
    else if (!cam_connected_) why = "Connect the camera first";
    else if (!cam_.pre.ok) why = "This camera can't run Lightbulb patches";
    else if (n_changes == 0) why = "Nothing to change; the camera already matches";
    bool code = false;
    for (auto& [id, ch] : changes)
      if (auto* p = cat.find(id); p && ch > 0)
        for (auto& op : p->choices[ch].ops) code |= op.kind == OpKind::Code32;

    std::string lbl = n_changes == 0 ? "Apply" : "Apply " + std::to_string(n_changes) + (n_changes == 1 ? " change" : " changes");
    float avail = ImGui::GetContentRegionAvail().x;
    if (PrimaryButton(lbl.c_str(), {compact_ ? avail : std::min(220 * sc, avail), 48 * sc}, !why, why)) apply_patches(false);
    action_visible = ImGui::IsItemVisible();
    Flow(ButtonWidth("Preview"));
    if (SecondaryButton("Preview", {0, 48 * sc}, !why, why)) apply_patches(true);
    Flow(ButtonWidth("Copy from camera"));
    if (SecondaryButton("Copy from camera", {0, 48 * sc}, live && !b, "Connect the camera first")) {
      for (auto& [id, v] : cam_.patch_states) sel_[id] = v;
      save_settings();
    }
    if (live && !b && ImGui::IsItemHovered()) Tooltip("Set every choice below to what the camera has now");
    if (why && !b) TextSmallWrappedDim("%s", why);
    else if (live) TextSmallWrappedDim("Live values are read back and verified. Stock values are backed up before the first write.");
    if (code)
      TextColored(col::Warn, "Some selected patches change code. They take effect once Lightbulb OS flushes the CPU "
                             "caches; saving to the SD card is the most reliable way for those.");
  } else {
    const char* why = nullptr;
    if (b) why = "Busy";
    else if (!card) why = "Pick an SD card in the SD card tab first";
    else if (card->vol.read_only) why = "The card is read-only";
    float avail = ImGui::GetContentRegionAvail().x;
    if (PrimaryButton("Save to SD card", {compact_ ? avail : std::min(220 * sc, avail), 48 * sc}, !why, why)) save_patches_to_sd();
    action_visible = ImGui::IsItemVisible();
    Flow(ButtonWidth("Load from card"));
    bool has_cfg = card && card_cfg_.count(card->vol.mount.string()) && card_cfg_[card->vol.mount.string()].exists;
    if (SecondaryButton("Load from card", {0, 48 * sc}, has_cfg && !b, "No BULBCFG.TXT on the card")) load_patches_from_sd();
    if (card) TextSmallWrappedDim("Writes DATA/BULBCFG.TXT on %s (verified, old file kept as BULBCFG.BAK).", card->vol.label.c_str());
    else if (why) TextSmallWrappedDim("%s", why);
  }
  EndCard();
  top_action_visible_ = action_visible;
  draw_tool_out();
  VSpace(10);

  // ---------------------------------------------------------------- filter
  // What each patch is compared with: the camera, or the config stored on the card.
  auto card_cfg = card_cfg_.find(sel_card_);
  bool on_card = patch_target_ == 1 && card && card_cfg != card_cfg_.end() && card_cfg->second.exists;
  auto stored = [&](const Patch& p) -> int {  // -1: unknown
    if (patch_target_ == 1) {
      if (!on_card) return -1;
      auto it = card_cfg->second.values.find("patch." + p.id);
      long long v = it == card_cfg->second.values.end() ? 0 : it->second;
      return v >= 0 && v < (long long)p.choices.size() ? int(v) : -1;
    }
    if (!live) return -1;
    auto it = cam_.patch_states.find(p.id);
    return it != cam_.patch_states.end() && it->second >= 0 && it->second < int(p.choices.size()) ? it->second : -1;
  };
  auto is_changed = [&](const Patch& p) {
    int s = stored(p);
    return sel_[p.id] != (s >= 0 ? s : 0);
  };
  const char* changed_label = "Only changed";
  float cb_w = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize(changed_label).x;
  float row_w = ImGui::GetContentRegionAvail().x;
  ImGui::SetNextItemWidth(compact_ ? row_w : row_w - cb_w - ImGui::GetStyle().ItemSpacing.x);
  ImGui::InputTextWithHint("##filter", "Search patches", patch_filter_, sizeof patch_filter_, ImGuiInputTextFlags_EscapeClearsAll);
  Flow(cb_w);
  ImGui::Checkbox(changed_label, &changed_only_);
  auto contains = [](const std::string& h, const std::string& n) {
    auto eq = [](char x, char y) { return std::tolower((unsigned char)x) == std::tolower((unsigned char)y); };
    return std::search(h.begin(), h.end(), n.begin(), n.end(), eq) != h.end();
  };
  auto shown = [&](const Patch& p) {
    std::string f = patch_filter_;
    if (!f.empty() && !contains(p.name, f) && !contains(p.desc, f) && !contains(p.id, f) && !contains(friendly_group(p.group), f)) return false;
    return !changed_only_ || is_changed(p);
  };
  if (std::none_of(cat.patches.begin(), cat.patches.end(), shown)) {
    TextWrappedDim(changed_only_ && !patch_filter_[0] ? "Nothing is changed." : "No patch matches.");
    if (LinkButton("Show all patches")) { patch_filter_[0] = 0; changed_only_ = false; }
  }
  VSpace(6);

  // ---------------------------------------------------------------- patch list
  for (auto& group : cat.groups()) {
    if (std::none_of(cat.patches.begin(), cat.patches.end(), [&](const Patch& p) { return p.group == group && shown(p); })) continue;
    SectionLabel(friendly_group(group));
    BeginCard(("##g" + group).c_str());
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {ImGui::GetStyle().ItemSpacing.x, 6 * sc});
    bool first = true;
    for (auto& p : cat.patches) {
      if (p.group != group || !shown(p)) continue;
      ImGui::PushID(p.id.c_str());
      if (!first) {
        VSpace(4);
        ImVec2 a = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddLine(a, {a.x + ImGui::GetContentRegionAvail().x, a.y}, col::Line);
        VSpace(6);
      }
      first = false;

      // Wide: description left, picker right. Narrow: picker under the description, full width.
      bool stacked = narrow_;
      float combo_w = stacked ? ImGui::GetContentRegionAvail().x : std::min(270 * sc, ImGui::GetContentRegionAvail().x * 0.42f);
      float text_w = stacked ? ImGui::GetContentRegionAvail().x : ImGui::GetContentRegionAvail().x - combo_w - 20 * sc;
      ImGui::BeginGroup();
      ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + text_w);
      ImGui::PushFont(fonts().bold, 0);
      ImGui::TextUnformatted(clean_name(p.name).c_str());
      ImGui::PopFont();
      if (p.experimental()) {
        float bw = TextWidth("EXPERIMENTAL", size::Small) + 16 * sc;
        if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + bw <= ImGui::GetCursorScreenPos().x + text_w) {
          ImGui::SameLine();
          ImGui::SetCursorPosY(ImGui::GetCursorPosY() - 6 * sc);
        }
        Badge("EXPERIMENTAL", col::Warn);
      }
      ImGui::PushFont(fonts().body, size::Small);
      ImGui::PushStyleColor(ImGuiCol_Text, col::TextDim);
      ImGui::TextWrapped("%s", p.desc.c_str());
      ImGui::PopStyleColor();
      ImGui::PopFont();
      ImGui::PopTextWrapPos();
      ImGui::EndGroup();

      if (!stacked) {
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (ImGui::GetContentRegionAvail().x - combo_w));
      }
      ImGui::BeginGroup();
      int& cur = sel_[p.id];
      if (cur < 0 || cur >= int(p.choices.size())) cur = 0;
      ImGui::SetNextItemWidth(combo_w);
      bool not_stock = cur != 0;
      if (not_stock) ImGui::PushStyleColor(ImGuiCol_FrameBg, accent_alpha(34));
      if (ImGui::BeginCombo("##c", p.choices[cur].label.c_str())) {
        for (int i = 0; i < int(p.choices.size()); ++i) {
          bool is_live = stored(p) == i;
          std::string item = p.choices[i].label + (is_live ? (patch_target_ == 1 ? "   (on card)" : "   (on camera)") : "");
          if (ImGui::Selectable(item.c_str(), cur == i)) { cur = i; save_settings(); }
        }
        ImGui::EndCombo();
      }
      if (not_stock) ImGui::PopStyleColor();
      if (int st = stored(p); st >= 0 && st != cur) {
        Dot(col::Accent, 3.5f, false);
        ImGui::SameLine(0, 6 * sc);
        TextSmallDim("%s: %s", patch_target_ == 1 ? "Card" : "Camera", p.choices[st].label.c_str());
      }
      ImGui::EndGroup();
      ImGui::PopID();
    }
    ImGui::PopStyleVar();
    EndCard();
    VSpace(10);
  }

  // ---------------------------------------------------------------- reset
  SectionLabel("RESET");
  BeginCard("##reset");
  if (SecondaryButton("Set all choices to stock", {0, 0}, !b, "Busy"))
    confirm_ = Confirm{"Set all choices to stock?", "Clears every choice on this page. Nothing is written until you apply or save.",
                       "Set to stock", [this] {
                         for (auto& [k, v] : sel_) v = 0;
                         save_settings();
                       }};
  Flow(ButtonWidth("Restore camera to stock"));
  if (DangerButton("Restore camera to stock", {0, 0}, live && !b, "Connect the camera first"))
    confirm_ = Confirm{"Restore camera to stock?", "Writes the original values back to the camera and sets all choices on this page to stock.",
                       "Restore", [this] { restore_stock(); }};
  TextSmallWrappedDim("Restore writes back every original value this app saved before patching, even after a restart.");
  EndCard();
}

void App::draw_preview_popup() {
  if (open_preview_ && !confirm_ && !show_settings_) { ImGui::OpenPopup("Preview"); open_preview_ = false; }
  float sc = ImGui::GetStyle().FontScaleDpi;
  ImVec2 vps = ImGui::GetMainViewport()->WorkSize;
  ImGui::SetNextWindowSize({std::min(760 * sc, vps.x - 24 * sc), std::min(560 * sc, vps.y - 24 * sc)});
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetWorkCenter(), ImGuiCond_Always, {0.5f, 0.5f});
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {24 * sc, 20 * sc});
  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 18 * sc);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.f);
  if (ImGui::BeginPopupModal("Preview", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize)) {
    Title("What would be written");
    if (preview_) {
      TextDim("%zu memory writes, %zu skipped. Nothing has been written yet.", preview_->ops.size(), preview_->skipped.size());
      ImGui::BeginChild("##ops", {0, -60 * sc}, ImGuiChildFlags_Borders);
      ImGui::PushFont(fonts().mono, size::Small);
      if (ImGui::BeginTable("ops", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_ScrollY)) {
        ImGui::TableSetupColumn("patch");
        ImGui::TableSetupColumn("kind");
        ImGui::TableSetupColumn("address");
        ImGui::TableSetupColumn("now");
        ImGui::TableSetupColumn("new");
        ImGui::TableHeadersRow();
        for (auto& op : preview_->ops) {
          ImGui::TableNextRow();
          ImGui::TableNextColumn(); ImGui::TextUnformatted(op.patch.c_str());
          ImGui::TableNextColumn(); ImGui::TextUnformatted(op.action == "restore" ? "restore" : kind_name(op.kind));
          ImGui::TableNextColumn(); ImGui::TextUnformatted(hex(op.addr, 9).c_str());
          ImGui::TableNextColumn(); ImGui::TextUnformatted(op.action == "restore" ? "" : hex(op.prev).c_str());
          ImGui::TableNextColumn(); ImGui::TextUnformatted(hex(op.val).c_str());
        }
        ImGui::EndTable();
      }
      for (auto& s : preview_->skipped) {
        ImGui::PushStyleColor(ImGuiCol_Text, col::Warn);
        ImGui::TextWrapped("skipped: %s", s.c_str());
        ImGui::PopStyleColor();
      }
      ImGui::PopFont();
      ImGui::EndChild();
    }
    VSpace(4);
    float w = std::min(130 * sc, (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f);
    RightAlign(w * 2 + ImGui::GetStyle().ItemSpacing.x);
    if (SecondaryButton("Close", {w, 0}) || ImGui::IsKeyPressed(ImGuiKey_Escape, false) || back_pressed_)
      ImGui::CloseCurrentPopup();
    ImGui::SameLine();
    if (PrimaryButton("Apply now", {w, 0}, !busy())) {
      ImGui::CloseCurrentPopup();
      apply_patches(false);
    }
    ImGui::EndPopup();
  }
  ImGui::PopStyleVar(3);
}

}  // namespace lb::ui

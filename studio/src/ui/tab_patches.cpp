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
  if (g == "REC MODES") return "SIZES AND BITRATES";
  if (g == "SENSOR LAB") return "SENSOR LAB";
  return g.c_str();
}

static bool is_processing(const Patch& p) { return p.group == "NR OFF" || p.group == "SHARP OFF"; }

// Patches with a recorded camera test. The rest are on the Experimental page.
static bool tested(const Patch& p) {
  for (const char* id : {"tdnr_spnr", "r2y_csy", "r2y_lpf", "r2y_edge_detail", "tdnr_wght_max"})
    if (p.id == id) return false;
  return is_processing(p);
}

// The choice that takes the most processing away.
static int off_choice(const Patch&) { return 1; }

static std::string clean_name(std::string n) {
  for (const char* tag : {" [EXP]", "[EXP]"})
    if (auto p = n.find(tag); p != std::string::npos) n.erase(p, std::strlen(tag));
  return n;
}

void App::tab_patches() {
  float sc = ImGui::GetStyle().FontScaleDpi;
  const auto& lay = active_layout();
  const auto& cat = active_catalog();
  const auto& mc = active_modes();
  // Patch choices that can't be on together with a mode or with another patch's choice
  // (computed once per target catalog).
  using Pick = std::pair<std::string, int>;
  using PExclMap = std::map<Pick, std::pair<std::vector<std::string>, std::vector<Pick>>>;
  auto build_pexcl = [](fw::TargetKind tk) {
    const auto& c_cat = builtin_catalog_for(tk);
    const auto& c_mc = builtin_modes_for(tk);
    PExclMap e;
    for (auto& p : c_cat.patches)
      for (int c = 1; c < int(p.choices.size()); ++c) {
        auto& x = e[{p.id, c}];
        x.first = patch_mode_conflicts(c_mc, p, c);
        for (auto& q : c_cat.patches)
          for (int d = 1; d < int(q.choices.size()); ++d)
            if (patches_clash(p, c, q, d)) x.second.push_back({q.id, d});
      }
    return e;
  };
  static const PExclMap pexcl_s5ii = build_pexcl(fw::TargetKind::S5II);
  static const PExclMap pexcl_s5iix = build_pexcl(fw::TargetKind::S5IIX);
  const auto& pexcl = lay.kind == fw::TargetKind::S5IIX ? pexcl_s5iix : pexcl_s5ii;
  static const std::pair<std::vector<std::string>, std::vector<Pick>> no_excl;
  auto excl_of = [&](const std::string& id, int c) -> const auto& {
    auto it = pexcl.find({id, c});
    return it == pexcl.end() ? no_excl : it->second;
  };
  bool b = busy();
  bool live = cam_connected_ && cam_.pre.ok;
  const SdCard* card = selected_card();

  PageTitle("Patches");
  if (lay.stock_has_prores || lay.stock_has_alli)
    TextSmallWrappedDim("%s (FW %s): All-Intra and ProRes are already built into stock firmware and are omitted here.",
                        lay.name, lay.version);
  TextWrappedDim("Choose a setting for each patch. Apply it to the camera right now (until it powers off), "
                 "or save it to the SD card so Lightbulb applies it on every boot.");
  VSpace(10);

  // ---------------------------------------------------------------- target + actions
  BeginCard("##ptop", {0, 0}, true);
  int prev_target = patch_target_;
  if (compact_) Segmented("target", {"Camera now", "SD card"}, &patch_target_, -1);
  else Segmented("target", {"Apply to camera now", "Save to SD card"}, &patch_target_);
  if (patch_target_ != prev_target && patch_target_ == 1) last_scan_ = {};
  VSpace(4);

  const bool sd = patch_target_ == 1;
  auto config = card_cfg_.find(sel_card_);
  if (sd && (!card || config == card_cfg_.end())) {
    TextWrappedDim(card ? "Could not read the card settings. Rescan the card." : "Select a card in the SD card tab first.");
    EndCard();
    draw_busy_card();
    return;
  }
  CardPatchChoices stored_sd;
  if (sd) {
    stored_sd = CardPatchChoices::from(config->second, active_target());
    if (draft_card_ != sel_card_ || sd_choices_ == sd_base_ || sd_choices_ == stored_sd)
      sd_choices_ = sd_base_ = stored_sd;
    draft_card_ = sel_card_;
  }
  auto& choices = sd ? sd_choices_.patches : sel_;
  auto& modes = sd ? sd_choices_.modes : sel_modes_;
  auto mode_on = [&](const std::string& id) {
    return sd ? stored_sd.modes.count(id) : (live ? cam_.modes.count(id) : 0);
  };
  auto picked = [&](const std::string& id) { auto it = choices.find(id); return it == choices.end() ? 0 : it->second; };
  // What switching this patch choice on would switch off: modes and other patches now picked.
  auto switched_off = [&](const Patch& p, int c) {
    std::vector<std::string> names;
    for (auto& id : excl_of(p.id, c).first)
      if (modes.count(id))
        if (auto* mm = mc.find(id)) names.push_back(mm->name);
    for (auto& [q, d] : excl_of(p.id, c).second)
      if (picked(q) == d) names.push_back(clean_name(cat.find(q)->name));
    return names;
  };
  auto changes = pending_changes();
  bool action_visible = true;
  // Without the camera its values are unknown: count the choices set away from stock.
  int n_changes = live ? int(changes.size()) + pending_modes()
                       : int(std::count_if(cat.patches.begin(), cat.patches.end(), [&](const Patch& p) { return picked(p.id) != 0; })) +
                             int(modes.size());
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
      for (auto& [id, v] : cam_.patch_states) choices[id] = v;
      if (cam_.modes_known) modes = cam_.modes;
      save_settings();
    }
    if (live && !b && ImGui::IsItemHovered()) Tooltip("Set every choice below to what the camera has now");
    if (config != card_cfg_.end() && config->second.exists) {
      Flow(ButtonWidth("Copy from card"));
      if (SecondaryButton("Copy from card", {0, 48 * sc}, !b, "Busy")) {
        auto saved = CardPatchChoices::from(config->second, active_target());
        choices = std::move(saved.patches);
        modes = std::move(saved.modes);
        save_settings();
      }
    }
    if (live && cam_.modes_active) {
      std::string names;
      for (const auto& m : mc.modes)
        if (cam_.modes.count(m.id)) names += (names.empty() ? "" : ", ") + m.name;
      TextColored(col::Warn, "Active in camera memory: %s", names.empty() ? "Unidentified recording modes" : names.c_str());
    }
    TextSmallWrappedDim("The switches below are your USB choices. Apply changes camera memory and leaves the SD card alone.");
    if (why && !b) {
      if (!cam_connected_ && n_changes > 0)
        TextSmallWrappedDim("Connect the camera to apply the %d choice%s set away from stock below.",
                            n_changes, n_changes == 1 ? "" : "s");
      else
        TextSmallWrappedDim("%s", why);
    } else if (live) {
      TextSmallWrappedDim("Values are read back and verified. Stock values are backed up before the first write.");
    }
    if (code && live && !cam_.sitea_stock)
      TextColored(col::Warn, "Lightbulb OS is already running, so code changes won't flush the CPU caches over USB. "
                             "Restart the camera (or save to the SD card) to apply code patches immediately.");
  } else {
    const char* why = nullptr;
    if (b) why = "Busy";
    else if (card->vol.read_only) why = "The card is read-only";
    else if (stored_sd != sd_base_) why = "Card changed. Load from card before saving.";
    if (why && !b) TextColored(col::Warn, "%s", why);
    float avail = ImGui::GetContentRegionAvail().x;
    if (PrimaryButton("Save to SD card", {compact_ ? avail : std::min(220 * sc, avail), 48 * sc}, !why, why)) save_patches_to_sd();
    action_visible = ImGui::IsItemVisible();
    Flow(ButtonWidth("Load from card"));
    if (SecondaryButton("Load from card", {0, 48 * sc}, !b, "Busy")) load_patches_from_sd();
    Flow(ButtonWidth("Copy USB choices"));
    if (SecondaryButton("Copy USB choices", {0, 48 * sc}, !b, "Busy")) {
      for (auto& [id, v] : choices) v = sel_.at(id);
      modes = sel_modes_;
    }
    Check("Keep patches active after quitting Lightbulb", &sd_choices_.keep_on_exit);
    TextSmallWrappedDim("On Exit OS saved on card: %s. Keep & Exit keeps patches for one session.", stored_sd.keep_on_exit ? "KEEP ON" : "STOCK");
    if (sd_choices_ != stored_sd) TextColored(col::Warn, "Unsaved card changes");
    TextSmallWrappedDim("Saving changes the next startup. It does not clear patches in camera memory.");
    TextSmallWrappedDim("%s has %zu saved recording modes. Studio verifies the write and keeps BULBCFG.BAK.",
                        card->vol.label.c_str(), stored_sd.modes.size());
  }
  EndCard();
  top_action_visible_ = action_visible;
  draw_busy_card();
  draw_tool_out();
  VSpace(10);

  // ---------------------------------------------------------------- filter
  // What each patch is compared with: the camera, or the config stored on the card.
  bool on_card = sd && config->second.exists;
  auto stored = [&](const Patch& p) -> int {  // -1: unknown
    if (patch_target_ == 1) {
      if (!on_card) return -1;
      auto it = config->second.values.find("patch." + p.id);
      long long v = it == config->second.values.end() ? 0 : it->second;
      return v >= 0 && v < (long long)p.choices.size() ? int(v) : -1;
    }
    if (!live) return -1;
    auto it = cam_.patch_states.find(p.id);
    return it != cam_.patch_states.end() && it->second >= 0 && it->second < int(p.choices.size()) ? it->second : -1;
  };
  auto is_changed = [&](const Patch& p) {
    int s = stored(p);
    return choices[p.id] != (s >= 0 ? s : 0);
  };
  {
    int n[2] = {};
    for (auto& p : cat.patches) n[!tested(p)] += choices[p.id] != 0;
    for (auto& id : modes)
      if (auto* mm = mc.find(id)) n[!mm->tested]++;
    std::string a = "Tested", e = "Experimental";
    if (n[0]) a += " (" + std::to_string(n[0]) + " on)";
    if (n[1]) e += " (" + std::to_string(n[1]) + " on)";
    Segmented("page", {a.c_str(), e.c_str()}, &patch_page_);
    if (patch_page_ == 1)
      TextSmallWrappedDim("Not confirmed on a camera yet. They may record wrong or crash the camera.");
    VSpace(4);
  }
  // The count matches what the filter shows: choices that differ from the camera (or the card).
  int n_diff = int(std::count_if(cat.patches.begin(), cat.patches.end(), is_changed));
  for (auto& m : mc.modes) n_diff += modes.count(m.id) != mode_on(m.id);
  char changed_buf[40];
  if (n_diff > 0) std::snprintf(changed_buf, sizeof changed_buf, "Only changed (%d)", n_diff);
  else std::snprintf(changed_buf, sizeof changed_buf, "Only changed");
  float cb_w = CheckWidth(changed_buf);
  float row_w = ImGui::GetContentRegionAvail().x;
  ImGui::SetNextItemWidth(compact_ ? row_w : row_w - cb_w - ImGui::GetStyle().ItemSpacing.x);
  ImGui::InputTextWithHint("##filter", "Search patches", patch_filter_, sizeof patch_filter_, ImGuiInputTextFlags_EscapeClearsAll);
  Flow(cb_w);
  Check(changed_buf, &changed_only_);
  auto contains = [](const std::string& h, const std::string& n) {
    auto eq = [](char x, char y) { return std::tolower((unsigned char)x) == std::tolower((unsigned char)y); };
    return std::search(h.begin(), h.end(), n.begin(), n.end(), eq) != h.end();
  };
  auto shown = [&](const Patch& p) {
    if (tested(p) != (patch_page_ == 0)) return false;
    std::string f = patch_filter_;
    if (!f.empty() && !contains(p.name, f) && !contains(p.desc, f) && !contains(p.id, f) && !contains(friendly_group(p.group), f)) return false;
    return !changed_only_ || is_changed(p);
  };
  auto mode_shown = [&](const RecMode& m) {
    std::string f = patch_filter_;
    if (m.tested != (patch_page_ == 0)) return false;
    if (!f.empty() && !contains(m.name, f) && !contains(m.desc, f) && !contains(m.id, f) && !contains(m.sensor, f) &&
        std::none_of(m.entries.begin(), m.entries.end(), [&](auto& e) { return contains(e.size, f) || contains(e.fps, f) || contains(e.codec, f) || contains(e.label, f); }) && !contains(m.group, f)) return false;
    return !changed_only_ || modes.count(m.id) != mode_on(m.id);
  };
  bool any_mode = false;
  for (auto& m : mc.modes) any_mode |= mode_shown(m);
  if (!any_mode && std::none_of(cat.patches.begin(), cat.patches.end(), shown)) {
    TextWrappedDim(changed_only_ && !patch_filter_[0] ? "Nothing is changed." : "No patch matches.");
    if (LinkButton("Show all patches")) { patch_filter_[0] = 0; changed_only_ = false; }
  }
  VSpace(6);

  // ---------------------------------------------------------------- recording modes
  for (const char* group : {"RECORDING MODES", "ALL-INTRA", "PRORES"}) {
    if (std::none_of(mc.modes.begin(), mc.modes.end(), [&](auto& m) { return m.group == group && mode_shown(m); })) continue;
    bool prores = !std::strcmp(group, "PRORES");
    SectionLabel(group);
    BeginCard((std::string("##") + group).c_str());
    TextSmallWrappedDim("%s", prores ? "ProRes takes the place of MP4 Lite in Rec File Format, with every mode you switch on. Go back to MOV before you switch ProRes off."
                                     : "Modes add up: each one you switch on is added to the MOV list.");
    TextSmallWrappedDim("%s", patch_target_ ? "Lightbulb switches them on when it starts." : "Set them before starting Lightbulb; they clear when the battery is out.");
    if (!sd && live && cam_.modes_active && !cam_.modes_known)
      TextColored(col::Warn, "Another tool set recording modes on this camera. Applying replaces them.");
    auto merged = merge_modes(mc, modes);
    // Modes that can't be on together (computed once per target catalog).
    auto build_mexcl = [](fw::TargetKind tk) {
      const auto& c_mc = builtin_modes_for(tk);
      std::map<std::string, std::vector<std::string>> e;
      for (auto& m : c_mc.modes) e[m.id] = hard_conflicts(c_mc, m.id);
      return e;
    };
    static const auto excl_s5ii = build_mexcl(fw::TargetKind::S5II);
    static const auto excl_s5iix = build_mexcl(fw::TargetKind::S5IIX);
    const auto& excl = lay.kind == fw::TargetKind::S5IIX ? excl_s5iix : excl_s5ii;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {ImGui::GetStyle().ItemSpacing.x, 4 * sc});
    auto small = [&](ImU32 c, const std::string& t) {
      ImGui::PushFont(fonts().body, size::Small);
      ImGui::PushStyleColor(ImGuiCol_Text, c);
      ImGui::TextWrapped("%s", t.c_str());
      ImGui::PopStyleColor();
      ImGui::PopFont();
    };
    for (auto& m : mc.modes) {
      if (m.group != group || !mode_shown(m)) continue;
      ImGui::PushID(m.id.c_str());
      VSpace(8);
      ImVec2 a = ImGui::GetCursorScreenPos();
      ImGui::GetWindowDrawList()->AddLine(a, {a.x + ImGui::GetContentRegionAvail().x, a.y}, col::Line);
      VSpace(8);
      bool on = modes.count(m.id) != 0;
      if (SwitchRow(m.name.c_str(), &on)) {
        if (on) {
          for (auto& id : excl.at(m.id))
            if (modes.erase(id)) log_info("Switched off " + mc.find(id)->name + ": it can't be on together with " + m.name + ".");
          for (auto& p : cat.patches)
            if (int c = picked(p.id); c > 0)
              for (auto& id : excl_of(p.id, c).first)
                if (id == m.id) {
                  choices[p.id] = 0;
                  log_info("Set " + clean_name(p.name) + " to " + p.choices[0].label + ": it can't be on together with " + m.name + ".");
                  break;
                }
          modes.insert(m.id);
        } else {
          modes.erase(m.id);
        }
        if (!sd) save_settings();
      }
      // What each entry records: one line, in columns when there is room.
      std::vector<ModeEntry> lines;  // entries that differ only in speed share a line
      for (auto& e : m.entries) {
        auto it = std::find_if(lines.begin(), lines.end(), [&](auto& l) { return !prores && e.label.empty() && l.size == e.size && l.codec == e.codec && l.mbps == e.mbps; });
        if (it == lines.end()) lines.push_back(e);
        else it->fps.insert(it->fps.size() - 1, ", " + e.fps.substr(0, e.fps.size() - 1));
      }
      for (auto& e : lines) {
        std::string rate = std::to_string(e.mbps) + " Mbps";
        if (narrow_) {
          small(col::Text, e.size + ", " + e.fps + ", " + rate);
          small(col::TextDim, e.codec);
        } else {
          ImGui::PushFont(fonts().body, size::Small);
          float x = ImGui::GetCursorPosX();
          ImGui::TextUnformatted(e.size.c_str());
          // A long list of speeds goes last.
          bool many = e.fps.find(',') != std::string::npos;
          ImGui::SameLine(x + 110 * sc);
          ImGui::TextUnformatted((many ? rate : e.fps).c_str());
          ImGui::SameLine(x + (many ? 210 : 190) * sc);
          ImGui::TextUnformatted((many ? e.codec : rate).c_str());
          ImGui::SameLine(x + (many ? 400 : 290) * sc);
          ImGui::TextUnformatted((many ? e.fps : e.codec).c_str());
          ImGui::PopFont();
        }
      }
      std::string names;
      for (auto& e : m.entries)
        if (!e.label.empty() && names.find("\"" + e.label + "\"") == std::string::npos) names += (names.empty() ? "\"" : ", \"") + e.label + "\"";
      if (m.entries[0].label.empty()) names = prores ? "" : "at the bottom of MOV";
      std::string meta = "Sensor: " + m.sensor;
      if (!names.empty()) meta += "   MOV: " + names;
      small(col::TextDim, meta);
      if (!m.desc.empty()) small(col::TextDim, m.desc);
      if (!m.stock_impact.empty()) small(col::Warn, m.stock_impact);
      if (sd && mode_on(m.id) != modes.count(m.id))
        small(col::Accent, mode_on(m.id) ? "Saved on card. Save to turn off." : "Off on card. Save to turn on.");
      else if (!sd && live && cam_.modes_known && cam_.modes.count(m.id) != modes.count(m.id))
        small(col::Accent, cam_.modes.count(m.id) ? "On the camera now. Apply to switch it off." : "Not on the camera yet. Apply to switch it on.");
      for (auto& c : merged.conflicts) {
        if (c.loser != m.id) continue;
        std::string w = mc.find(c.winner)->name;
        if (c.hard) small(col::Warn, "Can't be on together with \"" + w + "\": they need the same camera settings. Switch one off.");
        else small(col::TextDim, "Shares live view settings with \"" + w + "\", which wins. The live view may look different.");
      }
      for (auto& p : cat.patches)
        if (int c = picked(p.id); c > 0)
          for (auto& id : excl_of(p.id, c).first)
            if (id == m.id) {
              if (on) small(col::Warn, "Can't be on together with the patch \"" + clean_name(p.name) + "\": they need the same camera settings. Switch one off.");
              else small(col::TextDim, "Switching this on sets the patch \"" + clean_name(p.name) + "\" to " + p.choices[0].label + ": they need the same camera settings.");
            }
      if (!on)
        for (auto& id : excl.at(m.id))
          if (modes.count(id))
            small(col::TextDim, "Switching this on switches off \"" + mc.find(id)->name + "\": they need the same camera settings.");
      ImGui::PopID();
    }
    ImGui::PopStyleVar();
    EndCard();
    VSpace(10);
  }

  // ---------------------------------------------------------------- all processing
  // One switch for every NR and sharpening patch, drawn like the rows below it.
  if (!changed_only_ && std::any_of(cat.patches.begin(), cat.patches.end(), [&](const Patch& p) { return is_processing(p) && shown(p); })) {
    bool all_off = std::all_of(cat.patches.begin(), cat.patches.end(), [&](const Patch& p) { return !is_processing(p) || picked(p.id) == off_choice(p); });
    SectionLabel("PROCESSING");
    BeginCard("##allproc");
    bool on = all_off;
    if (SwitchRow("All processing off", &on)) {
      for (auto& p : cat.patches)
        if (is_processing(p)) choices[p.id] = on ? off_choice(p) : 0;
      if (!sd) save_settings();
    }
    TextSmallWrappedDim("Noise reduction and sharpening off on the Tested and Experimental pages: closest to RAW. "
                        "Switching it back sets them all to stock.");
    EndCard();
    VSpace(10);
  }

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
      int& cur = choices[p.id];
      if (cur < 0 || cur >= int(p.choices.size())) cur = 0;
      ImGui::SetNextItemWidth(combo_w);
      bool not_stock = cur != 0;
      if (not_stock) ImGui::PushStyleColor(ImGuiCol_FrameBg, accent_alpha(34));
      if (ImGui::BeginCombo("##c", p.choices[cur].label.c_str())) {
        for (int i = 0; i < int(p.choices.size()); ++i) {
          bool is_live = stored(p) == i;
          std::string item = p.choices[i].label + (is_live ? (patch_target_ == 1 ? "   (on card)" : "   (on camera)") : "");
          if (i > 0 && i != cur)
            if (auto off = switched_off(p, i); !off.empty()) item += "   (switches off " + off[0] + (off.size() > 1 ? " and more)" : ")");
          if (ImGui::Selectable(item.c_str(), cur == i)) {
            if (i > 0) {
              for (auto& id : excl_of(p.id, i).first)
                if (modes.erase(id))
                  if (auto* mm = mc.find(id))
                    log_info("Switched off " + mm->name + ": it can't be on together with " + clean_name(p.name) + ".");
              for (auto& [q, d] : excl_of(p.id, i).second)
                if (picked(q) == d) {
                  choices[q] = 0;
                  log_info("Set " + clean_name(cat.find(q)->name) + " to " + cat.find(q)->choices[0].label + ": it can't be on together with " + clean_name(p.name) + ".");
                }
            }
            cur = i;
            if (!sd) save_settings();
          }
        }
        ImGui::EndCombo();
      }
      if (not_stock) ImGui::PopStyleColor();
      if (auto off = cur > 0 ? switched_off(p, cur) : std::vector<std::string>{}; !off.empty()) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + combo_w);
        TextColored(col::Warn, "Can't be on together with \"%s\": they need the same camera settings. Switch one off.", off[0].c_str());
        ImGui::PopTextWrapPos();
      }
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
                         if (patch_target_ == 1) sd_choices_ = CardPatchChoices::from({}, active_target());
                         else {
                           for (auto& [k, v] : sel_) v = 0;
                           sel_modes_.clear();
                           save_settings();
                         }
                       }};
  if (sd) { EndCard(); return; }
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
      if (preview_modes_) TextDim("Recording modes: %d writes in one step (not listed below).", preview_modes_);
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

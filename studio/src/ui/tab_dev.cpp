// Guided Developer Tab: evidence-backed bench test harness reusing production
// Camera apply, readback, and restore paths, per-step crash-safe persistence,
// ffprobe/ffmpeg clip verification, and structured report export.
#include "ui/app.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "core/log.h"
#include "imgui.h"
#include "ui/theme.h"
#include "ui/widgets.h"

namespace lb::ui {

namespace fs = std::filesystem;

namespace {

ImU32 outcome_color(CaseOutcome o) {
  switch (o) {
    case CaseOutcome::Pass:    return col::Ok;
    case CaseOutcome::Fail:    return col::Bad;
    case CaseOutcome::Blocked: return col::Warn;
    case CaseOutcome::NotRun:  return col::TextDim;
  }
  return col::TextDim;
}

const char* outcome_tag(CaseOutcome o) {
  switch (o) {
    case CaseOutcome::Pass:    return "PASS";
    case CaseOutcome::Fail:    return "FAIL";
    case CaseOutcome::Blocked: return "BLCK";
    case CaseOutcome::NotRun:  return " -- ";
  }
  return " -- ";
}

void copy_str(char* dst, size_t n, const std::string& s) {
  std::strncpy(dst, s.c_str(), n - 1);
  dst[n - 1] = '\0';
}

}  // namespace

void App::ensure_test_session() {
  if (!test_plan_loaded_) {
    auto pr = load_test_plan(settings_.repo_root);
    if (pr) {
      test_plan_ = std::move(*pr);
      test_plan_errors_ = test_plan_.validate(builtin_catalog(), builtin_modes());
    } else {
      test_plan_errors_ = {pr.error()};
    }
    test_plan_loaded_ = true;
    dev_saved_sessions_ = TestSession::list_saved_sessions();
  }
  if (!test_session_) {
    // Auto-resume most recent saved session if available, else create a fresh one.
    if (!dev_saved_sessions_.empty()) {
      if (auto loaded = TestSession::load(dev_saved_sessions_.front())) {
        test_session_ = std::move(*loaded);
      }
    }
    if (!test_session_) {
      BenchConditions cond;
      cond.studio_version = LB_VERSION;
      cond.bulb_sha256 = build_.exists ? build_.sha256 : "";
      if (cam_connected_) {
        cond.camera_model = cam_.pre.model == 0x0522 ? "DC-S5M2" : "";
      }
      EvidenceTier tier = settings_.demo_mode ? EvidenceTier::Simulated : EvidenceTier::Physical;
      test_session_ = TestSession::create_new(test_plan_, cond, tier);
      (void)test_session_->save();
      dev_saved_sessions_ = TestSession::list_saved_sessions();
    }
    copy_str(dev_card_buf_, sizeof dev_card_buf_, test_session_->conditions.card_model);
    copy_str(dev_fs_buf_, sizeof dev_fs_buf_, test_session_->conditions.media_fs);
    copy_str(dev_temp_buf_, sizeof dev_temp_buf_, test_session_->conditions.ambient_c);
    copy_str(dev_notes_buf_, sizeof dev_notes_buf_, test_session_->conditions.notes);
  }
}

void App::dev_run_camera_op(const std::string& title,
                            std::function<Status(Camera&, TestSession&)> fn) {
  if (!test_session_) return;
  auto w = worker_;
  TestSession snap = *test_session_;
  auto env_settings = settings_;
  auto env_helper = helper_script();
  jobs_.submit(
      title,
      [this, w, snap, fn, env_settings, env_helper](JobContext& ctx) mutable -> Status {
        // Reuse the exact production camera connection + transport path!
        if (!w->cam) {
          ctx.progress("Connecting to camera...", -1.f);
          poll_camera();
          return err("Camera not connected yet — open Camera tab or connect USB first");
        }
        Status st = fn(*w->cam, snap);
        auto cst = w->cam->status();
        ctx.post([this, snap = std::move(snap), cst = std::move(cst)]() mutable {
          test_session_ = std::move(snap);
          if (cst) {
            cam_ = *cst;
            cam_connected_ = true;
            cam_checked_ = true;
          }
          dev_saved_sessions_ = TestSession::list_saved_sessions();
        });
        return st;
      },
      false, false);
}

void App::tab_dev() {
  ensure_test_session();
  float sc = ImGui::GetStyle().FontScaleDpi;
  const bool b = busy();

  Hero("Developer Test Harness");
  TextWrappedDim("Guided bench verification using production Studio apply, readback, and restore paths. "
                 "Progress saves atomically after every step; missing evidence cannot pass.");
  VSpace(8);

  if (!test_plan_errors_.empty()) {
    BeginCard("##plan_errs");
    TextColored(col::Bad, "Test plan validation warnings (%zu):", test_plan_errors_.size());
    for (size_t i = 0; i < std::min<size_t>(5, test_plan_errors_.size()); ++i) {
      TextSmallWrappedDim("- %s", test_plan_errors_[i].c_str());
    }
    EndCard();
    VSpace(6);
  }

  auto& sess = *test_session_;
  // Keep build metadata synced with local BULB.TXT
  if (build_.exists && sess.conditions.bulb_sha256 != build_.sha256) {
    sess.conditions.bulb_sha256 = build_.sha256;
  }
  if (sess.conditions.studio_version.empty()) sess.conditions.studio_version = LB_VERSION;

  // =========================================================================
  // 1. SESSION STATUS, CAMERA TRUST & BENCH CONDITIONS
  // =========================================================================
  ImU32 trust_col = sess.camera_trust == CameraTrust::VerifiedStock   ? col::Ok
                  : sess.camera_trust == CameraTrust::VerifiedPatched ? col::Accent
                                                                      : col::Bad;
  const char* trust_lbl = sess.camera_trust == CameraTrust::VerifiedStock   ? "CAMERA: VERIFIED STOCK"
                        : sess.camera_trust == CameraTrust::VerifiedPatched ? "CAMERA: VERIFIED PATCHED"
                                                                            : "CAMERA: UNKNOWN (BLOCKED)";

  BeginCard("##dev_header", {0, 0}, sess.camera_trust == CameraTrust::Unknown);
  Badge(trust_lbl, trust_col);
  ImGui::SameLine(0, 8 * sc);
  Badge(sess.tier == EvidenceTier::Physical ? "PHYSICAL BENCH" : "SIMULATED (NOT PHYSICAL PROOF)",
        sess.tier == EvidenceTier::Physical ? col::Ok : col::Warn);
  ImGui::SameLine(0, 10 * sc);
  ImGui::AlignTextToFramePadding();
  ImGui::PushFont(fonts().mono, size::Small);
  TextSmallDim("Plan v%s   %s", test_plan_.plan_version.c_str(), sess.session_id.c_str());
  ImGui::PopFont();

  if (!sess.trust_note.empty()) {
    VSpace(2);
    TextSmallWrappedDim("%s", sess.trust_note.c_str());
  }

  VSpace(6);
  if (sess.camera_trust == CameraTrust::Unknown) {
    if (PrimaryButton("Run Recovery & Verify Stock", {0, 0}, !b && cam_connected_,
                      cam_connected_ ? "Busy" : "Connect camera first")) {
      dev_run_camera_op("Recovering camera & verifying stock", [](Camera& cam, TestSession& s) {
        return s.run_recovery(cam);
      });
    }
    ImGui::SameLine(0, 8 * sc);
  } else {
    if (SecondaryButton("Verify Stock Baseline", {0, 0}, !b && cam_connected_,
                        cam_connected_ ? "Busy" : "Connect camera first")) {
      dev_run_camera_op("Verifying stock baseline", [](Camera& cam, TestSession& s) {
        return s.verify_stock_baseline(cam, nullptr);
      });
    }
    ImGui::SameLine(0, 8 * sc);
  }
  if (SecondaryButton("New Session", {0, 0}, !b)) {
    BenchConditions cond = sess.conditions;
    cond.studio_version = LB_VERSION;
    cond.bulb_sha256 = build_.exists ? build_.sha256 : "";
    EvidenceTier tier = settings_.demo_mode ? EvidenceTier::Simulated : EvidenceTier::Physical;
    test_session_ = TestSession::create_new(test_plan_, cond, tier);
    (void)test_session_->save();
    dev_saved_sessions_ = TestSession::list_saved_sessions();
  }
  ImGui::SameLine(0, 8 * sc);
  if (SecondaryButton("Export Report JSON...", {0, 0}, !b)) {
    folder_picked([](App& a, std::string out_dir) {
      if (!a.test_session_ || out_dir.empty()) return;
      fs::path out_file = fs::path(out_dir) / (a.test_session_->session_id + "-report.json");
      auto st = a.test_session_->export_report(a.test_plan_, out_file);
      if (st) {
        a.dev_last_report_ = out_file;
        log_ok("Exported bench test report to " + out_file.string());
      } else {
        log_error("Report export failed: " + st.error());
      }
    });
  }
  if (!dev_saved_sessions_.empty() && dev_saved_sessions_.size() > 1) {
    ImGui::SameLine(0, 8 * sc);
    ImGui::SetNextItemWidth(175 * sc);
    if (ImGui::BeginCombo("##resume_sess", "Resume saved...")) {
      for (const auto& sp : dev_saved_sessions_) {
        std::string nm = sp.stem().string();
        bool cur = (sp == sess.session_file);
        if (ImGui::Selectable(nm.c_str(), cur)) {
          if (auto loaded = TestSession::load(sp)) {
            test_session_ = std::move(*loaded);
            copy_str(dev_card_buf_, sizeof dev_card_buf_, test_session_->conditions.card_model);
            copy_str(dev_fs_buf_, sizeof dev_fs_buf_, test_session_->conditions.media_fs);
            copy_str(dev_temp_buf_, sizeof dev_temp_buf_, test_session_->conditions.ambient_c);
            copy_str(dev_notes_buf_, sizeof dev_notes_buf_, test_session_->conditions.notes);
          }
        }
      }
      ImGui::EndCombo();
    }
  }
  if (!dev_last_report_.empty()) {
    VSpace(4);
    TextColored(col::Ok, "Exported report: %s", dev_last_report_.filename().string().c_str());
    ImGui::SameLine(0, 8 * sc);
    if (LinkButton("Copy path")) copy_text(dev_last_report_.string(), "report path");
  }

  // Collapsible bench conditions (card model, media FS, ambient temp, notes)
  VSpace(4);
  if (ImGui::TreeNode("Bench Conditions & Build Info")) {
    bool cond_changed = false;
    ImGui::SetNextItemWidth(220 * sc);
    cond_changed |= ImGui::InputText("Card / SSD model", dev_card_buf_, sizeof dev_card_buf_);
    ImGui::SameLine(0, 12 * sc);
    ImGui::SetNextItemWidth(90 * sc);
    cond_changed |= ImGui::InputText("FS", dev_fs_buf_, sizeof dev_fs_buf_);
    ImGui::SameLine(0, 12 * sc);
    ImGui::SetNextItemWidth(80 * sc);
    cond_changed |= ImGui::InputText("Ambient", dev_temp_buf_, sizeof dev_temp_buf_);
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    cond_changed |= ImGui::InputText("Bench notes", dev_notes_buf_, sizeof dev_notes_buf_);
    if (cond_changed) {
      sess.conditions.card_model = dev_card_buf_;
      sess.conditions.media_fs = dev_fs_buf_;
      sess.conditions.ambient_c = dev_temp_buf_;
      sess.conditions.notes = dev_notes_buf_;
      (void)sess.save();
    }
    ImGui::PushFont(fonts().mono, size::Small);
    TextSmallDim("Studio %s   BULB %.12s   Camera %s %s",
                 sess.conditions.studio_version.c_str(),
                 sess.conditions.bulb_sha256.empty() ? "(none)" : sess.conditions.bulb_sha256.c_str(),
                 sess.conditions.camera_model.empty() ? "(unverified)" : sess.conditions.camera_model.c_str(),
                 sess.conditions.camera_fw.c_str());
    ImGui::PopFont();
    ImGui::TreePop();
  }
  EndCard();
  VSpace(8);

  // =========================================================================
  // 2. SUMMARY COUNTERS & FILTERS
  // =========================================================================
  int n_pass = 0, n_fail = 0, n_blocked = 0, n_not_run = 0;
  std::vector<const TestCaseDef*> filtered;
  auto groups = test_plan_.setup_groups();

  for (const auto& c : test_plan_.cases) {
    CaseOutcome eff = sess.effective_outcome(c);
    if (eff == CaseOutcome::Pass) ++n_pass;
    else if (eff == CaseOutcome::Fail) ++n_fail;
    else if (eff == CaseOutcome::Blocked) ++n_blocked;
    else ++n_not_run;

    if (dev_kind_filter_ > 0 && static_cast<int>(c.kind) != (dev_kind_filter_ - 1)) continue;
    if (dev_group_filter_ > 0 && dev_group_filter_ <= static_cast<int>(groups.size()) &&
        c.setup_group != groups[static_cast<size_t>(dev_group_filter_ - 1)]) continue;
    filtered.push_back(&c);
  }

  ImGui::PushFont(fonts().mono, size::Small);
  TextColored(col::Ok, "Pass %d", n_pass);
  ImGui::SameLine(0, 14 * sc);
  TextColored(n_fail ? col::Bad : col::TextDim, "Fail %d", n_fail);
  ImGui::SameLine(0, 14 * sc);
  TextColored(n_blocked ? col::Warn : col::TextDim, "Blocked %d", n_blocked);
  ImGui::SameLine(0, 14 * sc);
  TextDim("Not run %d   (showing %zu / %zu)", n_not_run, filtered.size(), test_plan_.cases.size());
  ImGui::PopFont();
  VSpace(4);

  static const char* kKindOpts[] = {"All kinds", "Patch effect", "Interactions", "Recording workflow", "Failure & recovery"};
  ImGui::SetNextItemWidth(170 * sc);
  ImGui::Combo("##dev_kind", &dev_kind_filter_, kKindOpts, 5);
  ImGui::SameLine(0, 8 * sc);
  ImGui::SetNextItemWidth(190 * sc);
  const char* cur_grp = (dev_group_filter_ == 0 || dev_group_filter_ > static_cast<int>(groups.size()))
                            ? "All setups"
                            : groups[static_cast<size_t>(dev_group_filter_ - 1)].c_str();
  if (ImGui::BeginCombo("##dev_grp", cur_grp)) {
    if (ImGui::Selectable("All setups", dev_group_filter_ == 0)) dev_group_filter_ = 0;
    for (size_t i = 0; i < groups.size(); ++i) {
      bool sel = (dev_group_filter_ == static_cast<int>(i + 1));
      if (ImGui::Selectable(groups[i].c_str(), sel)) dev_group_filter_ = static_cast<int>(i + 1);
    }
    ImGui::EndCombo();
  }
  VSpace(6);

  // =========================================================================
  // 3. TWO-COLUMN WORKSPACE: CASE QUEUE (LEFT) + GUIDED CASE RUNNER (RIGHT)
  // =========================================================================
  const TestCaseDef* active = test_plan_.find(sess.active_case_id);
  if (!active && !filtered.empty()) {
    active = filtered.front();
    sess.active_case_id = active->id;
  }

  if (ImGui::BeginTable("##dev_split", narrow_ ? 1 : 2, ImGuiTableFlags_SizingStretchProp)) {
    if (!narrow_) {
      ImGui::TableSetupColumn("queue", ImGuiTableColumnFlags_WidthStretch, 0.92f);
      ImGui::TableSetupColumn("runner", ImGuiTableColumnFlags_WidthStretch, 1.38f);
    }
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);

    SectionLabel("TEST QUEUE");
    BeginCard("##dev_queue", {0, narrow_ ? 240 * sc : 540 * sc});
    if (ImGui::BeginChild("##q_scroll", {0, 0}, ImGuiChildFlags_None)) {
      for (const TestCaseDef* cp : filtered) {
        CaseOutcome eff = sess.effective_outcome(*cp);
        bool is_sel = (active && active->id == cp->id);
        ImGui::PushID(cp->id.c_str());
        ImGui::PushFont(fonts().mono, size::Small);
        ImGui::PushStyleColor(ImGuiCol_Text, outcome_color(eff));
        ImGui::Text("[%s]", outcome_tag(eff));
        ImGui::PopStyleColor();
        ImGui::PopFont();
        ImGui::SameLine(0, 6 * sc);
        ImGui::PushFont(is_sel ? fonts().bold : fonts().body, size::Small);
        if (ImGui::Selectable(cp->title.c_str(), is_sel)) {
          sess.active_case_id = cp->id;
          const auto* st = sess.find_state(cp->id);
          copy_str(dev_case_notes_buf_, sizeof dev_case_notes_buf_, st ? st->manual_notes : "");
          copy_str(dev_fail_buf_, sizeof dev_fail_buf_, st ? st->fail_reason : "");
          (void)sess.save();
          active = cp;
        }
        ImGui::PopFont();
        ImGui::PopID();
      }
    }
    ImGui::EndChild();
    EndCard();

    if (!narrow_) ImGui::TableSetColumnIndex(1);
    else { ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); VSpace(8); }

    SectionLabel("ACTIVE CASE");
    BeginCard("##dev_runner", {0, 0});
    if (!active) {
      TextWrappedDim("Select a case from the queue.");
    } else {
      const TestCaseDef& c = *active;
      auto& cs = sess.state_for(c);
      std::string why_blocked;
      CaseOutcome eff = sess.effective_outcome(c, &why_blocked);

      Title(c.title.c_str());
      Badge(outcome_tag(eff), outcome_color(eff));
      ImGui::SameLine(0, 8 * sc);
      ImGui::AlignTextToFramePadding();
      ImGui::PushFont(fonts().mono, size::Small);
      TextSmallDim("%s   %s   %s%s", c.id.c_str(), to_string(c.kind), c.setup_group.c_str(),
                   c.preserves_order ? "   [ORDER FIXED]" : "");
      ImGui::PopFont();

      if (!c.claim_boundary.empty()) {
        VSpace(2);
        TextSmallWrappedDim("Claim boundary: %s", c.claim_boundary.c_str());
      }
      if (!c.known_stock_impact.empty()) {
        TextColored(col::Warn, "Stock impact: %s", c.known_stock_impact.c_str());
      }
      if (eff == CaseOutcome::Blocked && !why_blocked.empty()) {
        VSpace(2);
        TextColored(col::Warn, "Blocked: %s", why_blocked.c_str());
      }
      if (!cs.fail_reason.empty()) {
        VSpace(2);
        TextColored(col::Bad, "Failure: %s", cs.fail_reason.c_str());
      }

      // Ordered Steps
      VSpace(6);
      SectionLabel("STEPS");
      for (size_t i = 0; i < c.steps.size(); ++i) {
        auto it = test_plan_.step_templates.find(c.steps[i]);
        const char* tag = (it != test_plan_.step_templates.end() && it->second.automated) ? "AUTO" : "TESTER";
        const char* lbl = (it != test_plan_.step_templates.end()) ? it->second.label.c_str() : c.steps[i].c_str();
        ImGui::PushFont(fonts().mono, size::Small);
        TextSmallDim("%zu. [%s]", i + 1, tag);
        ImGui::PopFont();
        ImGui::SameLine(0, 6 * sc);
        TextSmallWrappedDim("%s", lbl);
      }

      // Production Camera Actions
      VSpace(8);
      SectionLabel("PRODUCTION CAMERA ACTIONS");
      const bool can_cam = !b && cam_connected_;
      const char* cam_why = b ? "Busy" : (!cam_connected_ ? "Connect camera first" : nullptr);

      if (SecondaryButton("1. Stock Baseline", {0, 0}, can_cam, cam_why)) {
        dev_run_camera_op("Verify stock baseline (" + c.id + ")", [c](Camera& cam, TestSession& s) {
          return s.verify_stock_baseline(cam, &c);
        });
      }
      ImGui::SameLine(0, 6 * sc);
      const bool can_apply = can_cam && sess.camera_trust != CameraTrust::Unknown;
      const char* apply_why = !can_cam ? cam_why : (sess.camera_trust == CameraTrust::Unknown ? "Camera state unknown — run Recovery first" : nullptr);
      if (PrimaryButton("2. Apply & Verify", {0, 0}, can_apply, apply_why)) {
        dev_run_camera_op("Apply & verify (" + c.id + ")", [c](Camera& cam, TestSession& s) {
          return s.apply_case(cam, c);
        });
      }
      ImGui::SameLine(0, 6 * sc);
      if (SecondaryButton("3. Re-Read", {0, 0}, can_cam, cam_why)) {
        dev_run_camera_op("Read back (" + c.id + ")", [c](Camera& cam, TestSession& s) {
          return s.readback_verify(cam, c);
        });
      }
      ImGui::SameLine(0, 6 * sc);
      if (SecondaryButton("4. Restore Stock", {0, 0}, can_cam, cam_why)) {
        dev_run_camera_op("Restore stock (" + c.id + ")", [c](Camera& cam, TestSession& s) {
          return s.restore_stock(cam, &c);
        });
      }

      VSpace(4);
      ImGui::PushFont(fonts().mono, size::Small);
      TextSmallDim("Baseline:%s   Applied:%s   Readback:%s   Restored:%s",
                   cs.baseline_verified ? "OK" : "-",
                   cs.applied_ok ? "OK" : "-",
                   cs.readback_verified ? "OK" : "-",
                   cs.restored_verified ? "OK" : "-");
      ImGui::PopFont();

      // Clip Verification Evidence
      VSpace(8);
      SectionLabel("CLIP EVIDENCE (FFPROBE / FFMPEG)");
      ImGui::Checkbox("Full ffmpeg decode (required for promotion)", &dev_full_decode_);
      if (SecondaryButton("Attach & Verify Clip...", {0, 0}, !b)) {
        bool do_full = dev_full_decode_;
        TestCaseDef c_copy = c;
        show_dialog(false, [c_copy, do_full](App& a, std::string picked) {
          if (picked.empty() || !a.test_session_) return;
          TestSession snap = *a.test_session_;
          a.jobs_.submit(
              "Verifying clip (" + c_copy.id + ")",
              [&a, snap, c_copy, p = fs::path(picked), do_full](JobContext& ctx) mutable -> Status {
                ctx.progress("Hashing SHA-256 & running ffprobe...", -1.f);
                auto res = snap.attach_and_verify_clip(c_copy, p, do_full);
                if (!res) return err(res.error());
                ctx.post([&a, snap = std::move(snap)]() mutable {
                  a.test_session_ = std::move(snap);
                });
                return {};
              },
              false, false);
        });
      }
      if (cs.clips.empty()) {
        TextSmallDim(c.clip_required ? "No clip attached yet (required to pass)." : "No clip attached (optional for this case).");
      } else {
        for (const auto& cl : cs.clips) {
          ImU32 cl_col = (cl.probe_ok && cl.failed_checks.empty() && (!cl.full_decode_ran || cl.full_decode_ok))
                             ? col::Ok
                             : col::Bad;
          ImGui::PushFont(fonts().mono, size::Small);
          TextColored(cl_col, "%s  %ux%u  %.2ffps  %.1fs  %.1fMbps  %s",
                      cl.filename.c_str(), cl.width, cl.height, cl.fps, cl.duration_s, cl.bitrate_mbps, cl.codec.c_str());
          TextSmallDim("  sha256 %.16s...  decode:%s",
                       cl.sha256.c_str(),
                       cl.full_decode_ran ? (cl.full_decode_ok ? "OK" : "FAIL") : "not run");
          if (!cl.failed_checks.empty()) {
            std::string fmsg;
            for (const auto& fc : cl.failed_checks) { if (!fmsg.empty()) fmsg += ", "; fmsg += fc; }
            TextColored(col::Bad, "  Failed checks: %s", fmsg.c_str());
          }
          ImGui::PopFont();
        }
      }

      // Separate Manual Observations
      VSpace(8);
      SectionLabel("MANUAL OBSERVATIONS (RECORDED SEPARATELY)");
      for (const auto& mname : c.required_manual_checks) {
        ManualCheckVal mv = cs.manual_checks.count(mname) ? cs.manual_checks[mname] : ManualCheckVal::NotRun;
        ImGui::PushID(mname.c_str());
        ImGui::AlignTextToFramePadding();
        TextSmallDim("%-22s", mname.c_str());
        ImGui::SameLine(0, 8 * sc);
        auto mbtn = [&](const char* lbl, ManualCheckVal target, ImU32 active_col) {
          bool on = (mv == target);
          if (on) ImGui::PushStyleColor(ImGuiCol_Button, (active_col & 0x00FFFFFF) | (90u << 24));
          if (ImGui::SmallButton(lbl)) sess.set_manual_check(c, mname, target);
          if (on) ImGui::PopStyleColor();
        };
        mbtn("Pass", ManualCheckVal::Pass, col::Ok);
        ImGui::SameLine(0, 4 * sc);
        mbtn("Fail", ManualCheckVal::Fail, col::Bad);
        ImGui::SameLine(0, 4 * sc);
        mbtn("Not run", ManualCheckVal::NotRun, col::TextDim);
        ImGui::PopID();
      }
      ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
      if (ImGui::InputTextWithHint("##man_notes", "Manual observation notes (geometry, artifacts, sync)...",
                                   dev_case_notes_buf_, sizeof dev_case_notes_buf_)) {
        cs.manual_notes = dev_case_notes_buf_;
        (void)sess.save();
      }

      // Verdict Controls (strictly gated by missing-evidence check!)
      VSpace(8);
      SectionLabel("CASE VERDICT");
      std::string why_not;
      bool pass_ok = sess.can_mark_pass(c, dev_full_decode_, &why_not);
      if (PrimaryButton("Mark Pass", {0, 0}, pass_ok, why_not.c_str())) {
        (void)sess.mark_pass(c, dev_full_decode_);
      }
      ImGui::SameLine(0, 8 * sc);
      if (DangerButton("Mark Fail", {0, 0}, true)) {
        std::string r = dev_fail_buf_[0] ? std::string(dev_fail_buf_) : std::string("Failed on bench");
        sess.mark_fail(c, r);
      }
      ImGui::SameLine(0, 8 * sc);
      if (SecondaryButton("Mark Blocked", {0, 0}, true)) {
        std::string r = dev_fail_buf_[0] ? std::string(dev_fail_buf_) : std::string("Blocked by setup/prerequisite");
        sess.mark_blocked(c, r);
      }
      ImGui::SameLine(0, 8 * sc);
      if (SecondaryButton("Next Case ->", {0, 0}, !filtered.empty())) {
        for (size_t i = 0; i < filtered.size(); ++i) {
          if (filtered[i]->id == c.id && i + 1 < filtered.size()) {
            sess.active_case_id = filtered[i + 1]->id;
            const auto* nst = sess.find_state(sess.active_case_id);
            copy_str(dev_case_notes_buf_, sizeof dev_case_notes_buf_, nst ? nst->manual_notes : "");
            copy_str(dev_fail_buf_, sizeof dev_fail_buf_, nst ? nst->fail_reason : "");
            (void)sess.save();
            break;
          }
        }
      }
      if (!pass_ok) {
        TextSmallWrappedDim("Cannot mark Pass yet: %s", why_not.c_str());
      }
      ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
      ImGui::InputTextWithHint("##fail_reason", "Fail / Blocked reason (optional)...",
                               dev_fail_buf_, sizeof dev_fail_buf_);
    }
    EndCard();

    ImGui::EndTable();
  }
}

}  // namespace lb::ui

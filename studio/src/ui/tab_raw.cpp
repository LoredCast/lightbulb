// Dedicated RAW Video tab: cinema monitor player, compact scrollable clip library,
// scientific telemetry & pacing plot, DaVinci Resolve CinemaDNG 1.4 export, and
// compact 64 MiB SD endurance readiness panel.
#include "ui/app.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "imgui.h"
#include "ui/theme.h"
#include "ui/widgets.h"

namespace lb::ui {

namespace fs = std::filesystem;

namespace {

// Minimal GL texture uploader via SDL_GL_GetProcAddress (Desktop GL & GLES3 safe).
constexpr unsigned kGlTexture2D    = 0x0DE1;
constexpr unsigned kGlRgba         = 0x1908;
constexpr unsigned kGlUnsignedByte = 0x1401;
constexpr unsigned kGlLinear       = 0x2601;
constexpr unsigned kGlClampToEdge  = 0x812F;
constexpr unsigned kGlTexMinFilter = 0x2801;
constexpr unsigned kGlTexMagFilter = 0x2800;
constexpr unsigned kGlTexWrapS     = 0x2802;
constexpr unsigned kGlTexWrapT     = 0x2803;
constexpr unsigned kGlUnpackAlign  = 0x0CF5;

struct GlTexApi {
  using GenTexFn     = void (*)(int, unsigned*);
  using DelTexFn     = void (*)(int, const unsigned*);
  using BindTexFn    = void (*)(unsigned, unsigned);
  using TexParamFn   = void (*)(unsigned, unsigned, int);
  using PixelStoreFn = void (*)(unsigned, int);
  using TexImg2DFn   = void (*)(unsigned, int, int, int, int, int, unsigned, unsigned, const void*);
  using TexSub2DFn   = void (*)(unsigned, int, int, int, int, int, unsigned, unsigned, const void*);

  GenTexFn gen_tex = nullptr;
  DelTexFn del_tex = nullptr;
  BindTexFn bind_tex = nullptr;
  TexParamFn tex_param = nullptr;
  PixelStoreFn pixel_store = nullptr;
  TexImg2DFn tex_img2d = nullptr;
  TexSub2DFn tex_sub2d = nullptr;

  bool ready() const {
    return gen_tex && del_tex && bind_tex && tex_param && pixel_store && tex_img2d && tex_sub2d;
  }
};

const GlTexApi& gl_api() {
  static GlTexApi api = [] {
    GlTexApi a;
    a.gen_tex     = reinterpret_cast<GlTexApi::GenTexFn>(SDL_GL_GetProcAddress("glGenTextures"));
    a.del_tex     = reinterpret_cast<GlTexApi::DelTexFn>(SDL_GL_GetProcAddress("glDeleteTextures"));
    a.bind_tex    = reinterpret_cast<GlTexApi::BindTexFn>(SDL_GL_GetProcAddress("glBindTexture"));
    a.tex_param   = reinterpret_cast<GlTexApi::TexParamFn>(SDL_GL_GetProcAddress("glTexParameteri"));
    a.pixel_store = reinterpret_cast<GlTexApi::PixelStoreFn>(SDL_GL_GetProcAddress("glPixelStorei"));
    a.tex_img2d   = reinterpret_cast<GlTexApi::TexImg2DFn>(SDL_GL_GetProcAddress("glTexImage2D"));
    a.tex_sub2d   = reinterpret_cast<GlTexApi::TexSub2DFn>(SDL_GL_GetProcAddress("glTexSubImage2D"));
    return a;
  }();
  return api;
}

void upload_rgba_texture(unsigned& tex, uint32_t& tex_w, uint32_t& tex_h, const RawPreviewImage& img) {
  const auto& gl = gl_api();
  if (!gl.ready() || img.width == 0 || img.height == 0 || img.rgba.empty()) return;
  if (tex == 0) {
    gl.gen_tex(1, &tex);
    gl.bind_tex(kGlTexture2D, tex);
    gl.tex_param(kGlTexture2D, kGlTexMinFilter, static_cast<int>(kGlLinear));
    gl.tex_param(kGlTexture2D, kGlTexMagFilter, static_cast<int>(kGlLinear));
    gl.tex_param(kGlTexture2D, kGlTexWrapS, static_cast<int>(kGlClampToEdge));
    gl.tex_param(kGlTexture2D, kGlTexWrapT, static_cast<int>(kGlClampToEdge));
  } else {
    gl.bind_tex(kGlTexture2D, tex);
  }
  gl.pixel_store(kGlUnpackAlign, 1);
  if (tex_w != img.width || tex_h != img.height) {
    gl.tex_img2d(kGlTexture2D, 0, static_cast<int>(kGlRgba),
                 static_cast<int>(img.width), static_cast<int>(img.height),
                 0, kGlRgba, kGlUnsignedByte, img.rgba.data());
    tex_w = img.width;
    tex_h = img.height;
  } else {
    gl.tex_sub2d(kGlTexture2D, 0, 0, 0,
                 static_cast<int>(img.width), static_cast<int>(img.height),
                 kGlRgba, kGlUnsignedByte, img.rgba.data());
  }
  gl.bind_tex(kGlTexture2D, 0);
}

std::string fmt_size(uint64_t bytes) {
  char buf[32];
  if (bytes >= 1000000000ULL) std::snprintf(buf, sizeof buf, "%.2f GB", static_cast<double>(bytes) / 1e9);
  else std::snprintf(buf, sizeof buf, "%.1f MB", static_cast<double>(bytes) / 1e6);
  return buf;
}

std::pair<int32_t, int32_t> export_fps_preset(int idx) {
  switch (idx) {
    case 1: return {24000, 1001};
    case 2: return {24, 1};
    case 3: return {25, 1};
    case 4: return {30000, 1001};
    case 5: return {30, 1};
    default: return {0, 1};
  }
}

void draw_hairline() {
  auto* dl = ImGui::GetWindowDrawList();
  ImVec2 p = ImGui::GetCursorScreenPos();
  float w = ImGui::GetContentRegionAvail().x;
  dl->AddLine(p, {p.x + w, p.y}, col::Line, 1.0f);
  ImGui::Dummy({0, 4});
}

// Flat segmented NLE strip helper (crisp 3px corners, 1px hairline dividers — ZERO pills!)
struct FlatStripCell {
  const char* label;
  float width;
  bool accent;
  const char* tip;
};

int draw_flat_strip(const char* id, const FlatStripCell* cells, int count, float h, float sc) {
  ImGui::PushID(id);
  float total_w = 0.0f;
  for (int i = 0; i < count; ++i) total_w += cells[i].width;
  ImVec2 p = ImGui::GetCursorScreenPos();
  auto* dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(p, {p.x + total_w, p.y + h}, IM_COL32(16, 16, 16, 255), 3 * sc);

  int clicked = -1;
  float x = p.x;
  ImGui::PushFont(fonts().mono, size::Small);
  for (int i = 0; i < count; ++i) {
    float cw = cells[i].width;
    ImGui::SetCursorScreenPos({x, p.y});
    ImGui::PushID(i);
    bool hit = ImGui::InvisibleButton("##c", {cw, h});
    bool hov = ImGui::IsItemHovered();
    bool act = ImGui::IsItemActive();
    if (hov && cells[i].tip) Tooltip("%s", cells[i].tip);
    ImGui::PopID();

    if (cells[i].accent) {
      dl->AddRectFilled({x + 1, p.y + 1}, {x + cw - 1, p.y + h - 1},
                        hov ? col::AccentHover : col::Accent, 2 * sc);
    } else if (act) {
      dl->AddRectFilled({x + 1, p.y + 1}, {x + cw - 1, p.y + h - 1}, IM_COL32(48, 48, 48, 255), 2 * sc);
    } else if (hov) {
      dl->AddRectFilled({x + 1, p.y + 1}, {x + cw - 1, p.y + h - 1}, IM_COL32(32, 32, 32, 255), 2 * sc);
    }
    if (i > 0) {
      dl->AddLine({x, p.y + 3 * sc}, {x, p.y + h - 3 * sc}, IM_COL32(44, 44, 44, 255), 1.0f);
    }
    ImVec2 ts = ImGui::CalcTextSize(cells[i].label);
    ImU32 fg = cells[i].accent ? col::Black : (hov ? col::Text : IM_COL32(210, 210, 210, 255));
    dl->AddText({x + (cw - ts.x) * 0.5f, p.y + (h - ts.y) * 0.5f}, fg, cells[i].label);
    if (hit) clicked = i;
    x += cw;
  }
  ImGui::PopFont();

  dl->AddRect(p, {p.x + total_w, p.y + h}, IM_COL32(48, 48, 48, 255), 3 * sc, 0, 1.0f);
  ImGui::SetCursorScreenPos(p);
  ImGui::Dummy({total_w, h});
  ImGui::PopID();
  return clicked;
}

// Custom cinema timeline scrubber with shaded In-Out trim region and crisp playhead.
bool draw_timeline_scrubber(const char* id, int* frame, int max_frame, int trim_in, int trim_out, float sc) {
  float w = ImGui::GetContentRegionAvail().x;
  float h = 22 * sc;
  ImVec2 p = ImGui::GetCursorScreenPos();
  ImGui::InvisibleButton(id, {w, h});
  bool changed = false;
  if ((ImGui::IsItemActive() || ImGui::IsItemClicked()) && max_frame > 0) {
    float mx = ImGui::GetIO().MousePos.x;
    float t = std::clamp((mx - p.x) / std::max(1.0f, w), 0.0f, 1.0f);
    int nf = static_cast<int>(std::lround(t * static_cast<float>(max_frame)));
    if (nf != *frame) {
      *frame = nf;
      changed = true;
    }
  }

  auto* dl = ImGui::GetWindowDrawList();
  float cy = p.y + h * 0.5f;
  float track_h = 4 * sc;
  float y0 = cy - track_h * 0.5f;
  float y1 = cy + track_h * 0.5f;
  dl->AddRectFilled({p.x, y0}, {p.x + w, y1}, IM_COL32(36, 36, 36, 255), 2 * sc);

  if (max_frame > 0) {
    float inv = 1.0f / static_cast<float>(max_frame);
    float x_in  = p.x + w * (static_cast<float>(trim_in) * inv);
    float x_out = p.x + w * (static_cast<float>(trim_out) * inv);
    float x_cur = p.x + w * (static_cast<float>(*frame) * inv);

    // Active In-Out trim span
    dl->AddRectFilled({x_in, y0 - 1 * sc}, {std::max(x_in + 2 * sc, x_out), y1 + 1 * sc},
                      accent_alpha(115), 2 * sc);
    // In/Out vertical ticks
    dl->AddLine({x_in, p.y + 3 * sc}, {x_in, p.y + h - 3 * sc}, col::Accent, 1.5f * sc);
    dl->AddLine({x_out, p.y + 3 * sc}, {x_out, p.y + h - 3 * sc}, col::Accent, 1.5f * sc);
    // Playhead needle & knob
    dl->AddLine({x_cur, p.y + 1 * sc}, {x_cur, p.y + h - 1 * sc}, col::Text, 1.5f * sc);
    dl->AddCircleFilled({x_cur, cy}, 5.0f * sc, col::Text);
  }
  return changed;
}

// Scientific-style monochrome luma histogram drawn directly via ImDrawList.
void draw_luma_histogram(const std::vector<float>& hist, float clipped_pct, float width, float height, float sc) {
  ImVec2 p = ImGui::GetCursorScreenPos();
  ImGui::Dummy({width, height});
  auto* dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(p, {p.x + width, p.y + height}, IM_COL32(8, 8, 8, 255), 2 * sc);
  dl->AddRect(p, {p.x + width, p.y + height}, col::Line, 2 * sc);
  if (hist.empty()) return;

  float mx = 1.0f;
  for (float v : hist) mx = std::max(mx, v);
  int n = static_cast<int>(hist.size());
  float bw = (width - 4 * sc) / static_cast<float>(n);
  for (int i = 0; i < n; ++i) {
    // Log-compressed height so shadows & highlights both read clearly
    float norm = std::log1p(hist[i]) / std::log1p(mx);
    float bh = norm * (height - 6 * sc);
    float x0 = p.x + 2 * sc + i * bw;
    float x1 = x0 + std::max(1.0f, bw - 0.5f);
    ImU32 c = (i >= n - 2 && clipped_pct > 0.2f) ? col::Warn : IM_COL32(185, 185, 185, 220);
    dl->AddRectFilled({x0, p.y + height - 2 * sc - bh}, {x1, p.y + height - 2 * sc}, c);
  }
  char cap[32];
  std::snprintf(cap, sizeof cap, "Clip %.2f%%", clipped_pct);
  ImGui::PushFont(fonts().mono, size::Small * 0.85f);
  ImVec2 ts = ImGui::CalcTextSize(cap);
  dl->AddText({p.x + width - ts.x - 5 * sc, p.y + 3 * sc},
              clipped_pct > 0.5f ? col::Warn : col::TextDim, cap);
  ImGui::PopFont();
}

// Scientific-journal frame interval (dt, ms) figure with 24.0 fps (41.7 ms) reference rule.
void draw_pacing_figure(const std::vector<float>& dts, float width, float height, float sc) {
  ImVec2 p = ImGui::GetCursorScreenPos();
  ImGui::Dummy({width, height});
  auto* dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(p, {p.x + width, p.y + height}, IM_COL32(7, 7, 7, 255), 2 * sc);
  dl->AddRect(p, {p.x + width, p.y + height}, col::Line, 2 * sc);
  if (dts.empty()) return;

  float dmin = dts[0], dmax = dts[0], dsum = 0.0f;
  for (float v : dts) { dmin = std::min(dmin, v); dmax = std::max(dmax, v); dsum += v; }
  float davg = dsum / static_cast<float>(dts.size());
  float ymax = std::max(52.0f, dmax * 1.18f);

  float pad_l = 42 * sc, pad_r = 8 * sc, pad_t = 16 * sc, pad_b = 8 * sc;
  float gx0 = p.x + pad_l, gx1 = p.x + width - pad_r;
  float gy0 = p.y + pad_t, gy1 = p.y + height - pad_b;
  float gw = std::max(1.0f, gx1 - gx0), gh = std::max(1.0f, gy1 - gy0);

  auto y_of = [&](float ms) { return gy1 - std::clamp(ms / ymax, 0.0f, 1.0f) * gh; };

  // Reference line: 41.67 ms (24.0 fps)
  float y24 = y_of(41.67f);
  for (float x = gx0; x < gx1; x += 8 * sc) {
    dl->AddLine({x, y24}, {std::min(x + 4 * sc, gx1), y24}, IM_COL32(61, 220, 132, 130), 1.0f);
  }
  ImGui::PushFont(fonts().mono, size::Small * 0.85f);
  dl->AddText({p.x + 4 * sc, y24 - 6 * sc}, IM_COL32(61, 220, 132, 190), "24p");
  char ytop[16];
  std::snprintf(ytop, sizeof ytop, "%.0fms", ymax);
  dl->AddText({p.x + 4 * sc, gy0 - 4 * sc}, col::TextFaint, ytop);

  char hdr[96];
  std::snprintf(hdr, sizeof hdr, "Frame Interval dt (ms)  |  min %.1f  mean %.1f  max %.1f  (dashed = 41.7 ms / 24p)",
                dmin, davg, dmax);
  dl->AddText({gx0, p.y + 2 * sc}, col::TextDim, hdr);
  ImGui::PopFont();

  // Polyline
  int n = static_cast<int>(dts.size());
  for (int i = 1; i < n; ++i) {
    float x0 = gx0 + gw * (static_cast<float>(i - 1) / static_cast<float>(std::max(1, n - 1)));
    float x1 = gx0 + gw * (static_cast<float>(i) / static_cast<float>(std::max(1, n - 1)));
    dl->AddLine({x0, y_of(dts[i - 1])}, {x1, y_of(dts[i])}, col::Accent, 1.4f * sc);
  }
}

}  // namespace

void draw_compact_sd_panel(const SdBenchReport& sb, float sc, bool narrow, const char* card_id) {
  SectionLabel("SD CARD SPEED & 64M ENDURANCE");
  BeginCard(card_id);

  ImU32 gcol = (sb.grade == SdCardGrade::ExcellentV90 || sb.grade == SdCardGrade::GreatV60 ||
                sb.grade == SdCardGrade::GoodV30) ? col::Ok
             : (sb.grade == SdCardGrade::FairBasic ? col::Warn : col::Bad);

  // Single aligned summary header line (no bulky pills)
  ImGui::PushFont(fonts().mono, size::Body);
  TextColored(gcol, "%.1f MB/s", sb.best_mbps);
  ImGui::PopFont();
  ImGui::SameLine(0, 10 * sc);
  ImGui::PushFont(fonts().bold, size::Body);
  ImGui::TextUnformatted(sb.grade_badge.c_str());
  ImGui::PopFont();
  ImGui::SameLine(0, 12 * sc);
  if (sb.has_64m_endurance) {
    TextSmallDim("64M avg %.1f  ·  post-SLC %.1f  ·  min %.1f MB/s (%u ms)%s",
                 sb.sustained_64m_mbps, sb.sustained_tail_mbps,
                 sb.sustained_min_chunk_mbps, static_cast<unsigned>(sb.sustained_max_ms),
                 sb.slc_drop_detected ? "  [SLC drop]" : "");
  } else {
    TextSmallDim("16M sweep @ %u KiB  ·  max chunk %u ms",
                 static_cast<unsigned>(sb.best_chunk_kib), static_cast<unsigned>(sb.max_stall_ms));
  }
  VSpace(4);
  draw_hairline();

  int cols = narrow ? 1 : 2;
  if (ImGui::BeginTable("##sd_split", cols, ImGuiTableFlags_SizingStretchSame)) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    // Compact chunk-size throughput bars
    if (!sb.sweeps.empty()) {
      ImGui::PushFont(fonts().mono, size::Small);
      float bw = std::max(80 * sc, ImGui::GetContentRegionAvail().x - 125 * sc);
      for (const auto& sw : sb.sweeps) {
        ImGui::AlignTextToFramePadding();
        TextSmallDim("%-4s", sw.label.c_str());
        ImGui::SameLine(40 * sc);
        float frac = static_cast<float>(std::min(1.0, sw.mbps / 100.0));
        Progress(frac, {bw, 10 * sc});
        ImGui::SameLine(0, 8 * sc);
        ImGui::Text("%4.1f MB/s", sw.mbps);
      }
      ImGui::PopFont();
    }
    VSpace(4);
    TextSmallWrappedDim("%s", sb.advice.c_str());

    if (!narrow) ImGui::TableSetColumnIndex(1);
    else { ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); VSpace(6); }

    // Tight 6-row mode compatibility matrix (tabular, journal style)
    if (!sb.modes.empty() && ImGui::BeginTable("##sd_modes", 2, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp)) {
      ImGui::TableSetupColumn("Mode (24p)", ImGuiTableColumnFlags_WidthStretch, 3.5f);
      ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, 68 * sc);
      for (const auto& m : sb.modes) {
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::PushFont(fonts().body, size::Small);
        if (m.continuous_ok) ImGui::TextUnformatted(m.label.c_str());
        else TextSmallDim("%s", m.label.c_str());
        ImGui::PopFont();
        ImGui::TableSetColumnIndex(1);
        ImGui::PushFont(fonts().mono, size::Small);
        TextColored(m.continuous_ok ? col::Ok : col::TextDim, m.continuous_ok ? "● OK" : "○ Burst");
        ImGui::PopFont();
      }
      ImGui::EndTable();
    }
    ImGui::EndTable();
  }
  EndCard();
}

void App::release_raw_texture() {
  if (raw_gl_tex_ != 0) {
    const auto& gl = gl_api();
    if (gl.del_tex) gl.del_tex(1, &raw_gl_tex_);
    raw_gl_tex_ = 0;
    raw_gl_w_ = 0;
    raw_gl_h_ = 0;
  }
}

void App::open_raw_clip(const fs::path& clip_path) {
  raw_playing_ = false;
  raw_clip_error_.clear();
  raw_decoded_idx_ = -1;
  raw_frame_idx_ = 0;
  raw_frame_u16_.clear();
  raw_dt_plot_.clear();
  raw_hist_plot_.clear();
  last_raw_export_.reset();

  auto det = inspect_s5rv_clip_detailed(clip_path);
  if (!det) {
    raw_clip_.reset();
    raw_clip_error_ = det.error();
    return;
  }
  raw_clip_ = std::move(*det);
  raw_trim_in_ = 0;
  raw_trim_out_ = std::max(0, static_cast<int>(raw_clip_->frames.size()) - 1);
  raw_export_fps_idx_ = 0;
  raw_dt_plot_.reserve(raw_clip_->frames.size());
  for (size_t i = 1; i < raw_clip_->frames.size(); ++i) {
    raw_dt_plot_.push_back(raw_clip_->frames[i].dt_ms);
  }
  raw_look_dirty_ = true;
}

void App::pick_raw_clip() {
  show_dialog(false, [](App& a, std::string picked) {
    if (!picked.empty()) a.open_raw_clip(fs::path(picked));
  });
}

void App::tab_raw() {
  float sc = ImGui::GetStyle().FontScaleDpi;

  // Gather clips & SD benchmark from selected card
  const SdCard* card = selected_card();
  const std::vector<RawClipInfo>* sd_clips = nullptr;
  const SdBenchReport* sd_bench = nullptr;
  if (card) {
    std::string k = card->vol.mount.string();
    if (auto it = card_raw_clips_.find(k); it != card_raw_clips_.end()) sd_clips = &it->second;
    if (auto it = card_sdbench_.find(k); it != card_sdbench_.end() && it->second.exists) sd_bench = &it->second;
  }

  // Auto-open newest clip on SD card if none open yet
  if (!raw_clip_ && raw_clip_error_.empty() && sd_clips && !sd_clips->empty()) {
    open_raw_clip(sd_clips->back().path);
  }

  // Advance playback timer
  if (raw_playing_ && raw_clip_ && raw_clip_->frames.size() >= 2) {
    double fps = (raw_play_fps_mode_ == 1) ? 24.0
                 : (raw_clip_->info.fps_measured > 0.5 ? raw_clip_->info.fps_measured : 24.0);
    auto step_dur = std::chrono::duration<double>(1.0 / std::clamp(fps, 1.0, 60.0));
    auto now = Clock::now();
    if (now - raw_last_step_ >= step_dur) {
      raw_last_step_ = now;
      int next = raw_frame_idx_ + 1;
      if (next > raw_trim_out_ || next >= static_cast<int>(raw_clip_->frames.size())) next = raw_trim_in_;
      raw_frame_idx_ = next;
    }
  }

  // Decode active frame & refresh GL texture
  if (raw_clip_ && !raw_clip_->frames.empty()) {
    raw_frame_idx_ = std::clamp(raw_frame_idx_, 0, static_cast<int>(raw_clip_->frames.size()) - 1);
    if (raw_decoded_idx_ != raw_frame_idx_) {
      auto pix = decode_s5rv_frame_at(*raw_clip_, static_cast<size_t>(raw_frame_idx_));
      if (pix) {
        raw_frame_u16_ = std::move(*pix);
        raw_decoded_idx_ = raw_frame_idx_;
        raw_look_dirty_ = true;
      } else {
        raw_clip_error_ = pix.error();
        raw_playing_ = false;
      }
    }
    if (raw_look_dirty_ && !raw_frame_u16_.empty()) {
      raw_preview_ = demosaic_bayer_preview(raw_frame_u16_.data(),
                                            raw_clip_->info.width, raw_clip_->info.height,
                                            raw_clip_->info.black_level, raw_clip_->info.cfa_phase,
                                            raw_exposure_ev_, raw_wb_preset_);
      upload_rgba_texture(raw_gl_tex_, raw_gl_w_, raw_gl_h_, raw_preview_);
      raw_hist_plot_.resize(raw_preview_.hist_luma.size());
      for (size_t i = 0; i < raw_preview_.hist_luma.size(); ++i) {
        raw_hist_plot_[i] = static_cast<float>(raw_preview_.hist_luma[i]);
      }
      raw_look_dirty_ = false;
    }
  }

  // =========================================================================
  // 1. FEATURED CINEMA PLAYER (PRIMARY FOCUS OF THIS TAB!)
  // =========================================================================
  if (raw_clip_) {
    const auto& info = raw_clip_->info;
    BeginCard("raw_monitor");

    // Clean aligned technical header strip (NO oversized pills!)
    ImGui::PushFont(fonts().bold, size::Body);
    ImGui::TextUnformatted(info.name.c_str());
    ImGui::PopFont();
    ImGui::SameLine(0, 12 * sc);
    ImGui::PushFont(fonts().mono, size::Small);
    TextDim("%ux%u  ·  %s (%.1f:1)  ·  %.2f fps  ·  %.1f MB/s  ·  drop %u  ·  ",
            info.width, info.height, info.codec_name.c_str(), raw_clip_->compression_ratio,
            info.fps_measured, raw_clip_->avg_mbps, static_cast<unsigned>(info.dropped));
    ImGui::SameLine(0, 0);
    bool crc_ok = info.has_footer && !info.truncated;
    TextColored(crc_ok ? col::Ok : col::Warn, crc_ok ? "CRC OK" : "PARTIAL");
    ImGui::PopFont();

    VSpace(6);
    // Aspect-locked OpenGL Bayer preview monitor
    if (raw_gl_tex_ != 0 && raw_gl_w_ > 0 && raw_gl_h_ > 0) {
      float avail_w = ImGui::GetContentRegionAvail().x;
      float aspect = static_cast<float>(raw_gl_h_) / static_cast<float>(raw_gl_w_);
      float img_w = avail_w;
      float img_h = img_w * aspect;
      float max_h = 490 * sc;
      if (img_h > max_h) {
        img_h = max_h;
        img_w = img_h / aspect;
      }
      float pad_x = std::max(0.0f, (avail_w - img_w) * 0.5f);
      if (pad_x > 1.0f) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + pad_x);
      ImVec2 p0 = ImGui::GetCursorScreenPos();
      ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(raw_gl_tex_)), {img_w, img_h});
      ImGui::GetWindowDrawList()->AddRect(p0, {p0.x + img_w, p0.y + img_h}, col::Line, 0.0f, 0, 1.0f);
    }

    VSpace(6);
    // Custom timeline scrubber with shaded In-Out trim span
    int max_idx = std::max(0, static_cast<int>(raw_clip_->frames.size()) - 1);
    if (draw_timeline_scrubber("##timeline", &raw_frame_idx_, max_idx, raw_trim_in_, raw_trim_out_, sc)) {
      raw_playing_ = false;
    }

    // Unified flat NLE Transport + Timecode + Trim + Rate bar (ZERO pill buttons!)
    double real_fps = info.fps_measured > 0.5 ? info.fps_measured : 24.0;
    double cur_sec  = static_cast<double>(raw_frame_idx_) / real_fps;
    double tot_sec  = static_cast<double>(std::max(1, max_idx)) / real_fps;
    float bar_h = 28 * sc;

    FlatStripCell xport[5] = {
        {"|<", 28 * sc, false, "Jump to In point"},
        {"<",  26 * sc, false, "Previous frame"},
        {raw_playing_ ? "Pause" : "Play", 58 * sc, true, "Play / Pause"},
        {">",  26 * sc, false, "Next frame"},
        {">|", 28 * sc, false, "Jump to Out point"},
    };
    int xp = draw_flat_strip("##xport", xport, 5, bar_h, sc);
    if (xp == 0) { raw_playing_ = false; raw_frame_idx_ = raw_trim_in_; }
    else if (xp == 1) { raw_playing_ = false; raw_frame_idx_ = std::max(0, raw_frame_idx_ - 1); }
    else if (xp == 2) { raw_playing_ = !raw_playing_; raw_last_step_ = Clock::now(); }
    else if (xp == 3) { raw_playing_ = false; raw_frame_idx_ = std::min(max_idx, raw_frame_idx_ + 1); }
    else if (xp == 4) { raw_playing_ = false; raw_frame_idx_ = raw_trim_out_; }

    ImGui::SameLine(0, 12 * sc);
    ImGui::PushFont(fonts().mono, size::Small);
    float tc_y = ImGui::GetCursorPosY() + (bar_h - ImGui::GetTextLineHeight()) * 0.5f;
    ImGui::SetCursorPosY(tc_y);
    TextDim("F %04d/%04d  ·  %.2fs / %.2fs", raw_frame_idx_, max_idx, cur_sec, tot_sec);
    ImGui::PopFont();

    bool trimmed = (raw_trim_in_ > 0 || raw_trim_out_ < max_idx);
    float trim_w = (trimmed ? 114 : 76) * sc;
    float rate_w = 108 * sc;
    if (!narrow_) {
      float right_need = trim_w + rate_w + 10 * sc;
      float avail_after = ImGui::GetContentRegionAvail().x;
      if (avail_after > right_need + 12 * sc) {
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - right_need);
      }
    } else {
      VSpace(4);
    }

    FlatStripCell trims[3] = {
        {"In",  38 * sc, false, "Set export In point to current frame"},
        {"Out", 38 * sc, false, "Set export Out point to current frame"},
        {"All", 38 * sc, false, "Reset trim range to full clip"},
    };
    int tr = draw_flat_strip("##trim", trims, trimmed ? 3 : 2, bar_h, sc);
    if (tr == 0) {
      raw_trim_in_ = raw_frame_idx_;
      if (raw_trim_out_ < raw_trim_in_) raw_trim_out_ = raw_trim_in_;
    } else if (tr == 1) {
      raw_trim_out_ = raw_frame_idx_;
      if (raw_trim_in_ > raw_trim_out_) raw_trim_in_ = raw_trim_out_;
    } else if (tr == 2) {
      raw_trim_in_ = 0;
      raw_trim_out_ = max_idx;
    }

    ImGui::SameLine(0, 8 * sc);
    char r24[16];
    if (real_fps < 23.0) std::snprintf(r24, sizeof r24, "24p");
    else std::snprintf(r24, sizeof r24, "24p");
    FlatStripCell rates[2] = {
        {"Real", 54 * sc, raw_play_fps_mode_ == 0, "Play at actual recorded frame rate"},
        {r24,    54 * sc, raw_play_fps_mode_ == 1, "Play at 24.0 fps (sped up if recorded slower)"},
    };
    int rt = draw_flat_strip("##rate", rates, 2, bar_h, sc);
    if (rt == 0 || rt == 1) raw_play_fps_mode_ = rt;

    VSpace(6);
    draw_hairline();

    // Compact Look & Luma Scope Strip (EV drag, WB dropdown, crisp monochrome histogram)
    if (ImGui::BeginTable("##look_row", narrow_ ? 1 : 2, ImGuiTableFlags_SizingStretchProp)) {
      if (!narrow_) {
        ImGui::TableSetupColumn("ctrl", ImGuiTableColumnFlags_WidthStretch, 1.2f);
        ImGui::TableSetupColumn("scope", ImGuiTableColumnFlags_WidthStretch, 1.0f);
      }
      ImGui::TableNextRow();
      ImGui::TableSetColumnIndex(0);
      ImGui::AlignTextToFramePadding();
      TextSmallDim("EV");
      ImGui::SameLine(0, 6 * sc);
      ImGui::SetNextItemWidth(104 * sc);
      if (ImGui::DragFloat("##ev", &raw_exposure_ev_, 0.05f, -3.0f, 4.0f, "%+.2f")) {
        raw_look_dirty_ = true;
      }
      if (ImGui::IsItemHovered()) Tooltip("Drag left/right to adjust preview exposure (double-click to type)");
      if (std::fabs(raw_exposure_ev_) > 0.01f) {
        ImGui::SameLine(0, 6 * sc);
        if (LinkButton("Reset")) { raw_exposure_ev_ = 0.0f; raw_look_dirty_ = true; }
      }
      ImGui::SameLine(0, 14 * sc);
      TextSmallDim("WB");
      ImGui::SameLine(0, 6 * sc);
      ImGui::SetNextItemWidth(106 * sc);
      static const char* kWbOpts[] = {"Daylight", "Tungsten", "Auto WB"};
      if (ImGui::Combo("##wb", &raw_wb_preset_, kWbOpts, 3)) {
        raw_look_dirty_ = true;
      }

      if (!narrow_) ImGui::TableSetColumnIndex(1);
      else { ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); VSpace(4); }
      draw_luma_histogram(raw_hist_plot_, raw_preview_.clipped_pct,
                          ImGui::GetContentRegionAvail().x, 34 * sc, sc);
      ImGui::EndTable();
    }
    EndCard();
    VSpace(10);
  }

  // =========================================================================
  // 2. BALANCED 2-COLUMN WORKSPACE: CLIP LIBRARY (LEFT) + DAVINCI EXPORT (RIGHT)
  // =========================================================================
  float mid_card_h = narrow_ ? 0.0f : 210.0f * sc;
  if (ImGui::BeginTable("##raw_mid", narrow_ ? 1 : 2, ImGuiTableFlags_SizingStretchProp)) {
    if (!narrow_) {
      ImGui::TableSetupColumn("lib", ImGuiTableColumnFlags_WidthStretch, 1.38f);
      ImGui::TableSetupColumn("exp", ImGuiTableColumnFlags_WidthStretch, 1.0f);
    }
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);

    // --- Left: Compact Scrollable Clip Library (header links, no chunky buttons) ---
    SectionLabel("CLIP LIBRARY");
    BeginCard("raw_lib", {0, mid_card_h});
    if (card) {
      TextSmallDim("%s", card->vol.label.c_str());
    } else {
      TextSmallDim("No SD card");
    }
    ImGui::SameLine(0, 12 * sc);
    if (!busy() && LinkButton("Open .BIN...")) pick_raw_clip();
    ImGui::SameLine(0, 12 * sc);
    if (!scanning_ && LinkButton("Rescan")) scan_cards(false);
    if (!raw_clip_error_.empty()) {
      VSpace(4);
      TextColored(col::Bad, "%s", raw_clip_error_.c_str());
    }
    VSpace(6);
    if (sd_clips && !sd_clips->empty()) {
      constexpr ImGuiTableFlags kTbl = ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg |
                                       ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp;
      float tbl_h = narrow_ ? 132 * sc : std::max(96 * sc, ImGui::GetContentRegionAvail().y);
      if (ImGui::BeginTable("##clips_tbl", 5, kTbl, {0, tbl_h})) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Clip",   ImGuiTableColumnFlags_WidthStretch, 1.25f);
        ImGui::TableSetupColumn("Raster", ImGuiTableColumnFlags_WidthStretch, 1.15f);
        ImGui::TableSetupColumn("Codec",  ImGuiTableColumnFlags_WidthStretch, 1.25f);
        ImGui::TableSetupColumn("FPS",    ImGuiTableColumnFlags_WidthFixed, 44 * sc);
        ImGui::TableSetupColumn("Size",   ImGuiTableColumnFlags_WidthFixed, 62 * sc);
        ImGui::PushFont(fonts().mono, size::Small * 0.9f);
        ImGui::TableHeadersRow();
        for (size_t i = 0; i < sd_clips->size(); ++i) {
          const auto& cl = (*sd_clips)[i];
          bool is_open = (raw_clip_ && raw_clip_->info.path == cl.path);
          ImGui::TableNextRow();
          ImGui::TableSetColumnIndex(0);
          if (ImGui::Selectable(cl.name.c_str(), is_open, ImGuiSelectableFlags_SpanAllColumns)) {
            open_raw_clip(cl.path);
          }
          ImGui::TableSetColumnIndex(1);
          ImGui::Text("%ux%u", cl.width, cl.height);
          ImGui::TableSetColumnIndex(2);
          ImGui::TextUnformatted(cl.codec_name.c_str());
          ImGui::TableSetColumnIndex(3);
          ImGui::Text("%.1f", cl.fps_measured);
          ImGui::TableSetColumnIndex(4);
          ImGui::TextUnformatted(fmt_size(cl.file_bytes).c_str());
        }
        ImGui::PopFont();
        ImGui::EndTable();
      }
    } else {
      TextSmallWrappedDim("No RAW*.BIN clips on SD card yet. Record on camera in Lightbulb OS -> RAW VIDEO, or click Open .BIN...");
    }
    EndCard();

    // --- Right: Clean DaVinci Resolve CinemaDNG 1.4 Export ---
    if (!narrow_) ImGui::TableSetColumnIndex(1);
    else { ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); VSpace(10); }

    SectionLabel("DAVINCI RESOLVE CINEMADNG 1.4");
    BeginCard("raw_exp", {0, mid_card_h});
    if (raw_clip_) {
      const auto& info = raw_clip_->info;
      int n_sel = std::max(1, raw_trim_out_ - raw_trim_in_ + 1);
      uint64_t est_bytes = static_cast<uint64_t>(n_sel) * info.width * info.height * 2ULL;

      if (ImGui::BeginTable("##exp_spec", 2, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn(); TextSmallDim("Trim Range");
        ImGui::TableNextColumn();
        ImGui::PushFont(fonts().mono, size::Small);
        ImGui::Text("%d – %d (%d f)", raw_trim_in_, raw_trim_out_, n_sel);
        ImGui::PopFont();
        ImGui::TableNextRow();
        ImGui::TableNextColumn(); TextSmallDim("Est. Output");
        ImGui::TableNextColumn();
        ImGui::PushFont(fonts().mono, size::Small);
        ImGui::Text("~%s (16-bit DNG)", fmt_size(est_bytes).c_str());
        ImGui::PopFont();
        ImGui::EndTable();
      }
      VSpace(6);

      static const char* kFpsLabels[] = {
          "Auto (measured / snap)",
          "23.976 fps (24000/1001)",
          "24.000 fps (24/1)",
          "25.000 fps (25/1)",
          "29.970 fps (30000/1001)",
          "30.000 fps (30/1)",
      };
      TextSmallDim("Frame Rate Tag (51044)");
      ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
      ImGui::Combo("##exp_fps", &raw_export_fps_idx_, kFpsLabels, 6);

      VSpace(8);
      if (PrimaryButton("Export CinemaDNG Sequence...", {ImGui::GetContentRegionAvail().x, 0}, !busy())) {
        RawExportOptions opt;
        auto [fn, fd] = export_fps_preset(raw_export_fps_idx_);
        opt.fps_num = fn;
        opt.fps_den = fd;
        opt.start_frame = static_cast<uint32_t>(raw_trim_in_);
        opt.end_frame   = static_cast<uint32_t>(raw_trim_out_ + 1);
        export_raw_clip(info, opt);
      }

      if (last_raw_export_) {
        VSpace(4);
        TextColored(col::Ok, "Exported %u f (%d/%d fps, %s)",
                    static_cast<unsigned>(last_raw_export_->frames_exported),
                    last_raw_export_->fps_num, last_raw_export_->fps_den,
                    fmt_size(last_raw_export_->bytes_written).c_str());
        ImGui::SameLine(0, 8 * sc);
        if (LinkButton("Copy path")) copy_text(last_raw_export_->out_dir.string(), "CinemaDNG folder path");
      }
    } else {
      TextSmallWrappedDim("Select a clip from the library or open a .BIN file to configure and export a DaVinci Resolve-ready Panasonic DC-S5M2 CinemaDNG 1.4 sequence.");
    }
    EndCard();

    ImGui::EndTable();
  }

  // =========================================================================
  // 3. SCIENTIFIC TELEMETRY TABLE & FRAME PACING FIGURE
  // =========================================================================
  if (raw_clip_) {
    const auto& info = raw_clip_->info;
    VSpace(10);
    SectionLabel("CLIP TELEMETRY & FRAME PACING ANALYSIS");
    BeginCard("raw_sci");

    if (ImGui::BeginTable("##sci_tbl", narrow_ ? 2 : 4, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp)) {
      auto kv = [&](const char* k, const char* v) {
        ImGui::TableNextColumn();
        ImGui::PushFont(fonts().body, size::Small);
        TextSmallDim("%s", k);
        ImGui::PopFont();
        ImGui::TableNextColumn();
        ImGui::PushFont(fonts().mono, size::Small);
        ImGui::TextUnformatted(v);
        ImGui::PopFont();
      };
      char b1[48], b2[48], b3[48], b4[48], b5[48], b6[48], b7[48], b8[48];
      std::snprintf(b1, sizeof b1, "%u × %u (%s)", info.width, info.height, info.cfa_name.c_str());
      std::snprintf(b2, sizeof b2, "%s (%.2f:1)", info.codec_name.c_str(), raw_clip_->compression_ratio);
      std::snprintf(b3, sizeof b3, "%.2f fps (snap %d/%d)", info.fps_measured, info.fps_num, info.fps_den);
      std::snprintf(b4, sizeof b4, "%.1f MB/s (%s)", raw_clip_->avg_mbps, fmt_size(info.file_bytes).c_str());
      std::snprintf(b5, sizeof b5, "%.1f / %.1f ms", raw_clip_->avg_encode_ms, raw_clip_->max_encode_ms);
      std::snprintf(b6, sizeof b6, "%u (%u dropped)", static_cast<unsigned>(info.frame_count), static_cast<unsigned>(info.dropped));
      std::snprintf(b7, sizeof b7, "%u (16-bit LE)", static_cast<unsigned>(info.black_level));
      std::snprintf(b8, sizeof b8, "%s · %s", info.mode_name.c_str(), (info.has_footer && !info.truncated) ? "CRC OK" : "Partial");

      ImGui::TableNextRow();
      kv("Geometry / CFA", b1);
      kv("Codec / Ratio",  b2);
      ImGui::TableNextRow();
      kv("Frame Rate",     b3);
      kv("Bitrate / Size", b4);
      ImGui::TableNextRow();
      kv("Encode avg/max", b5);
      kv("Frames",         b6);
      ImGui::TableNextRow();
      kv("Black Level",    b7);
      kv("Capture / CRC",  b8);
      ImGui::EndTable();
    }

    if (!raw_dt_plot_.empty()) {
      VSpace(8);
      draw_pacing_figure(raw_dt_plot_, ImGui::GetContentRegionAvail().x, 82 * sc, sc);
    }

    if (!raw_clip_->sidecar_txt.empty()) {
      VSpace(6);
      if (ImGui::TreeNode("Raw Sidecar Log (.TXT)")) {
        ImGui::PushFont(fonts().mono, size::Small);
        ImGui::TextUnformatted(raw_clip_->sidecar_txt.c_str());
        ImGui::PopFont();
        if (SecondaryButton("Copy log")) copy_text(raw_clip_->sidecar_txt, "RAW telemetry");
        ImGui::TreePop();
      }
    }
    EndCard();
  }

  // =========================================================================
  // 5. COMPACT 2-COLUMN SD SPEED & 64M ENDURANCE PANEL
  // =========================================================================
  if (sd_bench) {
    VSpace(10);
    draw_compact_sd_panel(*sd_bench, sc, narrow_);
  }
}

}  // namespace lb::ui

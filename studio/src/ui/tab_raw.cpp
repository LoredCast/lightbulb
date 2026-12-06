// Dedicated RAW Video tab: S5RV clip browser, live OpenGL Bayer demosaic player,
// frame timing inspector, 64 MiB SD endurance readiness, and DaVinci Resolve CinemaDNG 1.4 export.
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

// Minimal GL texture uploader via SDL_GL_GetProcAddress (Desktop GL & GLES3 safe, 0 extra headers).
constexpr unsigned kGlTexture2D      = 0x0DE1;
constexpr unsigned kGlRgba           = 0x1908;
constexpr unsigned kGlUnsignedByte   = 0x1401;
constexpr unsigned kGlLinear         = 0x2601;
constexpr unsigned kGlClampToEdge    = 0x812F;
constexpr unsigned kGlTexMinFilter   = 0x2801;
constexpr unsigned kGlTexMagFilter   = 0x2800;
constexpr unsigned kGlTexWrapS       = 0x2802;
constexpr unsigned kGlTexWrapT       = 0x2803;
constexpr unsigned kGlUnpackAlign    = 0x0CF5;

struct GlTexApi {
  using GenTexFn     = void (*)(int, unsigned*);
  using DelTexFn     = void (*)(int, const unsigned*);
  using BindTexFn    = void (*)(unsigned, unsigned);
  using TexParamFn   = void (*)(unsigned, unsigned, int);
  using PixelStoreFn = void (*)(unsigned, int);
  using TexImg2DFn   = void (*)(unsigned, int, int, int, int, int, unsigned, unsigned, const void*);
  using TexSub2DFn   = void (*)(unsigned, int, int, int, int, int, unsigned, unsigned, const void*);

  GenTexFn     gen_tex     = nullptr;
  DelTexFn     del_tex     = nullptr;
  BindTexFn    bind_tex    = nullptr;
  TexParamFn   tex_param   = nullptr;
  PixelStoreFn pixel_store = nullptr;
  TexImg2DFn   tex_img2d   = nullptr;
  TexSub2DFn   tex_sub2d   = nullptr;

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

void upload_rgba_texture(unsigned& tex, uint32_t& tex_w, uint32_t& tex_h,
                         const RawPreviewImage& img) {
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

std::string fmt_mb(uint64_t bytes) {
  char buf[32];
  std::snprintf(buf, sizeof buf, "%.1f MB", static_cast<double>(bytes) / 1e6);
  return buf;
}

std::pair<int32_t, int32_t> export_fps_preset(int idx) {
  switch (idx) {
    case 1: return {24000, 1001};
    case 2: return {24, 1};
    case 3: return {25, 1};
    case 4: return {30000, 1001};
    case 5: return {30, 1};
    default: return {0, 1};  // Auto (clip measured/snapped)
  }
}

void draw_sd_readiness_card(const SdBenchReport& sb, float sc) {
  SectionLabel("SD CARD SPEED & 64M ENDURANCE READINESS");
  BeginCard("raw_sd_readiness");
  ImU32 gcol = col::Bad;
  if (sb.grade == SdCardGrade::ExcellentV90 || sb.grade == SdCardGrade::GreatV60) gcol = col::Ok;
  else if (sb.grade == SdCardGrade::GoodV30) gcol = col::Ok;
  else if (sb.grade == SdCardGrade::FairBasic) gcol = col::Warn;

  ImGui::PushFont(fonts().bold, size::Title);
  TextColored(gcol, "%.1f MB/s", sb.best_mbps);
  ImGui::PopFont();
  ImGui::SameLine(0, 12 * sc);
  Badge(sb.grade_badge.c_str(), gcol);
  if (sb.has_64m_endurance) {
    ImGui::SameLine(0, 8 * sc);
    Badge(sb.slc_drop_detected ? "SLC cache drop" : "64M Verified",
          sb.slc_drop_detected ? col::Warn : col::Ok);
  }
  if (!sb.stalls_ok) {
    ImGui::SameLine(0, 8 * sc);
    Badge("Stalls detected", col::Warn);
  }
  VSpace(4);
  ImGui::TextWrapped("%s", sb.headline.c_str());
  TextSmallWrappedDim("%s", sb.advice.c_str());

  if (sb.has_64m_endurance) {
    VSpace(6);
    TextSmallDim("64 MiB stress test: avg %.1f MB/s  |  post-SLC tail %.1f MB/s  |  worst chunk %.1f MB/s (%u ms)",
                 sb.sustained_64m_mbps, sb.sustained_tail_mbps,
                 sb.sustained_min_chunk_mbps, static_cast<unsigned>(sb.sustained_max_ms));
  } else if (sb.max_stall_ms > 0) {
    VSpace(4);
    TextSmallDim("Quick 16 MiB sweep @ %u KiB chunks (max write %u ms). Re-run SD Speed Test in Lightbulb OS for 64 MiB endurance check.",
                 static_cast<unsigned>(sb.best_chunk_kib), static_cast<unsigned>(sb.max_stall_ms));
  }

  if (!sb.sweeps.empty()) {
    VSpace(8);
    float bar_w = std::min(300 * sc, ImGui::GetContentRegionAvail().x * 0.52f);
    for (const auto& sw : sb.sweeps) {
      float frac = static_cast<float>(std::min(1.0, sw.mbps / 110.0));
      char ov[40];
      std::snprintf(ov, sizeof ov, "%.1f MB/s", sw.mbps);
      ImGui::AlignTextToFramePadding();
      TextSmallDim("%-4s", sw.label.c_str());
      ImGui::SameLine(52 * sc);
      Progress(frac, {bar_w, 16 * sc}, ov);
    }
  }

  if (!sb.modes.empty()) {
    VSpace(10);
    TextSmallDim("What your card can record continuously at 24p:");
    VSpace(4);
    for (const auto& m : sb.modes) {
      Badge(m.continuous_ok ? "OK" : "Burst", m.continuous_ok ? col::Ok : col::Warn);
      ImGui::SameLine(0, 8 * sc);
      ImGui::AlignTextToFramePadding();
      if (m.continuous_ok) ImGui::TextUnformatted(m.label.c_str());
      else TextDim("%s", m.label.c_str());
    }
  }
  EndCard();
}

}  // namespace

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
  // Default export FPS: Auto if close to standard cinema rate, or keep Auto (user can switch to 24p in 1 click)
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

  // --- Gather clips from selected SD card ---
  const SdCard* card = selected_card();
  const std::vector<RawClipInfo>* sd_clips = nullptr;
  const SdBenchReport* sd_bench = nullptr;
  if (card) {
    std::string k = card->vol.mount.string();
    if (auto it = card_raw_clips_.find(k); it != card_raw_clips_.end()) sd_clips = &it->second;
    if (auto it = card_sdbench_.find(k); it != card_sdbench_.end() && it->second.exists) sd_bench = &it->second;
  }

  // Auto-open the newest clip on the inserted SD card if nothing is open yet
  if (!raw_clip_ && raw_clip_error_.empty() && sd_clips && !sd_clips->empty()) {
    open_raw_clip(sd_clips->back().path);
  }

  // --- Advance playback timer if playing ---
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

  // --- Decode active frame & refresh preview texture on demand ---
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
  // 1. CLIP BROWSER CARD (SD Card Clips + Open Local .BIN)
  // =========================================================================
  SectionLabel("DIRECT BAYER RAW CLIPS");
  BeginCard("raw_browser");
  {
    const char* open_lbl = "Open .BIN clip...";
    if (PrimaryButton(open_lbl, {0, 0}, !busy())) pick_raw_clip();
    Flow(ButtonWidth("Scan SD card"));
    if (SecondaryButton("Scan SD card", {0, 0}, !scanning_)) scan_cards(false);
    if (card) {
      ImGui::SameLine(0, 12 * sc);
      ImGui::AlignTextToFramePadding();
      TextSmallDim("SD: %s", card->vol.label.c_str());
    }
  }
  if (!raw_clip_error_.empty()) {
    VSpace(6);
    TextColored(col::Bad, "%s", raw_clip_error_.c_str());
  }
  if (sd_clips && !sd_clips->empty()) {
    VSpace(10);
    TextSmallDim("Clips found on SD card (%zu) — click to play, inspect, or export:", sd_clips->size());
    VSpace(4);
    for (size_t i = 0; i < sd_clips->size(); ++i) {
      const auto& cl = (*sd_clips)[i];
      bool active = (raw_clip_ && raw_clip_->info.path == cl.path);
      ImGui::PushID(static_cast<int>(i));
      char btn_lbl[128];
      std::snprintf(btn_lbl, sizeof btn_lbl, "%s  |  %ux%u  %s  %u f  %.1f fps  (%s)",
                    cl.name.c_str(), cl.width, cl.height, cl.codec_name.c_str(),
                    static_cast<unsigned>(cl.frame_count), cl.fps_measured,
                    fmt_mb(cl.file_bytes).c_str());
      if (active) {
        Badge("OPEN", col::Accent);
        ImGui::SameLine(0, 8 * sc);
      }
      if (SecondaryButton(btn_lbl, {ImGui::GetContentRegionAvail().x, 0})) {
        open_raw_clip(cl.path);
      }
      ImGui::PopID();
    }
  } else {
    VSpace(8);
    TextSmallWrappedDim("No RAW*.BIN clips found on the selected SD card yet. Record a clip from Lightbulb OS -> RAW VIDEO tab, or click \"Open .BIN clip...\" to inspect any archived clip.");
  }
  EndCard();

  // =========================================================================
  // 2. LIVE BAYER PLAYBACK & PREVIEW PLAYER
  // =========================================================================
  if (raw_clip_) {
    const auto& info = raw_clip_->info;
    VSpace(14);
    SectionLabel("PLAYBACK & BAYER PREVIEW");
    BeginCard("raw_player");

    // Clip header bar
    ImGui::PushFont(fonts().bold, size::Title);
    ImGui::TextUnformatted(info.name.c_str());
    ImGui::PopFont();
    ImGui::SameLine(0, 10 * sc);
    Badge(info.codec_name.c_str(), col::Accent);
    ImGui::SameLine(0, 6 * sc);
    char fps_b[32];
    std::snprintf(fps_b, sizeof fps_b, "%.2f fps", info.fps_measured);
    Badge(fps_b, info.fps_measured >= 23.0 ? col::Ok : col::Warn);
    ImGui::SameLine(0, 6 * sc);
    Badge(info.has_footer && !info.truncated ? "CRC OK" : "Partial",
          info.has_footer && !info.truncated ? col::Ok : col::Warn);

    VSpace(8);
    // OpenGL preview image with exact aspect ratio
    if (raw_gl_tex_ != 0 && raw_gl_w_ > 0 && raw_gl_h_ > 0) {
      float avail_w = ImGui::GetContentRegionAvail().x;
      float aspect = static_cast<float>(raw_gl_h_) / static_cast<float>(raw_gl_w_);
      float img_w = avail_w;
      float img_h = img_w * aspect;
      float max_h = 460 * sc;
      if (img_h > max_h) {
        img_h = max_h;
        img_w = img_h / aspect;
      }
      float pad_x = std::max(0.0f, (avail_w - img_w) * 0.5f);
      if (pad_x > 1.0f) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + pad_x);
      ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(raw_gl_tex_)), {img_w, img_h});
    }

    VSpace(8);
    // Timeline scrubber
    int max_idx = std::max(0, static_cast<int>(raw_clip_->frames.size()) - 1);
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    char scrub_fmt[48];
    std::snprintf(scrub_fmt, sizeof scrub_fmt, "Frame %%d / %d", max_idx);
    if (ImGui::SliderInt("##scrub", &raw_frame_idx_, 0, max_idx, scrub_fmt)) {
      raw_playing_ = false;
    }

    VSpace(6);
    // Transport buttons
    if (PrimaryButton(raw_playing_ ? "Pause" : "Play")) {
      raw_playing_ = !raw_playing_;
      raw_last_step_ = Clock::now();
    }
    Flow(ButtonWidth("|<"));
    if (SecondaryButton("|<")) { raw_playing_ = false; raw_frame_idx_ = raw_trim_in_; }
    Flow(ButtonWidth("<"));
    if (SecondaryButton("<")) { raw_playing_ = false; raw_frame_idx_ = std::max(0, raw_frame_idx_ - 1); }
    Flow(ButtonWidth(">"));
    if (SecondaryButton(">")) { raw_playing_ = false; raw_frame_idx_ = std::min(max_idx, raw_frame_idx_ + 1); }
    Flow(ButtonWidth(">|"));
    if (SecondaryButton(">|")) { raw_playing_ = false; raw_frame_idx_ = raw_trim_out_; }
    ImGui::SameLine(0, 12 * sc);
    ImGui::SetNextItemWidth(160 * sc);
    Segmented("play_rate", {"Real FPS", "24p"}, &raw_play_fps_mode_);

    VSpace(10);
    // Preview Look: Exposure + WB + Histogram
    if (!narrow_) {
      ImGui::SetNextItemWidth(220 * sc);
      if (ImGui::SliderFloat("Exposure (EV)", &raw_exposure_ev_, -3.0f, 4.0f, "%+.1f EV")) {
        raw_look_dirty_ = true;
      }
      ImGui::SameLine(0, 16 * sc);
      ImGui::SetNextItemWidth(240 * sc);
      if (Segmented("wb", {"Daylight", "Tungsten", "Auto WB"}, &raw_wb_preset_)) {
        raw_look_dirty_ = true;
      }
    } else {
      ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
      if (ImGui::SliderFloat("Exposure (EV)", &raw_exposure_ev_, -3.0f, 4.0f, "%+.1f EV")) {
        raw_look_dirty_ = true;
      }
      VSpace(4);
      if (Segmented("wb", {"Daylight", "Tungsten", "Auto WB"}, &raw_wb_preset_)) {
        raw_look_dirty_ = true;
      }
    }

    if (!raw_hist_plot_.empty()) {
      VSpace(8);
      char h_lbl[64];
      std::snprintf(h_lbl, sizeof h_lbl, "Luma Histogram  |  Clipped: %.2f%%", raw_preview_.clipped_pct);
      ImGui::PlotHistogram("##hist", raw_hist_plot_.data(), static_cast<int>(raw_hist_plot_.size()),
                           0, h_lbl, 0.0f, FLT_MAX, {ImGui::GetContentRegionAvail().x, 54 * sc});
    }
    EndCard();

    // =======================================================================
    // 3. DAVINCI RESOLVE CINEMADNG 1.4 EXPORT CARD (with FPS override & trim!)
    // =======================================================================
    VSpace(14);
    SectionLabel("EXPORT TO DAVINCI RESOLVE (CINEMADNG 1.4)");
    BeginCard("raw_export");
    TextSmallWrappedDim("Exports a DaVinci Resolve-ready Panasonic DC-S5M2 CinemaDNG 1.4 sequence (dual-illuminant matrices, ActiveArea, FrameRate tag 51044). Drag the exported folder straight into Resolve's Media Pool.");
    VSpace(8);

    static const char* kFpsLabels[] = {
        "Auto (measured / snapped)",
        "23.976 fps (24000/1001)",
        "24 fps (24/1)",
        "25 fps (25/1)",
        "29.97 fps (30000/1001)",
        "30 fps (30/1)",
    };
    ImGui::SetNextItemWidth(std::min(280 * sc, ImGui::GetContentRegionAvail().x));
    ImGui::Combo("Export Frame Rate", &raw_export_fps_idx_, kFpsLabels, 6);
    if (info.fps_measured < 20.0 && raw_export_fps_idx_ == 0) {
      TextSmallDim("Tip: This clip recorded at %.1f fps. Pick \"24 fps\" above if you want DaVinci Resolve to play it back at 24p.",
                   info.fps_measured);
    }

    VSpace(6);
    // Optional In/Out range trim
    ImGui::SetNextItemWidth(110 * sc);
    ImGui::InputInt("In##trim", &raw_trim_in_);
    raw_trim_in_ = std::clamp(raw_trim_in_, 0, max_idx);
    ImGui::SameLine(0, 6 * sc);
    if (SecondaryButton("Set In")) raw_trim_in_ = raw_frame_idx_;
    ImGui::SameLine(0, 14 * sc);
    ImGui::SetNextItemWidth(110 * sc);
    ImGui::InputInt("Out##trim", &raw_trim_out_);
    raw_trim_out_ = std::clamp(raw_trim_out_, raw_trim_in_, max_idx);
    ImGui::SameLine(0, 6 * sc);
    if (SecondaryButton("Set Out")) raw_trim_out_ = raw_frame_idx_;
    ImGui::SameLine(0, 10 * sc);
    TextSmallDim("(%d frame%s)", raw_trim_out_ - raw_trim_in_ + 1,
                 (raw_trim_out_ - raw_trim_in_) == 0 ? "" : "s");

    VSpace(10);
    if (PrimaryButton("Export to DaVinci CinemaDNG...", {0, 0}, !busy())) {
      RawExportOptions opt;
      auto [fn, fd] = export_fps_preset(raw_export_fps_idx_);
      opt.fps_num = fn;
      opt.fps_den = fd;
      opt.start_frame = static_cast<uint32_t>(raw_trim_in_);
      opt.end_frame   = static_cast<uint32_t>(raw_trim_out_ + 1);
      export_raw_clip(info, opt);
    }

    if (last_raw_export_) {
      VSpace(8);
      TextColored(col::Ok, "Ready for DaVinci Resolve! Exported %u CinemaDNG frames (%d/%d fps, %s) -> %s",
                  static_cast<unsigned>(last_raw_export_->frames_exported),
                  last_raw_export_->fps_num, last_raw_export_->fps_den,
                  fmt_mb(last_raw_export_->bytes_written).c_str(),
                  last_raw_export_->out_dir.string().c_str());
      VSpace(4);
      if (SecondaryButton("Copy folder path")) {
        copy_text(last_raw_export_->out_dir.string(), "CinemaDNG folder path");
      }
    }
    EndCard();

    // =======================================================================
    // 4. CLIP INSPECTOR, TELEMETRY & FRAME TIMING GRAPH
    // =======================================================================
    VSpace(14);
    SectionLabel("CLIP INSPECTOR & FRAME PACING");
    BeginCard("raw_inspect");
    ImGui::Text("Resolution: %ux%u   |   CFA: %s   |   Black Level: %u   |   Mode: %s",
                info.width, info.height, info.cfa_name.c_str(),
                static_cast<unsigned>(info.black_level), info.mode_name.c_str());
    TextSmallDim("Codec: %s  (%.2f:1 compression vs 16-bit)   |   Size: %s   |   Effective Bitrate: %.1f MB/s",
                 info.codec_name.c_str(), raw_clip_->compression_ratio,
                 fmt_mb(info.file_bytes).c_str(), raw_clip_->avg_mbps);
    TextSmallDim("Frames: %u (dropped: %u)   |   Measured FPS: %.2f (Cinema snap: %d/%d)   |   Avg/Max Encode: %.1f / %.1f ms",
                 static_cast<unsigned>(info.frame_count), static_cast<unsigned>(info.dropped),
                 info.fps_measured, info.fps_num, info.fps_den,
                 raw_clip_->avg_encode_ms, raw_clip_->max_encode_ms);

    if (!raw_dt_plot_.empty()) {
      VSpace(8);
      float dt_max = 50.0f;
      for (float v : raw_dt_plot_) dt_max = std::max(dt_max, v * 1.15f);
      ImGui::PlotLines("##dt", raw_dt_plot_.data(), static_cast<int>(raw_dt_plot_.size()),
                       0, "Frame-to-frame interval (ms) — 41.7 ms = 24.0 fps",
                       0.0f, dt_max, {ImGui::GetContentRegionAvail().x, 72 * sc});
    }

    if (!raw_clip_->sidecar_txt.empty()) {
      VSpace(8);
      if (ImGui::TreeNode("Camera Sidecar Telemetry (.TXT)")) {
        ImGui::PushFont(fonts().mono, size::Small);
        ImGui::TextUnformatted(raw_clip_->sidecar_txt.c_str());
        ImGui::PopFont();
        VSpace(4);
        if (SecondaryButton("Copy telemetry")) copy_text(raw_clip_->sidecar_txt, "RAW telemetry");
        ImGui::TreePop();
      }
    }
    EndCard();
  }

  // =========================================================================
  // 5. SD CARD SPEED & 64M ENDURANCE READINESS CARD
  // =========================================================================
  if (sd_bench) {
    VSpace(14);
    draw_sd_readiness_card(*sd_bench, sc);
  }
}

}  // namespace lb::ui

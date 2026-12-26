#include "ui/theme.h"

#include <algorithm>

#include <cstdio>
#include <vector>

#include "lb_assets.h"
#include "ui/i18n.h"
#include "ui/zh_glyphs.h"

namespace lb::ui {

Fonts& fonts() {
  static Fonts f;
  return f;
}

static ImFont* add(std::span<const unsigned char> data, float px) {
  ImFontConfig cfg;
  cfg.FontDataOwnedByAtlas = false;  // embedded, static storage
  cfg.OversampleH = 2;
  return ImGui::GetIO().Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(data.data()), int(data.size()), px, &cfg);
}


// The embedded UI fonts have no CJK glyphs, so merge one system font at run time.
static std::vector<unsigned char>& cjk_file() {
  static std::vector<unsigned char> data;
  return data;
}

static bool load_cjk_font() {
  auto& data = cjk_file();
  if (!data.empty()) return true;
  static const char* candidates[] = {
#if defined(_WIN32)
      "C:\\Windows\\Fonts\\msyh.ttc", "C:\\Windows\\Fonts\\msyh.ttf",
      "C:\\Windows\\Fonts\\simhei.ttf", "C:\\Windows\\Fonts\\simsun.ttc",
#elif defined(__APPLE__)
      "/System/Library/Fonts/PingFang.ttc",
#else
      "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
      "/usr/share/fonts/truetype/noto/NotoSansCJK-Regular.ttc",
      "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc",
#endif
  };
  for (const char* path : candidates) {
    std::FILE* f = std::fopen(path, "rb");
    if (!f) continue;
    std::fseek(f, 0, SEEK_END);
    long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (n > 0) {
      data.resize(size_t(n));
      if (std::fread(data.data(), 1, data.size(), f) != data.size()) data.clear();
    }
    std::fclose(f);
    if (!data.empty()) return true;
  }
  return false;
}

static void merge_cjk(ImFont* into, float px) {
  if (!into || !zh_hans() || !load_cjk_font()) return;
  static ImVector<ImWchar> ranges;
  if (ranges.empty()) {
    ImFontGlyphRangesBuilder b;
    b.AddText(kZhGlyphs);
    b.BuildRanges(&ranges);
  }
  ImFontConfig cfg;
  cfg.MergeMode = true;
  cfg.FontDataOwnedByAtlas = false;
  cfg.OversampleH = 2;
  cfg.GlyphRanges = ranges.Data;
  ImGui::GetIO().Fonts->AddFontFromMemoryTTF(cjk_file().data(), int(cjk_file().size()), px, &cfg);
}

void load_fonts() {
  auto& f = fonts();
  // Merge right after each add: MergeMode attaches glyphs to the font added last.
  f.body = add(lb::assets::font_ui(), size::Body);
  merge_cjk(f.body, size::Body);
  f.bold = add(lb::assets::font_ui_bold(), size::Body);
  merge_cjk(f.bold, size::Body);
  f.mono = add(lb::assets::font_mono(), size::Small);
  merge_cjk(f.mono, size::Small);
  ImGui::GetIO().FontDefault = f.body;
}

static ImU32 mix(ImU32 a, ImU32 b, float t) {
  auto ch = [&](int s) { float x = float((a >> s) & 255), y = float((b >> s) & 255); return ImU32(x + (y - x) * t + 0.5f) << s; };
  return ch(IM_COL32_R_SHIFT) | ch(IM_COL32_G_SHIFT) | ch(IM_COL32_B_SHIFT) | IM_COL32_A_MASK;
}

ImU32 kelvin_color(float k) {
  struct Stop { float k; ImU32 c; };
  static const Stop stops[] = {{1800, IM_COL32(255, 138, 0, 255)},   {2400, IM_COL32(255, 184, 0, 255)},
                               {3200, IM_COL32(255, 208, 102, 255)}, {4500, IM_COL32(255, 234, 196, 255)},
                               {6500, IM_COL32(255, 255, 255, 255)}, {8000, IM_COL32(212, 229, 255, 255)},
                               {10000, IM_COL32(160, 200, 255, 255)}};
  k = std::clamp(k, kKelvinMin, kKelvinMax);
  for (size_t i = 1; i < std::size(stops); ++i)
    if (k <= stops[i].k) return mix(stops[i - 1].c, stops[i].c, (k - stops[i - 1].k) / (stops[i].k - stops[i - 1].k));
  return stops[std::size(stops) - 1].c;
}

ImU32 accent_alpha(int alpha) { return (col::Accent & ~IM_COL32_A_MASK) | (ImU32(alpha) << IM_COL32_A_SHIFT); }

static void accent_style() {
  ImVec4* k = ImGui::GetStyle().Colors;
  ImVec4 a = ImGui::ColorConvertU32ToFloat4(col::Accent);
  for (int i : {ImGuiCol_CheckMark, ImGuiCol_SliderGrab, ImGuiCol_SliderGrabActive, ImGuiCol_SeparatorActive,
                ImGuiCol_TabSelectedOverline, ImGuiCol_PlotHistogram, ImGuiCol_NavCursor})
    k[i] = a;
  k[ImGuiCol_TextSelectedBg] = ImGui::ColorConvertU32ToFloat4(accent_alpha(70));
}

void set_accent_kelvin(float k) {
  col::Accent = kelvin_color(k);
  // Near white there is nothing brighter to hover to, so go a little darker instead.
  bool pale = ((col::Accent >> IM_COL32_B_SHIFT) & 255) > 170;
  col::AccentHover = pale ? mix(col::Accent, col::Black, 0.16f) : mix(col::Accent, IM_COL32_WHITE, 0.3f);
  accent_style();
}

static float g_scale = -1;
void request_scale(float scale) { g_scale = scale; }
bool take_scale_request(float* scale) {
  if (g_scale < 0) return false;
  *scale = g_scale;
  g_scale = -1;
  return true;
}

void apply_theme(float scale) {
  ImGuiStyle& s = ImGui::GetStyle();
  s = ImGuiStyle();
  ImGui::StyleColorsDark(&s);

  s.WindowPadding = {22, 18};
#ifdef __ANDROID__
  s.FramePadding = {14, 12};  // 40 dp buttons and fields, inside 48 dp rows: big enough for a thumb
#else
  s.FramePadding = {12, 8};
#endif
  s.ItemSpacing = {10, 8};
  s.ItemInnerSpacing = {8, 6};
  s.CellPadding = {10, 6};
  s.ScrollbarSize = 10;
  s.GrabMinSize = 12;
  s.WindowRounding = 0;
  s.ChildRounding = 14;
  s.FrameRounding = 10;
  s.PopupRounding = 12;
  s.GrabRounding = 8;
  s.ScrollbarRounding = 8;
  s.TabRounding = 10;
  s.WindowBorderSize = 0;
  s.ChildBorderSize = 1;
  s.PopupBorderSize = 1;
  s.FrameBorderSize = 1;
  s.SeparatorTextBorderSize = 1;
  s.SelectableTextAlign = {0, 0.5f};

  auto c = [](ImU32 u) { return ImGui::ColorConvertU32ToFloat4(u); };
  ImVec4* k = s.Colors;
  k[ImGuiCol_Text] = c(col::Text);
  k[ImGuiCol_TextDisabled] = c(col::TextFaint);
  k[ImGuiCol_WindowBg] = c(col::Canvas);
  k[ImGuiCol_ChildBg] = c(col::Surface);
  k[ImGuiCol_PopupBg] = c(IM_COL32(14, 14, 14, 255));
  k[ImGuiCol_Border] = c(IM_COL32(40, 40, 40, 255));
  k[ImGuiCol_BorderShadow] = {0, 0, 0, 0};
  k[ImGuiCol_FrameBg] = c(col::Control);
  k[ImGuiCol_FrameBgHovered] = c(col::ControlHi);
  k[ImGuiCol_FrameBgActive] = c(IM_COL32(48, 48, 48, 255));
  k[ImGuiCol_TitleBg] = c(col::Canvas);
  k[ImGuiCol_TitleBgActive] = c(col::Canvas);
  k[ImGuiCol_MenuBarBg] = c(col::Canvas);
  k[ImGuiCol_ScrollbarBg] = {0, 0, 0, 0};
  k[ImGuiCol_ScrollbarGrab] = c(IM_COL32(40, 40, 40, 255));
  k[ImGuiCol_ScrollbarGrabHovered] = c(IM_COL32(60, 60, 60, 255));
  k[ImGuiCol_ScrollbarGrabActive] = c(IM_COL32(80, 80, 80, 255));
  k[ImGuiCol_Button] = c(col::Control);
  k[ImGuiCol_ButtonHovered] = c(col::ControlHi);
  k[ImGuiCol_ButtonActive] = c(IM_COL32(48, 48, 48, 255));
  k[ImGuiCol_Header] = c(col::Control);
  k[ImGuiCol_HeaderHovered] = c(col::ControlHi);
  k[ImGuiCol_HeaderActive] = c(IM_COL32(48, 48, 48, 255));
  k[ImGuiCol_Separator] = c(col::Line);
  k[ImGuiCol_SeparatorHovered] = c(col::Line);
  k[ImGuiCol_ResizeGrip] = {0, 0, 0, 0};
  k[ImGuiCol_Tab] = c(col::Canvas);
  k[ImGuiCol_TabHovered] = c(col::Control);
  k[ImGuiCol_TabSelected] = c(col::Control);
  k[ImGuiCol_TableHeaderBg] = c(col::Black);
  k[ImGuiCol_TableBorderStrong] = c(col::Line);
  k[ImGuiCol_TableBorderLight] = c(col::Line);
  k[ImGuiCol_TableRowBg] = {0, 0, 0, 0};
  k[ImGuiCol_TableRowBgAlt] = c(IM_COL32(255, 255, 255, 6));
  k[ImGuiCol_ModalWindowDimBg] = c(IM_COL32(0, 0, 0, 200));

  accent_style();
  s.ScaleAllSizes(scale);
  s.FontScaleDpi = scale;
}

}  // namespace lb::ui

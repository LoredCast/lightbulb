#include "ui/widgets.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>

#include "imgui_internal.h"
#include "ui/theme.h"

namespace lb::ui {

static void vtext(ImU32 color, float size, ImFont* font, bool wrap, const char* fmt, va_list ap) {
  char buf[2048];
  std::vsnprintf(buf, sizeof buf, fmt, ap);
  ImGui::PushFont(font ? font : fonts().body, size);
  ImGui::PushStyleColor(ImGuiCol_Text, color);
  if (wrap) ImGui::TextWrapped("%s", buf);
  else ImGui::TextUnformatted(buf);
  ImGui::PopStyleColor();
  ImGui::PopFont();
}

void Tooltip(const char* fmt, ...) {
  auto& io = ImGui::GetIO();
  if (io.MouseSource == ImGuiMouseSource_TouchScreen && (!io.MouseDown[0] || io.MouseDownDuration[0] < 0.5f)) return;
  va_list ap;
  va_start(ap, fmt);
  ImGui::SetTooltipV(fmt, ap);
  va_end(ap);
}

void Title(const char* t) {
  ImGui::PushFont(fonts().bold, size::Title);
  ImGui::TextWrapped("%s", t);
  ImGui::PopFont();
}

void Hero(const char* t, ImU32 color) {
  ImGui::PushFont(fonts().bold, size::Hero);
  ImGui::PushStyleColor(ImGuiCol_Text, color ? color : col::Text);
  ImGui::TextWrapped("%s", t);
  ImGui::PopStyleColor();
  ImGui::PopFont();
}

void TextDim(const char* fmt, ...) { va_list ap; va_start(ap, fmt); vtext(col::TextDim, size::Body, nullptr, false, fmt, ap); va_end(ap); }
void TextSmallDim(const char* fmt, ...) { va_list ap; va_start(ap, fmt); vtext(col::TextDim, size::Small, nullptr, false, fmt, ap); va_end(ap); }
void TextSmallWrappedDim(const char* fmt, ...) { va_list ap; va_start(ap, fmt); vtext(col::TextDim, size::Small, nullptr, true, fmt, ap); va_end(ap); }
void TextWrappedDim(const char* fmt, ...) { va_list ap; va_start(ap, fmt); vtext(col::TextDim, size::Body, nullptr, true, fmt, ap); va_end(ap); }
void TextColored(ImU32 c, const char* fmt, ...) { va_list ap; va_start(ap, fmt); vtext(c, size::Body, nullptr, true, fmt, ap); va_end(ap); }

void SectionLabel(const char* t) {
  ImGui::PushFont(fonts().bold, size::Small);
  ImGui::PushStyleColor(ImGuiCol_Text, col::TextDim);
  ImGui::TextUnformatted(t);
  ImGui::PopStyleColor();
  ImGui::PopFont();
}

static bool styled_button(const char* label, ImVec2 size, bool enabled, const char* why, ImU32 bg, ImU32 bg_hover,
                          ImU32 fg, ImU32 border) {
  if (!enabled) ImGui::BeginDisabled();
  ImGui::PushStyleColor(ImGuiCol_Button, bg);
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, bg_hover);
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, bg_hover);
  ImGui::PushStyleColor(ImGuiCol_Text, fg);
  ImGui::PushStyleColor(ImGuiCol_Border, border);
  ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, border ? 1.f : 0.f);
  ImGui::PushFont(fonts().bold, 0.f);
  bool r = ImGui::Button(label, size);
  ImGui::PopFont();
  ImGui::PopStyleVar();
  ImGui::PopStyleColor(5);
  if (!enabled) {
    ImGui::EndDisabled();
    if (why && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) Tooltip("%s", why);
  }
  return r && enabled;
}

bool PrimaryButton(const char* l, ImVec2 s, bool e, const char* w) {
  return styled_button(l, s, e, w, col::Accent, col::AccentHover, col::Black, 0);
}
bool SecondaryButton(const char* l, ImVec2 s, bool e, const char* w) {
  return styled_button(l, s, e, w, IM_COL32(18, 18, 18, 255), IM_COL32(34, 34, 34, 255), col::Text, IM_COL32(44, 44, 44, 255));
}
bool DangerButton(const char* l, ImVec2 s, bool e, const char* w) {
  return styled_button(l, s, e, w, IM_COL32(18, 18, 18, 255), IM_COL32(48, 16, 18, 255), col::Bad, IM_COL32(80, 28, 30, 255));
}

bool LinkButton(const char* label) {
  // A real button, so it works from the keyboard too.
  float base = ImGui::GetCurrentWindow()->DC.CurrLineTextBaseOffset;
  ImVec2 ts = ImGui::CalcTextSize(label);
  ImVec2 p = ImGui::GetCursorScreenPos();
  bool clicked = ImGui::InvisibleButton(label, {ts.x, ts.y + base});
  auto* dl = ImGui::GetWindowDrawList();
  dl->AddText({p.x, p.y + base}, col::Accent, label);
  if (ImGui::IsItemHovered()) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    dl->AddLine({p.x, p.y + base + ts.y}, {p.x + ts.x, p.y + base + ts.y}, col::Accent);
  }
  return clicked;
}

bool KelvinSlider(const char* id, float* kelvin) {
  float sc = ImGui::GetStyle().FontScaleDpi;
  float w = ImGui::GetContentRegionAvail().x, h = ImGui::GetFrameHeight();
  ImVec2 p = ImGui::GetCursorScreenPos();
  for (int i : {ImGuiCol_FrameBg, ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive, ImGuiCol_SliderGrab, ImGuiCol_SliderGrabActive, ImGuiCol_Border})
    ImGui::PushStyleColor(ImGuiCol(i), ImVec4(0, 0, 0, 0));
  ImGui::SetNextItemWidth(w);
  bool changed = ImGui::SliderFloat(id, kelvin, kKelvinMin, kKelvinMax, "", ImGuiSliderFlags_AlwaysClamp);
  ImGui::PopStyleColor(6);
  if (changed) *kelvin = std::round(*kelvin / 50.f) * 50.f;
  auto* dl = ImGui::GetWindowDrawList();
  // Same travel as ImGui's grab, so the knob sits under the mouse.
  float inset = 2.f + ImGui::GetStyle().GrabMinSize * 0.5f;
  float x0 = p.x + inset, x1 = p.x + w - inset, cy = p.y + h * 0.5f, r = 5 * sc;
  constexpr int kSteps = 48;
  auto at = [&](int i) { return kKelvinMin + (kKelvinMax - kKelvinMin) * float(i) / kSteps; };
  dl->AddCircleFilled({x0, cy}, r, kelvin_color(kKelvinMin));
  dl->AddCircleFilled({x1, cy}, r, kelvin_color(kKelvinMax));
  for (int i = 0; i < kSteps; ++i) {
    ImU32 a = kelvin_color(at(i)), b = kelvin_color(at(i + 1));
    dl->AddRectFilledMultiColor({x0 + (x1 - x0) * i / kSteps, cy - r}, {x0 + (x1 - x0) * (i + 1) / kSteps, cy + r}, a, b, b, a);
  }
  float t = (std::clamp(*kelvin, kKelvinMin, kKelvinMax) - kKelvinMin) / (kKelvinMax - kKelvinMin);
  ImVec2 k{x0 + (x1 - x0) * t, cy};
  dl->AddCircleFilled(k, 11 * sc, col::Black);
  dl->AddCircleFilled(k, 9 * sc, kelvin_color(*kelvin));
  if (ImGui::IsItemHovered() || ImGui::IsItemActive()) dl->AddCircle(k, 12 * sc, IM_COL32_WHITE, 0, 1.5f * sc);
  return changed;
}

float CheckWidth(const char* label) { return 28 * ImGui::GetStyle().FontScaleDpi + ImGui::CalcTextSize(label).x; }

bool Check(const char* label, bool* on) {
  float sc = ImGui::GetStyle().FontScaleDpi, h = ImGui::GetFrameHeight(), b = 18 * sc;
  ImVec2 p = ImGui::GetCursorScreenPos();
  bool hit = ImGui::InvisibleButton(label, {CheckWidth(label), h});
  if (hit) *on = !*on;
  auto* dl = ImGui::GetWindowDrawList();
  ImVec2 a{p.x, p.y + (h - b) * 0.5f};
  bool hov = ImGui::IsItemHovered() || ImGui::IsItemFocused();
  dl->AddRectFilled(a, {a.x + b, a.y + b}, *on ? col::Accent : IM_COL32(24, 24, 24, 255), 5 * sc);
  if (!*on) dl->AddRect(a, {a.x + b, a.y + b}, hov ? IM_COL32(120, 120, 120, 255) : IM_COL32(70, 70, 70, 255), 5 * sc);
  if (*on) {
    ImVec2 pts[3] = {{a.x + b * .24f, a.y + b * .52f}, {a.x + b * .43f, a.y + b * .70f}, {a.x + b * .77f, a.y + b * .32f}};
    dl->AddPolyline(pts, 3, col::Black, 0, 2.2f * sc);
  }
  dl->AddText({p.x + 28 * sc, p.y + (h - ImGui::GetTextLineHeight()) * 0.5f}, col::Text, label);
  return hit;
}

bool SwitchRow(const char* label, bool* on) {
  float sc = ImGui::GetStyle().FontScaleDpi, w = ImGui::GetContentRegionAvail().x;
  ImGui::PushFont(fonts().bold, 0);
  float sw = 36 * sc, sh = 20 * sc;
  float tw = w - sw - 16 * sc;
  float th = ImGui::CalcTextSize(label, nullptr, false, tw).y;
  float h = std::max(th, 26 * sc);
  ImVec2 p = ImGui::GetCursorScreenPos();
  bool hit = ImGui::InvisibleButton("switch", {w, h});
  if (hit) *on = !*on;
  bool hov = ImGui::IsItemHovered() || ImGui::IsItemFocused();
  auto* dl = ImGui::GetWindowDrawList();
  dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {p.x, p.y + (h - th) * 0.5f}, col::Text, label, nullptr, tw);
  ImGui::PopFont();
  ImVec2 a{p.x + w - sw, p.y + (h - sh) * 0.5f};
  dl->AddRectFilled(a, {a.x + sw, a.y + sh}, *on ? (hov ? col::AccentHover : col::Accent) : (hov ? IM_COL32(66, 66, 66, 255) : IM_COL32(48, 48, 48, 255)), sh * 0.5f);
  dl->AddCircleFilled({*on ? a.x + sw - sh * 0.5f : a.x + sh * 0.5f, a.y + sh * 0.5f}, sh * 0.5f - 3 * sc, *on ? col::Black : IM_COL32(190, 190, 190, 255));
  if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  return hit;
}

void Dot(ImU32 color, float r, bool frame) {
  r *= ImGui::GetStyle().FontScaleDpi;
  ImVec2 p = ImGui::GetCursorScreenPos();
  float lh = ImGui::GetTextLineHeight();
  float h = frame ? std::max(ImGui::GetFrameHeight(), lh) : lh;
  if (frame) {
    ImGuiWindow* win = ImGui::GetCurrentWindow();
    win->DC.CurrLineTextBaseOffset = std::max(win->DC.CurrLineTextBaseOffset, (h - lh) * 0.5f);
  }
  ImGui::GetWindowDrawList()->AddCircleFilled({p.x + r, p.y + h * 0.5f}, r, color);
  ImGui::Dummy({r * 2, h});
}

void Badge(const char* text, ImU32 color) {
  ImGui::PushFont(fonts().bold, size::Small);
  ImVec2 ts = ImGui::CalcTextSize(text);
  float sc = ImGui::GetStyle().FontScaleDpi;
  ImVec2 pad{8 * sc, 3 * sc};
  ImVec2 p = ImGui::GetCursorScreenPos();
  float line = ImGui::GetFrameHeight();
  float y = p.y + (line - (ts.y + pad.y * 2)) * 0.5f;
  ImU32 bg = (color & 0x00FFFFFF) | (36u << 24);
  auto* dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled({p.x, y}, {p.x + ts.x + pad.x * 2, y + ts.y + pad.y * 2}, bg, 6 * sc);
  dl->AddText({p.x + pad.x, y + pad.y}, color, text);
  ImGui::Dummy({ts.x + pad.x * 2, line});
  ImGui::PopFont();
}

void Spinner(float radius, ImU32 color) {
  float sc = ImGui::GetStyle().FontScaleDpi;
  float r = radius * sc;
  float stroke = 2.5f * sc;
  float d = r * 2.f + stroke;
  float lh = ImGui::GetTextLineHeight();
  float h = std::max({ImGui::GetFrameHeight(), lh, d});
  // Align following SameLine() text vertically with the spinner's center on every row.
  ImGuiWindow* win = ImGui::GetCurrentWindow();
  win->DC.CurrLineTextBaseOffset = std::max(win->DC.CurrLineTextBaseOffset, (h - lh) * 0.5f);
  ImVec2 p = ImGui::GetCursorScreenPos();
  ImVec2 c{p.x + d * 0.5f, p.y + h * 0.5f};
  float t = float(ImGui::GetTime()) * 6.f;
  auto* dl = ImGui::GetWindowDrawList();
  dl->PathArcTo(c, r, t, t + 4.4f, 24);
  dl->PathStroke(color ? color : col::Accent, 0, stroke);
  ImGui::Dummy({d, h});
}

void Progress(float f, ImVec2 size, const char* overlay) {
  ImVec2 p = ImGui::GetCursorScreenPos();
  float w = size.x > 0 ? size.x : ImGui::GetContentRegionAvail().x;
  float h = size.y > 0 ? size.y : 6 * ImGui::GetStyle().FontScaleDpi;
  auto* dl = ImGui::GetWindowDrawList();
  float r = 2 * ImGui::GetStyle().FontScaleDpi;
  dl->AddRectFilled(p, {p.x + w, p.y + h}, IM_COL32(30, 30, 30, 255), r);
  if (f < 0) {  // indeterminate: a sliding segment
    float t = float(std::fmod(ImGui::GetTime() * 0.8, 1.0));
    float seg = w * 0.3f;
    float x0 = p.x + (w + seg) * t - seg;
    dl->PushClipRect(p, {p.x + w, p.y + h}, true);
    dl->AddRectFilled({x0, p.y}, {x0 + seg, p.y + h}, col::Accent, r);
    dl->PopClipRect();
  } else {
    dl->AddRectFilled(p, {p.x + std::max(r * 2, w * std::min(f, 1.f)), p.y + h}, col::Accent, r);
  }
  ImGui::Dummy({w, h});
  if (overlay) TextSmallDim("%s", overlay);
}

bool BeginCard(const char* id, ImVec2 size, bool highlight) {
  float sc = ImGui::GetStyle().FontScaleDpi;
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {20 * sc, 18 * sc});
  ImGui::PushStyleColor(ImGuiCol_Border, highlight ? accent_alpha(110) : col::Line);
  bool r = ImGui::BeginChild(id, size,
                             ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding |
                                 (size.y == 0 ? ImGuiChildFlags_AutoResizeY : 0),
                             ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleColor();
  ImGui::PopStyleVar();
  return r;
}
void EndCard() { ImGui::EndChild(); }

bool SegmentedTabs(const char* id, const std::vector<const char*>& labels, int* current, float height, float gap) {
  ImGui::PushID(id);
  bool changed = false;
  float sc = ImGui::GetStyle().FontScaleDpi;
  auto* dl = ImGui::GetWindowDrawList();
  ImGui::PushFont(fonts().bold, size::Body + 1);
  for (int i = 0; i < int(labels.size()); ++i) {
    if (i) ImGui::SameLine(0, gap > 0 ? gap : 28 * sc);
    ImVec2 ts = ImGui::CalcTextSize(labels[i]);
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::PushID(i);
    // Switch on press for mouse, on release for touch (so horizontal tab swipes don't accidentally switch tabs).
    ImGuiButtonFlags flags = (ImGui::GetIO().MouseSource == ImGuiMouseSource_TouchScreen)
                                 ? static_cast<ImGuiButtonFlags>(ImGuiButtonFlags_None)
                                 : static_cast<ImGuiButtonFlags>(ImGuiButtonFlags_PressedOnClick);
    if (ImGui::InvisibleButton("tab", {ts.x, height}, flags)) { *current = i; changed = true; }
    bool hov = ImGui::IsItemHovered();
    ImGui::PopID();
    bool sel = *current == i;
    ImU32 c = sel ? col::Text : (hov ? IM_COL32(190, 190, 190, 255) : col::TextDim);
    dl->AddText({p.x, p.y + (height - ts.y) * 0.5f - 2 * sc}, c, labels[i]);
    if (sel) dl->AddRectFilled({p.x, p.y + height - 3 * sc}, {p.x + ts.x, p.y + height}, col::Accent, 2 * sc);
  }
  ImGui::PopFont();
  ImGui::PopID();
  return changed;
}

bool Segmented(const char* id, const std::vector<const char*>& labels, int* current) {
  ImGui::PushID(id);
  float sc = ImGui::GetStyle().FontScaleDpi;
  auto* dl = ImGui::GetWindowDrawList();
  ImVec2 start = ImGui::GetCursorScreenPos();
  float pad = 4 * sc;
  float h = ImGui::GetFrameHeight();
  std::vector<float> widths;
  float total = pad;
  for (auto* l : labels) { widths.push_back(ImGui::CalcTextSize(l).x + 28 * sc); total += widths.back() + pad; }
  dl->AddRectFilled(start, {start.x + total, start.y + h + pad * 2}, IM_COL32(18, 18, 18, 255), 10 * sc);
  dl->AddRect(start, {start.x + total, start.y + h + pad * 2}, IM_COL32(44, 44, 44, 255), 10 * sc);
  bool changed = false;
  float x = start.x + pad;
  for (int i = 0; i < int(labels.size()); ++i) {
    ImGui::SetCursorScreenPos({x, start.y + pad});
    ImGui::PushID(i);
    if (ImGui::InvisibleButton("seg", {widths[i], h})) { *current = i; changed = true; }
    bool hov = ImGui::IsItemHovered();
    ImGui::PopID();
    bool sel = *current == i;
    if (sel) dl->AddRectFilled({x, start.y + pad}, {x + widths[i], start.y + pad + h}, IM_COL32(44, 44, 44, 255), 8 * sc);
    ImVec2 ts = ImGui::CalcTextSize(labels[i]);
    dl->AddText({x + (widths[i] - ts.x) * 0.5f, start.y + pad + (h - ts.y) * 0.5f},
                sel ? col::Text : (hov ? IM_COL32(200, 200, 200, 255) : col::TextDim), labels[i]);
    x += widths[i] + pad;
  }
  ImGui::SetCursorScreenPos(start);
  ImGui::Dummy({total, h + pad * 2});
  ImGui::PopID();
  return changed;
}

float RightAlign(float width) {
  float x = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - width;
  ImGui::SetCursorPosX(x);
  return x;
}

float ButtonWidth(const char* label, float min_w) {
  ImGui::PushFont(fonts().bold, 0.f);
  const char* end = ImGui::FindRenderedTextEnd(label);
  float w = ImGui::CalcTextSize(label, end).x + ImGui::GetStyle().FramePadding.x * 2;
  ImGui::PopFont();
  return std::max(w, min_w);
}

float RightEdge() { return ImGui::GetCurrentWindowRead()->WorkRect.Max.x; }

void Flow(float next_w) {
  float right = RightEdge();
  float x = ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x;
  if (x + next_w <= right + 0.5f) ImGui::SameLine();
}

float TextWidth(const char* text, float size) {
  ImGui::PushFont(fonts().bold, size);
  float w = ImGui::CalcTextSize(text).x;
  ImGui::PopFont();
  return w;
}

void VSpace(float px) { ImGui::Dummy({1, px * ImGui::GetStyle().FontScaleDpi}); }

}  // namespace lb::ui

#pragma once
#include <string>

namespace lb::ui {
// Reads the current GL back buffer and writes it as a PNG. Used by --screenshot.
bool save_framebuffer_png(const std::string& path, int width, int height);
}

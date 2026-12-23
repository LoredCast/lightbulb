#include "ui/i18n.h"

#include <cctype>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>

#include "ui/zh_hans_table.h"

namespace lb::ui {
namespace {

bool g_zh = false;
bool g_fixed = false;

bool is_chinese_tag(const char* tag) {
  if (!tag || !*tag) return false;
  std::string s = tag;
  for (auto& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  // zh, zh-Hans, zh_CN.UTF-8, ...
  return s.rfind("zh", 0) == 0;
}

const std::unordered_map<std::string, const char*>& table() {
  static const std::unordered_map<std::string, const char*> t = [] {
    std::unordered_map<std::string, const char*> m;
    m.reserve(sizeof(kZhHans) / sizeof(kZhHans[0]));
    for (const auto& e : kZhHans) m.emplace(e[0], e[1]);
    return m;
  }();
  return t;
}

}  // namespace

void set_language(const char* tag) {
  g_zh = is_chinese_tag(tag);
  g_fixed = true;
}

bool zh_hans() {
  if (!g_fixed) {
    const char* env = std::getenv("LIGHTBULB_LANG");
    if (!env) env = std::getenv("LC_ALL");
    if (!env) env = std::getenv("LC_MESSAGES");
    if (!env) env = std::getenv("LANG");
    g_zh = is_chinese_tag(env);
    g_fixed = true;
  }
  return g_zh;
}

const char* Tr(const char* en) {
  if (!en || !*en || !zh_hans()) return en;
  const auto& t = table();
  auto it = t.find(en);
  return it == t.end() ? en : it->second;
}

}  // namespace lb::ui

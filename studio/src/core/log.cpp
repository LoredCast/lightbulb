#include "core/log.h"

#include <cstdio>
#include <ctime>

namespace lb {

ActivityLog& ActivityLog::get() {
  static ActivityLog instance;
  return instance;
}

void ActivityLog::add(Level level, std::string text) {
  std::lock_guard lk(mu_);
  entries_.push_back({std::chrono::system_clock::now(), level, std::move(text)});
  constexpr size_t kMax = 2000;
  if (entries_.size() > kMax) entries_.erase(entries_.begin(), entries_.begin() + (entries_.size() - kMax));
  ++version_;
}

std::vector<LogEntry> ActivityLog::snapshot() const {
  std::lock_guard lk(mu_);
  return entries_;
}

uint64_t ActivityLog::version() const {
  std::lock_guard lk(mu_);
  return version_;
}

std::string format_time(std::chrono::system_clock::time_point t, bool utc_iso) {
  std::time_t tt = std::chrono::system_clock::to_time_t(t);
  std::tm tm{};
#if defined(_WIN32)
  if (utc_iso) gmtime_s(&tm, &tt); else localtime_s(&tm, &tt);
#else
  if (utc_iso) gmtime_r(&tt, &tm); else localtime_r(&tt, &tm);
#endif
  char buf[40];
  std::strftime(buf, sizeof buf, utc_iso ? "%Y-%m-%dT%H:%M:%SZ" : "%H:%M:%S", &tm);
  return buf;
}

std::string hex(uint64_t v, int width) {
  char buf[32];
  std::snprintf(buf, sizeof buf, "0x%0*llx", width, static_cast<unsigned long long>(v));
  return buf;
}

}  // namespace lb

// Thread-safe in-app activity log shown in the UI and written to the support bundle.
#pragma once

#include <chrono>
#include <mutex>
#include <string>
#include <vector>

namespace lb {

enum class Level { Info, Ok, Warn, Error };

struct LogEntry {
  std::chrono::system_clock::time_point when;
  Level level;
  std::string text;
};

class ActivityLog {
 public:
  static ActivityLog& get();
  void add(Level level, std::string text);
  std::vector<LogEntry> snapshot() const;
  uint64_t version() const;  // bumps on every add; cheap change detection for the UI

 private:
  mutable std::mutex mu_;
  std::vector<LogEntry> entries_;
  uint64_t version_ = 0;
};

inline void log_info(std::string t) { ActivityLog::get().add(Level::Info, std::move(t)); }
inline void log_ok(std::string t) { ActivityLog::get().add(Level::Ok, std::move(t)); }
inline void log_warn(std::string t) { ActivityLog::get().add(Level::Warn, std::move(t)); }
inline void log_error(std::string t) { ActivityLog::get().add(Level::Error, std::move(t)); }

std::string format_time(std::chrono::system_clock::time_point t, bool utc_iso = false);
std::string hex(uint64_t v, int width = 8);

}  // namespace lb

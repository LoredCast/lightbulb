// Thread-safe in-app activity log shown in the UI, written to a log file on disk
// (so a crash or a closed window still leaves a trace) and to the support bundle.
#pragma once

#include <chrono>
#include <cstdio>
#include <filesystem>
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

  // Also append every entry to `path` (one line each, flushed). The file rolls over to
  // `path`.1 at about 2 MB. Entries logged before this call are written first.
  void set_file(const std::filesystem::path& path);
  std::filesystem::path file() const;
  // The whole log as text, the same lines as the file, for the clipboard.
  std::string text() const;

  ~ActivityLog();

 private:
  void write_line_locked(const LogEntry& e);
  mutable std::mutex mu_;
  std::vector<LogEntry> entries_;
  uint64_t version_ = 0;
  std::filesystem::path file_path_;
  std::FILE* file_ = nullptr;
  size_t file_bytes_ = 0;
};

inline void log_info(std::string t) { ActivityLog::get().add(Level::Info, std::move(t)); }
inline void log_ok(std::string t) { ActivityLog::get().add(Level::Ok, std::move(t)); }
inline void log_warn(std::string t) { ActivityLog::get().add(Level::Warn, std::move(t)); }
inline void log_error(std::string t) { ActivityLog::get().add(Level::Error, std::move(t)); }

// "HH:MM:SS", with with_ms "HH:MM:SS.mmm"; utc_iso gives "YYYY-MM-DDTHH:MM:SS(.mmm)Z".
std::string format_time(std::chrono::system_clock::time_point t, bool utc_iso = false, bool with_ms = false);
// "2026-12-04 16:31:02.123 ERROR text": one log file line, also used for copying.
std::string format_entry(const LogEntry& e);
const char* level_name(Level l);
// "850 ms", "3.2 s", "2 min 05 s"
std::string format_duration(std::chrono::milliseconds d);
std::string hex(uint64_t v, int width = 8);

}  // namespace lb

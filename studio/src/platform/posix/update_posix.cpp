// Downloads with curl (or wget), and swaps the running program on Linux.
#include <sys/stat.h>
#include <unistd.h>

#include "platform/platform.h"

namespace lb::platform {
using namespace std::chrono_literals;

Status http_download(const std::string& url, const fs::path& dst, uint64_t max_bytes) {
  if (url.rfind("https://", 0) != 0) return err("Not a secure address: " + url);
  std::error_code ec;
  fs::remove(dst, ec);
  auto r = run_process({"curl", "-fsSL", "--proto", "=https", "--proto-redir", "=https", "--connect-timeout", "10", "--max-time", "170",
                        "--max-filesize", std::to_string(max_bytes), "-A", "lightbulb-studio", "-o", dst.string(), url}, {}, 180s);
  bool missing = !r || r->exit_code == 127;
  if (missing)
    r = run_process({"wget", "-q", "--https-only", "--timeout=15", "--tries=2", "-U", "lightbulb-studio", "-O", dst.string(), url}, {}, 180s);
  if (!r || r->exit_code == 127) return err("Install curl to download updates.");
  if (r->timed_out) return err("The download took too long.");
  if (r->exit_code != 0) return err(r->exit_code == 63 ? "The download has the wrong size." : r->exit_code == 22 || (missing && r->exit_code == 8) ? "Nothing to download there yet." : "No connection to GitHub.");
  if (fs::file_size(dst, ec) > max_bytes || ec) return err("The download has the wrong size.");
  return {};
}

#if defined(__linux__)
fs::path update_file() {
  std::error_code ec;
  fs::path exe = fs::read_symlink("/proc/self/exe", ec);
  return exe.parent_path() / ".lightbulb-studio.new";
}

Status install_update(const fs::path& file, const std::string& version) {
  std::error_code ec;
  fs::path exe = fs::read_symlink("/proc/self/exe", ec);
  if (ec) return err("Cannot find this program's file.");
  if (::chmod(file.c_str(), 0755) != 0) return err("Cannot make the new version runnable.");
  // It must start on this system before it replaces the working one.
  auto r = run_process({file.string(), "--version"}, {}, 10s);
  if (!r || r->exit_code != 0 || r->out.find(version) == std::string::npos)
    return err("The new version does not run on this system. Nothing was changed.");
  return atomic_replace(file, exe);
}

static fs::path g_restart;
void prepare_restart() {
  std::error_code ec;
  g_restart = fs::read_symlink("/proc/self/exe", ec);
  std::string s = g_restart.string();
  if (auto d = s.rfind(" (deleted)"); d != std::string::npos && d + 10 == s.size()) g_restart = s.substr(0, d);
}
void restart_if_prepared() {
  if (!g_restart.empty()) ::execl(g_restart.c_str(), g_restart.c_str(), static_cast<char*>(nullptr));
}
#else
fs::path update_file() { return data_dir() / "update"; }
Status install_update(const fs::path&, const std::string&) { return err("Download the new version from the releases page."); }
void prepare_restart() {}
void restart_if_prepared() {}
#endif
void clean_old_update() {
  std::error_code ec;
  fs::remove(update_file(), ec);
}
}  // namespace lb::platform

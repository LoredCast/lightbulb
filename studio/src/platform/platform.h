// Platform abstraction. Everything OS-specific sits behind this header.
// Implementations:
//   linux/platform_linux.cpp     (Wayland/X11 desktop, primary target)
//   macos/platform_macos.cpp     (Apple Silicon, /Volumes, diskutil)
//   windows/platform_windows.cpp (Windows 11, removable drive letters)
//   android/platform_android.cpp (documents API for cards, UsbManager for the camera)
//   posix/*.cpp                  (shared by Linux, macOS and Android)
#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/result.h"

namespace lb::platform {

namespace fs = std::filesystem;

// ---------------------------------------------------------------- volumes
struct Volume {
  fs::path mount;          // where the card is mounted, e.g. /run/media/me/LUMIX
  std::string label;       // human label ("LUMIX", "E:", ...)
  std::string device;      // block device / drive id, used for eject
  std::string fs_type;     // vfat, exfat, ...
  bool removable = false;  // the OS says this is removable media
  bool read_only = false;
  // Android: only a folder of the card (Android 11+ refuses the card's top folder in its
  // picker). Clips can be read; BULB.TXT, which must go in the top folder, cannot be installed.
  bool folder_only = false;
  long mount_id = 0;  // Linux: mountinfo id, larger is newer
};

// Mounted volumes that could be an SD card (FAT/exFAT or removable).
std::vector<Volume> list_candidate_volumes();

// Best-effort auto-mount of newly inserted unmounted removable FAT/exFAT cards (Linux).
// Skips `skip_device` (e.g. a card the user just ejected) unless empty.
void try_mount_unmounted_cards(const std::string& skip_device = {});

// Unmount and power off so the card can be pulled out safely.
Status eject_volume(const Volume& v);
// False where only the system settings can do it (Android).
bool can_eject();

// ---------------------------------------------------------------- folders
fs::path config_dir();  // settings.json lives here
fs::path data_dir();    // backups, exports, demo SD card
fs::path executable_dir();

// Open a folder or file in the system file manager. Best effort.
void reveal_in_file_manager(const fs::path& p);

// ---------------------------------------------------------------- durable files
// Flush file contents (fsync / FlushFileBuffers).
Status sync_file(const fs::path& p);
// Flush a directory entry so a rename survives power loss (no-op on Windows).
Status sync_dir(const fs::path& dir);
// Ask the OS to drop cached pages so a read-back really comes from the card. Best effort.
void drop_file_cache(const fs::path& p);
// Replace `to` with `from` atomically where the OS allows it.
Status atomic_replace(const fs::path& from, const fs::path& to);

// ---------------------------------------------------------------- processes
struct ProcessResult {
  int exit_code = -1;
  bool timed_out = false;
  std::string out;  // stdout
  std::string err;  // stderr
};

// Run a program to completion with a hard timeout. argv[0] is resolved via PATH.
Result<ProcessResult> run_process(const std::vector<std::string>& argv,
                                  const fs::path& cwd,
                                  std::chrono::milliseconds timeout);

// A long-lived child speaking a line protocol on stdin/stdout.
class LineProcess {
 public:
  virtual ~LineProcess() = default;
  virtual Status write_line(const std::string& line) = 0;
  // Reads one '\n'-terminated line. Fails on timeout or EOF.
  virtual Result<std::string> read_line(std::chrono::milliseconds timeout) = 0;
  virtual bool alive() = 0;
  virtual std::string drain_stderr() = 0;
};

Result<std::unique_ptr<LineProcess>> spawn_line_process(const std::vector<std::string>& argv,
                                                        const fs::path& cwd);

// ---------------------------------------------------------------- updates
// HTTPS download to a file. Fails when it is larger than max_bytes.
Status http_download(const std::string& url, const fs::path& dst, uint64_t max_bytes);
fs::path update_file();  // where a new version of this app is downloaded to
// Puts the downloaded version in place (Android: asks the system to install it).
Status install_update(const fs::path& file, const std::string& version);
void prepare_restart();      // start the new version when main() ends
void restart_if_prepared();
void clean_old_update();     // at start: remove leftovers

// Default Python interpreter name for this OS ("python3" or "py").
std::string default_python();

}  // namespace lb::platform

// Linux desktop (Wayland first, X11 works too).
#include <unistd.h>

#include <cstdlib>
#include <fstream>
#include <set>
#include <sstream>

#include "core/log.h"
#include "platform/platform.h"

namespace lb::platform {

namespace {

fs::path home() {
  const char* h = std::getenv("HOME");
  return h ? fs::path(h) : fs::path("/tmp");
}

fs::path xdg(const char* var, const char* fallback) {
  const char* v = std::getenv(var);
  return (v && *v) ? fs::path(v) : home() / fallback;
}

// /proc/self/mountinfo escapes spaces etc. as \040.
std::string unescape(const std::string& s) {
  std::string o;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '\\' && i + 3 < s.size()) {
      o += char(std::stoi(s.substr(i + 1, 3), nullptr, 8));
      i += 3;
    } else {
      o += s[i];
    }
  }
  return o;
}

bool sysfs_removable(const std::string& dev) {
  // /dev/sdb1 -> sdb, /dev/mmcblk0p1 -> mmcblk0
  std::string name = fs::path(dev).filename().string();
  if (name.empty()) return false;
  fs::path cls = fs::path("/sys/class/block") / name;
  std::error_code ec;
  fs::path real = fs::canonical(cls, ec);
  if (ec) return false;
  // Partition -> parent disk directory
  fs::path disk = fs::exists(real / "partition") ? real.parent_path() : real;
  if (disk.filename().string().rfind("mmcblk", 0) == 0) return true;  // SD/MMC reader
  std::ifstream f(disk / "removable");
  int v = 0;
  f >> v;
  if (v == 1) return true;
  // USB/MMC card readers often report removable=0; check the bus path too.
  std::string rs = real.string();
  return rs.find("/usb") != std::string::npos || rs.find("/mmc") != std::string::npos;
}

}  // namespace

void try_mount_unmounted_cards(const std::string& skip_device) {
  using namespace std::chrono_literals;
  // Detect unmounted removable FAT/exFAT partitions (common on Wayland desktops
  // without an active file-manager automounter or after re-inserting an SD card).
  auto r = run_process({"lsblk", "-nrpo", "NAME,FSTYPE,MOUNTPOINT,RM,TRAN"}, {}, 3s);
  if (!r || r->exit_code != 0) return;
  std::istringstream iss(r->out);
  std::string line;
  while (std::getline(iss, line)) {
    // Parse whitespace-delimited fields carefully (MOUNTPOINT may be empty!).
    // Use lsblk -P? Even simpler: inspect NAME, FSTYPE, RM via /sys/class/block.
    std::istringstream ls(line);
    std::string name, fstype;
    if (!(ls >> name >> fstype)) continue;
    if (name.rfind("/dev/", 0) != 0) continue;
    if (!skip_device.empty() && name == skip_device) continue;
    if (fstype != "exfat" && fstype != "vfat" && fstype != "msdos" && fstype != "fat") continue;
    if (!sysfs_removable(name)) continue;
    // Check if already mounted in /proc/self/mountinfo before invoking udisksctl.
    bool mounted = false;
    {
      std::ifstream mf("/proc/self/mountinfo");
      std::string ml;
      while (std::getline(mf, ml)) {
        if (ml.find(" " + name + " ") != std::string::npos) { mounted = true; break; }
      }
    }
    if (mounted) continue;
    auto m = run_process({"udisksctl", "mount", "--no-user-interaction", "-b", name}, {}, 8s);
    if (m && m->exit_code == 0) {
      log_info("Auto-mounted SD card: " + name);
    }
  }
}

std::vector<Volume> list_candidate_volumes() {
  std::vector<Volume> out;
  std::ifstream f("/proc/self/mountinfo");
  std::string line;
  static const std::set<std::string> kFs = {
      "vfat", "exfat", "msdos", "fat", "fuseblk", "fuse.exfat", "fuse.vfat", "fuse.exfat-fuse", "ntfs3",
  };
  static const std::set<std::string> kRemovableOnlyFs = {"ext4", "f2fs"};
  while (std::getline(f, line)) {
    auto dash = line.find(" - ");
    if (dash == std::string::npos) continue;
    std::istringstream pre(line.substr(0, dash)), post(line.substr(dash + 3));
    std::string id, parent, majmin, root, mnt, opts;
    pre >> id >> parent >> majmin >> root >> mnt >> opts;
    std::string fstype, source, superopts;
    post >> fstype >> source >> superopts;
    bool rem = sysfs_removable(source);
    bool is_fuse = fstype.rfind("fuse", 0) == 0;
    if (!kFs.count(fstype) && !(rem && (kRemovableOnlyFs.count(fstype) || is_fuse))) continue;
    mnt = unescape(mnt);
    // Never offer the EFI system partition or other system mounts.
    if (mnt == "/" || mnt.rfind("/boot", 0) == 0 || mnt.rfind("/efi", 0) == 0) continue;
    // A card pulled while a file on it was open leaves its old mount behind. Its device is
    // gone (or now belongs to the reinserted card, mounted again elsewhere): skip it.
    if (source.rfind("/dev/", 0) == 0 && !fs::exists("/sys/dev/block/" + majmin)) continue;
    Volume v;
    v.mount_id = std::atol(id.c_str());
    v.mount = mnt;
    v.label = fs::path(mnt).filename().string();
    v.device = source;
    v.fs_type = fstype;
    v.removable = rem;
    v.read_only = (opts.rfind("ro", 0) == 0 && (opts.size() == 2 || opts[2] == ','));
    out.push_back(v);
  }
  // The same device mounted twice: only the newest mount shows what is on the card now.
  std::erase_if(out, [&](const Volume& v) {
    if (v.device.rfind("/dev/", 0) != 0) return false;
    for (const auto& o : out)
      if (o.device == v.device && o.mount_id > v.mount_id) return true;
    return false;
  });
  return out;
}

bool can_eject() { return true; }

Status eject_volume(const Volume& v) {
  using namespace std::chrono_literals;
  if (v.device.rfind("/dev/", 0) == 0) {
    auto r = run_process({"udisksctl", "unmount", "--no-user-interaction", "-b", v.device}, {}, 20s);
    if (r && r->exit_code == 0) {
      // Power-off cuts the reader so it is safe to pull; harmless if it fails (built-in readers).
      (void)run_process({"udisksctl", "power-off", "--no-user-interaction", "-b", v.device}, {}, 10s);
      return {};
    }
    std::string why = r ? (r->err.empty() ? r->out : r->err) : r.error();
    auto g = run_process({"gio", "mount", "-u", v.mount.string()}, {}, 20s);
    if (g && g->exit_code == 0) return {};
    return err("Could not eject " + v.label + ": " + why);
  }
  auto g = run_process({"gio", "mount", "-u", v.mount.string()}, {}, 20s);
  if (g && g->exit_code == 0) return {};
  return err("Could not eject " + v.label + ". Use your file manager to eject it.");
}

fs::path config_dir() { return xdg("XDG_CONFIG_HOME", ".config") / "lightbulb-studio"; }
fs::path data_dir() { return xdg("XDG_DATA_HOME", ".local/share") / "lightbulb-studio"; }

fs::path executable_dir() {
  std::error_code ec;
  auto p = fs::read_symlink("/proc/self/exe", ec);
  return ec ? fs::current_path() : p.parent_path();
}

void reveal_in_file_manager(const fs::path& p) {
  std::error_code ec;
  using namespace std::chrono_literals;
  fs::path target = fs::is_directory(p, ec) ? p : p.parent_path();
  // xdg-open returns quickly; keep the timeout short so the worker isn't held.
  (void)run_process({"xdg-open", target.string()}, {}, 5s);
}

std::string default_python() { return "python3"; }

}  // namespace lb::platform

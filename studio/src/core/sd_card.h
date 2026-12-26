// SD card discovery and safe deployment of BULB.TXT.
#pragma once

#include <atomic>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "core/result.h"
#include "platform/platform.h"

namespace lb {

struct SdCard {
  platform::Volume vol;
  bool has_dcim = false, has_data = false, has_bulb = false, has_bulbx = false, looks_like_camera_card = false;
  uint64_t bulb_size = 0;
  std::string bulb_sha256;   // empty when BULB.TXT absent
  uint64_t bulbx_size = 0;
  std::string bulbx_sha256;  // empty when BULBX.TXT absent
  uint64_t free_bytes = 0, total_bytes = 0;
  bool manual = false;      // added by the user rather than detected
};

struct LocalBuild {
  std::filesystem::path path;
  bool exists = false;
  uint64_t size = 0;
  std::string sha256;
  std::string mtime;
};

// reuse_hashes: skip re-reading a BULB.TXT whose size and time did not change since
// the last scan. Meant for the background rescan; installs always hash the real file.
LocalBuild inspect_local_build(const std::filesystem::path& bulb_txt, bool reuse_hashes = false);
SdCard inspect_card(const platform::Volume& v, bool reuse_hashes = false);
std::vector<SdCard> scan_cards(const std::vector<std::filesystem::path>& manual_paths, bool reuse_hashes = false);
void forget_hashes();

// Progress callback: (stage text, fraction 0..1). Return false to cancel.
using Progress = std::function<bool(const std::string&, float)>;

struct DeployReport {
  std::filesystem::path dst;
  uint64_t bytes = 0;
  std::string sha256;
  bool replaced_existing = false;
  std::filesystem::path backup;  // previous BULB.TXT kept here
  std::string movie_hint;
  std::string data_note;  // what was done about the DATA folder, if anything
};

// Copies BULB.TXT (or BULBX.TXT for S5 IIX) onto the card:
//   free-space + writability checks -> write <STEM>.NEW in chunks -> fsync ->
//   read back and SHA-256 verify -> keep old file as <STEM>.BAK -> atomic rename ->
//   fsync directory -> verify the final file once more.
// The card is never left without a working binary if anything fails.
Result<DeployReport> deploy_bulb(const std::filesystem::path& src, const std::filesystem::path& sd_root,
                                 const Progress& progress, const std::string& target_name = "BULB.TXT");

// Small-file version of the same procedure (used for BULBCFG.TXT).
Status write_file_safely(const std::filesystem::path& dst, std::span<const unsigned char> bytes,
                         const std::string& backup_name);

struct LogFile {
  std::filesystem::path path;
  std::string name;
  uint64_t size = 0;
  std::string mtime;
};
std::vector<LogFile> list_sd_logs(const std::filesystem::path& sd_root);
Result<std::string> read_text_file(const std::filesystem::path& p, size_t max_bytes);

std::string human_bytes(uint64_t b);

}  // namespace lb

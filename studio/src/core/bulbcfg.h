// <SD>/DATA/BULBCFG.TXT: "key=int" lines read by Lightbulb OS at boot.
#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "core/result.h"
#include "core/modes.h"

namespace lb {

constexpr int kBulbCfgVersion = 11;

struct BulbConfig {
  bool exists = false;
  std::filesystem::path path;
  std::map<std::string, long long> values;  // without "version"
  std::string raw;
  std::vector<std::string> ignored_lines;   // lines that were not key=int
};

// Separate from the USB patch selection. Missing choices start at stock.
struct CardPatchChoices {
  std::map<std::string, int> patches;
  ModeSet modes;
  bool keep_on_exit = false;
  bool operator==(const CardPatchChoices&) const = default;
  fw::TargetKind target = fw::TargetKind::S5II;
  static CardPatchChoices from(const BulbConfig& cfg, fw::TargetKind target = fw::TargetKind::S5II);
  std::map<std::string, long long> values() const;
};

BulbConfig parse_bulbcfg(const std::string& text);
std::string render_bulbcfg(const std::map<std::string, long long>& values);

Result<BulbConfig> read_bulbcfg(const std::filesystem::path& sd_root);

// Merges `updates` into the existing file (other keys are preserved), writes it
// atomically, keeps the previous file as BULBCFG.BAK and verifies the result.
Status write_bulbcfg(const std::filesystem::path& sd_root, const std::map<std::string, long long>& updates,
                     const std::vector<std::string>& remove_keys = {}, const BulbConfig* expected = nullptr);

}  // namespace lb

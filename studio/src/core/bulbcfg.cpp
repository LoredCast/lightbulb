#include "core/bulbcfg.h"

#include <fstream>
#include <sstream>

#include "core/card_io.h"
#include "core/sd_card.h"

namespace lb {

namespace fs = std::filesystem;

static std::string trim(const std::string& s) {
  size_t a = s.find_first_not_of(" \t\r\n");
  if (a == std::string::npos) return "";
  size_t b = s.find_last_not_of(" \t\r\n");
  return s.substr(a, b - a + 1);
}

CardPatchChoices CardPatchChoices::from(const BulbConfig& cfg, fw::TargetKind target) {
  CardPatchChoices out;
  out.target = target;
  auto value = [&](const std::string& key) {
    auto it = cfg.values.find(key);
    return it == cfg.values.end() ? 0LL : it->second;
  };
  for (const auto& p : builtin_catalog_for(target).patches) {
    auto v = value("patch." + p.id);
    out.patches[p.id] = v >= 0 && size_t(v) < p.choices.size() ? int(v) : 0;
  }
  for (const auto& m : builtin_modes_for(target).modes)
    if (value("patch." + m.id)) out.modes.insert(m.id);
  out.keep_on_exit = value("tdnr_keep_on_exit") != 0;
  return out;
}

std::map<std::string, long long> CardPatchChoices::values() const {
  std::map<std::string, long long> out;
  for (const auto& [id, v] : patches) out["patch." + id] = v;
  for (const auto& m : builtin_modes_for(target).modes) out["patch." + m.id] = modes.count(m.id);
  out["tdnr_keep_on_exit"] = keep_on_exit;
  return out;
}

BulbConfig parse_bulbcfg(const std::string& text) {
  BulbConfig c;
  c.raw = text;
  std::istringstream in(text);
  std::string line;
  while (std::getline(in, line)) {
    auto eq = line.find('=');
    if (eq == std::string::npos) {
      if (!trim(line).empty()) c.ignored_lines.push_back(line);
      continue;
    }
    std::string k = trim(line.substr(0, eq)), v = trim(line.substr(eq + 1));
    try {
      size_t used = 0;
      long long n = std::stoll(v, &used, 10);
      if (used != v.size() || k.empty()) throw std::invalid_argument("x");
      if (k != "version") c.values[k] = n;
    } catch (...) {
      c.ignored_lines.push_back(line);
    }
  }
  // The OS accepts older spellings. Resolve them before rendering the
  // patch switches so switching a patch off cannot resurrect its old key.
  static constexpr std::pair<const char*, const char*> aliases[] = {
      {"tdnr_preset", "patch.tdnr_wght"}, {"patch_tdnr_alpha_bypass", "patch.tdnr_alpha"},
      {"patch_r2y_ynr_off", "patch.r2y_ynr"}, {"patch_r2y_edge_off", "patch.r2y_edge"},
      {"patch_r2y_edgenr_cnr_off", "patch.r2y_edgenr_cnr"},
      {"patch_cnr_otf_c_off", "patch.cnr_otf_c"}, {"patch_b2r_hpf_off", "patch.b2r_hpf"},
  };
  for (auto [old, key] : aliases) {
    auto it = c.values.find(old);
    if (it == c.values.end()) continue;
    c.values.try_emplace(key, it->second);
    c.values.erase(it);
  }
  return c;
}

std::string render_bulbcfg(const std::map<std::string, long long>& values) {
  std::string out = "version=" + std::to_string(kBulbCfgVersion) + "\n";
  for (auto& [k, v] : values)
    if (k != "version") out += k + "=" + std::to_string(v) + "\n";
  return out;
}

namespace {
// Reads one candidate file. A missing file is not an error.
Result<BulbConfig> read_cfg_file(const fs::path& p) {
  BulbConfig c;
  c.path = p;
  std::error_code ec;
  if (auto* b = card_backend(p)) {
    if (!b->stat(p.generic_string()).exists) return c;
    auto r = b->read(p.generic_string(), 1024 * 1024);
    if (!r) return err(r.error());
    c = parse_bulbcfg(std::string(r->begin(), r->end()));
  } else {
    if (!fs::is_regular_file(p, ec)) {
      if (ec && ec != std::errc::no_such_file_or_directory) return err("Cannot check " + p.string());
      return c;
    }
    std::ifstream f(p, std::ios::binary);
    if (!f) return err("Cannot open " + p.string());
    std::stringstream ss;
    ss << f.rdbuf();
    c = parse_bulbcfg(ss.str());
  }
  c.exists = true;
  c.path = p;
  return c;
}
}  // namespace

// Same order as the camera: DATA/BULBCFG.TXT, else the root copy that the
// camera saves on a card without a DATA folder (it cannot create folders).
// Saving always writes DATA, which then takes precedence on both sides.
Result<BulbConfig> read_bulbcfg(const fs::path& sd_root) {
  auto c = read_cfg_file(sd_root / "DATA" / "BULBCFG.TXT");
  if (!c || c->exists) return c;
  auto root = read_cfg_file(sd_root / "BULBCFG.TXT");
  if (!root || root->exists) return root;
  return c;
}

Status write_bulbcfg(const fs::path& sd_root, const std::map<std::string, long long>& updates,
                     const std::vector<std::string>& remove_keys, const BulbConfig* expected) {
  std::error_code ec;
  auto* b = card_backend(sd_root);
  if (b ? !b->stat(sd_root.generic_string()).dir : !fs::is_directory(sd_root, ec)) return err("SD card folder not found: " + sd_root.string());
  auto cur = read_bulbcfg(sd_root);
  if (!cur) return err(cur.error());
  if (expected && (expected->exists != cur->exists || CardPatchChoices::from(*cur) != CardPatchChoices::from(*expected)))
    return err("Patch settings changed on the card. Load from card and review your changes before saving.");
  auto values = cur->values;
  for (auto& k : remove_keys) values.erase(k);
  for (auto& [k, v] : updates) values[k] = v;
  std::string text = render_bulbcfg(values);
  std::vector<unsigned char> bytes(text.begin(), text.end());
  return write_file_safely(sd_root / "DATA" / "BULBCFG.TXT", bytes, "BULBCFG.BAK");
}

}  // namespace lb

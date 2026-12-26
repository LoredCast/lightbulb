#include "core/support_bundle.h"

#include <cctype>
#include <fstream>

#include "core/bulbcfg.h"
#include "core/card_io.h"
#include "core/log.h"
#include "core/sd_card.h"
#include "nlohmann/json.hpp"

namespace lb {

namespace fs = std::filesystem;
using nlohmann::json;

Result<fs::path> export_support_bundle(Camera* cam, const Settings& s, const std::optional<fs::path>& sd_root,
                                       const fs::path& out_dir) {
  auto now = std::chrono::system_clock::now();
  std::string stamp = format_time(now, true);
  std::string file_stamp;
  for (char c : stamp)
    if (std::isdigit(static_cast<unsigned char>(c))) file_stamp += c;
  file_stamp.insert(8, "_");

  json b;
  b["generated_utc"] = stamp;
  b["app"] = "Lightbulb Studio 2 (native)";
  b["demo_mode"] = s.demo_mode;
  auto lb = inspect_local_build(s.bulb_path());
  b["local_build"] = {{"path", lb.path.string()}, {"exists", lb.exists}, {"size", lb.size}, {"sha256", lb.sha256}, {"mtime", lb.mtime}};

  if (cam) {
    auto st = cam->status();
    if (st) {
      json ps = json::object();
      for (auto& [k, v] : st->patch_states) ps[k] = v;
      b["camera"] = {{"connected", true},
                     {"link", st->link_name},
                     {"preconditions", {{"ok", st->pre.ok}, {"model", hex(st->pre.model, 4)}, {"fw16", hex(st->pre.fw16, 4)}, {"nr10", hex(st->pre.nr10, 4)}}},
                     {"anchors", {{"op66", hex(st->op66)}, {"sitea", hex(st->sitea)}, {"siteb", hex(st->siteb)}}},
                     {"os_running", st->os_running},
                     {"uptime_ms", st->uptime_ms},
                     {"boot_hook_armed", st->boot_hook_armed},
                     {"btn_boot_diag", std::vector<uint32_t>(st->btn, st->btn + 7)},
                     {"stage1_diag", std::vector<uint32_t>(st->stage1, st->stage1 + 6)},
                     {"imx410", {{"idx", st->imx_idx}, {"label", st->imx_label}, {"ptr", hex(st->imx_ptr, 9)}}},
                     {"patch_states", ps}};
      if (auto* body = st->pre.body()) {
        b["camera"]["product"] = body->product;
        b["camera"]["firmware"] = body->version;
      }
      if (!st->pre.has_os_layout()) {
        auto& c = b["camera"];
        for (auto k : {"anchors", "os_running", "uptime_ms", "boot_hook_armed", "btn_boot_diag", "stage1_diag", "patch_states"})
          c.erase(k);
        c["preconditions"].erase("nr10");
        if (st->crop_w && st->crop_h) c["imx410"]["crop"] = {st->crop_w, st->crop_h};
      }
    } else {
      b["camera"] = {{"connected", false}, {"error", st.error()}};
    }
    if (st && st->pre.has_os_layout()) {
      if (auto lg = cam->read_logs()) b["ram_log"] = lg->ram_log;
      else b["ram_log_error"] = lg.error();
    }
  } else {
    b["camera"] = {{"connected", false}};
  }

  std::error_code dir_ec;
  if (sd_root && (card_backend(*sd_root) || fs::is_directory(*sd_root, dir_ec))) {
    if (auto cfg = read_bulbcfg(*sd_root)) {
      json vals = json::object();
      for (auto& [k, v] : cfg->values) vals[k] = v;
      b["sd_config"] = {{"exists", cfg->exists}, {"values", vals}, {"raw", cfg->raw}};
    }
    json logs = json::array();
    auto files = list_sd_logs(*sd_root);
    for (size_t i = 0; i < files.size() && i < 12; ++i) {
      auto name = files[i].name;
      for (char& c : name) c = char(std::toupper(static_cast<unsigned char>(c)));
      if (name.starts_with("RTDMP") || name == "RTDUMP_RANGES.JSON" || name == "UNVERIFIED.JSON") continue;
      auto t = read_text_file(files[i].path, 65536);
      logs.push_back({{"name", files[i].name}, {"size", files[i].size}, {"content", t ? *t : "<read error: " + t.error() + ">"}});
    }
    b["sd_logs"] = logs;
  }

  json act = json::array();
  for (auto& e : ActivityLog::get().snapshot())
    act.push_back(format_time(e.when, true, true) + " " + level_name(e.level) + " " + e.text);
  b["activity"] = act;
  b["activity_log_file"] = ActivityLog::get().file().string();

  std::error_code ec;
  fs::create_directories(out_dir, ec);
  if (ec) return err("Cannot create " + out_dir.string() + ": " + ec.message());
  fs::path out = out_dir / ("lightbulb_support_" + file_stamp + ".json");
  std::ofstream f(out);
  if (!f) return err("Cannot write " + out.string());
  // Logs can contain arbitrary bytes; never let a bad byte abort the export.
  f << b.dump(2, ' ', false, json::error_handler_t::replace);
  if (!f.flush()) return err("Cannot write " + out.string());
  return out;
}

}  // namespace lb

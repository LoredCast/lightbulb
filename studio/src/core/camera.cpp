#include "core/camera.h"

#include <chrono>
#include <cstdio>
#include <thread>
#include <fstream>
#include <set>
#include <sstream>

#include "core/camera_consts.h"
#include "core/guardrails.h"
#include "core/log.h"
#include "core/shutdown.h"
#include "nlohmann/json.hpp"
#include "platform/platform.h"

namespace lb {

namespace fs = std::filesystem;
using namespace fw;
using nlohmann::json;

#define LB_READ(var, expr)                 \
  auto var##_r = (expr);                   \
  if (!var##_r) return err(var##_r.error()); \
  auto var = *var##_r

static uint32_t le32(const std::vector<uint8_t>& b, size_t off) {
  if (off + 4 > b.size()) return 0;
  return uint32_t(b[off]) | uint32_t(b[off + 1]) << 8 | uint32_t(b[off + 2]) << 16 | uint32_t(b[off + 3]) << 24;
}

std::string Preconditions::explain() const {
  if (ok) return "Lumix S5 II on firmware 3.7, stock noise tables: ready.";
  std::string s;
  if (model != MODEL_EXPECTED) s += "This is not a Lumix S5 II (model " + hex(model, 4) + "). ";
  if (fw16 != FW_LOW16_EXPECTED) s += "Firmware is not 3.7 (" + hex(fw16, 4) + "). Lightbulb OS v1.3 only supports FW 3.7. ";
  if (nr10 != TDNR_NR10_STOCK) s += "Noise tables are not stock (" + hex(nr10, 4) + "); power-cycle the camera. ";
  return s;
}

std::pair<int, std::string> imx410_label(uint64_t mode_ptr) {
  static const std::map<int, std::string> names = {
      {0, "6K 6064x4040 14b"},           {1, "6K 6064x4040 1x1"},
      {4, "6K 6064x1342 (4.52:1 Pano)"}, {5, "2K 2020x1342 3x3"},
      {10, "2K 2020x672 (3:1 Strip)"},   {11, "3K 3032x1708 2x2"},
      {12, "3K 3032x2012 (3:2 Fast OG)"}, {13, "3K 3032x952 (3.18:1 Ultra)"},
      {14, "3K 3032x1152 (120p Scope)"}, {20, "6K 6064x2360 (2.57:1 Scope 15ms)"},
      {21, "4K 4160x2772 (APS-C 3:2)"},  {22, "4K 4160x2320 (APS-C 16:9)"},
  };
  if (mode_ptr >= IMX410_MODES_BASE_VA && mode_ptr < IMX410_MODES_BASE_VA + 24 * 0xC0) {
    uint64_t rel = mode_ptr - IMX410_MODES_BASE_VA;
    if (rel % 0xC0 == 0) {
      int idx = int(rel / 0xC0);
      auto it = names.find(idx);
      return {idx, it != names.end() ? it->second : "Mode #" + std::to_string(idx)};
    }
  }
  return {-1, "UNKNOWN"};
}

// ------------------------------------------------------------------ backup store
std::string BackupStore::key(OpKind k, uint64_t addr) {
  char buf[48];
  std::snprintf(buf, sizeof buf, "%s:0x%09llx", kind_name(k), static_cast<unsigned long long>(addr));
  return buf;
}

Status BackupStore::load() {
  cells_.clear();
  std::error_code ec;
  if (path_.empty() || !fs::exists(path_, ec)) return {};
  try {
    std::ifstream f(path_);
    json j = json::parse(f);
    for (auto& [k, v] : j.at("cells").items()) cells_[k] = v.get<uint32_t>();
  } catch (const std::exception& e) {
    return err("Backup file " + path_.string() + " is unreadable (" + e.what() +
               "). It was left untouched; restore-to-stock may be incomplete.");
  }
  return {};
}

Status BackupStore::save() const {
  if (path_.empty()) return {};
  json j;
  j["cells"] = json::object();
  for (auto& [k, v] : cells_) j["cells"][k] = v;
  std::error_code ec;
  fs::create_directories(path_.parent_path(), ec);
  fs::path tmp = path_;
  tmp += ".tmp";
  {
    std::ofstream f(tmp, std::ios::trunc);
    if (!f) return err("Cannot write backup " + tmp.string());
    f << j.dump(2);
    if (!f.flush()) return err("Cannot write backup " + tmp.string());
  }
  LB_TRY(platform::sync_file(tmp));
  return platform::atomic_replace(tmp, path_);
}

// ------------------------------------------------------------------ camera
Camera::Camera(std::unique_ptr<Link> link, fs::path backup_path)
    : link_(std::move(link)), backup_(link_->is_mock() ? fs::path{} : std::move(backup_path)), cat_(builtin_catalog()) {
  if (auto s = backup_.load(); !s) log_warn(s.error());
}

Result<uint32_t> Camera::read_cell(OpKind k, uint64_t addr) {
  if (is16(k)) {
    auto r = link_->read16(addr);
    if (!r) return err(r.error());
    return uint32_t(*r);
  }
  return link_->read32(addr);
}

Status Camera::write_cell(OpKind k, uint64_t addr, uint32_t v) {
  return is16(k) ? link_->write16(addr, uint16_t(v)) : link_->write32(addr, v);
}

Result<Preconditions> Camera::check_preconditions() {
  Preconditions p;
  LB_READ(model, link_->read16(MODEL_VA));
  LB_READ(fw, link_->read32(FW_VA));
  LB_READ(nr10, link_->read16(TDNR_NR10_VA));
  p.model = model;
  p.fw16 = uint16_t(fw & 0xFFFF);
  p.nr10 = nr10;
  p.ok = p.model == MODEL_EXPECTED && p.fw16 == FW_LOW16_EXPECTED && p.nr10 == TDNR_NR10_STOCK;
  return p;
}

Result<CameraStatus> Camera::status() {
  CameraStatus s;
  s.mock = link_->is_mock();
  s.link_name = link_->describe();
  LB_READ(pre, check_preconditions());
  s.pre = pre;
  LB_READ(op66, link_->read32(OP66_VA));
  LB_READ(sitea, link_->read32(SITEA_VA));
  LB_READ(siteb, link_->read32(SITEB_VA));
  s.op66 = op66; s.sitea = sitea; s.siteb = siteb;
  s.op66_stock = op66 == OP66_STOCK;
  s.sitea_stock = sitea == SITEA_STOCK;
  s.siteb_stock = siteb == SITEB_STOCK;

  LB_READ(btn, link_->read_bytes(BTN_DIAG_BASE_UNCACHED, 28));
  for (int i = 0; i < 7; ++i) s.btn[i] = le32(btn, 4 * i);
  s.boot_hook_armed = s.btn[1] == BOOT_MAGIC && !s.sitea_stock;

  LB_READ(s1, link_->read_bytes(STAGE1_DIAG_BASE_UNCACHED, 24));
  for (int i = 0; i < 6; ++i) s.stage1[i] = le32(s1, 4 * i);

  LB_READ(st, link_->read_bytes(STATUS_PAGE_UNCACHED, 152));
  s.status_magic = le32(st, 0);
  if (s.status_magic == STATUS_RUNNING || s.status_magic == STATUS_CLEAN_EXIT || s.status_magic == STATUS_ERROR) {
    // rig.py decode_status() layout ("<18Ii13I2Q2I")
    s.heartbeat = le32(st, 4);
    s.uptime_ms = le32(st, 8);
    s.active_mod_id = le32(st, 12);
    s.active_mod_state = le32(st, 16);
    s.log_len = le32(st, 32);
    s.loaded_size = le32(st, 36);
    s.last_cmd_rc = int32_t(le32(st, 72));
    s.err_count = le32(st, 92);
    s.os_state = s.status_magic == STATUS_RUNNING ? CameraStatus::OsState::Running
               : s.status_magic == STATUS_CLEAN_EXIT ? CameraStatus::OsState::CleanExit
                                                     : CameraStatus::OsState::Error;
    // Match kern_main.c:1435: DRAM can retain stale STATUS_RUNNING across a power cycle
    // while siteA reverts to stock, so only treat Lightbulb OS as live if siteA is hooked.
    s.os_running = (s.os_state == CameraStatus::OsState::Running) && !s.sitea_stock && !s.boot_hook_armed;
  } else {
    // Legacy layout as read by the old Studio bridge
    s.os_running = s.status_magic == STATUS_MAGIC && !s.sitea_stock && s.btn[1] != BOOT_MAGIC;
    s.os_state = s.os_running ? CameraStatus::OsState::Running : CameraStatus::OsState::NotLoaded;
    s.heartbeat = le32(st, 8);
    s.uptime_ms = le32(st, 12);
    s.active_mod_id = le32(st, 16);
    s.log_len = le32(st, 36);
    s.loaded_size = le32(st, 40);
  }

  LB_READ(lo, link_->read32(IMX410_MODE_PTR_VA));
  LB_READ(hi, link_->read32(IMX410_MODE_PTR_VA + 4));
  s.imx_ptr = (uint64_t(hi) << 32) | lo;
  auto [idx, lbl] = imx410_label(s.imx_ptr);
  s.imx_idx = idx;
  s.imx_label = lbl;

  for (auto& p : cat_.patches) {
    LB_READ(v, read_cell(p.probe_kind, p.probe_addr));
    int matched = 0;
    for (size_t i = 0; i < p.choices.size(); ++i)
      if (p.choices[i].probe_val == v) { matched = int(i); break; }
    s.patch_states[p.id] = matched;
  }
  return s;
}

Result<ApplyReport> Camera::apply(const Selections& sel, bool dry_run) {
  LB_READ(pre, check_preconditions());
  if (!pre.ok) return err("Camera check failed. " + pre.explain());

  ApplyReport rep;
  rep.dry_run = dry_run;

  for (auto& [pid, choice] : sel) {
    const Patch* p = cat_.find(pid);
    if (!p) { rep.skipped.push_back("unknown patch " + pid); continue; }
    if (choice < 0 || choice >= int(p->choices.size())) {
      rep.skipped.push_back("invalid choice " + std::to_string(choice) + " for " + pid);
      continue;
    }

    if (choice == 0) {
      // Back to stock: restore every cell any non-stock choice of this patch touches.
      std::set<std::pair<int, uint64_t>> cells;
      for (size_t c = 1; c < p->choices.size(); ++c)
        for (auto& op : p->choices[c].ops)
          for (int k = 0; k < op.count; ++k) cells.insert({int(op.kind), op.addr + uint64_t(k) * op.effective_stride()});
      // Match the original's sort order (kind name, then address).
      std::vector<std::pair<std::string, uint64_t>> ordered;
      for (auto& [k, a] : cells) ordered.push_back({kind_name(OpKind(k)), a});
      std::sort(ordered.begin(), ordered.end());
      for (auto& [kname, addr] : ordered) {
        OpKind kind = *parse_kind(kname);
        auto key = BackupStore::key(kind, addr);
        if (!backup_.has(key)) continue;
        uint32_t orig = backup_.cells().at(key);
        if (!dry_run) {
          if (auto w = write_cell(kind, addr, orig); !w) return err("Restore failed at " + hex(addr, 9) + ": " + w.error());
        }
        rep.ops.push_back({pid, "restore", kind, addr, 0, orig});
      }
      continue;
    }

    for (auto& op : p->choices[choice].ops) {
      for (int k = 0; k < op.count; ++k) {
        uint64_t addr = op.addr + uint64_t(k) * op.effective_stride();
        if (!addr_allowed(op.kind, addr)) {
          rep.skipped.push_back(std::string("guardrail blocked ") + kind_name(op.kind) + " @" + hex(addr, 9));
          continue;
        }
        LB_READ(cur, read_cell(op.kind, addr));
        if (op.kind == OpKind::Code32 && op.stock && cur != *op.stock && cur != op.val) {
          rep.skipped.push_back("CODE32 mismatch @" + hex(addr, 9) + " cur=" + hex(cur) + " exp=" + hex(*op.stock));
          continue;
        }
        auto key = BackupStore::key(op.kind, addr);
        if (!dry_run && !backup_.has(key)) {
          backup_.put(key, cur);
          // Persist the original BEFORE touching the camera so a crash can never lose it.
          if (auto s = backup_.save(); !s) return err("Could not save the stock-value backup, nothing more was written: " + s.error());
        }
        uint32_t tgt = (op.kind == OpKind::Dram32Rmw || op.kind == OpKind::Mmio32Rmw) ? ((cur & ~op.clear_mask) | op.val) : op.val;
        if (!dry_run) {
          if (auto w = write_cell(op.kind, addr, tgt); !w)
            return err("Write failed at " + hex(addr, 9) + " (" + pid + "): " + w.error() +
                       ". Earlier writes are kept; use Restore stock to undo them.");
          auto rb = read_cell(op.kind, addr);
          if (!rb || *rb != tgt) rep.verify_failed.push_back(pid + " @" + hex(addr, 9));
        }
        if (op.kind == OpKind::Code32) rep.has_code_writes = true;
        rep.ops.push_back({pid, "write", op.kind, addr, cur, tgt});
      }
    }
  }
  return rep;
}

Result<int> Camera::restore_all(bool dry_run) {
  int restored = 0;
  for (auto& [key, orig] : backup_.cells()) {
    auto colon = key.find(':');
    auto kind = parse_kind(key.substr(0, colon));
    if (!kind) continue;
    uint64_t addr = std::stoull(key.substr(colon + 1), nullptr, 16);
    if (!addr_allowed(*kind, addr)) continue;
    if (!dry_run) {
      if (auto w = write_cell(*kind, addr, orig); !w)
        return err("Restore stopped at " + hex(addr, 9) + ": " + w.error() + " (" + std::to_string(restored) + " cells restored so far)");
    }
    ++restored;
  }
  if (!dry_run) {
    backup_.clear();
    LB_TRY(backup_.save());
  }
  return restored;
}

Result<LogsReport> Camera::read_logs() {
  LogsReport r;
  LB_READ(st, link_->read_bytes(STATUS_PAGE_UNCACHED, 152));
  uint32_t magic = le32(st, 0);
  bool rig_layout = magic == STATUS_RUNNING || magic == STATUS_CLEAN_EXIT || magic == STATUS_ERROR;
  uint32_t log_len = std::min(le32(st, rig_layout ? 32 : 36), LOG_RING_SIZE);
  if (link_->is_mock() && log_len == 0) log_len = 256;
  // op 0x75 moves 2 bytes per USB request, so read the tail like rig.py does (4 KB).
  size_t n = log_len > 0 ? log_len : 4096;
  size_t start = n > 4096 ? n - 4096 : 0;
  size_t read_len = std::max<size_t>(256, n - start);
  LB_READ(raw, link_->read_bytes(LOG_RING_UNCACHED + start, read_len));
  auto nul = std::find(raw.begin(), raw.end(), uint8_t(0));
  r.ram_log.assign(raw.begin(), nul);
  LB_READ(btn, link_->read_bytes(BTN_DIAG_BASE_UNCACHED, 28));
  for (int i = 0; i < 7; ++i) r.btn[i] = le32(btn, 4 * i);
  LB_READ(s1, link_->read_bytes(STAGE1_DIAG_BASE_UNCACHED, 24));
  for (int i = 0; i < 6; ++i) r.stage1[i] = le32(s1, 4 * i);
  return r;
}

Result<Camera::RigReply> Camera::rig_command(uint32_t cid, uint32_t arg0, uint32_t arg1) {
  LB_READ(hdr, link_->read_bytes(RIG_CMD_VA, 16));
  uint32_t magic = le32(hdr, 0), cur_seq = le32(hdr, 4);
  uint32_t seq = cur_seq + 1;
  if (seq == 0) seq = 1;
  LB_TRY(link_->write32(RIG_CMD_VA + 0x0C, cid));
  LB_TRY(link_->write32(RIG_CMD_VA + 0x10, arg0));
  LB_TRY(link_->write32(RIG_CMD_VA + 0x14, arg1));
  if (magic != RIG_CMD_MAGIC) LB_TRY(link_->write32(RIG_CMD_VA + 0x00, RIG_CMD_MAGIC));
  LB_TRY(link_->write32(RIG_CMD_VA + 0x04, seq));  // doorbell last

  auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (!stopping() && std::chrono::steady_clock::now() < deadline) {
    LB_READ(resp, link_->read_bytes(RIG_CMD_VA, 32));
    if (le32(resp, 8) == seq) {
      RigReply r;
      r.seq = seq;
      r.rc = int32_t(le32(resp, 0x18));
      uint32_t rlen = std::min<uint32_t>(le32(resp, 0x1C), 512);
      if (rlen) {
        LB_READ(body, link_->read_bytes(RIG_CMD_VA + 0x20, rlen));
        r.body.assign(body.begin(), body.end());
        r.body = r.body.substr(0, r.body.find('\0'));
      }
      return r;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  return err("No answer from Lightbulb OS within 5 s (command " + std::to_string(cid) +
             "). Is Lightbulb running on the camera?");
}

Result<ToolOutput> Camera::rig(RigAction a) {
  if (link_->is_mock()) return link_->rig(a);
  uint32_t cid = 0, arg0 = 0;
  switch (a) {
    case RigAction::Quit: cid = RIG_QUIT; break;
    case RigAction::Audit: cid = RIG_RECOVERY_AUDIT; break;
    case RigAction::LaunchPatches: cid = RIG_MOD_LAUNCH; arg0 = 4; break;
    case RigAction::LaunchWorkbench: cid = RIG_MOD_LAUNCH; arg0 = 0; break;
    case RigAction::LaunchDoom: cid = RIG_MOD_LAUNCH; arg0 = 2; break;
    case RigAction::LaunchSettings: cid = RIG_MOD_LAUNCH; arg0 = 3; break;
    case RigAction::StopModule: cid = RIG_MOD_STOP; break;
  }
  ToolOutput o;
  o.command = std::string("RIG! ") + rig_action_name(a) + " (id " + std::to_string(cid) + ", arg0 " + std::to_string(arg0) + ")";
  auto r = rig_command(cid, arg0, 0);
  if (!r) return err(r.error());
  o.exit_code = r->rc;
  o.ok = r->rc == 0;
  o.out = "ACK seq " + std::to_string(r->seq) + ", rc " + std::to_string(r->rc) + (r->body.empty() ? "" : "\n" + r->body);
  if (!o.ok) o.err = "Lightbulb OS answered rc " + std::to_string(r->rc) + (r->body.empty() ? "" : ": " + r->body);
  return o;
}

Result<uint32_t> Camera::unload_to_rec() {
  if (link_->is_mock()) {
    (void)link_->rig(RigAction::Quit);
    return 1u;
  }
  auto r = rig_command(RIG_CMD_QUIT, 1, 0);  // keep patches + arm AF-ON + DISP
  if (!r) return err(r.error());
  if (r->rc != 0)
    return err("Lightbulb OS rejected 'back to REC' (rc " + std::to_string(r->rc) + ")" +
               (r->body.empty() ? "" : ": " + r->body));
  return r->seq;
}

}  // namespace lb

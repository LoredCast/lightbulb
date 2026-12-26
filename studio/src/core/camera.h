// Camera operations ported from the original bridge, with stricter failure handling:
//  * every USB read/write is checked; the first failure stops the operation and is reported
//  * original values are persisted to the backup file BEFORE a cell is overwritten
//  * every write is read back and verified
#pragma once

#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/camera_consts.h"
#include "core/catalog.h"
#include "core/modes.h"
#include "core/transport.h"

namespace lb {

struct Preconditions {
  bool ok = false;
  uint16_t model = 0, fw16 = 0, nr10 = 0;
  bool experimental_cameras = false;
  const lb_body_t* body() const {
    auto* p = lb_body(model, fw16);
    return p && (experimental_cameras || !p->experimental) ? p : nullptr;
  }
  const fw::TargetLayout* layout() const { return body() ? fw::target_layout(model, fw16) : nullptr; }
  fw::TargetKind target_kind() const {
    auto* l = layout();
    return l ? l->kind : fw::TargetKind::S5II;
  }
  bool has_os_layout() const { return layout() != nullptr; }
  std::string explain() const;
};

struct CameraStatus {
  bool mock = false;
  std::string link_name;
  Preconditions pre;
  uint32_t op66 = 0, sitea = 0, siteb = 0;
  bool op66_stock = false, sitea_stock = false, siteb_stock = false;
  // Lightbulb OS status page
  uint32_t status_magic = 0, heartbeat = 0, uptime_ms = 0, active_mod_id = 0, log_len = 0, loaded_size = 0;
  bool os_running = false;
  enum class OsState { NotLoaded, Running, CleanExit, Error } os_state = OsState::NotLoaded;
  uint32_t err_count = 0, active_mod_state = 0;
  int32_t last_cmd_rc = 0;
  // AF-ON + DISP button boot hook breadcrumbs
  uint32_t btn[7] = {};
  bool boot_hook_armed = false;
  // Stage-1 loader diagnostics
  uint32_t stage1[6] = {};
  // IMX410
  int imx_idx = -1;
  std::string imx_label;
  uint64_t imx_ptr = 0;
  uint32_t crop_w = 0, crop_h = 0;
  // patch id -> live choice index
  std::map<std::string, int> patch_states;
  // Recording modes
  bool modes_active = false;  // the camera uses an extended recording menu
  bool modes_known = true;    // false: set by another tool, so which ones is unknown
  ModeSet modes;
};

struct OpRecord {
  std::string patch, action;  // action: write | restore
  OpKind kind;
  uint64_t addr;
  uint32_t prev = 0, val = 0;
};

struct ApplyReport {
  bool dry_run = false;
  std::vector<OpRecord> ops;
  std::vector<std::string> skipped;   // guardrail / code mismatch, not fatal
  std::vector<std::string> verify_failed;
  bool has_code_writes = false;       // CODE32 writes occurred
  bool caches_flushed = false;        // CPU D/I-caches flushed via one-step commit stub
};

struct LogsReport {
  std::string ram_log;
  uint32_t btn[7] = {};
  uint32_t stage1[6] = {};
};

using Selections = std::vector<std::pair<std::string, int>>;  // ordered (patch id, choice)

// Original values of every cell the app has touched (so "Restore stock" works across restarts).
class BackupStore {
 public:
  explicit BackupStore(std::filesystem::path p) : path_(std::move(p)) {}
  Status load();
  Status save() const;  // atomic replace
  bool has(const std::string& k) const { return cells_.count(k) != 0; }
  void put(const std::string& k, uint32_t v) { cells_[k] = v; }
  void erase(const std::string& k) { cells_.erase(k); }
  const std::map<std::string, uint32_t>& cells() const { return cells_; }
  void clear() { cells_.clear(); }
  static std::string key(OpKind k, uint64_t addr);

 private:
  std::filesystem::path path_;  // empty => memory only (demo mode)
  std::map<std::string, uint32_t> cells_;
};

class Camera {
 public:
  Camera(std::unique_ptr<Link> link, std::filesystem::path backup_path, bool experimental_cameras = false);
  Link& link() { return *link_; }
  // Where the running Lightbulb OS keeps its status, log and command pages. status() finds
  // them; until then the current layout is assumed.
  const fw::OsPages& pages() const { return pages_; }
  const fw::TargetLayout& active_layout() const { return *layout_; }
  const Catalog& active_catalog() const { return builtin_catalog_for(layout_->kind); }
  const ModeCatalog& active_modes() const { return builtin_modes_for(layout_->kind); }

  Result<Preconditions> check_preconditions();
  Status require_os_layout();
  Result<CameraStatus> status();
  Result<ApplyReport> apply(const Selections& sel, bool dry_run, const StepProgress& progress = {});
  // Makes exactly these recording modes active (camera_modes.cpp). Returns the number of writes.
  // `patches`: choices that stay on, so taking a mode away doesn't undo them.
  // Also hands back the commit-program word and op 0x66 handler it read, so callers need not read them again.
  Status check_modes_possible(uint32_t* word0_out = nullptr, uint32_t* handler_out = nullptr);
  Result<int> set_modes(const ModeSet& ids, const Selections& patches, bool dry_run,
                        bool unarm_when_empty = true, const StepProgress& progress = {});
  Result<int> restore_all(bool dry_run, const StepProgress& progress = {});
  Result<LogsReport> read_logs(const StepProgress& progress = {});
  // RIG! mailbox command, same protocol as rig.py send_rig_cmd(): write id/args,
  // set magic if missing, ring the doorbell (seq) and wait up to 5 s for the ACK.
  struct RigReply { uint32_t seq = 0; int32_t rc = 0; std::string body; };
  Result<RigReply> rig_command(uint32_t cid, uint32_t arg0 = 0, uint32_t arg1 = 0,
                               const std::function<bool(uint32_t)>& sd_progress = {});
  // Module control. Demo camera: simulated; real camera: the mailbox above.
  Result<ToolOutput> rig(RigAction a);
  // Back to REC, keep patches, arm AF-ON + DISP SD reboot.
  Result<uint32_t> unload_to_rec();
  bool has_backup_cells() const { return !backup_.cells().empty(); }

 private:
  struct StubWrite { uint64_t addr; uint32_t val; bool half; };
  Result<uint32_t> read_cell(OpKind k, uint64_t addr);
  Status read_modes(CameraStatus& s);
  Status write_cell(OpKind k, uint64_t addr, uint32_t v);
  // write_cell when the cell holds `cur` right now: skips what already matches.
  Status write_cell_from(OpKind k, uint64_t addr, uint32_t cur, uint32_t v);
  // `checked`: {word0, handler} from a check_modes_possible earlier in the same operation.
  Status commit_stub_writes(const std::vector<StubWrite>& writes, bool unarm_after,
                            const StepProgress& progress = {}, const uint32_t* checked = nullptr);
  Status ready_commit_program(uint32_t word0, uint32_t handler, float p0, float p1, const StepProgress& progress);
  Status run_stage(const std::vector<uint8_t>& buf, size_t n_ops, const std::string& staged, const std::string& what,
                   const std::string& if_failed, float p0, float p1, const StepProgress& progress);

  std::unique_ptr<Link> link_;
  bool experimental_cameras_;
  fw::OsPages pages_ = fw::kPages;
  // The commit program in the cave was read back in full in link epoch stub_epoch_ and has not
  // failed since: later commits in that epoch skip the 496-byte readback.
  bool stub_ok_ = false;
  uint64_t stub_epoch_ = 0;
  std::optional<Preconditions> pre_ok_;  // a passed identity check, valid in link epoch pre_epoch_
  uint64_t pre_epoch_ = 0;
  std::filesystem::path backup_path_;
  std::optional<fw::TargetKind> backup_target_;
  BackupStore backup_{std::filesystem::path{}};
  const fw::TargetLayout* layout_ = &fw::kS5II;
};

std::pair<int, std::string> imx410_label(uint64_t mode_ptr);
std::pair<int, std::string> imx410_label(const lb_body_t* body, uint64_t mode_ptr);

}  // namespace lb

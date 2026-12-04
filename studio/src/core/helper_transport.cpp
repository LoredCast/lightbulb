#include "core/helper_transport.h"

#include <fstream>
#include <sstream>

#include "core/camera_consts.h"
#include "core/guardrails.h"
#include "core/log.h"
#include "nlohmann/json.hpp"

namespace lb {

namespace fs = std::filesystem;
using nlohmann::json;
using namespace std::chrono_literals;

namespace {
bool is_mmio(uint64_t va) { return va >= 0x16000000 && va < 0x17000000; }

std::vector<uint8_t> unhex(const std::string& s) {
  std::vector<uint8_t> out;
  out.reserve(s.size() / 2);
  auto nib = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return 0;
  };
  for (size_t i = 0; i + 1 < s.size(); i += 2) out.push_back(uint8_t(nib(s[i]) << 4 | nib(s[i + 1])));
  return out;
}
}  // namespace

Status check_live_config(const LiveConfig& cfg) {
  if (cfg.repo_root.empty()) return err("Set the Lightbulb folder in Settings to talk to a real camera.");
  std::error_code ec;  // never throw: the folder may be on a drive that went away
  if (!fs::is_directory(cfg.tools_dir(), ec))
    return err("Can't find " + cfg.tools_dir().string() + ". Check the Lightbulb folder in Settings.");
  if (!fs::is_regular_file(cfg.helper_script, ec)) return err("USB helper missing: " + cfg.helper_script.string());
  return {};
}

Result<std::unique_ptr<HelperLink>> HelperLink::open(const LiveConfig& cfg) {
  LB_TRY(check_live_config(cfg));
  std::unique_ptr<HelperLink> link(new HelperLink(cfg, nullptr));
  LB_TRY(link->ensure_open());
  return link;
}

Status HelperLink::ensure_open() {
  if (proc_ && proc_->alive()) return {};
  proc_.reset();
  auto p = platform::spawn_line_process(
      {cfg_.python, "-u", cfg_.helper_script.string(), "--tools", cfg_.tools_dir().string(), "--repo",
       cfg_.repo_root.string()},
      cfg_.repo_root);
  if (!p) return err("Could not start Python (" + cfg_.python + "): " + p.error());
  auto proc = std::move(p.value());
  // The helper opens the USB device and answers with a hello line.
  auto hello = proc->read_line(10s);
  if (!hello) {
    std::string e = proc->drain_stderr();
    return err("USB helper did not start: " + hello.error() + (e.empty() ? "" : "\n" + e));
  }
  try {
    auto j = json::parse(*hello);
    if (!j.value("ok", false)) return err(j.value("error", std::string("Camera not found")));
    backend_ = j.value("backend", std::string("USB helper"));
  } catch (const std::exception& e) {
    return err(std::string("USB helper sent garbage: ") + e.what());
  }
  proc_ = std::move(proc);
  new_epoch();  // a new USB session
  return {};
}

void HelperLink::release() {
  if (proc_ && proc_->alive()) (void)proc_->write_line(R"({"op":"close"})");
  proc_.reset();
}

HelperLink::~HelperLink() { release(); }

Result<std::string> HelperLink::call(const std::string& req) {
  LB_TRY(ensure_open());
  if (!proc_->alive()) return err("USB helper exited: " + proc_->drain_stderr());
  LB_TRY(proc_->write_line(req));
  auto line = proc_->read_line(8s);
  if (!line) {
    std::string e = proc_->drain_stderr();
    proc_.reset();  // a stuck helper is killed; the next call starts a fresh one
    return err("USB helper: " + line.error() + (e.empty() ? "" : "\n" + e));
  }
  json j;
  try {
    j = json::parse(*line);
  } catch (const std::exception& e) {
    return err(std::string("USB helper reply is not JSON: ") + e.what());
  }
  if (!j.value("ok", false)) return err(j.value("error", std::string("USB error")));
  return j.value("hex", std::string());
}

Result<uint32_t> HelperLink::read32(uint64_t va) {
  json r;
  if (is_mmio(va)) {
    r = {{"op", "read_u32"}, {"va", va}};
  } else {
    r = {{"op", "read"}, {"va", to_uncached(va)}, {"len", 4}};
  }
  auto h = call(r.dump());
  if (!h) return err(h.error());
  auto b = unhex(*h);
  if (b.size() < 4) return err("Short read at " + hex(va, 9));
  return uint32_t(b[0]) | uint32_t(b[1]) << 8 | uint32_t(b[2]) << 16 | uint32_t(b[3]) << 24;
}

Result<std::vector<uint8_t>> HelperLink::read_bytes(uint64_t va, size_t len) {
  std::vector<uint8_t> out;
  uint64_t u = to_uncached(va);
  // op 0x75 moves 2 bytes per USB request; 256-byte chunks keep each helper call short.
  for (size_t off = 0; off < len; off += 256) {
    size_t n = std::min<size_t>(256, len - off);
    auto h = call(json{{"op", "read"}, {"va", u + off}, {"len", n}}.dump());
    if (!h) return err(h.error());
    auto b = unhex(*h);
    if (b.size() != n) return err("Short read at " + hex(u + off, 9));
    out.insert(out.end(), b.begin(), b.end());
  }
  return out;
}

Status HelperLink::write32(uint64_t va, uint32_t val) {
  uint64_t target = is_mmio(va) ? va : to_uncached(va);
  auto r = call(json{{"op", "write_u32"}, {"va", target}, {"val", val}}.dump());
  if (!r) return err(r.error());
  return {};
}

Status HelperLink::run_op66() {
  auto r = call(R"({"op":"run66"})");
  if (!r) return err(r.error());
  return {};
}

Result<ToolOutput> HelperLink::run_tool(const std::vector<std::string>& args, std::chrono::seconds timeout) {
  release();  // rig.py opens its own USB session; never share the device with it
  return lantern::run(cfg_, args, timeout);
}

Result<ToolOutput> HelperLink::boot(bool dry_run, bool warm) {
  if (!dry_run) new_epoch();
  release();
  return lantern::boot(cfg_, dry_run, warm);
}

Result<ToolOutput> HelperLink::rig(RigAction a) {
  new_epoch();
  release();
  return lantern::rig(cfg_, a);
}

Result<ToolOutput> HelperLink::isp_audit(std::string& raw) {
  release();
  return lantern::isp_audit(cfg_, raw);
}

namespace lantern {

Status check_tools(const LiveConfig& cfg) {
  if (cfg.repo_root.empty()) return err("Set the Lightbulb folder in Settings: booting and the ISP audit use its rig.py tools.");
  std::error_code ec;  // never throw: the folder may be on a drive that went away
  if (!fs::is_directory(cfg.tools_dir(), ec))
    return err("Can't find " + cfg.tools_dir().string() + ". Check the Lightbulb folder in Settings.");
  return {};
}

Result<ToolOutput> run(const LiveConfig& cfg, const std::vector<std::string>& args, std::chrono::seconds timeout) {
  LB_TRY(check_tools(cfg));
  std::vector<std::string> argv{cfg.python};
  argv.insert(argv.end(), args.begin(), args.end());
  ToolOutput o;
  for (auto& a : args) o.command += (o.command.empty() ? "" : " ") + fs::path(a).filename().string();
  auto r = platform::run_process(argv, cfg.repo_root, timeout);
  if (!r) return err(r.error());
  if (r->timed_out) return err(o.command + " timed out after " + std::to_string(timeout.count()) + " s");
  o.exit_code = r->exit_code;
  o.ok = r->exit_code == 0;
  o.out = r->out;
  o.err = r->err;
  return o;
}

Result<ToolOutput> boot(const LiveConfig& cfg, bool dry_run, bool warm) {
  // rig.py is dry-run unless --execute is given.
  std::vector<std::string> a{(cfg.tools_dir() / "rig.py").string(), "boot"};
  if (!dry_run) a.push_back("--execute");
  if (warm) a.push_back("--warm");
  return run(cfg, a, 45s);
}

// Camera::rig() talks to the RIG! mailbox directly; this is the rig.py equivalent,
// kept for parity and debugging (rig.py is dry-run unless --execute is passed).
Result<ToolOutput> rig(const LiveConfig& cfg, RigAction a) {
  std::vector<std::string> sub;
  switch (a) {
    case RigAction::Quit: sub = {"quit"}; break;
    case RigAction::Audit: sub = {"cmd", "recovery.audit"}; break;
    case RigAction::LaunchPatches: sub = {"cmd", "mod.launch", "4"}; break;
    case RigAction::LaunchWorkbench: sub = {"cmd", "mod.launch", "0"}; break;
    case RigAction::LaunchDoom: sub = {"cmd", "mod.launch", "2"}; break;
    case RigAction::LaunchSettings: sub = {"cmd", "mod.launch", "3"}; break;
    case RigAction::StopModule: sub = {"cmd", "mod.stop"}; break;
  }
  std::vector<std::string> args{(cfg.tools_dir() / "rig.py").string()};
  args.insert(args.end(), sub.begin(), sub.end());
  args.push_back("--execute");
  return run(cfg, args, 30s);
}

Result<ToolOutput> isp_audit(const LiveConfig& cfg, std::string& raw) {
  fs::path out = platform::data_dir() / "last_isp_audit.json";
  std::error_code ec;
  fs::remove(out, ec);
  auto r = run(cfg, {(cfg.tools_dir() / "b22_isp_pipeline_audit.py").string(), "audit", "--label", "studio_live",
                     "--out", out.string()},
               30s);
  if (!r) return r;
  std::ifstream f(out);
  std::stringstream ss;
  ss << f.rdbuf();
  raw = ss.str();
  return r;
}

}  // namespace lantern

}  // namespace lb

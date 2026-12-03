// Core tests: no hardware, no UI. Run with ctest or ./lb_core_tests.
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

#include "core/bulbcfg.h"
#include "core/card_io.h"
#include "core/camera.h"
#include "core/catalog.h"
#include "core/guardrails.h"
#include "core/mock_transport.h"
#include "core/native_boot.h"
#include "core/native_usb_link.h"
#include "core/shutdown.h"
#include "core/s5_protocol.h"
#include "fake_s5_camera.h"
#include "core/sd_card.h"
#include "core/sha256.h"
#include "core/updates.h"
#include "core/settings.h"
#include "platform/platform.h"
#include "nlohmann/json.hpp"

namespace fs = std::filesystem;
using namespace lb;

static int g_fail = 0, g_pass = 0;
#define CHECK(cond)                                                          \
  do {                                                                       \
    if (cond) ++g_pass;                                                      \
    else { ++g_fail; std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } \
  } while (0)

struct TempDir {
  fs::path p;
  TempDir() {
    p = fs::temp_directory_path() / ("lbtest_" + std::to_string(std::rand()) + std::to_string(std::rand()));
    fs::create_directories(p);
  }
  ~TempDir() { std::error_code ec; fs::remove_all(p, ec); }
};

static void write_file(const fs::path& p, const std::string& s) { std::ofstream(p, std::ios::binary) << s; }
static std::string read_file(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(f), {}};
}

static void test_sha256() {
  std::string abc = "abc";
  CHECK(Sha256::hex_of({reinterpret_cast<const unsigned char*>(abc.data()), abc.size()}) ==
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  CHECK(Sha256::hex_of({}) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
}

static void test_catalog() {
  auto& c = builtin_catalog();
  CHECK(c.patches.size() == 20);
  CHECK(c.groups().size() == 4);
  CHECK(c.find("rec_cs6k") && c.find("rec_cs6k")->choices.size() == 3);
  size_t ops = 0;
  for (auto& p : c.patches)
    for (auto& ch : p.choices) ops += ch.ops.size();
  CHECK(ops == 706);
}

static void test_guardrails() {
  // Same cases as the original bridge's unit test.
  CHECK(!addr_allowed(OpKind::Dram32, 0x11FCF0270));
  CHECK(!addr_allowed(OpKind::Code32, 0x11D0ABA10));
  CHECK(!addr_allowed(OpKind::Mmio32, 0x40000000));
  CHECK(addr_allowed(OpKind::Code32, 0x11DA61544));
  CHECK(addr_allowed(OpKind::Dram32, 0x11DD08858));
  CHECK(addr_allowed(OpKind::Dram16, 0x11F200680));
  CHECK(!addr_allowed(OpKind::Dram32, 0x11DD08856));  // misaligned
  // Every op in the catalog must pass the guardrail (so nothing is silently skipped).
  int blocked = 0;
  for (auto& p : builtin_catalog().patches)
    for (auto& ch : p.choices)
      for (auto& op : ch.ops)
        for (int k = 0; k < op.count; ++k)
          if (!addr_allowed(op.kind, op.addr + uint64_t(k) * op.effective_stride())) ++blocked;
  CHECK(blocked == 0);
}

// Byte-for-byte parity with the original Python bridge: for every patch choice
// (and all patches at once) the exact same sequence of USB writes must happen.
static void test_apply_parity() {
  std::ifstream f(std::string(LB_TEST_DATA_DIR) + "/golden_apply.json");
  auto golden = nlohmann::json::parse(f);
  int cases = 0, mismatched = 0;
  for (auto& g : golden) {
    auto link = std::make_unique<MockLink>();
    MockLink* raw = link.get();
    Camera cam(std::move(link), {});
    Selections sel;
    for (auto& s : g["selections"]) sel.push_back({s[0].get<std::string>(), s[1].get<int>()});
    auto rep = cam.apply(sel, false);
    ++cases;
    bool same = rep.ok() && int(rep->ops.size()) == g["ops_count"].get<int>() &&
                int(rep->skipped.size()) == g["skipped"].get<int>() && rep->verify_failed.empty() &&
                raw->writes().size() == g["writes"].size();
    if (same)
      for (size_t i = 0; i < raw->writes().size(); ++i)
        if (raw->writes()[i].first != g["writes"][i][0].get<uint64_t>() ||
            raw->writes()[i].second != g["writes"][i][1].get<uint32_t>()) { same = false; break; }
    if (!same) {
      ++mismatched;
      std::printf("  parity mismatch for %s\n", g["selections"].dump().c_str());
    }
  }
  CHECK(cases == 44);
  CHECK(mismatched == 0);
}

static void test_status_and_restore() {
  Camera cam(std::make_unique<MockLink>(), {});
  auto st = cam.status();
  CHECK(st.ok());
  CHECK(st->pre.ok);
  CHECK(st->boot_hook_armed == false);  // sitea stock
  CHECK(!st->os_running);
  CHECK(st->patch_states.size() == 20);
  CHECK(st->patch_states["rec_cs6k"] == 0);

  auto rep = cam.apply({{"rec_cs6k", 1}, {"tdnr_alpha", 1}}, false);
  CHECK(rep.ok() && rep->has_code_writes);
  st = cam.status();
  CHECK(st->patch_states["rec_cs6k"] == 1);
  CHECK(st->patch_states["tdnr_alpha"] == 1);

  // Setting a patch back to stock restores exactly its cells.
  auto back = cam.apply({{"tdnr_alpha", 0}}, false);
  CHECK(back.ok() && back->ops.size() == 3);
  st = cam.status();
  CHECK(st->patch_states["tdnr_alpha"] == 0);
  CHECK(st->patch_states["rec_cs6k"] == 1);

  auto n = cam.restore_all(false);
  CHECK(n.ok() && *n > 40);
  st = cam.status();
  CHECK(st->patch_states["rec_cs6k"] == 0);

  auto dry = cam.apply({{"rec_cs6k", 2}}, true);
  CHECK(dry.ok() && dry->ops.size() == 49);
  st = cam.status();
  CHECK(st->patch_states["rec_cs6k"] == 0);  // dry run wrote nothing
}

static void test_boot_flow_and_logs() {
  Camera cam(std::make_unique<MockLink>(), {});
  auto b = cam.link().boot(false, false);
  CHECK(b.ok() && b->ok);
  auto st = cam.status();
  CHECK(st->os_running);
  auto logs = cam.read_logs();
  CHECK(logs.ok() && logs->ram_log.find("Lightbulb OS v1.3") != std::string::npos);
  auto seq = cam.unload_to_rec();
  CHECK(seq.ok());
  st = cam.status();
  CHECK(!st->os_running);
  // ... and it can be started again afterwards
  CHECK(cam.link().boot(false, false)->ok);
  CHECK(cam.status()->os_running);
}

// A "real" (non-demo) link whose firmware side answers the RIG! mailbox like Lightbulb OS.
class MailboxLink : public MockLink {
 public:
  bool is_mock() const override { return false; }
  int32_t rc = 0;
  std::vector<uint32_t> cmds;
  Status write32(uint64_t va, uint32_t val) override {
    auto s = MockLink::write32(va, val);
    if (va == 0x1C8C0F104) {  // doorbell: seq written last
      cmds.push_back(*read32(0x1C8C0F10C));
      (void)MockLink::write32(0x1C8C0F108, val);              // ack = seq
      (void)MockLink::write32(0x1C8C0F118, uint32_t(rc));     // rc
      (void)MockLink::write32(0x1C8C0F11C, 3);                // body length
      (void)MockLink::write32(0x1C8C0F120, 0x004B4F);         // "OK\0"
    }
    return s;
  }
};

static void test_rig_mailbox() {
  auto link = std::make_unique<MailboxLink>();
  MailboxLink* raw = link.get();
  Camera cam(std::move(link), {});
  auto r = cam.rig(RigAction::LaunchDoom);
  CHECK(r.ok() && r->ok);
  CHECK(raw->cmds.size() == 1 && raw->cmds[0] == 2);           // mod.launch
  CHECK(*raw->read32(0x1C8C0F110) == 2);                       // arg0 = Doom
  CHECK(*raw->read32(0x1C8C0F100) == 0x52494721);              // magic set when missing
  CHECK(r->out.find("OK") != std::string::npos);
  r = cam.rig(RigAction::Quit);
  CHECK(r.ok() && raw->cmds.back() == 99);
  auto u = cam.unload_to_rec();
  CHECK(u.ok() && raw->cmds.back() == 99 && *raw->read32(0x1C8C0F110) == 1);
  raw->rc = -3;
  u = cam.unload_to_rec();
  CHECK(!u.ok() && u.error().find("rc -3") != std::string::npos);
}

static void test_status_layouts() {
  // rig.py layout: magic 'LBO\x01', heartbeat @4, uptime @8, log_len @32 (requires siteA hooked!)
  auto link = std::make_unique<MockLink>();
  (void)link->write32(0x11D0ABA10, 0x94B911D8);  // siteA hooked by Lightbulb OS
  (void)link->write32(0x41FCF0284, 0x00000000);  // boot hook not armed while OS running
  (void)link->write32(0x4C8C0F000, 0x4C424F01);
  (void)link->write32(0x4C8C0F004, 7);
  (void)link->write32(0x4C8C0F008, 123456);
  (void)link->write32(0x4C8C0F00C, 4);
  Camera cam(std::move(link), {});
  auto st = cam.status();
  CHECK(st.ok() && st->os_running && st->heartbeat == 7 && st->uptime_ms == 123456 && st->active_mod_id == 4);
  auto link2 = std::make_unique<MockLink>();
  (void)link2->write32(0x4C8C0F000, 0x4C424FEE);
  Camera cam2(std::move(link2), {});
  st = cam2.status();
  CHECK(st.ok() && !st->os_running && st->os_state == CameraStatus::OsState::Error);
}

static void test_precondition_failure_blocks_writes() {
  auto link = std::make_unique<MockLink>();
  (void)link->write32(0x10F936008, 0x0373);  // pretend FW 3.6
  MockLink* raw = link.get();
  Camera cam(std::move(link), {});
  size_t before = raw->writes().size();
  auto r = cam.apply({{"rec_cs6k", 1}}, false);
  CHECK(!r.ok());
  CHECK(r.ok() || r.error().find("Firmware") != std::string::npos);
  CHECK(raw->writes().size() == before);
}

static void test_backup_persisted_before_write() {
  TempDir t;
  fs::path bk = t.p / "backup.json";
  // A Camera over a mock does not persist (demo mode); exercise BackupStore directly.
  BackupStore s(bk);
  s.put(BackupStore::key(OpKind::Dram32, 0x11DD08858), 0x1DC3ED88);
  CHECK(s.save().ok());
  BackupStore r(bk);
  CHECK(r.load().ok());
  CHECK(r.has("dram32:0x11dd08858"));
  write_file(bk, "{not json");
  BackupStore bad(bk);
  CHECK(!bad.load().ok());
}

static void test_bulbcfg() {
  TempDir t;
  CHECK(write_bulbcfg(t.p, {{"keep_boot_hook", 1}, {"patch.rec_cs6k", 2}}).ok());
  auto c = read_bulbcfg(t.p);
  CHECK(c.ok() && c->exists);
  CHECK(c->values["patch.rec_cs6k"] == 2);
  CHECK(read_file(t.p / "DATA" / "BULBCFG.TXT").rfind("version=9\n", 0) == 0);
  // Merge keeps unrelated keys and writes a backup of the previous file.
  CHECK(write_bulbcfg(t.p, {{"patch.tdnr_alpha", 1}}).ok());
  c = read_bulbcfg(t.p);
  CHECK(c->values["keep_boot_hook"] == 1 && c->values["patch.tdnr_alpha"] == 1);
  CHECK(fs::exists(t.p / "DATA" / "BULBCFG.BAK"));
  CHECK(!fs::exists(t.p / "DATA" / "BULBCFG.NEW"));
  auto parsed = parse_bulbcfg("version=9\nfoo = 3\nbar=abc\n# comment\n");
  CHECK(parsed.values.size() == 1 && parsed.values["foo"] == 3 && parsed.ignored_lines.size() == 2);
}

static void test_deploy() {
  TempDir t;
  fs::path src = t.p / "BULB.TXT";
  std::string payload(3 * 1024 * 1024 + 17, 'x');
  for (size_t i = 0; i < payload.size(); ++i) payload[i] = char((i * 2654435761u) >> 13);
  write_file(src, payload);
  fs::path sd = t.p / "sd";
  fs::create_directories(sd / "DCIM");

  std::vector<float> fractions;
  auto rep = deploy_bulb(src, sd, [&](const std::string&, float f) { fractions.push_back(f); return true; });
  CHECK(rep.ok());
  CHECK(read_file(sd / "BULB.TXT") == payload);
  CHECK(!rep->replaced_existing);
  CHECK(!fs::exists(sd / "BULB.NEW"));
  CHECK(!fractions.empty() && fractions.back() == 1.0f);

  // Update: the old version is kept as BULB.BAK.
  std::string v2 = payload + "v2";
  write_file(src, v2);
  rep = deploy_bulb(src, sd, nullptr);
  CHECK(rep.ok() && rep->replaced_existing);
  CHECK(read_file(sd / "BULB.TXT") == v2);
  CHECK(read_file(sd / "BULB.BAK") == payload);

  // Cancel mid-write: the card keeps the previous working file, no temp left behind.
  write_file(src, payload + "v3");
  int calls = 0;
  rep = deploy_bulb(src, sd, [&](const std::string& stage, float) { return !(stage == "Writing" && ++calls > 2); });
  CHECK(!rep.ok());
  CHECK(read_file(sd / "BULB.TXT") == v2);
  CHECK(!fs::exists(sd / "BULB.NEW"));

  // Missing card / missing build give clear errors.
  CHECK(!deploy_bulb(src, t.p / "nope", nullptr).ok());
  CHECK(!deploy_bulb(t.p / "missing.txt", sd, nullptr).ok());

  auto card = inspect_card({sd, "sd", "", "", true, false});
  CHECK(card.has_bulb && card.has_dcim && card.bulb_sha256.size() == 64);
}

static void test_sd_logs() {
  TempDir t;
  fs::create_directories(t.p / "DATA");
  write_file(t.p / "DATA" / "CRASH00.TXT", "mock crash log\n");
  write_file(t.p / "DATA" / "IMG.JPG", "x");
  auto logs = list_sd_logs(t.p);
  CHECK(logs.size() == 1 && logs[0].name == "CRASH00.TXT");
}


// ---------------------------------------------------------------- native USB

static lb::S5Protocol::Options no_sleep() {
  lb::S5Protocol::Options o;
  o.sleep = [](std::chrono::milliseconds) {};
  return o;
}

static std::vector<uint8_t> unhex(const std::string& s) {
  std::vector<uint8_t> v;
  for (size_t i = 0; i + 1 < s.size(); i += 2) v.push_back(uint8_t(std::stoul(s.substr(i, 2), nullptr, 16)));
  return v;
}

// Byte-for-byte against the uploaded Python implementation (tests/data/s5_reference.json).
static void test_s5_reference() {
  std::ifstream f(std::string(LB_TEST_DATA_DIR) + "/s5_reference.json");
  auto ref = nlohmann::json::parse(f);
  int frames = 0;
  for (auto& fr : ref["frames"]) {
    auto got = lb::s5::build_frame(uint8_t(fr["cls"].get<int>()), uint8_t(fr["op"].get<int>()), unhex(fr["operands"]));
    CHECK(lbtest::to_hex(got) == fr["frame"].get<std::string>());
    ++frames;
  }
  CHECK(frames == 5);
  auto py_log = [](const nlohmann::json& s) {
    std::vector<std::string> v;
    for (auto& e : s["log"]) v.push_back(e[0] == "ctrl" ? "ctrl:" + std::to_string(e[1].get<int>()) : "out:" + e[1].get<std::string>());
    return v;
  };
  for (auto& s : ref["sessions"]) {
    auto pipe = std::make_unique<lbtest::ReferencePipe>();
    auto* raw = pipe.get();
    lb::S5Protocol proto(std::move(pipe), no_sleep());
    std::string call = s["call"];
    if (call == "read_bytes75") {
      auto r = proto.read_bytes75(s["va"].get<uint64_t>(), s["len"].get<size_t>());
      CHECK(r.ok() && lbtest::to_hex(*r) == s["result"].get<std::string>());
    } else if (call == "read32") {
      auto r = proto.read32_48(s["va"].get<uint64_t>());
      CHECK(r.ok() && *r == s["result"].get<uint32_t>());
    } else {
      CHECK(proto.write_block(s["va"].get<uint64_t>(), unhex(s["data"])).ok());
    }
    CHECK(raw->log == py_log(s));
    CHECK(raw->protocol_errors == 0);
  }
}

static void test_s5_retries() {
  auto pipe = std::make_unique<lbtest::EmulatedCamera>();
  auto* cam = pipe.get();
  (void)cam->mem.write32(0x1C8C0F000, 0xA1B2C3D4);
  lb::S5Protocol proto(std::move(pipe), no_sleep());
  cam->drop_replies = 2;
  cam->corrupt_replies = 1;
  auto r = proto.read_bytes75(0x4C8C0F000, 4);  // uncached alias -> same index
  CHECK(r.ok() && lbtest::rd32(*r, 0) == 0xA1B2C3D4);
  CHECK(proto.retries() == 3);
  cam->drop_replies = 50;
  r = proto.read_bytes75(0x1C8C0F000, 2);
  CHECK(!r.ok() && r.error().find("0x1c8c0f000") != std::string::npos);
  cam->drop_replies = 0;
  auto before = proto.transfers();
  cam->unplugged = true;  // errno 19: give up at once
  CHECK(!proto.read32_48(0x16D00004).ok());
  CHECK(proto.transfers() == before + 1);
  cam->unplugged = false;
  CHECK(!proto.read32_48(0x80000000).ok());              // bit 31: refused like peek48
  CHECK(!proto.read_bytes75(0x0C8C0F000, 2).ok());        // not a DRAM alias
  CHECK(!proto.write_block(0x1C8C0F001, {1, 2}).ok());    // odd address
  CHECK(cam->protocol_errors == 0);
}

// The whole Camera layer on the native link, against an emulated camera.
static void test_native_link_camera() {
  lbtest::EmulatedCamera emu;
  TempDir td;
  int opens = 0;
  auto link = lb::NativeUsbLink::open(
      lb::LiveConfig{}, [&]() -> lb::Result<std::unique_ptr<lb::UsbPipe>> {
        ++opens;
        return std::unique_ptr<lb::UsbPipe>(new lbtest::PipeRef(emu));
      },
      no_sleep());
  CHECK(link.ok());
  lb::NativeUsbLink* raw = link->get();
  Camera cam(std::move(*link), td.p / "backup.json");
  auto st = cam.status();
  CHECK(st.ok() && st->pre.ok && !st->os_running);

  // Patches: same end state as the Python bridge, written as halfword pairs.
  auto rep = cam.apply({{"rec_cs6k", 1}, {"tdnr_alpha", 1}}, false);
  CHECK(rep.ok() && rep->verify_failed.empty());
  CHECK(cam.status()->patch_states["rec_cs6k"] == 1);
  CHECK(emu.halfword_writes.size() == 2 * rep->ops.size());
  CHECK(cam.restore_all(false).ok());
  CHECK(cam.status()->patch_states["rec_cs6k"] == 0);

  // Lightbulb OS running: status page and RIG! commands natively.
  (void)emu.mem.write32(0x11D0ABA10, 0x94B911D8);  // siteA hooked while OS running
  (void)emu.mem.write32(0x41FCF0284, 0x00000000);  // boot hook not armed
  (void)emu.mem.write32(0x1C8C0F000, 0x4C424F01);
  (void)emu.mem.write32(0x1C8C0F004, 9);
  st = cam.status();
  CHECK(st.ok() && st->os_running && st->heartbeat == 9);
  auto g = cam.rig(RigAction::LaunchSettings);
  CHECK(g.ok() && g->ok && emu.rig_cmds.size() == 1 && emu.rig_cmds[0] == 2);
  auto u = cam.unload_to_rec();
  CHECK(u.ok() && emu.rig_cmds.size() == 2 && emu.rig_cmds[1] == 99);
  emu.rig_rc = -2;
  CHECK(!cam.unload_to_rec().ok());

  // MMIO writes are refused.
  CHECK(!raw->write32(0x16D00000, 1).ok());
  // Without the Lightbulb folder the built-in boot is used; a dry run writes nothing.
  auto writes = emu.halfword_writes.size();
  auto b = raw->boot(true, false);
  CHECK(b.ok() && b->ok && emu.halfword_writes.size() == writes);
  raw->release();
  CHECK(cam.status().ok() && opens == 2);
  CHECK(emu.protocol_errors == 0);
}

// Built-in boot and ISP audit: every USB message equals rig.py / b22 audit.
static void test_native_boot() {
  std::ifstream f(std::string(LB_TEST_DATA_DIR) + "/boot_reference.json");
  auto ref = nlohmann::json::parse(f);
  auto load = [](lbtest::MemPipe& p, const nlohmann::json& m) {
    for (auto& [k, v] : m.items()) p.mem[std::stoull(k)] = v.get<uint32_t>();
  };
  for (auto& c : ref["boot"]) {
    auto pipe = std::make_unique<lbtest::MemPipe>();
    auto* raw = pipe.get();
    load(*raw, c["mem"]);
    raw->no_reply = c["no_reply"];
    lb::S5Protocol proto(std::move(pipe), no_sleep());
    auto r = lb::native::boot(proto, c["warm"]);
    CHECK(r.ok() == !c["aborted"].get<bool>());
    CHECK(raw->log == c["log"].get<std::vector<std::string>>());
    CHECK(raw->protocol_errors == 0);
    if (c["name"] == "cold") CHECK(r->ok && r->out.find("Started (459808") != std::string::npos);
    if (c["name"] == "hook armed") CHECK(!r->ok && !r->err.empty());  // loader never reported done
  }
  auto pipe = std::make_unique<lbtest::MemPipe>();
  auto* raw = pipe.get();
  load(*raw, ref["audit"]["mem"]);
  lb::S5Protocol proto(std::move(pipe), no_sleep());
  std::string out;
  auto r = lb::native::isp_audit(proto, out);
  CHECK(r.ok() && r->ok);
  CHECK(raw->log == ref["audit"]["log"].get<std::vector<std::string>>());
  CHECK(nlohmann::json::parse(out)["decoded"] == ref["audit"]["decoded"]);
}

// A card behind the document API (Android), with every step able to fail.
struct FakeBackend final : lb::CardBackend {
  std::map<std::string, std::vector<unsigned char>> files;
  bool rename_works = true, corrupt = false;
  int fail_writes_after = -1;
  Entry stat(const std::string& p) override {
    Entry e{p.substr(p.rfind('/') + 1)};
    if (auto it = files.find(p); it != files.end()) { e.exists = true; e.size = it->second.size(); e.mtime_ms = 1000; }
    else if (p == "/saf/1") e.exists = e.dir = true;
    else for (auto& [k, v] : files) if (k.rfind(p + "/", 0) == 0) e.exists = e.dir = true;
    return e;
  }
  Result<std::vector<unsigned char>> read(const std::string& p, size_t max) override {
    if (!files.count(p)) return lb::err("missing");
    auto v = files[p];
    if (v.size() > max) v.resize(max);
    return v;
  }
  Status write(const std::string& p, std::span<const unsigned char> b) override {
    if (fail_writes_after == 0) return lb::err("card removed");
    if (fail_writes_after > 0) --fail_writes_after;
    files[p] = {b.begin(), b.end()};
    if (corrupt) files[p].back() ^= 1;
    return {};
  }
  Status remove(const std::string& p) override { return files.erase(p) ? Status{} : Status(lb::err("missing")); }
  Status rename(const std::string& p, const std::string& n) override {
    if (!rename_works) return lb::err("not supported");
    auto to = p.substr(0, p.rfind('/') + 1) + n;
    if (files.count(to)) return lb::err("exists");
    files[to] = files[p];
    files.erase(p);
    return {};
  }
  std::vector<Entry> list(const std::string& d) override {
    std::vector<Entry> v;
    for (auto& [k, x] : files) if (k.rfind(d + "/", 0) == 0) v.push_back(stat(k));
    return v;
  }
  bool space(const std::string&, uint64_t*, uint64_t*) override { return false; }
  std::string label(const std::string&) override { return "LUMIX"; }
};

static void test_document_card() {
  FakeBackend b;
  lb::set_card_backend(&b);
  TempDir td;
  std::ofstream(td.p / "BULB.TXT", std::ios::binary) << "new build";
  auto text = [&](const char* n) { auto& v = b.files[std::string("/saf/1/") + n]; return std::string(v.begin(), v.end()); };
  auto put = [&](const char* s) { b.files.clear(); std::string t = s; b.files["/saf/1/BULB.TXT"] = {t.begin(), t.end()}; };
  for (bool rename : {true, false}) {
    put("old build");
    b.rename_works = rename;
    auto r = lb::deploy_bulb(td.p / "BULB.TXT", "/saf/1", nullptr);
    CHECK(r.ok() && r->replaced_existing && text("BULB.TXT") == "new build" && text("BULB.BAK") == "old build");
    CHECK(!b.stat("/saf/1/BULB.NEW").exists);
  }
  b.rename_works = true;
  put("old build");
  b.corrupt = true;
  CHECK(!lb::deploy_bulb(td.p / "BULB.TXT", "/saf/1", nullptr).ok() && text("BULB.TXT") == "old build");
  b.corrupt = false;
  for (int n : {0, 1}) {  // the card is pulled during the new file / the backup
    put("old build");
    b.fail_writes_after = n;
    CHECK(!lb::deploy_bulb(td.p / "BULB.TXT", "/saf/1", nullptr).ok() && text("BULB.TXT") == "old build");
    b.fail_writes_after = -1;
  }
  put("old build");
  CHECK(!lb::deploy_bulb(td.p / "BULB.TXT", "/saf/1", [](const std::string&, float f) { return f < 0.5f; }).ok());
  CHECK(text("BULB.TXT") == "old build" && !b.stat("/saf/1/BULB.NEW").exists);
  auto cards = lb::scan_cards({"/saf/1"});
  CHECK(!cards.empty() && cards[0].vol.label == "LUMIX" && cards[0].has_bulb && !cards[0].bulb_sha256.empty());
  CHECK(lb::write_bulbcfg("/saf/1", {{"patch.rec_cs6k", 1}}).ok());
  CHECK(lb::read_bulbcfg("/saf/1")->values.at("patch.rec_cs6k") == 1);
  CHECK(lb::list_sd_logs("/saf/1").size() == 1);
  lb::set_card_backend(nullptr);
}

// Closing the app stops camera work between messages, without retrying.
static void test_stop() {
  auto pipe = std::make_unique<lbtest::MemPipe>();
  auto* raw = pipe.get();
  lb::S5Protocol proto(std::move(pipe), no_sleep());
  lb::g_stopping = true;
  CHECK(!proto.read_bytes75(0x1C8C0F000, 64).ok());
  lb::g_stopping = false;
  CHECK(raw->log.empty() && proto.retries() == 0);
}

static void test_updates() {
  CHECK(version_newer("1.10", "1.9") && version_newer("2.0.1", "2.0") && !version_newer("1.3", "1.3.0") && !version_newer("1.2", "1.3"));
  CHECK(!version_newer("2-beta", "1.0") && !version_newer("", "1") && !version_newer("1..2", "1"));
  std::string body(5000, 'x');
  std::string sha = Sha256::hex_of({reinterpret_cast<const unsigned char*>(body.data()), body.size()});
  const std::string base = "https://github.com/LoredCast/lightbulb/releases/download/";
  auto rel = [&](const std::string& tag, const std::string& file, const std::string& url, const std::string& digest, size_t size, const char* extra = "") {
    return nlohmann::json{{"tag_name", tag}, {"draft", std::string(extra) == "draft"}, {"prerelease", std::string(extra) == "pre"},
                          {"assets", {{{"name", file}, {"browser_download_url", url}, {"digest", digest}, {"size", size}}}}};
  };
  nlohmann::json list = nlohmann::json::array();
  list.push_back(rel("os-v1.3", "BULB.TXT", base + "os-v1.3/BULB.TXT", "sha256:" + sha, body.size()));
  list.push_back(rel("os-v1.10", "BULB.TXT", base + "os-v1.10/BULB.TXT", "sha256:" + sha, body.size()));
  list.push_back(rel("os-v1.4", "BULB.TXT", base + "os-v1.4/BULB.TXT", "sha256:" + sha, body.size()));
  list.push_back(rel("os-v9", "BULB.TXT", base + "os-v9/BULB.TXT", "sha256:" + sha, body.size(), "draft"));
  list.push_back(rel("os-v8", "BULB.TXT", base + "os-v8/BULB.TXT", "sha256:" + sha, body.size(), "pre"));
  list.push_back(rel("os-v7", "BULB.TXT", "https://example.com/BULB.TXT", "sha256:" + sha, body.size()));
  list.push_back(rel("os-v6", "BULB.TXT", base + "x", "", body.size()));
  list.push_back(rel("os-v5", "BULB.TXT", base + "x", "sha256:" + sha, 900u << 20));
  list.push_back(rel("studio-v3.0.0", "app", base + "studio-v3.0.0/app", "sha256:" + sha, body.size()));
  list.push_back(7);
  auto r = parse_releases(list.dump(), "app");
  CHECK(r && r->os && r->os->version == "1.10" && r->studio && r->studio->version == "3.0.0");
  CHECK(parse_releases("[]", "app") && !parse_releases("[]", "app")->os);
  CHECK(!parse_releases("{\"message\":\"Not Found\"}", "app") && !parse_releases("<html>", "app"));
  CHECK(parse_releases(R"([{"tag_name":null,"assets":3},{"tag_name":"os-v1","assets":[{"name":5}]}])", "app"));
  TempDir t;
  fs::path dst = t.p / "sub" / "BULB.TXT";
  auto good = [&](const std::string&, const fs::path& p, uint64_t) { write_file(p, body); return Status{}; };
  auto bad = [&](const std::string&, const fs::path& p, uint64_t) { write_file(p, std::string(5000, 'y')); return Status{}; };
  auto off = [&](const std::string&, const fs::path&, uint64_t) { return Status(err("offline")); };
  CHECK(download_release(*r->os, dst, good) && read_file(dst) == body);
  write_file(dst, "keep me");
  CHECK(!download_release(*r->os, dst, bad) && read_file(dst) == "keep me");
  CHECK(!download_release(*r->os, dst, off) && read_file(dst) == "keep me");
  std::error_code ec;
  CHECK(!fs::exists(dst.string() + ".part", ec));
  CHECK(!platform::http_download("http://example.com/", t.p / "x", 100));  // never without https
}

int main() {
  struct { const char* name; void (*fn)(); } tests[] = {
      {"sha256", test_sha256},
      {"updates from GitHub", test_updates},
      {"catalog", test_catalog},
      {"guardrails", test_guardrails},
      {"apply parity with original bridge", test_apply_parity},
      {"status, stock restore, dry run", test_status_and_restore},
      {"boot flow and logs", test_boot_flow_and_logs},
      {"RIG! mailbox protocol (as rig.py)", test_rig_mailbox},
      {"status page layouts", test_status_layouts},
      {"precondition failure blocks writes", test_precondition_failure_blocks_writes},
      {"backup store", test_backup_persisted_before_write},
      {"BULBCFG.TXT", test_bulbcfg},
      {"safe SD deploy", test_deploy},
      {"SD logs", test_sd_logs},
      {"native USB: frames match the Python tools", test_s5_reference},
      {"native USB: retries and refusals", test_s5_retries},
      {"built-in boot and ISP audit match rig.py", test_native_boot},
      {"card behind the document API", test_document_card},
      {"closing stops camera work", test_stop},
      {"native USB: camera flows on an emulated S5 II", test_native_link_camera},
  };
  for (auto& t : tests) {
    int before = g_fail;
    t.fn();
    std::printf("%s %s\n", g_fail == before ? "[ ok ]" : "[FAIL]", t.name);
  }
  std::printf("\n%d checks passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}

// Core tests: no hardware, no UI. Run with ctest or ./lb_core_tests.
#include <random>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <atomic>
#include <functional>
#include <thread>
#include <string>
#include <vector>

#include "core/bulbcfg.h"
#include "core/card_io.h"
#include "core/ram_dumper.h"
#include "core/rt_dump.h"
#include <cstring>
#include "core/camera.h"
#include "core/catalog.h"
#include "core/guardrails.h"
#include "core/jobs.h"
#include "core/log.h"
#include "core/modes.h"
#include "core/mock_transport.h"
#include "core/native_boot.h"
#include "core/native_usb_link.h"
#include "core/lj92.h"
#include "core/ltc_decoder.h"
#include "core/raw_dng.h"
#include "core/comp_photo.h"
#include "core/raw_master.h"
#include "core/raw_movies.h"
#include "core/rcm_v8.h"
#include "s5rv_planes.h"
#include "s5rv_cadence.h"
#include "core/virtual_dng.h"
#include "s5raw2_codec.h"
#include "core/shutdown.h"
#include "core/s5_protocol.h"
#include "fake_s5_camera.h"
#include "core/sd_card.h"
#include "core/sha256.h"
#include "core/updates.h"
#include "core/settings.h"
#include "core/test_harness.h"
#include "platform/platform.h"
#if defined(__linux__) && !defined(__ANDROID__)
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
#include "lb_assets.h"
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

static void test_rcm_stripes() {
  using namespace lb::rcm;
  // Four category-10 differences in TL, BL, TR, BR order. The stock
  // 1101 prefix precedes each sample and bytes are transmitted LSB first.
  constexpr uint8_t stock[] = {0x1b,0xd0,0x06,0xbe,0x81,0x6d,0xc0};
  uint16_t still_px[4]{};
  CHECK(decode(stock, 56, Profile::Still14, still_px, 2, 2, 2));
  CHECK(still_px[0]==514 && still_px[1]==518 && still_px[2]==519 && still_px[3]==515);
  // Fixed fixture with both endpoints, negative differences and a new pair
  // of rows. Decode the right-hand stripe without touching the left one.
  constexpr uint8_t packed[] = {0xf8,0x7f,0xff,0x5f,0xff,0xfb,0x7f,0xff,0x0f,0x00,0x12,0x65,0x19,0x27};
  constexpr uint16_t expected[] = {0,4095,4095,0, 1,2,2,0, 0,4093,1,4094, 0,4,0,2};
  std::array<uint16_t,24> buf;
  buf.fill(0xffff);
  auto out = std::span(buf).subspan(2);
  CHECK(decode(packed, 110, Profile::Video12, out, 6, 4, 4));
  for (int y=0; y<4; ++y) {
    CHECK(buf[y*6]==0xffff && buf[y*6+1]==0xffff);
    for (int x=0; x<4; ++x) CHECK(out[y*6+x]==expected[y*4+x]);
  }
  CHECK(!decode(packed, 109, Profile::Video12, out, 6, 4, 4));
  CHECK(!decode(packed, 111, Profile::Video12, out, 6, 4, 4));
  CHECK(!decode(std::span(packed).first(13), 110, Profile::Video12, out, 6, 4, 4));
  CHECK(!decode(packed, 110, Profile::Video12, out.first(21), 6, 4, 4));
  CHECK(!decode(packed, 110, Profile::Video12, out, 6, 3, 4));
  CHECK(!decode(packed, 110, Profile::Video12, out, 3, 4, 4));
  // Largest positive then negative deltas for each CFA channel. Each is
  // exactly 16 bits in the bounded profile (1101 + twelve data bits).
  constexpr uint8_t extremes[] = {0xfb,0xff,0xfb,0xff,0xfb,0xff,0xfb,0xff,
                                  0x0b,0,0x0b,0,0x0b,0,0x0b,0};
  CHECK(decode(extremes, 128, Profile::Bounded12, out, 4, 4, 2));
  for (int i=0; i<8; ++i) CHECK(out[i]==((i & 2) ? 0 : 4095));
  constexpr uint8_t underflow[] = {0x02, 0}; // 01 + 0 => -1 from seed 0
  CHECK(!decode(underflow, 9, Profile::Video12, out, 2, 2, 2));
}

static void test_sha256() {
  std::string abc = "abc";
  CHECK(Sha256::hex_of({reinterpret_cast<const unsigned char*>(abc.data()), abc.size()}) ==
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  CHECK(Sha256::hex_of({}) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
}

static void test_catalog() {
  auto& c = builtin_catalog();
  CHECK(c.patches.size() == 28);
  CHECK(c.find("tdnr_wght_max") && c.find("tdnr_wght_max")->choices.size() == 2);  // B25: code, not eep_fix
  CHECK(!c.find("b2r_hpf"));     // MMIO @0x16220970 cannot be written over USB (already OFF in V-Log)
  CHECK(!c.find("tdnr_wght"));   // EEPROM mirror @0x10F883E7E removed
  CHECK(!c.find("tdnr_bldof"));  // EEPROM mirror @0x10F881BD8 removed
  CHECK(!c.find("raw_elf"));     // EEPROM mirror @0x10F883E56 removed
  CHECK(c.groups().size() == 5);
  CHECK(c.find("rec_cs6k") && c.find("rec_cs6k")->choices.size() == 3);
  size_t ops = 0, with_stock = 0;
  for (auto& p : c.patches)
    for (auto& ch : p.choices)
      for (auto& op : ch.ops) {
        ++ops;
        if (op.stock) ++with_stock;
      }
  CHECK(ops == 825);
  CHECK(with_stock == 775);
}

static void test_guardrails() {
  // Same cases as the original bridge's unit test.
  CHECK(!addr_allowed(OpKind::Dram32, 0x11FCF0270));
  CHECK(!addr_allowed(OpKind::Code32, 0x11D0ABA10));
  CHECK(!addr_allowed(OpKind::Mmio32, 0x40000000));
  CHECK(!addr_allowed(OpKind::Dram16, 0x10F883E7E));   // eep_fix EEPROM mirror blocked for new writes
  CHECK(!addr_allowed(OpKind::Dram16, 0x10F881BD8));
  CHECK(!addr_allowed(OpKind::Dram16, 0x10F883E56));
  CHECK(restore_addr_allowed(OpKind::Dram16, 0x10F883E7E));  // legacy backups may still restore
  CHECK(!restore_addr_allowed(OpKind::Dram32, 0x11FCF0270)); // cave still forbidden even on restore
  CHECK(addr_allowed(OpKind::Code32, 0x11DA61544));
  CHECK(addr_allowed(OpKind::Dram32, 0x11DD08858));
  CHECK(addr_allowed(OpKind::Dram16, 0x11F200680));
  CHECK(!addr_allowed(OpKind::Dram32, 0x11DD08856));  // misaligned
  // B25 code sites: exactly these words, not their neighbours.
  for (uint64_t a : {0x11DABF28Cull, 0x11DABFA9Cull, 0x11DAC02B8ull, 0x11DAC148Cull, 0x11D217654ull,
                     0x11D2AC41Cull, 0x11D2AC424ull, 0x11D325444ull, 0x11D363BB4ull})
    CHECK(addr_allowed(OpKind::Code32, a));
  CHECK(!addr_allowed(OpKind::Code32, 0x11D217650) && !addr_allowed(OpKind::Code32, 0x11D217658));
  CHECK(!addr_allowed(OpKind::Code32, 0x11DAC1488) && !addr_allowed(OpKind::Code32, 0x11DAC1490));
  CHECK(!addr_allowed(OpKind::Code32, 0x11D2AC418) && !addr_allowed(OpKind::Code32, 0x11D2AC428));
  // B24: the RAM copies the camera can save to flash take no new write of any kind.
  int persistent_ok = 0;
  for (uint64_t a = 0x10F810000; a < 0x10F916400; a += 4)
    for (OpKind k : {OpKind::Dram16, OpKind::Dram32, OpKind::Dram32Rmw, OpKind::Code32, OpKind::Mmio32})
      if (addr_allowed(k, a)) ++persistent_ok;
  CHECK(persistent_ok == 0);
  // Every op in the catalog must pass the guardrail (so nothing is silently skipped).
  int blocked = 0;
  for (auto& p : builtin_catalog().patches)
    for (auto& ch : p.choices)
      for (auto& op : ch.ops)
        for (int k = 0; k < op.count; ++k)
          if (!addr_allowed(op.kind, op.addr + uint64_t(k) * op.effective_stride())) ++blocked;
  CHECK(blocked == 0);
  // And no catalog op lies in those persistent copies.
  int persistent_ops = 0;
  for (auto& p : builtin_catalog().patches)
    for (auto& ch : p.choices)
      for (auto& op : ch.ops) {
        uint64_t end = op.addr + uint64_t(op.count) * op.effective_stride();
        if (op.addr < 0x10F916400 && end > 0x10F810000) ++persistent_ops;
      }
  CHECK(persistent_ops == 0);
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
                int(rep->skipped.size()) == g["skipped"].get<int>() && rep->verify_failed.empty();
    if (same && !rep->has_code_writes) {
      same = raw->writes().size() == g["writes"].size();
      if (same)
        for (size_t i = 0; i < raw->writes().size(); ++i)
          if (raw->writes()[i].first != g["writes"][i][0].get<uint64_t>() ||
              raw->writes()[i].second != g["writes"][i][1].get<uint32_t>()) { same = false; break; }
    } else if (same && rep->has_code_writes) {
      // CODE32 writes go through the cache-flushing op 0x66 commit stub: verify flush + final memory state.
      same = rep->caches_flushed;
      std::map<uint64_t, uint32_t> expected;
      for (auto& w : g["writes"]) expected[w[0].get<uint64_t>()] = w[1].get<uint32_t>();
      for (auto& [a, v] : expected)
        if (*raw->read32(a) != v) { same = false; break; }
    }
    if (!same) {
      ++mismatched;
      std::printf("  parity mismatch for %s\n", g["selections"].dump().c_str());
    }
  }
  CHECK(cases == 49);
  CHECK(mismatched == 0);
}

static void test_status_and_restore() {
  Camera cam(std::make_unique<MockLink>(), {});
  auto st = cam.status();
  CHECK(st.ok());
  CHECK(st->pre.ok);
  CHECK(st->boot_hook_armed == false);  // sitea stock
  CHECK(!st->os_running);
  CHECK(st->patch_states.size() == 28);
  CHECK(st->patch_states["rec_cs6k"] == 0);

  auto rep = cam.apply({{"rec_cs6k", 1}, {"tdnr_alpha", 1}}, false);
  CHECK(rep.ok() && rep->has_code_writes && rep->caches_flushed);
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

  // Anamorphic de-squeeze choice 1 apply + restore round-trip.
  auto anamo = cam.apply({{"anamo_desqueeze", 1}}, false);
  CHECK(anamo.ok() && anamo->ops.size() == 11 && anamo->verify_failed.empty());
  st = cam.status();
  CHECK(st->patch_states["anamo_desqueeze"] == 1);
  auto anamo_back = cam.apply({{"anamo_desqueeze", 0}}, false);
  CHECK(anamo_back.ok() && anamo_back->verify_failed.empty());
  st = cam.status();
  CHECK(st->patch_states["anamo_desqueeze"] == 0);

  // Consecutive Code32 processing applies must keep OP66_VA armed (no I-cache poison) and flush every time,
  // including the 4 patches that previously failed after a prior Code32 apply:
  // tdnr_alpha, cnr_otf_c, r2y_edge, r2y_edge_detail.
  Camera cam_proc(std::make_unique<MockLink>(), {});
  int prog_calls = 0;
  float last_frac = -1.f;
  bool monotonic = true;
  StepProgress track = [&](const std::string&, float f) {
    ++prog_calls;
    if (f < last_frac) monotonic = false;
    last_frac = f;
  };
  for (const char* pid : {"r2y_ynr", "tdnr_alpha", "cnr_otf_c", "r2y_edge", "r2y_edge_detail", "r2y_csy",
                          "tdnr_wght_max"}) {
    last_frac = -1.f;
    auto r = cam_proc.apply({{pid, 1}}, false, track);
    CHECK(r.ok() && r->has_code_writes && r->caches_flushed && r->verify_failed.empty());
    CHECK(*cam_proc.link().read32(0x11FCF02D0) == 0x17FFFF4C);  // stays armed between applies
  }
  CHECK(prog_calls > 10 && monotonic);
  auto st_proc = cam_proc.status();
  CHECK(st_proc.ok() && st_proc->patch_states["tdnr_alpha"] == 1 && st_proc->patch_states["cnr_otf_c"] == 1 &&
        st_proc->patch_states["r2y_edge"] == 1 && st_proc->patch_states["r2y_edge_detail"] == 1);
  // Restore with modes + processing patches: hook stays armed until battery pull (no I-cache poison),
  // so Restore -> Apply -> Restore works reliably in the same session!
  CHECK(cam_proc.set_modes({"full_height_48p"}, {}, false).ok());
  CHECK(cam_proc.set_modes({}, {}, false, /*unarm_when_empty=*/true).ok());
  CHECK(*cam_proc.link().read32(0x11FCF02D0) == 0x17FFFF4C);
  CHECK(cam_proc.restore_all(false).ok());
  CHECK(*cam_proc.link().read32(0x11FCF02D0) == 0x17FFFF4C);  // stays armed until battery pull
  // Follow-up Apply right after Restore must succeed cleanly and flush caches again:
  auto re_apply = cam_proc.apply({{"tdnr_alpha", 1}, {"r2y_edge", 1}}, false);
  CHECK(re_apply.ok() && re_apply->caches_flushed && re_apply->verify_failed.empty());
  CHECK(cam_proc.set_modes({"full_height_48p"}, {{"tdnr_alpha", 1}, {"r2y_edge", 1}}, false).ok());
  CHECK(cam_proc.status()->patch_states["tdnr_alpha"] == 1 && cam_proc.status()->modes.count("full_height_48p") == 1);
  CHECK(cam_proc.set_modes({}, {}, false).ok());
  CHECK(cam_proc.restore_all(false).ok());
  CHECK(cam_proc.status()->patch_states["tdnr_alpha"] == 0 && !cam_proc.status()->modes_active);
}

static void test_boot_flow_and_logs() {
  Camera cam(std::make_unique<MockLink>(), {});
  auto b = cam.link().boot(false, false);
  CHECK(b.ok() && b->ok);
  auto st = cam.status();
  CHECK(st->os_running);
  auto logs = cam.read_logs();
  CHECK(logs.ok() && logs->ram_log.find("Lightbulb OS v1.9") != std::string::npos);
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
    if (va == 0x1F100F104) {  // doorbell: seq written last
      cmds.push_back(*read32(0x1F100F10C));
      (void)MockLink::write32(0x1F100F108, val);              // ack = seq
      (void)MockLink::write32(0x1F100F118, uint32_t(rc));     // rc
      (void)MockLink::write32(0x1F100F11C, 3);                // body length
      (void)MockLink::write32(0x1F100F120, 0x004B4F);         // "OK\0"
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
  CHECK(*raw->read32(0x1F100F110) == 2);                       // arg0 = Doom
  CHECK(*raw->read32(0x1F100F100) == 0x52494721);              // magic set when missing
  CHECK(r->out.find("OK") != std::string::npos);
  r = cam.rig(RigAction::Quit);
  CHECK(r.ok() && raw->cmds.back() == 99);
  auto u = cam.unload_to_rec();
  CHECK(u.ok() && raw->cmds.back() == 99 && *raw->read32(0x1F100F110) == 1);
  raw->rc = -3;
  u = cam.unload_to_rec();
  CHECK(!u.ok() && u.error().find("rc -3") != std::string::npos);
}

class SnapshotLink final : public MockLink {
 public:
  static constexpr uint64_t page=0x4F100F000, cmd=0x1F100F100;
  bool bad=false, short_once=true, pending=false;
  int commands=0;
  bool is_mock() const override { return false; }
  SnapshotLink() {
    write32(page,0x4C424F01);
    write32(page+12,UINT32_MAX);
    write32(page+156,4);
  }
  Result<std::vector<uint8_t>> read_bytes(uint64_t a,size_t n) override {
    if (a!=0x1C6800000) return MockLink::read_bytes(a,n);
    if (short_once) { short_once=false; return err("transient read"); }
    return std::vector<uint8_t>{'a','b','c',uint8_t(bad?'x':'d')};
  }
  Status write32(uint64_t a,uint32_t v) override {
    LB_TRY(MockLink::write32(a,v));
    if (pending && a==cmd+12 && v==13) {
      write32(cmd+8,*read32(cmd+4));
      write32(cmd+28,0);
      write32(page+128,0);
      pending=false;
    }
    if (a==cmd+4) {
      ++commands;
      CHECK(*read32(cmd+12)==14);
      if (pending) return {};
      bool usb=*read32(cmd+16)!=0;
      std::string answer=usb ? "LBD1 app 11000 4 ce3479bd" : "stopped=0";
      write32(cmd+8,v);
      write32(cmd+28,answer.size());
      write32(page+128,4);
      answer.append(4,'\0');
      for (size_t i=0;i+4<answer.size();i+=4) {
        uint32_t word=0;
        std::memcpy(&word,answer.data()+i,4);
        write32(cmd+32+i,word);
      }
    }
    return {};
  }
};

static void test_rt_dump() {
  TempDir t;
  auto link=std::make_unique<SnapshotLink>();
  auto* sim=link.get();
  Camera camera(std::move(link),{});
  CHECK(!capture_rt_dump(camera,t.p) && !sim->commands);
  sim->write32(sim->page+152,0x3144424c);
  sim->write32(sim->page+12,1);
  CHECK(!capture_rt_dump(camera,{}) && !sim->commands);
  sim->write32(sim->page+12,UINT32_MAX);
  sim->write32(sim->cmd+8,42);
  CHECK(!capture_rt_dump(camera,t.p) && !sim->commands);
  CHECK(!camera.rig_command(14,0,0) && !sim->commands);
  sim->write32(sim->cmd+8,0);
  sim->pending=true;
  CHECK(!capture_rt_dump(camera,{},[](const auto& stage,float){return stage=="Checking Lightbulb OS";}) && !sim->pending);
  auto sd=capture_rt_dump(camera,{});
  CHECK(sd && sd->bytes==4 && sd->folder=="DATA");
  auto direct=capture_rt_dump(camera,t.p);
  CHECK(direct && read_file(direct->folder/"rtdump.bin")=="abcd" && !sim->short_once);
  sim->bad=true;
  CHECK(!capture_rt_dump(camera,t.p));
  CHECK(!capture_rt_dump(camera,t.p,[](auto&,float){return false;}));
  auto src=t.p/"DATA";
  fs::create_directory(src);
  std::string entry="file=\\DATA\\RTDMP00.BIN start=0x11000 len=0x4 range=app fnv=0xce3479bd offset=0x2 chunk=0\n";
  std::string end="summary files=1 chunks=1 bytes=4 errors=0\n";
  write_file(src/"RTDMP00.BIN","xxabcd");
  write_file(src/"RTDMP.TXT",entry+end);
  auto rep=import_rt_dump(t.p,t.p);
  CHECK(rep && direct && rep->sha256==direct->sha256 && read_file(rep->folder/"rtdump.bin")=="abcd");
  CHECK(rep && read_file(rep->folder/"rtdump_ranges.json").find("fnv_ok")!=std::string::npos);
  if (rep) {
    auto roundtrip=import_rt_dump(rep->folder,t.p);
    CHECK(roundtrip && roundtrip->sha256==rep->sha256);
    write_file(rep->folder/"rtdump.bin","abce");
    CHECK(!import_rt_dump(rep->folder,t.p,{},true));
    write_file(rep->folder/"rtdump.bin","abcde");
    CHECK(!import_rt_dump(rep->folder,t.p,{},true));
    write_file(rep->folder/"rtdump_ranges.json","{}");
    CHECK(!import_rt_dump(rep->folder,t.p,{},true));
  }
  CHECK(!import_rt_dump(src,t.p,[](auto&,float){return false;}));
  write_file(src/"RTDMP.TXT",entry+"summary files=2 chunks=1 bytes=4 errors=0\n");
  CHECK(!import_rt_dump(src,t.p,{},true));
  std::string next=entry;
  next[next.size()-2]='1';
  const std::string two="summary files=1 chunks=2 bytes=8 errors=0\n";
  write_file(src/"RTDMP.TXT",entry+next+two);
  CHECK(!import_rt_dump(src,t.p,{},true));
  next.replace(next.find("11000"),5,"11004");
  write_file(src/"RTDMP.TXT",entry+next+two);
  CHECK(!import_rt_dump(src,t.p,{},true));
  next.replace(next.find("RTDMP00"),7,"RTDMP01");
  write_file(src/"RTDMP01.BIN","xxabcd");
  write_file(src/"RTDMP.TXT",entry+next+"summary files=2 chunks=2 bytes=8 errors=0\n");
  auto pair=import_rt_dump(src,t.p);
  CHECK(pair && read_file(pair->folder/"rtdump.bin")=="abcdabcd");
  write_file(src/"RTDMP.TXT",entry);
  CHECK(!import_rt_dump(src,t.p));
  write_file(src/"RTDMP.TXT","file=../RTDMP00.BIN"+entry.substr(entry.find(" start="))+end);
  CHECK(!import_rt_dump(src,t.p));
  write_file(src/"RTDMP.TXT",entry+end);
  write_file(src/"RTDMP00.BIN","xxabce");
  CHECK(!import_rt_dump(src,t.p));
  auto legacy=import_rt_dump(src,t.p,{},true);
  CHECK(legacy && legacy->mismatches==1 && read_file(legacy->folder/"rtdump_ranges.json").find("\"fnv_ok\": false")!=std::string::npos);
  write_file(src/"RTDMP00.BIN","xxabc");
  CHECK(!import_rt_dump(src,t.p,{},true));
  write_file(src/"rtdump.bin","abcd");
  CHECK(!import_rt_dump(src,t.p,{},true)); // do not hide a truncated card segment
  fs::remove(src/"RTDMP00.BIN");
  auto archive=import_rt_dump(src,t.p);
  CHECK(archive && rep && archive->sha256==rep->sha256);
  write_file(src/"rtdump.bin","abc");
  CHECK(!import_rt_dump(src,t.p,{},true));
  if (const char* folder = std::getenv("LB_IIX_RT_FIXTURE")) {
    CHECK(!import_rt_dump(folder, t.p));
    auto replay = import_rt_dump(folder, t.p, {}, true, true);
    CHECK(replay && replay->bytes == 293601280 && replay->mismatches == 11 &&
          replay->sha256 == "1e8d3de8dc70b1a0fd2298ba0cd2645b55a81e1fd32cc9a1ed5b5167a4e31c75");
    if (replay) {
      auto profile = nlohmann::json::parse(read_file(replay->folder / "rtdump_ranges.json")).at("camera");
      CHECK(profile.at("product") == "DC-S5M2X" && !profile.at("identity_verified").get<bool>());
      auto& live = profile.at("live");
      CHECK(live.at("row") == 9 && live.at("crop_width") == 2000 && live.at("crop_height") == 1336);
      CHECK(!live.at("verified").get<bool>() && profile.at("palette_fnv") == "0xbe7fd944");
      CHECK(profile.at("sensor_rows").size() == 24 && profile.at("drive_slots").size() == 60);
      CHECK(profile.at("sensor_rows").at(1).at("width") == 6064);
      CHECK(profile.at("sensor_rows").at(12).at("height") == 2012);
      std::printf("  %s\n", replay->camera_summary.c_str());
    }
  }
  if (const char* folder=std::getenv("LB_RT_FIXTURE")) {
    auto replay=import_rt_dump(folder,t.p,{},true);
    if (!replay) std::printf("  Snapshot import failed: %s\n",replay.error().c_str());
    else std::printf("  Snapshot import %llu bytes %s\n",(unsigned long long)replay->bytes,replay->sha256.c_str());
    CHECK(replay && replay->bytes==261100784 && replay->mismatches==22 &&
          replay->sha256=="b38ad07a5566b1ac523efb3ba98084da14d4e12da4cabe015d27d03acf1e44d2");
  }
}

static void test_status_layouts() {
  // rig.py layout: magic 'LBO\x01', heartbeat @4, uptime @8, log_len @32 (requires siteA hooked!)
  auto link = std::make_unique<MockLink>();
  (void)link->write32(0x11D0ABA10, 0x94B911D8);  // siteA hooked by Lightbulb OS
  (void)link->write32(0x41FCF0284, 0x00000000);  // boot hook not armed while OS running
  (void)link->write32(0x4F100F000, 0x4C424F01);
  (void)link->write32(0x4F100F004, 7);
  (void)link->write32(0x4F100F008, 123456);
  (void)link->write32(0x4F100F00C, 4);
  Camera cam(std::move(link), {});
  auto st = cam.status();
  CHECK(st.ok() && st->os_running && st->heartbeat == 7 && st->uptime_ms == 123456 && st->active_mod_id == 4);
  auto link2 = std::make_unique<MockLink>();
  (void)link2->write32(0x4F100F000, 0x4C424FEE);
  Camera cam2(std::move(link2), {});
  st = cam2.status();
  CHECK(st.ok() && !st->os_running && st->os_state == CameraStatus::OsState::Error);
  CHECK(cam2.pages().status == 0x4F100F000 && cam2.pages().cmd == 0x1F100F100);
  // An older Lightbulb OS keeps its pages in the video ring: found there, and the log and
  // mailbox follow it.
  auto link3 = std::make_unique<MockLink>();
  (void)link3->write32(0x11D0ABA10, 0x94B911D8);
  (void)link3->write32(0x41FCF0284, 0x00000000);
  (void)link3->write32(0x4C8C0F000, 0x4C424F01);
  (void)link3->write32(0x4C8C0F004, 3);
  (void)link3->write32(0x4C8C0F008, 99000);
  Camera cam3(std::move(link3), {});
  st = cam3.status();
  CHECK(st.ok() && st->os_running && st->heartbeat == 3 && st->uptime_ms == 99000 &&
        cam3.pages().status == 0x4C8C0F000 && cam3.pages().log == 0x4C8C00000 && cam3.pages().cmd == 0x1C8C0F100);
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
  CHECK(read_file(t.p / "DATA" / "BULBCFG.TXT").rfind("version=11\n", 0) == 0);
  // Merge keeps unrelated keys and writes a backup of the previous file.
  CHECK(write_bulbcfg(t.p, {{"patch.tdnr_alpha", 1}}).ok());
  c = read_bulbcfg(t.p);
  CHECK(c->values["keep_boot_hook"] == 1 && c->values["patch.tdnr_alpha"] == 1);
  CHECK(fs::exists(t.p / "DATA" / "BULBCFG.BAK"));
  CHECK(!fs::exists(t.p / "DATA" / "BULBCFG.NEW"));
  auto parsed = parse_bulbcfg("version=9\nfoo = 3\nbar=abc\n# comment\n");
  CHECK(parsed.values.size() == 1 && parsed.values["foo"] == 3 && parsed.ignored_lines.size() == 2);

  auto legacy = parse_bulbcfg("patch.tdnr_alpha=0\npatch_tdnr_alpha_bypass=1\npatch_r2y_edge_off=1\n");
  CHECK(legacy.values.at("patch.tdnr_alpha") == 0 && legacy.values.at("patch.r2y_edge") == 1);
  CHECK(!legacy.values.count("patch_tdnr_alpha_bypass") && !legacy.values.count("patch_r2y_edge_off"));
  CHECK(write_bulbcfg(t.p, {{"stable_display", 1}, {"background_diag", 2}}).ok());

  // OS edits the card while Studio has its own USB choices. An SD save must
  // detect newer patch choices and retain unrelated OS settings.
  CHECK(write_bulbcfg(t.p, {{"patch.3k_scope_hfr_3p", 1}, {"tdnr_keep_on_exit", 1}, {"raw_iso", 640}}).ok());
  auto os = read_bulbcfg(t.p);
  CHECK(os.ok());
  auto draft = CardPatchChoices::from(*os);
  CHECK(draft.keep_on_exit && draft.modes.count("3k_scope_hfr_3p") && draft.patches.at("tdnr_alpha") == 1);
  CHECK(!write_bulbcfg(t.p, CardPatchChoices::from({}).values(), {}, &*c).ok());
  CHECK(read_bulbcfg(t.p)->raw == os->raw);
  draft.keep_on_exit = false;
  draft.modes.clear();
  CHECK(write_bulbcfg(t.p, {{"raw_iso", 800}}).ok());
  CHECK(write_bulbcfg(t.p, draft.values(), {}, &*os).ok());
  auto updated = read_bulbcfg(t.p);
  CHECK(updated->values.at("stable_display") == 1 && updated->values.at("background_diag") == 2);
  CHECK(updated->values.at("raw_iso") == 800 && updated->values.at("tdnr_keep_on_exit") == 0 &&
        updated->values.at("patch.3k_scope_hfr_3p") == 0 && CardPatchChoices::from(*updated) == draft);
  CHECK(CardPatchChoices::from({}).modes.empty() && !CardPatchChoices::from({}).keep_on_exit);

  // The camera saves to the root on a card without DATA. Studio reads that
  // copy, and its next save goes to DATA, which then wins on both sides.
  TempDir r;
  write_file(r.p / "BULBCFG.TXT", "version=11\npatch.r2y_edge=1\n");
  auto rooted = read_bulbcfg(r.p);
  CHECK(rooted.ok() && rooted->exists && rooted->path == r.p / "BULBCFG.TXT" &&
        rooted->values.at("patch.r2y_edge") == 1);
  CHECK(write_bulbcfg(r.p, {{"raw_iso", 800}}).ok());
  rooted = read_bulbcfg(r.p);
  CHECK(rooted->path == r.p / "DATA" / "BULBCFG.TXT" && rooted->values.at("patch.r2y_edge") == 1 &&
        rooted->values.at("raw_iso") == 800);
}

static void test_deploy() {
  TempDir t;
  fs::path src = t.p / "BULB.TXT";
  std::string payload(3 * 1024 * 1024 + 17, 'x');
  for (size_t i = 0; i < payload.size(); ++i) payload[i] = char((i * 2654435761u) >> 13);
  write_file(src, payload);
  fs::path sd = t.p / "sd";
  fs::create_directories(sd / "DCIM");

  fs::create_directories(sd / "DATA");
  fs::create_directories(sd / "DCIM/160_PANA");
  write_file(sd / "DCIM/160_PANA/PS529188.MOV", "movie");
  write_file(sd / "DCIM/160_PANA/PS529189.JPG.xmp", "metadata");
  std::vector<float> fractions;
  auto rep = deploy_bulb(src, sd, [&](const std::string&, float f) { fractions.push_back(f); return true; });
  CHECK(rep.ok());
  CHECK(read_file(sd / "BULB.TXT") == payload);
  CHECK(read_file(sd / "DATA/MOVNEXT.TXT") == "160_PANA/PS529189.MOV\nLB-MOVIE-1\n");
  CHECK(rep && rep->movie_hint=="160_PANA/PS529189.MOV");
  write_file(sd / "DATA/MOVNEXT.TXT", "manual");
  CHECK(!rep->replaced_existing);
  CHECK(!fs::exists(sd / "BULB.NEW"));
  CHECK(!fractions.empty() && fractions.back() == 1.0f);

  // Update: the old version is kept as BULB.BAK.
  std::string v2 = payload + "v2";
  write_file(src, v2);
  rep = deploy_bulb(src, sd, nullptr);
  CHECK(rep.ok() && rep->replaced_existing);
  CHECK(read_file(sd / "BULB.TXT") == v2);
  CHECK(read_file(sd / "DATA/MOVNEXT.TXT") == "manual");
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

  // A card without DATA gets the folder, and settings the camera saved in
  // the root are copied in. A second install leaves both alone.
  fs::path bare = t.p / "bare";
  fs::create_directories(bare);
  rep = deploy_bulb(src, bare, nullptr);
  CHECK(rep.ok() && fs::is_directory(bare / "DATA") && !fs::exists(bare / "DATA/BULBCFG.TXT") &&
        !rep->data_note.empty());
  fs::path rooted = t.p / "rooted";
  fs::create_directories(rooted);
  write_file(rooted / "BULBCFG.TXT", "version=11\nbackground_diag=1\n");
  rep = deploy_bulb(src, rooted, nullptr);
  CHECK(rep.ok() && read_file(rooted / "DATA/BULBCFG.TXT") == "version=11\nbackground_diag=1\n");
  CHECK(fs::exists(rooted / "BULBCFG.TXT"));
  rep = deploy_bulb(src, rooted, nullptr);
  CHECK(rep.ok() && rep->data_note.empty());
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
  (void)cam->mem.write32(0x1F100F000, 0xA1B2C3D4);
  lb::S5Protocol proto(std::move(pipe), no_sleep());
  cam->drop_replies = 2;
  cam->corrupt_replies = 1;
  auto r = proto.read_bytes75(0x4F100F000, 4);  // uncached alias -> same index
  CHECK(r.ok() && lbtest::rd32(*r, 0) == 0xA1B2C3D4);
  CHECK(proto.retries() >= 1);
  // Also verify a standalone bad-checksum reply triggers retry + resync cleanly.
  auto retries_before = proto.retries();
  cam->corrupt_replies = 1;
  r = proto.read_bytes75(0x4F100F000, 4);
  CHECK(r.ok() && lbtest::rd32(*r, 0) == 0xA1B2C3D4 && proto.retries() == retries_before + 1);
  cam->drop_replies = 50;
  r = proto.read_bytes75(0x1F100F000, 2);
  CHECK(!r.ok() && r.error().find("0x1f100f000") != std::string::npos);
  cam->drop_replies = 0;
  auto before = proto.transfers();
  cam->unplugged = true;  // errno 19: give up at once
  CHECK(!proto.read32_48(0x16D00004).ok());
  CHECK(proto.transfers() == before + 1);
  cam->unplugged = false;
  CHECK(!proto.read32_48(0x80000000).ok());              // bit 31: refused like peek48
  // op 0x48 DRAM reads: only the uncached alias, 4-aligned, entirely below bit 31.
  CHECK(lb::s5::uncached48(0x11FCF0000, 496) == 0x41FCF0000ull);
  CHECK(lb::s5::uncached48(0x41FCF0280, 28) == 0x41FCF0280ull);
  CHECK(lb::s5::uncached48(0x17FFFFFFC, 4) == 0x47FFFFFFCull);
  CHECK(!lb::s5::uncached48(0x17FFFFFFC, 8));             // runs into bit 31
  CHECK(!lb::s5::uncached48(0x1C8C04000, 4));             // STAGE: bit 31
  CHECK(!lb::s5::uncached48(0x4F100F000, 4));             // status page: bit 31
  CHECK(!lb::s5::uncached48(0x11FCF0002, 4));             // unaligned
  CHECK(!lb::s5::uncached48(0x16300000, 4));              // MMIO is not DRAM
  CHECK(!lb::s5::uncached48(0x11FCF0000, 0));
  CHECK(!proto.read_bytes48(0x4F100F000, 4).ok() && !proto.read_bytes48(0x11FCF0000, 4).ok());  // only the 0x4_ alias below bit 31
  CHECK(!proto.read_bytes75(0x0C8C0F000, 2).ok());        // not a DRAM alias
  CHECK(!proto.write_block(0x1F100F001, {1, 2}).ok());    // odd address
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

  // Patches: CODE32 ops go through the cache-flushing commit stub and read back cleanly.
  auto rep = cam.apply({{"rec_cs6k", 1}, {"tdnr_alpha", 1}}, false);
  CHECK(rep.ok() && rep->verify_failed.empty() && rep->caches_flushed);
  CHECK(cam.status()->patch_states["rec_cs6k"] == 1);
  CHECK(cam.status()->patch_states["tdnr_alpha"] == 1);
  CHECK(cam.restore_all(false).ok());
  CHECK(cam.status()->patch_states["rec_cs6k"] == 0);
  CHECK(cam.status()->patch_states["tdnr_alpha"] == 0);

  // Lightbulb OS running: status page and RIG! commands natively.
  (void)emu.mem.write32(0x11D0ABA10, 0x94B911D8);  // siteA hooked while OS running
  (void)emu.mem.write32(0x41FCF0284, 0x00000000);  // boot hook not armed
  (void)emu.mem.write32(0x1F100F000, 0x4C424F01);
  (void)emu.mem.write32(0x1F100F004, 9);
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
  // 32-bit DRAM reads below bit 31 are one op 0x48 on the uncached alias; above it, two op 0x75.
  (void)emu.mem.write32(0x11FCF0100, 0xCAFEF00D);
  (void)emu.mem.write32(0x1C8C04100, 0x12345678);
  auto xfers_before = raw->protocol()->transfers();
  auto r48 = raw->read32(0x11FCF0100);
  CHECK(r48.ok() && *r48 == 0xCAFEF00D && raw->protocol()->transfers() == xfers_before + 1);
  xfers_before = raw->protocol()->transfers();
  auto r75 = raw->read32(0x1C8C04100);
  CHECK(r75.ok() && *r75 == 0x12345678 && raw->protocol()->transfers() == xfers_before + 2);
  xfers_before = raw->protocol()->transfers();
  auto blk = raw->read_bytes(0x11FCF0100, 64);
  CHECK(blk.ok() && lbtest::rd32(*blk, 0) == 0xCAFEF00D && raw->protocol()->transfers() == xfers_before + 16);
  // Only the halfwords that change are written.
  auto hw = emu.halfword_writes.size();
  CHECK(raw->write32_changed(0x11FCF0100, 0xCAFEF00D, 0xCAFE0001).ok() && emu.halfword_writes.size() == hw + 1);
  CHECK(emu.halfword_writes.back().first == 0x11FCF0100 && *emu.mem.read32(0x11FCF0100) == 0xCAFE0001);
  CHECK(raw->write32_changed(0x11FCF0100, 0xCAFE0001, 0xBEEF0001).ok() && emu.halfword_writes.size() == hw + 2);
  CHECK(emu.halfword_writes.back().first == 0x11FCF0102 && *emu.mem.read32(0x11FCF0100) == 0xBEEF0001);
  CHECK(raw->write32_changed(0x11FCF0100, 0xBEEF0001, 0xBEEF0001).ok() && emu.halfword_writes.size() == hw + 2);
  CHECK(raw->write32_changed(0x11FCF0100, 0xBEEF0001, 0x00010002).ok() && emu.halfword_writes.size() == hw + 4);
  CHECK(*emu.mem.read32(0x11FCF0100) == 0x00010002);
  // Native 16-bit read16/write16 use a single USB op 0x75 / op 0x76 transfer (not 2/4 via read32+write32).
  xfers_before = raw->protocol()->transfers();
  auto w16 = raw->read16(0x11F200682);
  CHECK(w16.ok() && *w16 == 0x0038 && raw->protocol()->transfers() == xfers_before + 1);
  xfers_before = raw->protocol()->transfers();
  CHECK(raw->write16(0x11F200680, 0x1234).ok() && raw->protocol()->transfers() == xfers_before + 1);
  // Without the Lightbulb folder the built-in boot is used; a dry run writes nothing.
  auto writes = emu.halfword_writes.size();
  auto b = raw->boot(true, false);
  CHECK(b.ok() && b->ok && emu.halfword_writes.size() == writes);
  raw->release();
  CHECK(cam.status().ok() && opens == 2);
  CHECK(emu.protocol_errors == 0);
}

// A lost reply in the middle of a block costs that halfword again, not the whole block.
static void test_write_block_resumes() {
  auto pipe = std::make_unique<lbtest::EmulatedCamera>();
  auto* cam = pipe.get();
  lb::S5Protocol proto(std::move(pipe), no_sleep());
  std::vector<uint8_t> data(64);
  for (size_t i = 0; i < data.size(); ++i) data[i] = uint8_t(0x30 + i);
  cam->drop_reply_in = 20;  // the 21st halfword is written but its answer never comes
  CHECK(proto.write_block(0x1C8C04100, data).ok());
  CHECK(proto.retries() == 1);
  CHECK(cam->halfword_writes.size() == 33);  // 32 + the one sent again
  auto back = proto.read_bytes75(0x1C8C04100, 64);
  CHECK(back.ok() && *back == data);
  CHECK(cam->protocol_errors == 0);
}

// The commit program is read back in full once per USB session, not on every commit.
static void test_commit_program_once_per_session() {
  lbtest::EmulatedCamera emu;
  TempDir td;
  auto link = lb::NativeUsbLink::open(
      lb::LiveConfig{}, [&]() -> lb::Result<std::unique_ptr<lb::UsbPipe>> {
        return std::unique_ptr<lb::UsbPipe>(new lbtest::PipeRef(emu));
      },
      no_sleep());
  CHECK(link.ok());
  lb::NativeUsbLink* raw = link->get();
  Camera cam(std::move(*link), td.p / "backup.json");
  CHECK(cam.apply({{"tdnr_alpha", 1}}, false).ok());  // uploads and reads back the program
  auto before = raw->protocol()->transfers();
  auto warm = cam.apply({{"r2y_ynr", 1}}, false);
  CHECK(warm.ok() && warm->verify_failed.empty() && warm->caches_flushed);
  CHECK(raw->protocol()->transfers() - before < 124);  // a full readback alone is 124 commands
  (void)emu.mem.write32(0x11FCF0100, 0xDEADBEEF);    // the cave changes behind Studio's back
  CHECK(cam.apply({{"r2y_lpf", 1}}, false).ok());     // same session: not read again
  raw->release();                                     // replug or battery pull: a new session
  auto again = cam.apply({{"tdnr_spnr", 1}}, false);
  CHECK(!again.ok() && again.error().find("Readback mismatch") != std::string::npos);
  CHECK(emu.protocol_errors == 0);
}

// With dram_reads_48 off, DRAM reads use op 0x75 only (the behaviour before op 0x48 reads).
static void test_native_link_no48() {
  lbtest::EmulatedCamera emu;
  auto o = no_sleep();
  o.dram_reads_48 = false;
  auto link = lb::NativeUsbLink::open(
      lb::LiveConfig{}, [&]() -> lb::Result<std::unique_ptr<lb::UsbPipe>> {
        return std::unique_ptr<lb::UsbPipe>(new lbtest::PipeRef(emu));
      },
      o);
  CHECK(link.ok());
  (void)emu.mem.write32(0x11FCF0100, 0xCAFEF00D);
  auto before = (*link)->protocol()->transfers();
  auto r = (*link)->read32(0x11FCF0100);
  CHECK(r.ok() && *r == 0xCAFEF00D && (*link)->protocol()->transfers() == before + 2);
  before = (*link)->protocol()->transfers();
  CHECK((*link)->read_bytes(0x11FCF0100, 8).ok() && (*link)->protocol()->transfers() == before + 4);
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
    if (c["aborted"].get<bool>()) {
      CHECK(!r.ok());
      CHECK(raw->mem.size() == c["mem"].size());
      for (auto& [k, v] : c["mem"].items()) CHECK(raw->mem.at(std::stoull(k)) == v.get<uint32_t>());
      for (const auto& msg : raw->log)
        if (msg.starts_with("out:")) CHECK(msg.substr(10, 2) == "48");  // reads only
    }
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
    // The camera cannot create folders: an install always leaves DATA behind.
    CHECK(text("DATA/BULBCFG.TXT") == "version=11\n" && !r->data_note.empty());
  }
  b.rename_works = true;
  {
    // Settings the camera saved in the root of a card without DATA move in.
    put("old build");
    std::string cam = "version=11\npatch.r2y_edge=1\n";
    b.files["/saf/1/BULBCFG.TXT"] = {cam.begin(), cam.end()};
    CHECK(lb::read_bulbcfg("/saf/1")->values.at("patch.r2y_edge") == 1);
    auto r = lb::deploy_bulb(td.p / "BULB.TXT", "/saf/1", nullptr);
    CHECK(r.ok() && text("DATA/BULBCFG.TXT") == cam && text("BULBCFG.TXT") == cam);
    r = lb::deploy_bulb(td.p / "BULB.TXT", "/saf/1", nullptr);
    CHECK(r.ok() && r->data_note.empty());
  }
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
  CHECK(!cards[0].vol.folder_only);
  {
    // Android 11+ hands out a folder of the card (DATA), never its top folder: such a card is
    // for clips only, and BULB.TXT is not installed into it.
    auto hex = [](const std::string& t) {
      std::string o;
      for (unsigned char c : t) { o += "0123456789abcdef"[c >> 4]; o += "0123456789abcdef"[c & 15]; }
      return o;
    };
    std::string data_tree = "/saf/" + hex("content://com.android.externalstorage.documents/tree/1A2B-3C4D%3ADATA");
    std::string top_tree = "/saf/" + hex("content://com.android.externalstorage.documents/tree/1A2B-3C4D%3A");
    std::string bulb(b.files["/saf/1/BULB.TXT"].begin(), b.files["/saf/1/BULB.TXT"].end());
    b.files[data_tree + "/RAW000.BIN"] = {'x'};
    b.files[top_tree + "/BULB.TXT"] = {bulb.begin(), bulb.end()};
    auto fc = lb::scan_cards({data_tree, top_tree});
    const lb::SdCard* data_card = nullptr;
    const lb::SdCard* top_card = nullptr;
    for (auto& c : fc) {
      if (c.vol.mount.generic_string() == data_tree) data_card = &c;
      if (c.vol.mount.generic_string() == top_tree) top_card = &c;
    }
    CHECK(data_card && data_card->vol.folder_only);
    CHECK(top_card && !top_card->vol.folder_only);
  }
  CHECK(lb::write_bulbcfg("/saf/1", {{"patch.rec_cs6k", 1}}).ok());
  CHECK(lb::read_bulbcfg("/saf/1")->values.at("patch.rec_cs6k") == 1);
  CHECK(lb::list_sd_logs("/saf/1").size() == 1);
  {
    const std::string sb_txt =
        "# LIGHTBULB SDBENCH\n"
        "SCHEMA=sdbench-v3\n"
        "SWEEP 4M 4194304 16777216 474 35.3 107 118 145 0\n"
        "SUSTAINED_64M_MBPS=33.5\n"
        "SUSTAINED_TAIL_MBPS=34.8\n"
        "SUSTAINED_MIN_CHUNK_MBPS=15.9\n"
        "SUSTAINED_MAX_MS=263\n"
        "BEST_CHUNK_KIB=4096\n"
        "SUSTAINED_MBPS=33.5\n"
        "MAX_CHUNK_MS=263\n"
        "# END_SDBENCH\n";
    b.files["/saf/1/DATA/SDBENCH.TXT"] = {sb_txt.begin(), sb_txt.end()};
    auto sb = lb::read_sd_bench("/saf/1");
    CHECK(sb.has_value() && sb->exists && sb->has_64m_endurance);
    if (sb) {
      CHECK(sb->sustained_64m_mbps > 33.4 && sb->sustained_64m_mbps < 33.6);
      CHECK(sb->sustained_tail_mbps > 34.7 && sb->sustained_tail_mbps < 34.9);
      CHECK(sb->sustained_max_ms == 263 && sb->grade == SdCardGrade::GoodV30);
    }
  }
  lb::set_card_backend(nullptr);
}

// Closing the app stops camera work between messages, without retrying.
static void test_stop() {
  auto pipe = std::make_unique<lbtest::MemPipe>();
  auto* raw = pipe.get();
  lb::S5Protocol proto(std::move(pipe), no_sleep());
  lb::g_stopping = true;
  CHECK(!proto.read_bytes75(0x1F100F000, 64).ok());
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
  // Nightly builds also take the OS from nightly prereleases (never the app); stable builds never do.
  auto nl = list;
  nl.push_back(rel("nightly-1.10.4", "BULB.TXT", base + "nightly-1.10.4/BULB.TXT", "sha256:" + sha, body.size(), "pre"));
  nl.push_back(rel("nightly-3.0.0.9", "app", base + "nightly-3.0.0.9/app", "sha256:" + sha, body.size(), "pre"));
  nl.push_back(rel("nightly-1.10.5", "BULB.TXT", base + "nightly-1.10.5/BULB.TXT", "sha256:" + sha, body.size(), "draft"));
  auto st = parse_releases(nl.dump(), "app");
  CHECK(st && st->os->version == "1.10" && st->studio->version == "3.0.0");
  auto ng = parse_releases(nl.dump(), "app", true);
  CHECK(ng && ng->os->version == "1.10.4" && ng->studio->version == "3.0.0");
  // A stable release newer than the last nightly wins on the nightly channel too.
  nl.push_back(rel("os-v1.11", "BULB.TXT", base + "os-v1.11/BULB.TXT", "sha256:" + sha, body.size()));
  CHECK(parse_releases(nl.dump(), "app", true)->os->version == "1.11");
  CHECK(version_newer("1.6.2.7", "1.6.2") && version_newer("1.6.3", "1.6.2.7"));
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

// The numbers below come from running mode_lab.py (see the conflict table in its data).
static void test_modes() {
  auto& c = builtin_modes();
  CHECK(c.modes.size() == 32 && c.cells.size() == 1092 && c.stub.size() == 496);
  // The display aspect code (get_movie_aspect and its caller) stays stock: changing it to 3:2
  // made 3K Open Gate 50/60p crash the camera in live view.
  bool display_code = false;
  for (auto& x : c.cells)
    display_code |= (x.addr >= 0x11CF781B0 && x.addr < 0x11CF782B0) || (x.addr >= 0x11D061F00 && x.addr < 0x11D061F70);
  CHECK(!display_code);
  CHECK(!addr_allowed(OpKind::Code32, 0x11D061F10) && !addr_allowed(OpKind::Code32, 0x11CF78234));
  std::set<std::string> groups;
  for (auto& m : c.modes) {
    std::set<uint16_t> ids;
    for (auto& r : m.rows) ids.insert(r.begin(), r.end());
    CHECK(m.entries.size() == ids.size() && !ids.empty() && !m.sensor.empty());
    for (auto& e : m.entries) if (!e.label.empty()) {
      CHECK(e.label.size() < 24 && e.label.starts_with(e.size + "("));
      CHECK(e.label.ends_with(")," + e.fps));
    }
    for (int t : {kRowsListNtsc, kRowsListPal, kRowsList24})  // every listed entry is allowed too
      for (auto q : m.rows[t]) CHECK(std::count(m.rows[t + 1].begin(), m.rows[t + 1].end(), q) == 1);
    groups.insert(m.group);
  }
  CHECK(groups.size() == 3 && !c.find("3k_og_hfr") && !c.find("sensor_xpan_48p") && !c.find("6k_xpan_48p") && !c.find("6k_xpan_60p"));
  auto& xp = c.find("6k_xpan240_60p")->entries;
  CHECK(xp[0].size == "3840x1600" && xp[0].fps == "59.94p" && xp[0].mbps == 200 && xp[1].fps == "50.00p");
  CHECK(!c.find("6k_xpan240_60p")->stock_impact.empty());
  int tested = 0, blocked = 0;
  for (auto& m : c.modes) tested += m.tested;
  for (auto& x : c.cells) blocked += !addr_allowed(x.kind, x.addr);
  CHECK(tested == 13 && blocked == 0);  // full_height_48p is Experimental (8px center strip); 5 All-Intra modes tested (issue #3)
  auto conflict = [&](const char* a, const char* b) {
    auto m = merge_modes(c, {a, b});
    return m.conflicts.empty() ? 0 : m.conflicts[0].hard ? 2 : 1;
  };
  CHECK(conflict("full_height_48p", "2k_og_120p") == 0);
  CHECK(conflict("full_height_48p", "ff_12bit_48p") == 0);
  CHECK(conflict("full_height_48p", "6k_xpan240_60p") == 0);  // zero crop clash after dropping asp=0!
  CHECK(conflict("6k_xpan240_60p", "2k_og_120p") == 1);
  CHECK(conflict("6k_xpan240_60p", "ff_12bit_48p") == 2);
  CHECK(conflict("6k_xpan240_60p", "3k_og_60p") == 2);
  auto all = merge_modes(c, {"full_height_48p", "6k_xpan240_60p", "ff_12bit_48p", "2k_og_120p"});
  CHECK(all.rows[kRowsListNtsc].size() == 7 && all.rows[kRowsList24].empty());
  // Modes that can't be on together: the generator's lists (also in Lightbulb OS) match the rule here.
  {
    auto blob = lb::assets::modes_json();
    auto raw = nlohmann::json::parse(std::string(reinterpret_cast<const char*>(blob.data()), blob.size()));
    bool same = true, symmetric = true;
    for (auto& jm : raw.at("modes")) {
      auto mine = hard_conflicts(c, jm.at("id"));
      same &= mine == jm.at("conflicts").get<std::vector<std::string>>();
      for (auto& o : mine) {
        auto back = hard_conflicts(c, o);
        symmetric &= std::find(back.begin(), back.end(), jm.at("id").get<std::string>()) != back.end();
      }
    }
    CHECK(same && symmetric);
  }
  auto x60 = hard_conflicts(c, "6k_xpan240_60p");
  CHECK(std::find(x60.begin(), x60.end(), "3k_og_60p") != x60.end() && hard_conflicts(c, "full_height_48p").empty());
  CHECK(!modes_conflict_error(c, {"6k_xpan240_60p", "3k_og_60p"}).empty() && modes_conflict_error(c, {"6k_xpan240_60p", "6k_xpan240_48p", "full_height_48p"}).empty());
  ModeSet every;  // as many as can be on together: each mode unless it conflicts with an earlier one
  for (auto& m : c.modes) {
    auto ex = hard_conflicts(c, m.id);
    if (std::none_of(ex.begin(), ex.end(), [&](auto& id) { return every.count(id) != 0; })) every.insert(m.id);
  }
  CHECK(every.size() >= 19 && modes_conflict_error(c, every).empty());
  // The sensor crop table is not soft: 6K XPan 48p and 2K Open Gate 120p need different full-frame 16:9 crops.
  auto x48 = hard_conflicts(c, "6k_xpan240_48p");
  CHECK(std::find(x48.begin(), x48.end(), "2k_og_120p") != x48.end() && std::find(x48.begin(), x48.end(), "3k_ultra_hfr") != x48.end());
  // Patches that rebuild the same entries as a mode, or set the same sensor mode as another patch.
  {
    auto& pc = builtin_catalog();
    auto conf = [&](const char* id, int ch) { return patch_mode_conflicts(c, *pc.find(id), ch); };
    auto has = [](const std::vector<std::string>& v, const char* id) { return std::find(v.begin(), v.end(), id) != v.end(); };
    CHECK(has(conf("rec_cs4k_60p", 2), "3k_og_60p") && has(conf("rec_cs4k_60p", 2), "6k_xpan240_60p"));
    // CinemaScope 4K 4096x1728 goes with every mode that keeps C4K at 1728 lines; 8:3 XPan records 1536.
    CHECK(conf("rec_cs4k_60p", 1) == std::vector<std::string>{"6k_xpan83_48p"});
    // The two XPan variants change the same cells to other sizes: one variant at a time. Within a
    // variant, 48p and 50/60p agree on every shared cell and go together.
    auto family = [](const std::string& id) { return id.substr(0, id.rfind('_')); };
    for (const char* a : {"6k_xpan240_48p", "6k_xpan83_48p", "6k_xpan240_60p", "6k_xpan83_60p"})
      for (const char* b : {"6k_xpan240_48p", "6k_xpan83_48p", "6k_xpan240_60p", "6k_xpan83_60p"})
        if (std::string(a) != b) CHECK(has(hard_conflicts(c, a), b) == (family(a) != family(b)));
    CHECK(conf("rec_cs6k", 1) == std::vector<std::string>{"6k_xpan_24p"} && conf("rec_og_size", 4) == std::vector<std::string>{"3k_og_24p"});
    CHECK(patches_clash(*pc.find("rec_cs6k"), 2, *pc.find("rec_sensor_lab"), 2) && !patches_clash(*pc.find("rec_cs6k"), 2, *pc.find("rec_sensor_lab"), 1));
    // Processing patches go with every mode and every other patch.
    bool proc_free = true;
    for (auto& p : pc.patches) {
      if (p.group != "NR OFF" && p.group != "SHARP OFF") continue;
      for (int ch = 1; ch < int(p.choices.size()); ++ch) {
        proc_free &= patch_mode_conflicts(c, p, ch).empty();
        for (auto& q : pc.patches)
          for (int d = 1; d < int(q.choices.size()); ++d) proc_free &= !patches_clash(p, ch, q, d);
      }
    }
    CHECK(proc_free);
    PatchPicks all_proc;
    for (auto& p : pc.patches)
      if (p.group == "NR OFF" || p.group == "SHARP OFF") all_proc.push_back({p.id, 1});
    CHECK(selection_conflict_error(pc, c, all_proc, every).empty());
    auto e1 = selection_conflict_error(pc, c, {{"rec_cs4k_60p", 2}}, {"3k_og_60p"});
    auto e2 = selection_conflict_error(pc, c, {{"rec_cs6k", 2}, {"rec_sensor_lab", 3}}, {});
    CHECK(e1.find("can't be on together") != std::string::npos && e1.find("CinemaScope") != std::string::npos && e2.find("Sensor Lab") != std::string::npos);
    CHECK(selection_conflict_error(pc, c, {{"rec_cs4k_60p", 1}, {"rec_cs6k", 0}}, {"6k_xpan240_48p"}).empty());
  }

  auto link = std::make_unique<MockLink>();
  auto* raw = link.get();
  Camera cam(std::move(link), {});
  auto cells_are = [&](const ModeMerge& m) {
    for (size_t i = 0; i < c.cells.size(); ++i) {
      auto& x = c.cells[i];
      auto it = m.cells.find(int(i));
      if (it == m.cells.end()) continue;
      uint32_t v = is16(x.kind) ? *raw->read16(x.addr) : *raw->read32(x.addr);
      if (v != it->second) return false;
    }
    return true;
  };
  CHECK(!cam.status()->modes_active);
  // Modes that can't be on together are refused before anything is read or written.
  size_t writes0 = raw->writes().size();
  auto both = cam.set_modes({"6k_xpan240_60p", "3k_og_60p"}, {}, false);
  CHECK(!both && both.error().find("can't be on together") != std::string::npos && raw->writes().size() == writes0);
  CHECK(!cam.set_modes({"6k_xpan240_60p", "3k_og_60p"}, {}, true));
  CHECK(!cam.set_modes({"3k_og_60p"}, {{"rec_cs4k_60p", 2}}, false) && raw->writes().size() == writes0);
  auto dry = cam.set_modes({"2k_og_120p"}, {}, true);
  CHECK(dry && *dry > 150 && !cam.status()->modes_active && raw->writes().empty());
  ModeSet one{"2k_og_120p"}, two{"2k_og_120p", "full_height_48p"};
  // A cell expected to hold its value already (here: stock, which the mode keeps) but which
  // doesn't is still staged and set.
  int keep = -1;
  for (auto& [i, v] : merge_modes(c, one).cells)
    if (v == c.cells[i].stock && c.cells[i].kind != OpKind::Code32) { keep = i; break; }
  CHECK(keep >= 0);
  auto& kc = c.cells[keep];
  if (is16(kc.kind)) (void)raw->write16(kc.addr, uint16_t(kc.stock ^ 0x5A));
  else (void)raw->write32(kc.addr, kc.stock ^ 0x5A5A);
  CHECK(cam.set_modes(one, {}, false) && cam.status()->modes == one);
  CHECK(cells_are(merge_modes(c, one)));
  auto planned = cam.set_modes(two, {}, true);
  auto staged = cam.set_modes(two, {}, false);
  CHECK(planned && staged && cam.status()->modes == two);  // stacks
  CHECK(*staged < *planned);  // what "one" already set is not staged again
  CHECK(cells_are(merge_modes(c, two)));
  CHECK(*raw->read32(0x1028CF4C0) == 0x010100DB && *raw->read32(0x1028CF4F0) == 0x010100FB && *raw->read32(0x1028CF500) == 0xFFFF);
  CHECK(*raw->read32(0x11CB4AA68) == 0x028CF000 && *raw->read32(0x11D001D40) == 0x028D0A00);
  // The 4:2:2 twins (0x016E, 0x0111, 0x00E8) show the modes' texts but keep their stock size and record
  // green (PS529169): written after the copy, their rows point at the modes' entries, flag bits kept.
  CHECK(*raw->read32(0x1028CF000 + 0x380) == 0x0101016F && *raw->read32(0x1028CF000 + 0x390) == 0x0101816F);
  CHECK(*raw->read32(0x1028D0000 + 0x1E0) == 0x010100FB && *raw->read32(0x1028D0000 + 0x060) == 0x010100D9);
  CHECK(merge_modes(c, two).swaps.size() == 8 && merge_modes(c, {"ff_12bit_48p"}).swaps.empty());  // 4K size kept: 4:2:2 is fine
  CHECK(cam.set_modes(one, {}, false) && cam.status()->modes == one);  // one is taken away again
  bool back = true;
  for (auto& [i, v] : merge_modes(c, {"full_height_48p"}).cells)
    if (!merge_modes(c, one).cells.count(i)) back &= (is16(c.cells[i].kind) ? *raw->read16(c.cells[i].addr) : *raw->read32(c.cells[i].addr)) == c.cells[i].stock;
  CHECK(back);
  CHECK(*raw->read32(0x11CB4A9F8) == 0x0FA000C8);  // no 24 Hz entries: that list stays stock
  ModeSet mov{"alli_4k_400", "prores_c4k"};
  CHECK(merge_modes(c, mov).conflicts.empty() && merge_modes(c, {"prores_c4k", "prores_fhd", "alli_c4k_400"}).conflicts.empty());
  CHECK(cam.set_modes(mov, {}, false) && cam.status()->modes == mov);
  CHECK(*raw->read32(0x1028CF4C0) == 0x010100C9 && *raw->read32(0x1028CF4E0) == 0xFFFF);       // All-Intra in the list
  CHECK(*raw->read32(0x1028D02A0) == 0x010100CA && *raw->read32(0x1028D1260) == 0x010100D6);   // 25p and 24.00p in theirs
  CHECK(*raw->read32(0x1028CFA00 + 332 + 8) == 0x81E601E6 && *raw->read32(0x1028D1A00 + 124 + 4) == 0x81E801E8);  // ProRes: allowed
  CHECK(*raw->read16(0x10F9FEF48) == 9 && *raw->read32(0x11D064EC8) == 0x7100201F);
  CHECK(*raw->read32(0x11CB4A9F8) == 0x028D1000 && *raw->read32(0x11D001D48) == 0x028D1A00);
  CHECK(cam.set_modes({"prores_fhd"}, {}, false) && cam.status()->modes == ModeSet{"prores_fhd"});  // nothing added to the MOV list
  CHECK(*raw->read32(0x11D064EC8) == 0x7100101F && *raw->read32(0x11CB4A9F8) == 0x0FA000C8 && *raw->read32(0x11D001AF8) == 0x028D1A00);
  CHECK(cam.set_modes(every, {}, false) && cam.status()->modes == every);
  (void)raw->write32(0x1028CF4C0, 0x01010000);  // another tool changed the menu
  CHECK(cam.status()->modes_active && !cam.status()->modes_known);
  CHECK(cam.set_modes({}, {}, false));
  CHECK(!cam.status()->modes_active && *raw->read32(0x11CB4AA68) == 0x0FA00338 && *raw->read32(0x11FCF02D0) == 0x17FFFF4C);
  bool stock = true;
  for (auto& x : c.cells) stock &= (is16(x.kind) ? *raw->read16(x.addr) : *raw->read32(x.addr)) == x.stock;
  CHECK(stock);
  // A patch that stays on keeps its cells when a mode that shares them (same values) goes away.
  CHECK(cam.apply({{"rec_cs4k_60p", 1}}, false));
  CHECK(cam.set_modes({"6k_xpan240_48p"}, {{"rec_cs4k_60p", 1}}, false) && cam.set_modes({}, {{"rec_cs4k_60p", 1}}, false));
  CHECK(cam.status()->patch_states["rec_cs4k_60p"] == 1);
  // A patch and a mode that need different values are refused.
  CHECK(cam.apply({{"rec_cs4k_60p", 0}, {"rec_og_size", 4}}, false));
  CHECK(!cam.set_modes({"3k_og_24p"}, {{"rec_og_size", 4}}, false) && cam.status()->patch_states["rec_og_size"] == 4);
  // Unknown code or a running Lightbulb: nothing is written.
  Camera cam2(std::make_unique<MockLink>(), {});
  (void)cam2.link().write32(0x11CE59E08, 0x12345678);
  CHECK(!cam2.set_modes(one, {}, false) && !cam2.status()->modes_active);
  Camera cam3(std::make_unique<MockLink>(), {});
  (void)cam3.link().boot(false, false);
  CHECK(!cam3.set_modes(one, {}, false) && !cam3.status()->modes_active);
}

// Fault-injecting non-mock link (seeded with authentic FW 3.7 stock values) for safety tests.
class FaultLink : public MockLink {
 public:
  FaultLink() {
    for (auto& p : builtin_catalog().patches)
      for (auto& ch : p.choices)
        for (auto& op : ch.ops)
          if (op.stock) {
            for (int k = 0; k < op.count; ++k) {
              uint64_t a = op.addr + uint64_t(k) * op.effective_stride();
              if (is16(op.kind)) (void)MockLink::write16(a, uint16_t(*op.stock));
              else (void)MockLink::write32(a, *op.stock);
            }
          }
    clear_writes();
  }
  bool is_mock() const override { return false; }

  uint64_t ignore_write_va = 0;       // silently drop writes to this VA
  uint64_t flip_read_va = 0;          // XOR read value on every 2nd read of this VA
  int flip_reads_seen = 0;
  bool flip_once = false;             // only the first flipped read is wrong
  uint64_t corrupt_block_va = 0;      // corrupt byte at corrupt_block_off during write_block(va)
  size_t corrupt_block_off = 0;
  int op66_calls = 0;

  Result<uint32_t> read32(uint64_t va) override {
    auto r = MockLink::read32(va);
    if (r && flip_read_va && va == flip_read_va && (++flip_reads_seen % 2 == 0)) {
      if (flip_once) flip_read_va = 0;
      return *r ^ 0x100u;
    }
    return r;
  }
  Status write32(uint64_t va, uint32_t val) override {
    if (ignore_write_va && va == ignore_write_va) return {};
    return MockLink::write32(va, val);
  }
  Status write_block(uint64_t va, const std::vector<uint8_t>& data, const ByteProgress& progress = {}) override {
    auto copy = data;
    if (corrupt_block_va && va == corrupt_block_va && corrupt_block_off < copy.size())
      copy[corrupt_block_off] ^= 0x5Au;
    return MockLink::write_block(va, copy, progress);
  }
  Status run_op66() override {
    ++op66_calls;
    auto st = MockLink::run_op66();
    // The camera's own code changes other bits of a cell right after the commit.
    if (st && fw_touch_va) (void)MockLink::write32(fw_touch_va, *MockLink::read32(fw_touch_va) ^ fw_touch_xor);
    return st;
  }
  uint64_t fw_touch_va = 0;
  uint32_t fw_touch_xor = 0;
};

// R2Y edge shadow words: the camera rewrites their flags and strength with its settings, and only
// bit 0 (the enable bit) is the patch's. Read-back and both restores look at that bit alone and
// leave the camera's newer bits in place.
static void test_rmw_owned_bits() {
  TempDir td;
  auto l = std::make_unique<FaultLink>();
  (void)l->write32(0x117D1A518, 0x05110005);
  (void)l->write32(0x117D1A520, 0x00110005);
  (void)l->write32(0x117D1A528, 0x08110005);
  l->clear_writes();
  l->fw_touch_va = 0x117D1A520;
  l->fw_touch_xor = 0x00440000;  // the setup path rewrites byte 2
  FaultLink* r = l.get();
  fs::path bk = td.p / "r2y.json";
  Camera c(std::move(l), bk);
  auto a = c.apply({{"r2y_edge", 1}}, false);
  CHECK(a.ok() && a->verify_failed.empty());
  CHECK(*r->read32(0x117D1A518) == 0x05110004 && *r->read32(0x117D1A520) == 0x00550004 &&
        *r->read32(0x117D1A528) == 0x08110004);

  // Back to stock for this patch: bit 0 returns, the camera's byte 2 stays.
  r->fw_touch_xor = 0x00000006;  // the tuning path rewrites bits 1 and 2
  auto b = c.apply({{"r2y_edge", 0}}, false);
  CHECK(b.ok() && b->verify_failed.empty());
  CHECK(*r->read32(0x117D1A520) == 0x00550003 && *r->read32(0x117D1A518) == 0x05110005);

  // Restore stock from the backup: same, and every cell leaves the backup.
  CHECK(c.apply({{"r2y_edge", 1}}, false).ok());
  CHECK(*r->read32(0x117D1A520) == 0x00550004);
  r->fw_touch_xor = 0x0F000000;  // byte 3, the strength
  auto res = c.restore_all(false);
  CHECK(res.ok());
  CHECK(*r->read32(0x117D1A520) == 0x0F550005 && *r->read32(0x117D1A528) == 0x08110005);
  BackupStore left(bk);
  CHECK(left.load().ok() && left.cells().empty());
}

static void test_safety_hardening() {
  // 1 & 2: USB pacing defaults + late/stale reply queue drain + anchor check + whole-block redo.
  {
    lb::S5Protocol::Options def;
    CHECK(def.write_pace_us == 2000);
    CHECK(def.read_pace_us == 1000);
    CHECK(def.verify_anchors == true);

    auto pipe = std::make_unique<lbtest::EmulatedCamera>();
    auto* cam = pipe.get();
    (void)cam->mem.write32(0x1F100F000, 0xA1B2C3D4);
    cam->preserve_queue = true;
    cam->late_replies = 1;       // first op times out and drops 5 stale pairs (10 packets!) into IN FIFO
    cam->late_stale_pairs = 5;   // exceeds old 3-packet drain cap
    lb::S5Protocol proto(std::move(pipe), no_sleep());
    auto r = proto.read_bytes75(0x1F100F000, 4);
    CHECK(r.ok() && lbtest::rd32(*r, 0) == 0xA1B2C3D4);
    CHECK(proto.retries() >= 1);
    CHECK(cam->protocol_errors == 0);
  }

  // 4: Restore verifies every cell, retains unverified cells in backup, and allows restoring legacy EEPROM cells.
  {
    TempDir td;
    fs::path bk = td.p / "backup.json";
    auto link = std::make_unique<FaultLink>();
    FaultLink* raw = link.get();
    Camera cam(std::move(link), bk);

    // Apply a non-code DRAM patch and verify backup was saved.
    auto r = cam.apply({{"rec_cs6k", 1}}, false);
    CHECK(r.ok() && r->verify_failed.empty());
    CHECK(fs::exists(bk));

    // Drop writes to 0x11DD08858 during restore: restore MUST fail and KEEP that cell in backup!
    raw->ignore_write_va = 0x11DD08858;
    auto res = cam.restore_all(false);
    CHECK(!res.ok() && res.error().find("0x11dd08858") != std::string::npos);
    BackupStore partial(bk);
    CHECK(partial.load().ok());
    CHECK(partial.has("dram32:0x11dd08858"));  // failed cell retained!
    CHECK(partial.cells().size() == 1);        // all verified cells were removed

    // Once the cell becomes writable again, a retry restores it and empties the backup.
    raw->ignore_write_va = 0;
    auto res2 = cam.restore_all(false);
    CHECK(res2.ok() && *res2 == 1);
    BackupStore empty(bk);
    CHECK(empty.load().ok() && empty.cells().empty());

    // Legacy EEPROM cell in an old backup file (0x10F883E7E) is still allowed to restore!
    (void)raw->write16(0x10F883E7E, 0x0000);  // pretend old tool zeroed it
    BackupStore legacy(bk);
    legacy.put(BackupStore::key(OpKind::Dram16, 0x10F883E7E), 0x8080);
    CHECK(legacy.save().ok());
    Camera cam2(std::make_unique<FaultLink>(), bk);
    (void)cam2.link().write16(0x10F883E7E, 0x0000);
    auto res3 = cam2.restore_all(false);
    CHECK(res3.ok() && *res3 == 1);
    CHECK(*cam2.link().read16(0x10F883E7E) == 0x8080);
  }

  // 6: Backup reads: a cell with no known stock value is read twice and an unstable read refused;
  // a read that matches nothing is read again; already-patched cell saves real FW 3.7 stock; garbage refused.
  {
    TempDir td;
    // No known stock value (R2Y .bss shadow): unstable double-read refuses before writing anything.
    auto l1 = std::make_unique<FaultLink>();
    l1->flip_read_va = 0x117D1A518;
    FaultLink* r1 = l1.get();
    Camera c1(std::move(l1), td.p / "b1.json");
    auto a1 = c1.apply({{"r2y_edge", 1}}, false);
    CHECK(!a1.ok() && a1.error().find("Unstable USB read") != std::string::npos);
    CHECK(r1->writes().empty() && r1->op66_calls == 0);

    // A cell with a known stock value is read once; a bad first read is read again, not refused.
    auto l0 = std::make_unique<FaultLink>();
    l0->flip_read_va = 0x11DA61544;
    l0->flip_reads_seen = 1;  // the very first read comes back wrong
    l0->flip_once = true;
    fs::path b0 = td.p / "b0.json";
    Camera c0(std::move(l0), b0);
    auto a0 = c0.apply({{"tdnr_alpha", 1}}, false);
    CHECK(a0.ok() && a0->verify_failed.empty());
    BackupStore s0(b0);
    CHECK(s0.load().ok() && s0.cells().at("code32:0x11da61544") == 0x39400023u);

    // Already-patched cell with missing backup saves TRUE FW 3.7 stock (0x39400023), NOT patched 0x52800023!
    auto l2 = std::make_unique<FaultLink>();
    (void)l2->write32(0x11DA61544, 0x52800023);  // already patched from an earlier session
    l2->clear_writes();
    fs::path b2 = td.p / "b2.json";
    Camera c2(std::move(l2), b2);
    auto a2 = c2.apply({{"tdnr_alpha", 1}}, false);
    CHECK(a2.ok());
    BackupStore s2(b2);
    CHECK(s2.load().ok());
    CHECK(s2.has("code32:0x11da61544") && s2.cells().at("code32:0x11da61544") == 0x39400023u);  // true stock preserved!

    // Unexpected garbage value refuses before writing anything.
    auto l3 = std::make_unique<FaultLink>();
    (void)l3->write32(0x11DD08858, 0xDEADBEEF);
    l3->clear_writes();
    FaultLink* r3 = l3.get();
    Camera c3(std::move(l3), td.p / "b3.json");
    auto a3 = c3.apply({{"rec_cs6k", 1}}, false);
    CHECK(!a3.ok() && a3.error().find("Unexpected memory value") != std::string::npos);
    CHECK(r3->writes().empty());
  }

  // 7: Full byte-for-byte CAVE & STAGE readback before op 0x66: a halfword that came back wrong is
  // written again; one that stays wrong aborts before op 0x66. Plus V8 camera-side bounds (PAE6).
  {
    TempDir td;
    // Corrupt 1 byte in the middle of a fresh CAVE upload (byte 200 of 496): rewritten, then committed.
    auto l1 = std::make_unique<FaultLink>();
    l1->corrupt_block_va = 0x11FCF0000;
    l1->corrupt_block_off = 200;
    FaultLink* r1 = l1.get();
    Camera c1(std::move(l1), td.p / "c1.json");
    auto a1 = c1.apply({{"tdnr_alpha", 1}}, false);
    CHECK(a1.ok() && a1->verify_failed.empty() && r1->op66_calls == 1);
    auto cave = r1->read_bytes(0x11FCF0000, 496);
    CHECK(cave.ok() && *cave == builtin_modes().stub);
    // A CAVE word that never takes the write: caught, op 0x66 never runs.
    auto l1b = std::make_unique<FaultLink>();
    l1b->ignore_write_va = 0x11FCF00C8;
    FaultLink* r1b = l1b.get();
    Camera c1b(std::move(l1b), td.p / "c1b.json");
    auto a1b = c1b.apply({{"tdnr_alpha", 1}}, false);
    CHECK(!a1b.ok() && a1b.error().find("Readback mismatch") != std::string::npos);
    CHECK(r1b->op66_calls == 0);

    // Corrupt 1 byte in the middle of STAGE (byte 20): rewritten, then committed.
    auto l2 = std::make_unique<FaultLink>();
    l2->corrupt_block_va = 0x1C8C04000;
    l2->corrupt_block_off = 20;
    FaultLink* r2 = l2.get();
    Camera c2(std::move(l2), td.p / "c2.json");
    auto a2 = c2.apply({{"tdnr_alpha", 1}}, false);
    CHECK(a2.ok() && a2->verify_failed.empty() && r2->op66_calls == 1);
    CHECK(c2.status()->patch_states["tdnr_alpha"] == 1);
    // A STAGE word that never takes the write: caught, magic disarmed, op 0x66 never runs.
    auto l2b = std::make_unique<FaultLink>();
    l2b->ignore_write_va = 0x1C8C04014;
    FaultLink* r2b = l2b.get();
    Camera c2b(std::move(l2b), td.p / "c2b.json");
    auto a2b = c2b.apply({{"tdnr_alpha", 1}}, false);
    CHECK(!a2b.ok() && a2b.error().find("Readback mismatch") != std::string::npos);
    CHECK(r2b->op66_calls == 0);
    CHECK(*r2b->read32(0x1C8C04000) == 0);  // stage magic disarmed

    // Camera-side V8 stub rejects an out-of-range write (EEPROM mirror 0x10F883E7E) with PAE6!
    MockLink m;
    uint16_t orig_eep = *m.read16(0x10F883E7E);
    (void)m.write32(0x11FCF02D0, 0x17FFFF4C);  // arm handler
    (void)m.write32(0x1C8C04000, 0x50415436);  // STAGE_MAGIC
    (void)m.write32(0x1C8C04004, 1);           // 1 op
    (void)m.write32(0x1C8C04008, 0);           // flags = 0
    (void)m.write32(0x1C8C0400C, 0);           // 0 copies
    (void)m.write32(0x1C8C04010, 0x0F883E7Eu | 1u);  // forbidden EEPROM address (halfword)
    (void)m.write32(0x1C8C04014, 0x0000);
    CHECK(m.run_op66().ok());
    CHECK(*m.read32(0x1C8C04008) == 0x50414536u);  // "PAE6"
    CHECK(*m.read32(0x1C8C0400C) == 0u);           // 0 ops applied
    CHECK(*m.read16(0x10F883E7E) == orig_eep);     // untouched!
  }
}

// Activity log file, step lines and failure details: what a user copies into a bug report.
static void test_log_and_jobs() {
  namespace fs = std::filesystem;
  fs::path dir = fs::temp_directory_path() / ("lb_log_test_" + std::to_string(std::rand()));
  std::error_code ec;
  fs::remove_all(dir, ec);
  log_info("before the file");  // earlier lines are written when the file is set
  ActivityLog::get().set_file(dir / "studio.log");
  CHECK(ActivityLog::get().file() == dir / "studio.log");

  JobRunner jobs;
  std::atomic<int> done{0};
  jobs.submit("Test task", [&](JobContext& ctx) -> Status {
    ctx.progress("Reading block (1/3)", 0.1f);
    ctx.progress("Reading block (2/3)", 0.5f);  // same step: no second log line
    ctx.progress("Checking values at 0x11D217654", 0.9f);
    ++done;
    return err("value at 0x11D217654 is 0x12001c01, expected 0x12001c00");
  });
  for (int i = 0; i < 500 && (done == 0 || jobs.busy()); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(2));
  auto oc = jobs.last_outcome();
  CHECK(oc && !oc->ok && oc->stage == "Checking values at 0x11D217654");
  std::string d = oc ? oc->details() : "";
  CHECK(d.find("Task: Test task (failed)") != std::string::npos);
  CHECK(d.find("Last step: Checking values at 0x11D217654") != std::string::npos);
  CHECK(d.find("Error: value at 0x11D217654") != std::string::npos);
  CHECK(d.find("Took: ") != std::string::npos);

  std::string all = ActivityLog::get().text();
  auto count = [&](const std::string& needle) {
    size_t n = 0;
    for (size_t at = all.find(needle); at != std::string::npos; at = all.find(needle, at + 1)) ++n;
    return n;
  };
  CHECK(count("Test task: started") == 1);
  CHECK(count("Reading block") == 1);
  CHECK(count("ERROR Test task: failed (") == 1);
  CHECK(count("during \"Checking values at 0x11D217654\": value at") == 1);

  std::string file;
  {
    std::ifstream f(dir / "studio.log");  // closed before the folder is removed (Windows)
    file.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  }
  CHECK(file.find("INFO  before the file") != std::string::npos);
  CHECK(file.find("ERROR Test task: failed") != std::string::npos);
  // Lines carry the date and milliseconds: "YYYY-MM-DD HH:MM:SS.mmm LEVEL text".
  auto nl = file.find("INFO  before the file");
  CHECK(nl != std::string::npos && nl >= 24 && file[nl - 5] == '.' && file[nl - 24 + 4] == '-');

  CHECK(format_duration(std::chrono::milliseconds(850)) == "850 ms");
  CHECK(format_duration(std::chrono::milliseconds(3200)) == "3.2 s");
  CHECK(format_duration(std::chrono::milliseconds(125000)) == "2 min 05 s");
  ActivityLog::get().set_file({});  // closes the log file
  CHECK(ActivityLog::get().file().empty());
  fs::remove_all(dir, ec);
  CHECK(!ec && !fs::exists(dir));
}

static uint32_t test_crc32(const uint8_t* p, size_t n) {
  uint32_t c = 0xFFFFFFFFU;
  for (size_t i = 0; i < n; ++i) {
    c ^= p[i];
    for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320U & (0U - (c & 1U)));
  }
  return c ^ 0xFFFFFFFFU;
}

static void push_u16(std::vector<uint8_t>& b, uint16_t v) {
  b.push_back(static_cast<uint8_t>(v & 0xFF));
  b.push_back(static_cast<uint8_t>(v >> 8));
}

static void push_u32(std::vector<uint8_t>& b, uint32_t v) {
  for (int i = 0; i < 4; ++i) b.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFF));
}

static void push_u64(std::vector<uint8_t>& b, uint64_t v) {
  for (int i = 0; i < 8; ++i) b.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFF));
}

static void test_export_folder_name() {
  CHECK(cinemadng_folder_name("", "RAW028") == "RAW028_CinemaDNG");
  CHECK(cinemadng_folder_name("{clip}_CinemaDNG", "RAW028") == "RAW028_CinemaDNG");
  CHECK(cinemadng_folder_name("Shoot A/{clip}: take?", "RAW028") == "Shoot A_RAW028_ take_");
  CHECK(cinemadng_folder_name("  {clip} grade. ", "RAW1") == "RAW1 grade");
  CHECK(cinemadng_folder_name(" .. ", "RAW1") == "RAW1_CinemaDNG");
  TempDir t;
  CHECK(unused_folder(t.p, "A") == t.p / "A");
  fs::create_directories(t.p / "A");
  CHECK(unused_folder(t.p, "A") == t.p / "A_2");
  fs::create_directories(t.p / "A_2");
  CHECK(unused_folder(t.p, "A") == t.p / "A_3");
}

static void test_raw_dng() {
  // 1) User-friendly SD speed benchmark parsing & card grading (all 5 tiers + stall check)
  const std::string v30_txt =
      "# LIGHTBULB SDBENCH\n"
      "SCHEMA=SDBENCH_V1\n"
      "SWEEP 64K 65536 33554432 2380 14.1 1 4 19 0\n"
      "SWEEP 256K 262144 33554432 1320 25.4 5 10 38 0\n"
      "SWEEP 1M 1048576 33554432 970 34.6 24 30 62 0\n"
      "SWEEP 4M 4194304 33554432 848 39.6 92 106 144 0\n"
      "SUSTAINED_MBPS=39.6\n"
      "BEST_CHUNK_KIB=4096\n"
      "MAX_CHUNK_MS=144\n"
      "# END_SDBENCH\n";
  auto rep = parse_sdbench_text(v30_txt);
  CHECK(rep.exists);
  CHECK(rep.sweeps.size() == 4);
  CHECK(rep.best_mbps > 39.5 && rep.best_mbps < 39.7);
  CHECK(rep.best_chunk_kib == 4096);
  CHECK(rep.max_stall_ms == 144);
  CHECK(rep.stalls_ok);
  CHECK(rep.grade == SdCardGrade::GoodV30);
  CHECK(rep.modes.size() == 6);
  CHECK(rep.modes[0].continuous_ok);   // 1080p LOG6/LOG7 (21 MB/s)
  CHECK(rep.modes[1].continuous_ok);   // 2K OG LOG6/LOG7 (27 MB/s)
  CHECK(rep.modes[2].continuous_ok);   // 3K 2.39:1 LOG6 6:1 (30 MB/s)
  CHECK(rep.modes[3].continuous_ok);   // 3K 2.39:1 LOG7 5:1 (37 MB/s)
  CHECK(!rep.modes[4].continuous_ok);  // 2K OG Lossless (49 MB/s)
  CHECK(!rep.modes[5].continuous_ok);  // 3K OG LOG6/LOG7 (59 MB/s)

  // 64 MiB endurance pass + SLC cache drop detection
  const std::string slc_txt =
      "SWEEP 4M 4194304 16777216 400 41.9 95 100 110 0\n"
      "SUSTAINED_64M_MBPS=31.0\n"
      "SUSTAINED_TAIL_MBPS=28.5\n"
      "SUSTAINED_MIN_CHUNK_MBPS=24.2\n"
      "SUSTAINED_MAX_MS=173\n"
      "SUSTAINED_MBPS=28.5\n"
      "# END_SDBENCH\n";
  auto slc = parse_sdbench_text(slc_txt);
  CHECK(slc.has_64m_endurance && slc.slc_drop_detected);
  CHECK(slc.grade == SdCardGrade::FairBasic);
  CHECK(slc.sustained_max_ms == 173 && slc.stalls_ok);

  CHECK(parse_sdbench_text("SUSTAINED_MBPS=14.2\nMAX_CHUNK_MS=500\n").grade == SdCardGrade::TooSlow);
  CHECK(!parse_sdbench_text("SUSTAINED_MBPS=14.2\nMAX_CHUNK_MS=500\n").stalls_ok);
  CHECK(parse_sdbench_text("SUSTAINED_MBPS=24.0\n").grade == SdCardGrade::FairBasic);
  CHECK(parse_sdbench_text("SUSTAINED_MBPS=62.5\n").grade == SdCardGrade::GreatV60);
  CHECK(parse_sdbench_text("SUSTAINED_MBPS=125.0\n").grade == SdCardGrade::ExcellentV90);
  CHECK(!parse_sdbench_text("# empty\n").exists);

  TempDir sd;
  fs::create_directories(sd.p / "DATA");
  write_file(sd.p / "DATA" / "SDBENCH.TXT", v30_txt);
  auto from_sd = read_sd_bench(sd.p);
  CHECK(from_sd.has_value());
  CHECK(from_sd->grade == SdCardGrade::GoodV30);

  // 2) Cinema frame rate snapping
  CHECK(snap_cinema_fps(23.976) == std::make_pair(24000, 1001));
  CHECK(snap_cinema_fps(24.10)  == std::make_pair(24, 1));
  CHECK(snap_cinema_fps(25.02)  == std::make_pair(25, 1));
  CHECK(snap_cinema_fps(29.97)  == std::make_pair(30000, 1001));
  CHECK(snap_cinema_fps(59.94)  == std::make_pair(60000, 1001));

  // 3) Codec decoders: RAW16, HW12P/RAW12P, LOG8_RAW + malformed rejection
  const uint32_t W = 16, H = 4, N = W * H;
  std::vector<uint8_t> raw16_bytes(N * 2);
  for (uint32_t i = 0; i < N; ++i) {
    uint16_t v = static_cast<uint16_t>(512 + i * 256);
    raw16_bytes[i * 2]     = static_cast<uint8_t>(v & 0xFF);
    raw16_bytes[i * 2 + 1] = static_cast<uint8_t>(v >> 8);
  }
  auto d16 = decode_s5rv_payload(0, raw16_bytes.data(), raw16_bytes.size(), W, H);
  CHECK(d16.ok() && d16->size() == N);
  CHECK((*d16)[0] == 512 && (*d16)[10] == static_cast<uint16_t>(512 + 10 * 256));

  std::vector<uint8_t> hw12p_bytes((N * 3) / 2);
  for (uint32_t i = 0; i < N; i += 2) {
    uint32_t a = (32U + i * 17U) & 0xFFFU;
    uint32_t b = (32U + (i + 1U) * 17U) & 0xFFFU;
    size_t o = (i / 2) * 3;
    hw12p_bytes[o]     = static_cast<uint8_t>(a & 0xFFU);
    hw12p_bytes[o + 1] = static_cast<uint8_t>(((a >> 8) & 0x0FU) | ((b & 0x0FU) << 4));
    hw12p_bytes[o + 2] = static_cast<uint8_t>((b >> 4) & 0xFFU);
  }
  auto d12 = decode_s5rv_payload(6, hw12p_bytes.data(), hw12p_bytes.size(), W, H);
  CHECK(d12.ok() && d12->size() == N);
  CHECK((*d12)[0] == (32U << 4) && (*d12)[1] == ((32U + 17U) << 4));
  CHECK((*d12)[N - 1] == (((32U + (N - 1U) * 17U) & 0xFFFU) << 4));

  std::vector<uint8_t> log8_bytes(N);
  for (uint32_t i = 0; i < N; ++i) log8_bytes[i] = static_cast<uint8_t>(i * 4);
  auto dlog = decode_s5rv_payload(5, log8_bytes.data(), log8_bytes.size(), W, H);
  CHECK(dlog.ok() && dlog->size() == N);
  CHECK((*dlog)[0] == 16);  // midpoint of [0, 1] in 12-bit << 4
  CHECK((*dlog)[N - 1] > (*dlog)[N / 2] && (*dlog)[N / 2] > (*dlog)[1]);

  CHECK(!decode_s5rv_payload(6, hw12p_bytes.data(), hw12p_bytes.size() - 3, W, H).ok());
  CHECK(!decode_s5rv_payload(99, hw12p_bytes.data(), hw12p_bytes.size(), W, H).ok());

  // LOG8_DPCM (codec 3): row 0 h=0 (constant), row 1 h=2 (zigzag +1/-1 with 4 pad bits)
  std::vector<uint8_t> dpcm;
  // Row 0: hdr=0x00, v0=10, v1=20 -> 16 pixels alternating 10, 20
  dpcm.push_back(0x00);
  dpcm.push_back(10);
  dpcm.push_back(20);
  // Row 1: hdr=0x02, v0=10, v1=20, then 14 2-bit residuals: zigzag 2 (+1) for even, 1 (-1) for odd
  dpcm.push_back(0x02);
  dpcm.push_back(10);
  dpcm.push_back(20);
  uint64_t rbits = 0;
  for (int i = 0; i < 14; ++i) rbits |= static_cast<uint64_t>((i & 1) ? 1U : 2U) << (i * 2);
  for (int b = 0; b < 4; ++b) dpcm.push_back(static_cast<uint8_t>((rbits >> (b * 8)) & 0xFFU));
  auto ddpcm = decode_s5rv_payload(3, dpcm.data(), dpcm.size(), 16, 2);
  CHECK(ddpcm.ok() && ddpcm->size() == 32);
  if (ddpcm.ok()) {
    CHECK((*ddpcm)[0] == (*ddpcm)[14]);   // row 0 even pixels equal
    CHECK((*ddpcm)[1] == (*ddpcm)[15]);   // row 0 odd pixels equal
    CHECK((*ddpcm)[16 + 14] > (*ddpcm)[16 + 0]);  // row 1 even increased by +7
    CHECK((*ddpcm)[16 + 15] < (*ddpcm)[16 + 1]);  // row 1 odd decreased by -7
  }

  // Planar frames retain the entire 12-bit sensor banks. Uneven seam
  // widths and both guard regions must be handled without a CFA shift.
  {
    constexpr unsigned w = 5952, h = 4;
    std::vector<uint8_t> planes(64 + h * 9216, 0xee);
    s5rv_plane_hdr_t hd{S5RV_PLANE_MAGIC, 64, 2988, 8, 0};
    hd.hash = s5rv_plane_hash(&hd);
    std::memcpy(planes.data(), &hd, sizeof(hd));
    for (unsigned y = 0; y < h; ++y) {
      for (unsigned x = 0; x < w; x += 2) {
        size_t off = x < 2980 ? 64 + y * 4608 + (x + 8) * 3 / 2 :
                                64 + (h + y) * 4608 + (x - 2980) * 3 / 2;
        uint32_t v = ((x + y) & 4095) | (((x + y + 1) & 4095) << 12);
        for (unsigned j = 0; j < 3; ++j) planes[off + j] = uint8_t(v >> (8 * j));
      }
    }
    auto d = decode_s5rv_payload(6, planes.data(), planes.size(), w, h, 0x60);
    bool exact = d && d->size() == w*h;
    for (unsigned i = 0; exact && i < w*h; ++i)
      exact = (*d)[i] == (((i / w + i % w) & 4095) << 4);
    CHECK(exact);
    CHECK(!decode_s5rv_payload(6, planes.data(), planes.size()-1, w, h, 0x60));
    CHECK(!decode_s5rv_payload(6, planes.data(), planes.size(), w, h, 0x20));
    planes[9] ^= 1;
    CHECK(!decode_s5rv_payload(6, planes.data(), planes.size(), w, h, 0x60));
    hd.crop = 2990;
    hd.hash = s5rv_plane_hash(&hd);
    std::memcpy(planes.data(), &hd, sizeof(hd));
    CHECK(!decode_s5rv_payload(6, planes.data(), planes.size(), w, h, 0x60));
  }
  if (const char* path = std::getenv("LB_PLANES_CLIP")) {
    auto cap = inspect_s5rv_clip_detailed(path);
    CHECK(cap && cap->info.width == 5952 && cap->info.height == 2496 && cap->frames.size() == 4 &&
          cap->info.has_footer && cap->info.audio_in_clip && (cap->info.file_flags & 0x40));
    if (cap) {
      auto frame = decode_s5rv_frame_at(*cap, 3);
      CHECK(frame && frame->size() == 5952U*2496U);
      TempDir dest;
      auto result = export_s5rv_to_cinemadng(path, dest.p);
      if (!result) std::printf("Plane clip export failed: %s\n", result.error().c_str());
      CHECK(result && result->frames_exported == 4);
    }
  }

  // 4) Synthetic 2-frame S5RV v1 HW12P clip -> scan_sd_raw_clips -> inspect -> DaVinci CinemaDNG export
  std::vector<uint8_t> clip;
  // 64-byte S5RV file header
  push_u32(clip, 0x56523553U);  // "S5RV"
  push_u16(clip, 1);            // version
  push_u16(clip, 64);           // header_bytes
  push_u32(clip, W);
  push_u32(clip, H);
  push_u16(clip, 16);           // bits_in
  push_u16(clip, 512);          // black_level
  clip.push_back(0);            // cfa_phase RGGB
  clip.push_back(6);            // codec_id HW12P
  clip.push_back(1);            // rec_mode BURST
  clip.push_back(0);            // crop_id 0
  push_u32(clip, 24000000U);    // cntvct_hz
  push_u32(clip, 0);            // start_cntvct_lo
  push_u32(clip, 0);            // start_cntvct_hi
  push_u32(clip, 0);            // sensor_stride_bytes
  for (int i = 0; i < 20; ++i) clip.push_back(0);
  uint32_t hcrc = test_crc32(clip.data(), 60);
  push_u32(clip, hcrc);
  CHECK(clip.size() == 64);

  // Two frames spaced 41.67 ms apart (1,000,000 ticks @ 24 MHz = 24.0 fps)
  for (uint32_t fi = 0; fi < 2; ++fi) {
    std::vector<uint8_t> fhdr;
    push_u32(fhdr, 0x52463553U);  // "S5FR"
    push_u32(fhdr, fi);
    push_u64(fhdr, static_cast<uint64_t>(fi) * 1000000ULL);
    push_u32(fhdr, static_cast<uint32_t>(hw12p_bytes.size()));
    push_u32(fhdr, test_crc32(hw12p_bytes.data(), hw12p_bytes.size()));
    push_u16(fhdr, 0);
    push_u16(fhdr, 1);  // bit 0 = payload_crc_valid
    push_u32(fhdr, test_crc32(fhdr.data(), 28));
    CHECK(fhdr.size() == 32);
    clip.insert(clip.end(), fhdr.begin(), fhdr.end());
    clip.insert(clip.end(), hw12p_bytes.begin(), hw12p_bytes.end());
  }
  // 32-byte footer (s5rv_end_hdr_t)
  std::vector<uint8_t> ftr;
  push_u32(ftr, 0x4E453553U);  // "S5EN"
  push_u32(ftr, 2);            // frame_count
  push_u64(ftr, clip.size());  // total_bytes prior to footer
  push_u64(ftr, 2000000ULL);   // end_ticks
  push_u32(ftr, 0);            // dropped
  push_u32(ftr, test_crc32(ftr.data(), 28));
  CHECK(ftr.size() == 32);
  clip.insert(clip.end(), ftr.begin(), ftr.end());

  fs::path clip_path = sd.p / "DATA" / "RAW007.BIN";
  {
    std::ofstream f(clip_path, std::ios::binary);
    f.write(reinterpret_cast<const char*>(clip.data()), static_cast<std::streamsize>(clip.size()));
  }
  fs::path clip_older = sd.p / "DATA" / "RAW002.BIN";
  {
    std::ofstream f(clip_older, std::ios::binary);
    f.write(reinterpret_cast<const char*>(clip.data()), static_cast<std::streamsize>(clip.size()));
  }

  int checks = 0;
  auto partial = scan_sd_raw_clips(sd.p, [&] { return ++checks >= 4; });
  CHECK(partial.empty() && checks >= 4);
  auto clips = scan_sd_raw_clips(sd.p);
  CHECK(clips.size() == 2);
  if (clips.size() < 2) return;
  CHECK(clips[0].name == "RAW007.BIN");  // newest recorded clip first!
  CHECK(clips[1].name == "RAW002.BIN");
  CHECK(clips[0].width == W && clips[0].height == H);
  CHECK(clips[0].codec_id == 6 && clips[0].codec_name == "HW12P");
  CHECK(clips[0].frame_count == 2 && clips[0].has_footer && !clips[0].truncated);
  CHECK(clips[0].fps_num == 24 && clips[0].fps_den == 1);

  int prog_calls = 0;
  auto exp = export_s5rv_to_cinemadng(clip_path, sd.p / "exports", [&](const std::string&, float) {
    ++prog_calls;
    return true;
  });
  CHECK(exp.ok());
  CHECK(exp->frames_exported == 2);
  CHECK(exp->fps_num == 24 && exp->fps_den == 1);
  CHECK(prog_calls >= 2);
  CHECK(fs::is_regular_file(exp->out_dir / "RAW007_000000.dng"));
  CHECK(fs::is_regular_file(exp->out_dir / "RAW007_000001.dng"));
  CHECK(fs::is_regular_file(exp->out_dir / "manifest.json"));

  // Verify CinemaDNG 1.4 TIFF structure (36 strictly ascending tags incl. FrameRate 51044)
  std::string dng = read_file(exp->out_dir / "RAW007_000000.dng");
  CHECK(dng.size() > N * 2 + 400);
  CHECK(dng.find(std::string("Panasonic DC-S5M2") + char(0)) != std::string::npos);
  CHECK(dng[0] == 'I' && dng[1] == 'I' && static_cast<uint8_t>(dng[2]) == 42);
  auto u16at = [&](size_t o) -> uint16_t {
    return static_cast<uint16_t>(static_cast<uint8_t>(dng[o]) | (static_cast<uint8_t>(dng[o + 1]) << 8));
  };
  auto u32at = [&](size_t o) -> uint32_t {
    return static_cast<uint32_t>(static_cast<uint8_t>(dng[o])) |
           (static_cast<uint32_t>(static_cast<uint8_t>(dng[o + 1])) << 8) |
           (static_cast<uint32_t>(static_cast<uint8_t>(dng[o + 2])) << 16) |
           (static_cast<uint32_t>(static_cast<uint8_t>(dng[o + 3])) << 24);
  };
  uint32_t ifd_off = u32at(4);
  uint16_t ntags = u16at(ifd_off);
  CHECK(ntags == 36);
  uint16_t prev_tag = 0;
  bool has_framerate = false, has_cm1 = false, has_cm2 = false, has_active_area = false;
  bool has_tc = false, has_reel = false;
  uint32_t white = 0, illum1 = 0, illum2 = 0;
  for (uint16_t t = 0; t < ntags; ++t) {
    uint16_t tag = u16at(ifd_off + 2 + t * 12);
    if (tag == 50717) white = u32at(ifd_off + 2 + t * 12 + 8);
    if (tag == 50779) illum2 = u16at(ifd_off + 2 + t * 12 + 8);
    if (tag == 50778) illum1 = u16at(ifd_off + 2 + t * 12 + 8);
    if (tag == 51043) has_tc = true;
    if (tag == 51081) has_reel = true;
    CHECK(tag > prev_tag);
    prev_tag = tag;
    if (tag == 51044) {
      has_framerate = true;
      uint32_t voff = u32at(ifd_off + 2 + t * 12 + 8);
      CHECK(u32at(voff) == 24 && u32at(voff + 4) == 1);
    }
    if (tag == 50721 || tag == 50722) {
      size_t entry = ifd_off + 2 + t * 12;
      CHECK(u16at(entry + 2) == 10 && u32at(entry + 4) == 9);
      size_t offset = u32at(entry + 8);
      CHECK(u32at(offset) == (tag == 50721 ? 13022U : 10308U));
      CHECK(int32_t(u32at(offset + 8)) == (tag == 50721 ? -8170 : -4206));
      for (int j = 0; j < 9; ++j) CHECK(u32at(offset + 8 * j + 4) == 10000);
    }
    if (tag == 50721) has_cm1 = true;
    if (tag == 50722) has_cm2 = true;
    if (tag == 50829) has_active_area = true;
  }
  // Standard A and D65 colour matrices, white at the sensor's clip point, timecode and reel name.
  CHECK(has_framerate && has_cm1 && has_cm2 && has_active_area);
  CHECK(white == 63984 && illum1 == 17 && illum2 == 21);
  CHECK(has_tc && has_reel);
  CHECK(dng.find("Panasonic") != std::string::npos);
  CHECK(dng.find("DC-S5M2") != std::string::npos);

  // Archive packed codes without linearizing them. Include a multi-block
  // frame so reads can span block boundaries in the parallel decoder.
  for (uint8_t codec : {0, 1, 5, 6, 15, 16, 17}) {
    const unsigned w = codec == 6 ? 2048 : 128, h = codec == 6 ? 1536 : 32;
    const unsigned bytes = w * h * master_sample_bits(codec) / 8;
    std::vector<uint8_t> v(clip.begin(), clip.begin() + 96);
    auto field = [&](size_t i, uint32_t n) {
      for (int k = 0; k < 4; ++k) v[i + k] = uint8_t(n >> (8 * k));
    };
    v[21] = codec;
    field(8, w);
    field(12, h);
    field(60, test_crc32(v.data(), 60));
    field(80, bytes);
    v.resize(96 + bytes, 0x55);
    for (unsigned i = 0; i < bytes; i += 29) v[96+i] = uint8_t(i);
    field(84, test_crc32(v.data()+96, bytes));
    field(92, test_crc32(v.data()+64, 28));
    auto source = sd.p / ("sample" + std::to_string(codec) + ".BIN");
    write_file(source, std::string(v.begin(), v.end()));
    auto m = convert_raw_master(source, sd.p, {});
    CHECK(m && m->output_bytes < m->source_bytes);
    if (!m) continue;
    auto restored = convert_raw_master(m->path, sd.p, {});
    CHECK(restored && read_file(restored->path) == read_file(source));
    auto r = RawFileReader::open(m->path);
    std::vector<uint8_t> payload(bytes);
    CHECK(r && (*r)->read_at(96, payload.data(), payload.size()) &&
          std::equal(payload.begin(), payload.end(), v.begin()+96));
  }

  // 5) Detailed inspector, random-access decode, Bayer preview demosaic & trimmed FPS-override export
  auto det = inspect_s5rv_clip_detailed(clip_path);
  CHECK(det.ok() && det->frames.size() == 2);
  if (det.ok()) {
    CHECK(det->frames[1].dt_ms > 41.0f && det->frames[1].dt_ms < 42.5f);
    CHECK(det->compression_ratio > 1.3 && det->compression_ratio < 1.4);
    CHECK(det->compression_ratio_12b > 0.99 && det->compression_ratio_12b < 1.05);
    auto f1 = decode_s5rv_frame_at(*det, 1);
    CHECK(f1.ok() && f1->size() == N);
    if (f1.ok()) {
      auto prev = demosaic_bayer_preview(f1->data(), W, H, 512, 0, 0.5f, 2, 0);
      CHECK(prev.width == W / 2 && prev.height == H / 2);
      CHECK(prev.rgba.size() == (W / 2) * (H / 2) * 4);
      uint32_t hsum = 0;
      for (uint32_t c : prev.hist_luma) hsum += c;
      CHECK(hsum == prev.width * prev.height);

      // Verify V-Log view mode lifts shadows to Panasonic V-Log 0.125 floor (>= 31/255) and differs from LUT
      auto prev_vlog = demosaic_bayer_preview(f1->data(), W, H, 512, 0, 0.5f, 2, 1);
      CHECK(prev_vlog.width == prev.width && prev_vlog.height == prev.height);
      CHECK(prev_vlog.rgba[0] >= 31 && prev_vlog.rgba[1] >= 31 && prev_vlog.rgba[2] >= 31);
      CHECK(prev_vlog.rgba != prev.rgba);

      // Full resolution (zoomed player): one pixel per sensor pixel, and on a flat field every
      // pixel has exactly the half-resolution colour (only the sampling differs).
      auto full = demosaic_bayer_preview(f1->data(), W, H, 512, 0, 0.5f, 2, 0, 0, true);
      CHECK(full.width == W && full.height == H && full.rgba.size() == size_t(W) * H * 4);
      std::vector<uint16_t> flat(N);
      for (uint32_t y = 0; y < H; ++y)
        for (uint32_t x = 0; x < W; ++x) flat[size_t(y) * W + x] = uint16_t((y & 1) ? ((x & 1) ? 9000 : 15000) : ((x & 1) ? 15000 : 11000));
      auto fh = demosaic_bayer_preview(flat.data(), W, H, 512, 0, 0.f, 0, 0);
      auto ff = demosaic_bayer_preview(flat.data(), W, H, 512, 0, 0.f, 0, 0, 0, true);
      bool same = ff.width == W;
      for (uint32_t y = 0; same && y < H; y += 7)
        for (uint32_t x = 0; same && x < W; x += 5)
          for (int c = 0; c < 3; ++c)
            same = same && ff.rgba[(size_t(y) * W + x) * 4 + c] == fh.rgba[(size_t(y / 2) * (W / 2) + x / 2) * 4 + c];
      CHECK(same);
    }
  }

  // Wrong 24/1 header, 25p or NTSC cadence, polling jitter, and missed slots.
  for (uint32_t period : {960000U, 1001000U, 1000000U, 800800U}) {
    std::vector<uint8_t> bin(clip.begin(), clip.begin() + 64);
    auto set = [&](size_t off, uint32_t v) {
      for (int j = 0; j < 4; ++j) bin[off+j] = uint8_t(v >> (8*j));
    };
    set(48, period == 1000000 ? 25 : 24);
    set(52, 1);
    set(60, test_crc32(bin.data(), 60));
    for (unsigned f = 0; f <= 240; ++f) {
      size_t off = bin.size();
      push_u32(bin, 0x52463553U); push_u32(bin, f);
      push_u64(bin, uint64_t(period) * (f + f/7) + (f % 3) * 12000);
      push_u32(bin, uint32_t(hw12p_bytes.size())); push_u32(bin, 0);
      push_u32(bin, 0); push_u32(bin, test_crc32(bin.data() + off, 28));
      bin.insert(bin.end(), hw12p_bytes.begin(), hw12p_bytes.end());
    }
    auto path = sd.p / "RAW089.BIN";
    write_file(path, std::string(reinterpret_cast<const char*>(bin.data()), bin.size()));
    auto c = inspect_s5rv_clip_detailed(path);
    auto expected = snap_cinema_fps(24000000. / period);
    CHECK(c && c->info.fps_num == expected.first && c->info.fps_den == expected.second);
    CHECK(c && c->info.sensor_hz == 24000000. / period);
    CHECK(c && c->info.fps_measured < 24000000. / period);
  }
  {
    s5rv_cadence_t slow{};
    uint32_t num = 50, den = 1;
    for (int j = 0; j < 200; ++j) s5rv_cadence_add(&slow, 960000, 24000000);
    CHECK(!s5rv_cadence_resolve(&slow, 24000000, &num, &den) && num == 50);
  }

  // 6) A dropped frame (one 24p period missing between frames 1 and 2) is filled with the
  //    previous frame, and the player's white balance becomes the DNG's AsShotNeutral.
  {
    std::vector<uint8_t> gclip(clip.begin(), clip.begin() + 64);
    auto put32 = [&](size_t o, uint32_t v) { for (int b = 0; b < 4; ++b) gclip[o + b] = static_cast<uint8_t>(v >> (8 * b)); };
    put32(48, 24);  // fps_num: the sensor's rate, as the recorder writes it
    put32(52, 1);   // fps_den
    put32(60, test_crc32(gclip.data(), 60));
    const uint64_t ticks[3] = {0, 1000000ULL, 3000000ULL};
    for (uint32_t fi = 0; fi < 3; ++fi) {
      std::vector<uint8_t> fhdr;
      push_u32(fhdr, 0x52463553U);
      push_u32(fhdr, fi);
      push_u64(fhdr, ticks[fi]);
      push_u32(fhdr, static_cast<uint32_t>(hw12p_bytes.size()));
      push_u32(fhdr, test_crc32(hw12p_bytes.data(), hw12p_bytes.size()));
      push_u16(fhdr, 0);
      push_u16(fhdr, 1);
      push_u32(fhdr, test_crc32(fhdr.data(), 28));
      gclip.insert(gclip.end(), fhdr.begin(), fhdr.end());
      gclip.insert(gclip.end(), hw12p_bytes.begin(), hw12p_bytes.end());
    }
    fs::path gpath = sd.p / "gap" / "RAW050.BIN";
    fs::create_directories(gpath.parent_path());
    {
      std::ofstream f(gpath, std::ios::binary);
      f.write(reinterpret_cast<const char*>(gclip.data()), static_cast<std::streamsize>(gclip.size()));
    }
    RawExportOptions gopt;
    gopt.wb_gain_r = 1.25f;  // AsShotNeutral R = 1/1.25 = 0.8
    gopt.wb_gain_b = 2.5f;   // AsShotNeutral B = 1/2.5 = 0.4
    auto gexp = export_s5rv_to_cinemadng(gpath, sd.p / "gap_out", nullptr, gopt);
    CHECK(gexp.ok());
    if (gexp.ok()) {
      CHECK(gexp->frames_exported == 3);
      CHECK(gexp->frames_repeated == 1);
      for (int k = 0; k < 4; ++k) CHECK(fs::is_regular_file(gexp->out_dir / ("RAW050_00000" + std::to_string(k) + ".dng")));
      CHECK(!fs::exists(gexp->out_dir / "RAW050_000004.dng"));
      auto first = read_file(gexp->out_dir / "RAW050_000001.dng");
      auto repeat = read_file(gexp->out_dir / "RAW050_000002.dng");
      std::string g = read_file(gexp->out_dir / "RAW050_000000.dng");
      auto g32 = [&](size_t o) -> uint32_t {
        uint32_t v = 0;
        for (int b = 0; b < 4; ++b) v |= static_cast<uint32_t>(static_cast<uint8_t>(g[o + b])) << (8 * b);
        return v;
      };
      uint32_t gifd = g32(4);
      uint16_t gn = static_cast<uint16_t>(g32(gifd) & 0xFFFFU);
      bool found = false;
      for (uint16_t t = 0; t < gn; ++t) {
        size_t e = gifd + 2 + t * 12;
        if ((g32(e) & 0xFFFFU) == 51043) {
          auto tc = g32(e + 8);
          CHECK(first.at(tc) == 1 && repeat.at(tc) == 2);
          repeat[tc] = first[tc];
        }
        if ((g32(e) & 0xFFFFU) != 50728) continue;
        uint32_t v = g32(e + 8);
        found = g32(v) == 8000 && g32(v + 8) == 10000 && g32(v + 16) == 4000;
      }
      CHECK(first == repeat);  // identical pixels, unique SMPTE timecodes
      CHECK(found);
      CHECK(read_file(gexp->out_dir / "manifest.json").find("\"frames_repeated\": 1") != std::string::npos);
    }
    // Exercise both movie streams without requiring a system encoder in core tests.
    struct TestWriter final : MovieWriter {
      MovieSpec spec;
      std::vector<uint32_t>& hashes;
      TestWriter(const MovieSpec& s, std::vector<uint32_t>& h) : spec(s), hashes(h) {}
      Status frame(const std::vector<uint16_t>& rgb, const std::function<bool()>&) override {
        CHECK(rgb.size() == size_t(spec.width) * spec.height * 3);
        hashes.push_back(test_crc32(reinterpret_cast<const uint8_t*>(rgb.data()), rgb.size() * 2));
        return {};
      }
      Status finish(const std::function<bool()>&) override {
        write_file(spec.path, "test movie");
        return {};
      }
    };
    RawExportOptions movie = gopt;
    movie.start_frame = 1;
    movie.prores = 5;
    movie.proxy = 1;
    std::vector<uint32_t> log, film;
    movie.movie_writer = [&](const MovieSpec& spec) -> Result<std::unique_ptr<MovieWriter>> {
      CHECK(spec.timecode == "00:00:00:01" && spec.reel == "RAW050");
      CHECK(spec.product == "DC-S5M2");
      CHECK(spec.fps_num == 24 && spec.fps_den == 1 && spec.audio_samples == 6000);
      CHECK(spec.path.filename() == "RAW050.mov" && spec.width == W && spec.height == H);
      CHECK(spec.profile == 5 || spec.profile == 1);
      return std::unique_ptr<MovieWriter>(new TestWriter(spec, spec.profile == 5 ? log : film));
    };
    auto delivered = export_s5rv_to_cinemadng(gpath, sd.p / "movies", {}, movie);
    CHECK(delivered && delivered->frames_repeated == 1);
    CHECK(log.size() == 3 && film.size() == 3 && log[0] == log[1] && film[0] == film[1] && log != film);
    if (delivered) {
      CHECK(fs::exists(delivered->out_dir / "RAW050_000002.dng"));
      CHECK(fs::exists(delivered->out_dir / "ProRes" / "RAW050.mov"));
      CHECK(fs::exists(delivered->out_dir / "Proxy" / "RAW050.mov"));
    }
    movie.prores = -1;
    movie.cinema_dng = false;
    movie.proxy_cube = "input.cube";
    film.clear();
    auto only = export_s5rv_to_cinemadng(gpath, sd.p / "movies", {}, movie);
    CHECK(only && !fs::exists(only->out_dir / "RAW050_000000.dng"));
    CHECK(log == film);  // a custom LUT receives V-Log, unmodified by the built-in look
    movie.movie_writer = {};
    CHECK(!export_s5rv_to_cinemadng(gpath, sd.p / "movies", {}, movie));
    movie.proxy = -1;
    CHECK(!export_s5rv_to_cinemadng(gpath, sd.p / "movies", {}, movie));
    RawExportOptions nofill;
    nofill.fill_gaps = false;
    auto nexp = export_s5rv_to_cinemadng(gpath, sd.p / "gap_nofill", nullptr, nofill);
    CHECK(nexp.ok() && nexp->frames_repeated == 0 && !fs::exists(nexp->out_dir / "RAW050_000003.dng"));
  }

  // 7) Audio recorded into the clip (S5AU chunks): parsed, played back with gaps as silence,
  //    and exported as a WAV cut to the exported frames.
  {
    std::vector<uint8_t> aclip(clip.begin(), clip.begin() + 64);
    auto put32 = [&](size_t o, uint32_t v) { for (int b = 0; b < 4; ++b) aclip[o + b] = static_cast<uint8_t>(v >> (8 * b)); };
    put32(36, lb_raw_flags(lb_body(LB_MODEL_S5IIX, LB_FW_S5IIX_27)) | 4U);
    put32(48, 24);
    put32(52, 1);
    put32(60, test_crc32(aclip.data(), 60));
    auto pcm = [](uint32_t first, uint32_t n) {
      std::vector<uint8_t> b;
      for (uint32_t k = 0; k < n; ++k) {
        uint16_t l = static_cast<uint16_t>((first + k) & 0x7FFF);
        push_u16(b, l);
        push_u16(b, static_cast<uint16_t>(-static_cast<int16_t>(l)));
      }
      return b;
    };
    auto add_audio = [&](uint32_t seq, uint32_t first, uint32_t n, uint16_t flags) {
      auto body = pcm(first, n);
      std::vector<uint8_t> h;
      push_u32(h, 0x55413553U);  // "S5AU"
      push_u32(h, seq);
      push_u64(h, 500000ULL);    // first audio block arrived 20.8 ms after frame 0
      push_u32(h, static_cast<uint32_t>(body.size()));
      push_u32(h, first);
      push_u16(h, 1024);
      push_u16(h, flags);
      push_u32(h, test_crc32(h.data(), 28));
      aclip.insert(aclip.end(), h.begin(), h.end());
      aclip.insert(aclip.end(), body.begin(), body.end());
    };
    for (uint32_t fi = 0; fi < 3; ++fi) {
      std::vector<uint8_t> fhdr;
      push_u32(fhdr, 0x52463553U);
      push_u32(fhdr, fi);
      push_u64(fhdr, fi * 1000000ULL);
      push_u32(fhdr, static_cast<uint32_t>(hw12p_bytes.size()));
      push_u32(fhdr, test_crc32(hw12p_bytes.data(), hw12p_bytes.size()));
      push_u16(fhdr, 0);
      push_u16(fhdr, 1);
      push_u32(fhdr, test_crc32(fhdr.data(), 28));
      aclip.insert(aclip.end(), fhdr.begin(), fhdr.end());
      aclip.insert(aclip.end(), hw12p_bytes.begin(), hw12p_bytes.end());
      if (fi == 0) add_audio(0, 0, 2048, 0);
      if (fi == 2) add_audio(1, 4096, 1024, 1);  // 2048 samples were lost before this chunk
    }
    fs::path apath = sd.p / "aud" / "RAW060.BIN";
    fs::create_directories(apath.parent_path());
    {
      std::ofstream f(apath, std::ios::binary);
      f.write(reinterpret_cast<const char*>(aclip.data()), static_cast<std::streamsize>(aclip.size()));
    }
    auto ad = inspect_s5rv_clip_detailed(apath);
    CHECK(ad.ok());
    if (ad.ok()) {
      CHECK(ad->frames.size() == 3 && !ad->info.truncated);
      CHECK(ad->info.audio_in_clip && ad->info.audio_chunks == 2 && ad->info.audio_gaps == 1);
      CHECK(ad->audio.size() == 2 && ad->info.audio_end_sample == 5120);
      // Frame 0 was captured 1000 samples before the first block arrived, which held 1024 samples.
      CHECK(std::llround(raw_audio_sample_at_ticks(ad->info, 0)) == 24);
      auto rd = RawFileReader::open(apath);
      CHECK(rd.ok());
      if (rd.ok()) {
        std::vector<int16_t> lr(2 * 8);
        read_clip_audio(*ad, **rd, 2044, 8, lr.data());  // 2044..2047 real, 2048..2051 lost
        CHECK(lr[0] == 2044 && lr[1] == -2044 && lr[6] == 2047 && lr[8] == 0 && lr[15] == 0);
        read_clip_audio(*ad, **rd, 4095, 3, lr.data());
        CHECK(lr[0] == 0 && lr[2] == 4096 && lr[4] == 4097);
        read_clip_audio(*ad, **rd, -4, 6, lr.data());
        CHECK(lr[6] == 0 && lr[8] == 0 && lr[9] == 0);
      }
      auto da = decode_s5rv_frame_at(*ad, 2);
      CHECK(da.ok());
    }
    // Masters preserve the container itself, including audio gaps, CRCs, padding and timing.
    auto master = convert_raw_master(apath, sd.p, {});
    CHECK(master && master->path.extension() == ".LBR");
    if (master) {
      auto archived = inspect_s5rv_clip_detailed(master->path);
      CHECK(archived && archived->info.audio_gaps == 1 && archived->frames.size() == 3);
      if (archived && ad) {
        auto a = decode_s5rv_frame_at(*archived, 2), b = decode_s5rv_frame_at(*ad, 2);
        CHECK(a && b && *a == *b);
      }
      auto restored = convert_raw_master(master->path, sd.p, {});
      CHECK(restored && read_file(apath) == read_file(restored->path));
      auto library = scan_raw_clips_in_folder(master->path.parent_path());
      CHECK(library.size() == 1 && library.front().file_bytes == master->output_bytes);
      {
        fs::path pdir = sd.p / "prog_scan";
        fs::create_directories(pdir);
        fs::copy_file(master->path, pdir / master->path.filename(), fs::copy_options::overwrite_existing);
        write_file(pdir / "NOT_RAW.BIN", std::string(128, '\x5a'));
        std::vector<std::tuple<size_t, size_t, size_t>> prog;
        auto plist = scan_raw_clips_in_folder(pdir, {}, [&](size_t done, size_t total, size_t found) {
          prog.emplace_back(done, total, found);
        });
        CHECK(plist.size() == 1);
        CHECK(prog.size() == 3);
        CHECK(std::get<0>(prog.front()) == 0 && std::get<1>(prog.front()) == 2 && std::get<2>(prog.front()) == 0);
        CHECK(std::get<0>(prog.back()) == 2 && std::get<1>(prog.back()) == 2 && std::get<2>(prog.back()) == 1);
        CHECK(std::get<0>(prog[0]) <= std::get<0>(prog[1]) && std::get<0>(prog[1]) <= std::get<0>(prog[2]));
      }
      VirtualDngFs virtual_fs;
      CHECK(virtual_fs.open(master->path.parent_path()) && virtual_fs.clip_count() == 1);
      CHECK(export_s5rv_to_cinemadng(master->path, sd.p / "from_master"));
      CHECK(archived && std::string(archived->info.product()) == "DC-S5M2X");
      for (const char* path : {"/RAW060/RAW060_000000.dng", "/RAW060/manifest.json", "/RAW060/RAW060.wav"}) {
        std::vector<uint8_t> header(8192);
        int n = virtual_fs.read(path, 0, header.data(), header.size());
        CHECK(n > 0 && std::string(header.begin(), header.begin() + n).find("DC-S5M2X") != std::string::npos);
      }
      auto bytes = read_file(master->path);
      bytes.at(16) ^= 1;
      auto bad = sd.p / "damaged.LBR";
      write_file(bad, bytes);
      CHECK(!inspect_s5rv_clip(bad));
      bytes.pop_back();
      write_file(bad, bytes);
      CHECK(!RawFileReader::open(bad));
      CHECK(!convert_raw_master(apath, sd.p, [](auto&, float){ return false; }));
      CHECK(read_file(apath) == read_file(restored->path));
    }
    auto aexp = export_s5rv_to_cinemadng(apath, sd.p / "aud_out", nullptr, RawExportOptions{});
    CHECK(aexp.ok());
    if (aexp.ok()) {
      CHECK(aexp->frames_exported == 3 && aexp->audio_copied && aexp->audio_samples == 6000);
      std::string w = read_file(aexp->out_dir / "RAW060.wav");
      CHECK(w.find("DC-S5M2X") != std::string::npos);
      CHECK(read_file(aexp->out_dir / "manifest.json").find("Panasonic DC-S5M2X") != std::string::npos);
      CHECK(read_file(aexp->out_dir / "RAW060_000000.dng").find("Panasonic DC-S5M2X") != std::string::npos);
      size_t data_pos = w.find("data");
      CHECK(w.substr(0, 4) == "RIFF" && w.find("bext") == 12 && data_pos != std::string::npos);
      size_t pcm_off = (data_pos != std::string::npos) ? data_pos + 8 : 44;
      CHECK(w.size() == pcm_off + 6000 * 4);
      auto s16 = [&](size_t frame, int ch) {
        size_t o = pcm_off + frame * 4 + ch * 2;
        return static_cast<int16_t>(static_cast<uint8_t>(w[o]) | (static_cast<uint8_t>(w[o + 1]) << 8));
      };
      if (w.size() == pcm_off + 6000 * 4) {
        CHECK(s16(0, 0) == 24 && s16(0, 1) == -24);   // starts at frame 0's sample
        CHECK(s16(2023, 0) == 2047 && s16(2024, 0) == 0);  // then the lost audio is silent
        CHECK(s16(4072, 0) == 4096);                  // and the next chunk lands at its own sample
      }
      CHECK(read_file(aexp->out_dir / "manifest.json").find("\"audio_wav\": \"RAW060.wav\"") != std::string::npos);
    }
    RawExportOptions noaud;
    noaud.write_audio = false;
    auto nexp2 = export_s5rv_to_cinemadng(apath, sd.p / "aud_none", nullptr, noaud);
    CHECK(nexp2.ok() && !nexp2->audio_copied && !fs::exists(nexp2->out_dir / "RAW060.wav"));
  }

  // LOG7_DPCM (7) & LOG6_DPCM (8) h=0 constant-row decode checks
  std::vector<uint8_t> d7;
  // 2 rows of 16 px, h=0 -> 1 byte hdr + 14 bits (2 bytes) per row = 3 bytes/row
  for (int r = 0; r < 2; ++r) {
    d7.push_back(0x00);
    uint32_t pair = 12U | (40U << 7);
    d7.push_back(static_cast<uint8_t>(pair & 0xFFU));
    d7.push_back(static_cast<uint8_t>((pair >> 8) & 0xFFU));
  }
  auto dec7 = decode_s5rv_payload(7, d7.data(), d7.size(), 16, 2);
  CHECK(dec7.ok() && dec7->size() == 32 && (*dec7)[0] == (*dec7)[14] && (*dec7)[1] > (*dec7)[0]);

  std::vector<uint8_t> d6;
  for (int r = 0; r < 2; ++r) {
    d6.push_back(0x00);
    uint32_t pair = 6U | (20U << 6);
    d6.push_back(static_cast<uint8_t>(pair & 0xFFU));
    d6.push_back(static_cast<uint8_t>((pair >> 8) & 0xFFU));
  }
  auto dec6 = decode_s5rv_payload(8, d6.data(), d6.size(), 16, 2);
  CHECK(dec6.ok() && dec6->size() == 32 && (*dec6)[0] == (*dec6)[14] && (*dec6)[1] > (*dec6)[0]);

  // Trimmed 1-frame export with explicit 30000/1001 FPS override
  RawExportOptions opt;
  opt.fps_num = 30000;
  opt.fps_den = 1001;
  opt.start_frame = 1;
  opt.end_frame = 2;
  auto exp2 = export_s5rv_to_cinemadng(clip_path, sd.p / "exports_trim", nullptr, opt);
  CHECK(exp2.ok() && exp2->frames_exported == 1 && exp2->fps_num == 30000 && exp2->fps_den == 1001);
}


// A test-side S5RV DPCM encoder for codes (not pixels): cross-block prediction, one residual
// width per 16-pixel block, rows byte-aligned. Matches the camera's bitstream.
static std::vector<uint8_t> xblk_encode_codes(const std::vector<uint16_t>& codes, uint32_t w, uint32_t h,
                                              uint32_t bits) {
  std::vector<uint8_t> out;
  const uint32_t nb = (w + 15) / 16, hb = (nb + 1) / 2;
  for (uint32_t y = 0; y < h; ++y) {
    size_t hdr = out.size();
    out.resize(out.size() + hb, 0);
    uint64_t acc = 0;
    uint32_t nbits = 0;
    auto put = [&](uint32_t v, uint32_t k) {
      if (!k) return;
      acc |= static_cast<uint64_t>(v) << nbits;
      nbits += k;
      while (nbits >= 8) { out.push_back(static_cast<uint8_t>(acc)); acc >>= 8; nbits -= 8; }
    };
    uint32_t pv0 = 1U << (bits - 1), pv1 = pv0;
    for (uint32_t b = 0; b < nb; ++b) {
      uint32_t z = std::min<uint32_t>(16, w - b * 16);
      const uint16_t* v = codes.data() + static_cast<size_t>(y) * w + b * 16;
      uint32_t zz[16], k = 0;
      for (uint32_t i = 0; i < z; ++i) {
        int32_t pred = i >= 2 ? v[i - 2] : static_cast<int32_t>(i == 0 ? pv0 : pv1);
        int32_t d = static_cast<int32_t>(v[i]) - pred;
        zz[i] = static_cast<uint32_t>((d << 1) ^ (d >> 31));
        while (k < 14 && (zz[i] >> k) != 0) ++k;
      }
      out[hdr + b / 2] |= static_cast<uint8_t>((b & 1) ? (k << 4) : k);
      for (uint32_t i = 0; i < z; ++i) put(zz[i], k);
      if (z >= 2) { pv0 = v[z - 2]; pv1 = v[z - 1]; }
    }
    if (nbits) out.push_back(static_cast<uint8_t>(acc));
  }
  return out;
}

static void test_raw_calibration() {
  // White level: the decoded value of a sensor-clipped pixel (63995 -> 12-bit 3999) per codec.
  CHECK(s5rv_white_level(0) == 63984 && s5rv_white_level(2) == 63984 && s5rv_white_level(6) == 63984);
  CHECK(s5rv_white_level(3) == 63744);  // LOG8: top bin 3968..3999 decodes to 3984
  CHECK(s5rv_white_level(7) == 64000);  // LOG7
  CHECK(s5rv_white_level(8) == 64512);  // LOG6
  CHECK(s5rv_white_level(4) == 63872);  // LOG9
  auto day = s5m2_daylight_gains();
  auto tung = s5m2_tungsten_gains();
  CHECK(day.first > 2.1f && day.first < 2.4f && day.second > 1.3f && day.second < 1.6f);
  CHECK(tung.first < day.first && tung.second > day.second);

  // A cross-block LOG clip with a LOG8 frame and a LOG7 frame (AUTO quality): both decode, and
  // the 8-bit export stores exactly the recorded codes.
  TempDir td;
  const uint32_t W = 64, H = 8, N = W * H;
  std::vector<uint16_t> c8(N), c7(N);
  for (uint32_t y = 0; y < H; ++y)
    for (uint32_t x = 0; x < W; ++x) {
      c8[y * W + x] = static_cast<uint16_t>(60 + ((x * 7 + y * 13) % 90) + (x & 1) * 5);
      c7[y * W + x] = static_cast<uint16_t>(20 + ((x * 3 + y * 5) % 60));
    }
  std::vector<uint8_t> clip;
  push_u32(clip, 0x56523553U); push_u16(clip, 1); push_u16(clip, 64);
  push_u32(clip, W); push_u32(clip, H); push_u16(clip, 16); push_u16(clip, 512);
  clip.push_back(0); clip.push_back(3); clip.push_back(0); clip.push_back(0);  // RGGB, LOG8, STREAM
  push_u32(clip, 24000000U); push_u32(clip, 0); push_u32(clip, 0);
  push_u32(clip, 1U << 3);  // flags: cross-block DPCM
  push_u64(clip, 0); push_u32(clip, 24); push_u32(clip, 1); push_u32(clip, 2400U);
  push_u32(clip, test_crc32(clip.data(), 60));
  const std::vector<uint16_t>* cs[2] = {&c8, &c7};
  const uint8_t codec[2] = {3, 7};
  for (uint32_t fi = 0; fi < 2; ++fi) {
    auto pl = xblk_encode_codes(*cs[fi], W, H, fi == 0 ? 8 : 7);
    std::vector<uint8_t> fh;
    push_u32(fh, 0x52463553U); push_u32(fh, fi); push_u64(fh, 1000000ULL * fi);
    push_u32(fh, static_cast<uint32_t>(pl.size())); push_u32(fh, test_crc32(pl.data(), pl.size()));
    push_u16(fh, 0); push_u16(fh, static_cast<uint16_t>(1U | ((codec[fi] + 1U) << 8)));
    push_u32(fh, test_crc32(fh.data(), 28));
    clip.insert(clip.end(), fh.begin(), fh.end());
    clip.insert(clip.end(), pl.begin(), pl.end());
  }
  fs::path cp = td.p / "RAW040.BIN";
  std::ofstream(cp, std::ios::binary).write(reinterpret_cast<const char*>(clip.data()), clip.size());
  auto det = inspect_s5rv_clip_detailed(cp);
  CHECK(det.ok() && det->frames.size() == 2 && det->info.auto_quality &&
        (det->info.file_flags & kS5rvFlagDpcmXblk) != 0);
  if (!det.ok() || det->frames.size() != 2) return;
  CHECK(s5rv_frame_codec(det->info, det->frames[0].flags) == 3);
  CHECK(s5rv_frame_codec(det->info, det->frames[1].flags) == 7);
  // The quick scanner must follow per-frame tags even when it skips payloads.
  {
    auto mixed = clip;
    auto put32 = [&](size_t at, uint32_t v) {
      for (unsigned j = 0; j < 4; ++j) mixed[at + j] = uint8_t(v >> (j * 8));
    };
    mixed[21] = S5RV_CODEC_S5R2_LL12;
    put32(60, test_crc32(mixed.data(), 60));
    for (size_t j = 0; j < 2; ++j) {
      const auto at = det->frames[j].payload_offset - 32;
      mixed[at + 27] = 1 + (j ? S5RV_CODEC_S5R2_HQ : S5RV_CODEC_S5R2_LL12);
      put32(at + 28, test_crc32(mixed.data() + at, 28));
    }
    const auto p = td.p / "RAW041.BIN";
    std::ofstream(p, std::ios::binary).write(reinterpret_cast<const char*>(mixed.data()), mixed.size());
    const auto summary = inspect_s5rv_clip(p);
    CHECK(summary.ok() && summary->ll12_frames == 1 && summary->codec_name == "AUTO 1/2 LL12");
  }
  auto f0 = decode_s5rv_frame_at(*det, 0);
  auto f1 = decode_s5rv_frame_at(*det, 1);
  CHECK(f0.ok() && f1.ok());
  // without the cross-block flag the same payload is not the same picture
  RawClipDetail legacy = *det;
  legacy.info.file_flags = 0;
  auto f0_legacy = decode_s5rv_frame_at(legacy, 0);
  CHECK(!f0_legacy.ok() || *f0_legacy != *f0);

  RawExportOptions o8;
  o8.dng_bits = 8;
  o8.write_audio = false;
  auto e8 = export_s5rv_to_cinemadng(cp, td.p / "e8", nullptr, o8);
  CHECK(e8.ok() && e8->frames_exported == 2);
  RawExportOptions o12 = o8;
  o12.dng_bits = 12;
  o12.deband = false;
  auto e12 = export_s5rv_to_cinemadng(cp, td.p / "e12", nullptr, o12);
  CHECK(e12.ok());
  if (e8.ok() && e12.ok() && f0.ok() && f1.ok()) {
    for (uint32_t fi = 0; fi < 2; ++fi) {
      std::string name = "RAW040_00000" + std::to_string(fi) + ".dng";
      std::string d8 = read_file(e8->out_dir / name), d12 = read_file(e12->out_dir / name);
      CHECK(d8.size() > N && d12.size() > N * 3 / 2);
      // pixels are the last N bytes (8-bit codes) / N*1.5 bytes (12-bit, MSB first)
      const uint8_t* p8 = reinterpret_cast<const uint8_t*>(d8.data()) + d8.size() - N;
      bool codes_ok = true, lin_ok = true, p12_ok = true;
      const auto& pix = fi == 0 ? *f0 : *f1;
      for (uint32_t i = 0; i < N; ++i) codes_ok &= p8[i] == (*cs[fi])[i];
      // LinearizationTable (50712) maps each code to the decoded value
      size_t lt = d8.find(std::string("\x18\xC6\x03\x00", 4));
      lin_ok = lt != std::string::npos;
      if (lin_ok) {
        uint32_t off = static_cast<uint8_t>(d8[lt + 8]) | (static_cast<uint8_t>(d8[lt + 9]) << 8) |
                       (static_cast<uint8_t>(d8[lt + 10]) << 16);
        for (uint32_t i = 0; i < N; ++i) {
          uint32_t c = p8[i];
          uint16_t v = static_cast<uint16_t>(static_cast<uint8_t>(d8[off + c * 2]) | (static_cast<uint8_t>(d8[off + c * 2 + 1]) << 8));
          lin_ok &= v == pix[i];
        }
      }
      // 12-bit holds noise-matched codes: its LinearizationTable maps each back to within half a
      // step (a step is about 0.2 sigma of the sensor noise) of the decoded value.
      const uint8_t* p12 = reinterpret_cast<const uint8_t*>(d12.data()) + d12.size() - N * 3 / 2;
      size_t lt12 = d12.find(std::string("\x18\xC6\x03\x00", 4));
      p12_ok = lt12 != std::string::npos;
      const uint32_t n12 = p12_ok ? (static_cast<uint8_t>(d12[lt12 + 4]) | (static_cast<uint8_t>(d12[lt12 + 5]) << 8)) : 0;
      const uint32_t off12 = p12_ok ? (static_cast<uint8_t>(d12[lt12 + 8]) | (static_cast<uint8_t>(d12[lt12 + 9]) << 8) |
                                       (static_cast<uint8_t>(d12[lt12 + 10]) << 16)) : 0;
      p12_ok &= n12 > 3500 && n12 <= 4096;
      auto lin12 = [&](uint32_t c) {
        return static_cast<int>(static_cast<uint8_t>(d12[off12 + c * 2]) | (static_cast<uint8_t>(d12[off12 + c * 2 + 1]) << 8));
      };
      for (uint32_t i = 0; p12_ok && i < N; i += 2, p12 += 3) {
        uint32_t a = (p12[0] << 4) | (p12[1] >> 4), b = ((p12[1] & 0xFU) << 8) | p12[2];
        for (auto [c, v] : {std::pair<uint32_t, int>{a, pix[i]}, {b, pix[i + 1]}}) {
          double sig = std::sqrt(36.0 + 0.45 * std::max(0, v - 512));
          p12_ok &= c < n12 && std::abs(lin12(c) - v) <= 0.15 * sig + 1.0;
        }
      }
      CHECK(codes_ok && lin_ok && p12_ok);
    }
  }

  // De-band: a slow LOG7 gradient cut into steps gets smooth, a linear codec is left alone.
  {
    const uint32_t GW = 512, GH = 64;
    std::vector<uint16_t> codes(GW * GH);
    for (uint32_t y = 0; y < GH; ++y)
      for (uint32_t x = 0; x < GW; ++x) codes[y * GW + x] = static_cast<uint16_t>(30 + x / 64);  // 8 steps
    std::vector<uint8_t> g;
    push_u32(g, 0x56523553U); push_u16(g, 1); push_u16(g, 64);
    push_u32(g, GW); push_u32(g, GH); push_u16(g, 16); push_u16(g, 512);
    g.push_back(0); g.push_back(7); g.push_back(0); g.push_back(0);
    push_u32(g, 24000000U); push_u32(g, 0); push_u32(g, 0); push_u32(g, 1U << 3);
    push_u64(g, 0); push_u32(g, 24); push_u32(g, 1); push_u32(g, 2400U);
    push_u32(g, test_crc32(g.data(), 60));
    auto pl = xblk_encode_codes(codes, GW, GH, 7);
    std::vector<uint8_t> fh;
    push_u32(fh, 0x52463553U); push_u32(fh, 0); push_u64(fh, 0);
    push_u32(fh, static_cast<uint32_t>(pl.size())); push_u32(fh, 0);
    push_u16(fh, 0); push_u16(fh, 0); push_u32(fh, test_crc32(fh.data(), 28));
    g.insert(g.end(), fh.begin(), fh.end());
    g.insert(g.end(), pl.begin(), pl.end());
    fs::path gp = td.p / "RAW041.BIN";
    std::ofstream(gp, std::ios::binary).write(reinterpret_cast<const char*>(g.data()), g.size());
    auto gd = inspect_s5rv_clip_detailed(gp);
    auto gf = gd.ok() ? decode_s5rv_frame_at(*gd, 0) : Result<std::vector<uint16_t>>(err("no clip"));
    CHECK(gf.ok());
    if (gf.ok()) {
      auto smooth = *gf;
      s5rv_deband(smooth.data(), 7, GW, GH);
      auto smooth4 = *gf;
      s5rv_deband(smooth4.data(), 7, GW, GH, 4);
      CHECK(smooth4 == smooth);
      auto max_step = [&](const std::vector<uint16_t>& v) {
        int m = 0;
        for (uint32_t x = 2; x < GW; x += 2) m = std::max(m, std::abs(int(v[32 * GW + x]) - int(v[32 * GW + x - 2])));
        return m;
      };
      size_t distinct_before = std::set<uint16_t>(gf->begin(), gf->end()).size();
      size_t distinct_after = std::set<uint16_t>(smooth.begin(), smooth.end()).size();
      CHECK(max_step(smooth) * 3 < max_step(*gf));
      CHECK(distinct_after > distinct_before * 8);
      // every pixel stays inside its code's step (between the neighbouring codes' values)
      bool inside = true;
      for (size_t i = 0; i < smooth.size(); ++i) {
        int v = smooth[i];
        int code = 30 + int(i % GW) / 64;
        int prev = code > 30 ? (*gf)[(i / GW) * GW + (code - 31) * 64] : 0;
        int next = code < 37 ? (*gf)[(i / GW) * GW + (code - 29) * 64] : 65535;
        inside &= v > prev && v < next;
      }
      CHECK(inside);
      auto lin = *gf;
      s5rv_deband(lin.data(), 2, GW, GH);
      CHECK(lin == *gf);
    }
  }
}

static void test_harness_suite() {
  // 1. Embedded test plan loads cleanly and validates 100% of patch variants, modes, and conflict orders.
  const TestPlan& plan = builtin_test_plan();
  CHECK(plan.schema == "lightbulb-test-plan-v1");
  CHECK(plan.cases.size() >= 150);
  auto errs = plan.validate(builtin_catalog(), builtin_modes());
  CHECK(errs.empty());

  const TestCaseDef* c_patch = plan.find("PE-PATCH-rec_cs6k-c1");
  const TestCaseDef* c_other = plan.find("PE-PATCH-tdnr_alpha-c1");
  const TestCaseDef* c_conf  = plan.find("INT-CONFLICT-6k_xpan240_48p-then-3k_og_60p");
  CHECK(c_patch && c_other && c_conf);

  TempDir td;
  fs::path sess_path = td.p / "session.json";
  BenchConditions cond;
  cond.card_model = "TestCard V90 256GB";
  cond.studio_version = "test";

  // 2. Full progression on simulated camera (MockLink): auto-tagged Simulated, missing evidence cannot pass!
  {
    auto link = std::make_unique<MockLink>();
    Camera cam(std::move(link), td.p / "bk1.json");
    TestSession s = TestSession::create_new(plan, cond, EvidenceTier::Physical, sess_path);

    // Before baseline verification, dependent cases are Blocked because camera_trust == Unknown.
    CHECK(s.camera_trust == CameraTrust::Unknown);
    CHECK(s.effective_outcome(*c_patch) == CaseOutcome::Blocked);

    CHECK(s.verify_stock_baseline(cam, c_patch).ok());
    CHECK(s.camera_trust == CameraTrust::VerifiedStock);
    CHECK(s.tier == EvidenceTier::Simulated);  // MockLink forces Simulated tier!
    CHECK(s.effective_outcome(*c_patch) == CaseOutcome::NotRun);

    // Apply & live readback verification
    CHECK(s.apply_case(cam, *c_patch).ok());
    CHECK(s.camera_trust == CameraTrust::VerifiedPatched);
    CHECK(s.state_for(*c_patch).readback_verified);

    // Restore stock & verify live readback
    CHECK(s.restore_stock(cam, c_patch).ok());
    CHECK(s.camera_trust == CameraTrust::VerifiedStock);
    CHECK(s.state_for(*c_patch).restored_verified);

    // Missing clip evidence -> mark_pass MUST fail!
    std::string why;
    CHECK(!s.can_mark_pass(*c_patch, false, &why) && why.find("clip") != std::string::npos);
    CHECK(!s.mark_pass(*c_patch, false).ok());

    // Attach verified clip evidence, still missing manual checks -> mark_pass MUST fail!
    ClipEvidence good_clip;
    good_clip.filename = "P1000001.MOV";
    good_clip.sha256 = "0123456789abcdef";
    good_clip.probe_ran = true;
    good_clip.probe_ok = true;
    good_clip.full_decode_ran = true;
    good_clip.full_decode_ok = true;
    s.state_for(*c_patch).clips.push_back(good_clip);
    CHECK(!s.can_mark_pass(*c_patch, true, &why) && why.find("manual") != std::string::npos);
    CHECK(!s.mark_pass(*c_patch, true).ok());

    // Complete all required manual checks -> mark_pass succeeds!
    for (const auto& m : c_patch->required_manual_checks) {
      s.set_manual_check(*c_patch, m, ManualCheckVal::Pass);
    }
    CHECK(s.mark_pass(*c_patch, true).ok());
    CHECK(s.effective_outcome(*c_patch) == CaseOutcome::Pass);

    // 3. Conflict interaction order test: guard rejects conflicting second mode while preserving first.
    CHECK(s.apply_case(cam, *c_conf).ok());
    CHECK(s.state_for(*c_conf).conflict_verified);
    CHECK(s.restore_stock(cam, c_conf).ok());
    for (const auto& m : c_conf->required_manual_checks) {
      s.set_manual_check(*c_conf, m, ManualCheckVal::Pass);
    }
    CHECK(s.mark_pass(*c_conf, false).ok());

    // 4. Crash / restart resume from per-step saved session JSON preserves every field!
    auto resumed = TestSession::load(sess_path);
    CHECK(resumed.ok());
    CHECK(resumed->session_id == s.session_id);
    CHECK(resumed->tier == EvidenceTier::Simulated);
    CHECK(resumed->camera_trust == CameraTrust::VerifiedStock);
    CHECK(resumed->conditions.card_model == "TestCard V90 256GB");
    CHECK(resumed->effective_outcome(*c_patch) == CaseOutcome::Pass);
    CHECK(resumed->effective_outcome(*c_conf) == CaseOutcome::Pass);

    // 5. Export report & verify simulated passes NEVER qualify as physical verification!
    fs::path runs_dir = td.p / "runs";
    fs::path sim_rep = runs_dir / "sim_run.json";
    CHECK(resumed->export_report(plan, sim_rep).ok());
    auto pub_sim = load_public_test_status(plan, runs_dir);
    CHECK(pub_sim[c_patch->id].status == "Experimental");
    CHECK(pub_sim[c_patch->id].physical_passes == 0);

    // Promote a genuine physical report -> status becomes Tested; physical failure surfaces explicitly!
    TestSession phys = *resumed;
    phys.tier = EvidenceTier::Physical;
    phys.mark_fail(*c_other, "Observed banding on V90 card");
    CHECK(phys.export_report(plan, runs_dir / "phys_run.json").ok());
    auto pub_phys = load_public_test_status(plan, runs_dir);
    CHECK(pub_phys[c_patch->id].status == "Tested");
    CHECK(pub_phys[c_patch->id].physical_passes == 1);
    CHECK(pub_phys[c_other->id].status == "Experimental (known failure)");
    CHECK(pub_phys[c_other->id].physical_fails == 1);
  }

  // 6. Partial apply & failed restore via FaultLink -> camera_trust becomes Unknown, blocks dependent cases,
  //    and recovery re-establishes stock baseline cleanly!
  {
    auto link = std::make_unique<FaultLink>();
    FaultLink* raw = link.get();
    Camera cam(std::move(link), td.p / "bk2.json");
    TestSession s = TestSession::create_new(plan, cond, EvidenceTier::Physical, td.p / "sess_fault.json");
    CHECK(s.verify_stock_baseline(cam, c_patch).ok());
    CHECK(s.camera_trust == CameraTrust::VerifiedStock);

    // Inject partial apply (drop write to 0x11DD08858): apply fails -> camera_trust == Unknown -> blocks other cases!
    raw->ignore_write_va = 0x11DD08858;
    CHECK(!s.apply_case(cam, *c_patch).ok());
    CHECK(s.camera_trust == CameraTrust::Unknown);
    CHECK(s.effective_outcome(*c_other) == CaseOutcome::Blocked);
    CHECK(!s.apply_case(cam, *c_other).ok());  // refuses apply while Unknown!

    // Clear fault & recover -> restores stock & unblocks queue!
    raw->ignore_write_va = 0;
    CHECK(s.run_recovery(cam).ok());
    CHECK(s.camera_trust == CameraTrust::VerifiedStock);
    CHECK(s.effective_outcome(*c_other) == CaseOutcome::NotRun);

    // Apply cleanly, then inject restore failure -> camera_trust MUST stay Unknown (never trusts ACK)!
    CHECK(s.apply_case(cam, *c_patch).ok());
    raw->ignore_write_va = 0x11DD08858;
    CHECK(!s.restore_stock(cam, c_patch).ok());
    CHECK(s.camera_trust == CameraTrust::Unknown);
    CHECK(s.effective_outcome(*c_other) == CaseOutcome::Blocked);

    // Recover after fault clears -> verified stock restored!
    raw->ignore_write_va = 0;
    CHECK(s.run_recovery(cam).ok());
    CHECK(s.camera_trust == CameraTrust::VerifiedStock);
    CHECK(s.effective_outcome(*c_other) == CaseOutcome::NotRun);
  }
}

// BRICE2 rows (S5RAW 2 since 2026-12-09): every predictor round-trips, a row carries its
// predictor, and slices written before (BRICE, left prediction) still decode as they did.
void test_s5raw2_brice2() {
  s5r2_codec_init();
  // Full open gate tests the actual frame and slice limits, independent of DMA.
  {
    constexpr uint32_t w = 5952, h = 3968;
    constexpr auto ll = S5RV_CODEC_S5R2_LL12;
    std::vector<uint16_t> src(size_t(w) * h);
    for (size_t i = 0; i < src.size(); ++i)
      src[i] = uint16_t(((i * 13 + (i / w) * 17 + (i & 1) * 137) & 4095) << 4);
    std::vector<uint8_t> data(s5r2_codec_bound(ll, w, h));
    size_t n = s5r2_encode_rows(ll, 0, src.data(), w, 0, h, w * 2, data.data(), data.size(), nullptr, false);
    auto decoded = decode_s5rv_payload(ll, data.data(), n, w, h, 0);
    CHECK(n > 0 && decoded.ok() && *decoded == src);
  }
  const uint32_t W = 200, H = 70;  // a tail block of 8 and a second slice of 6 rows
  const size_t N = static_cast<size_t>(W) * H;
  std::vector<uint16_t> raw16(N);
  uint32_t seed = 12345;
  for (uint32_t y = 0; y < H; ++y)
    for (uint32_t x = 0; x < W; ++x) {
      seed = seed * 1103515245U + 12345U;
      const uint32_t base = 600U + ((x / 7U) * 97U + (y / 5U) * 211U) % 30000U;
      raw16[y * W + x] = static_cast<uint16_t>(base + (seed >> 16) % 300U);
    }
  std::vector<uint8_t> buf(s5r2_codec_bound(S5RV_CODEC_S5R2_LL12, W, H));
  std::vector<uint16_t> ref_std;
  size_t sizes[3] = {0, 0, 0};
  for (uint8_t pred : {uint8_t(S5R2_PRED_MED), uint8_t(S5R2_PRED_AVG), uint8_t(S5R2_PRED_LEFT)}) {
    s5r2_set_encode_pred(pred);
    CHECK(s5r2_encode_pred() == pred);
    size_t n = s5r2_encode_rows(S5RV_CODEC_S5R2_LL12, 0, raw16.data(), W, 0, H, W * 2, buf.data(), buf.size(), nullptr, false);
    sizes[pred] = n;
    auto d = decode_s5rv_payload(10, buf.data(), n, W, H, 0);
    bool exact = d.ok();
    for (size_t i = 0; exact && i < N; ++i) exact = (*d)[i] == static_cast<uint16_t>(raw16[i] & 0xFFF0U);
    CHECK(exact);
    // Slice flags BRICE + BLK16; row 2 of the first slice names the predictor in its seed word.
    std::vector<s5r2_slice_info_t> sl(4);
    CHECK(s5r2_index_slices(buf.data(), n, H, sl.data(), sl.size()) == 2);
    CHECK((sl[0].hdr.flags & S5R2_SLICE_FLAGS_BRICE2) == S5R2_SLICE_FLAGS_BRICE2);
    const uint8_t* rows = buf.data() + sizeof(s5r2_slice_hdr_t);
    size_t off = 0;
    for (int r = 0; r < 2; ++r) off += 8U + (rows[off + 4] | (rows[off + 5] << 8) | (rows[off + 6] << 16));
    CHECK(rows[off + 3] == pred);
    // Lossy: the predictor changes the size, never the pixels.
    size_t ns = s5r2_encode_rows(S5RV_CODEC_S5R2_STD, 0, raw16.data(), W, 0, H, W * 2, buf.data(), buf.size(), nullptr, false);
    auto ds = decode_s5rv_payload(12, buf.data(), ns, W, H, 0);
    CHECK(ds.ok());
    if (ds.ok()) {
      if (ref_std.empty()) ref_std = *ds;
      else CHECK(*ds == ref_std);
    }
    // A damaged predictor field is refused, not misread.
    if (pred == S5R2_PRED_MED) {
      size_t n2 = s5r2_encode_rows(S5RV_CODEC_S5R2_LL12, 0, raw16.data(), W, 0, H, W * 2, buf.data(), buf.size(), nullptr, false);
      buf[sizeof(s5r2_slice_hdr_t) + off + 3] = 3;
      std::vector<uint16_t> out(N);
      CHECK(s5r2_decode_frame(buf.data(), n2, out.data(), W, H) != 0);
    }
  }
  s5r2_set_encode_pred(S5R2_PRED_MED);
  CHECK(sizes[S5R2_PRED_MED] > 0 && sizes[S5R2_PRED_MED] < sizes[S5R2_PRED_LEFT]);

  // BRICE slices from the encoder before BRICE2 (40x4 test frame): the same pixels as then.
  static const uint8_t kLl12V1[] = {
      0x53, 0x35, 0x53, 0x32, 0x04, 0x00, 0x00, 0x00, 0x0C, 0x40, 0xFF, 0x0F, 0x14, 0x01, 0x00, 0x00,
      0x20, 0x30, 0x06, 0x00, 0x34, 0x00, 0x00, 0x00, 0x87, 0x0A, 0x00, 0x00, 0x93, 0x24, 0x49, 0x92,
      0x24, 0x09, 0x00, 0x30, 0x18, 0x0C, 0x06, 0x83, 0xC1, 0x60, 0x30, 0x18, 0x0C, 0x06, 0x83, 0xA1,
      0xAA, 0xAA, 0xAA, 0xEA, 0xE0, 0xC0, 0xC0, 0xC0, 0xC0, 0xC0, 0xC0, 0xC0, 0xC0, 0xC0, 0xC0, 0xC0,
      0xC0, 0xC0, 0xC0, 0xF0, 0x43, 0xE8, 0x90, 0x43, 0x0C, 0x31, 0xC4, 0x10, 0x43, 0x7B, 0xEE, 0x09,
      0xD7, 0x80, 0x29, 0x00, 0x40, 0x00, 0x00, 0x00, 0xBA, 0x0B, 0x00, 0x00, 0xAB, 0x22, 0xAA, 0x88,
      0x2A, 0x00, 0x00, 0x18, 0x6C, 0xB0, 0xC1, 0x06, 0x07, 0x12, 0x88, 0xC1, 0x06, 0x1B, 0x1C, 0x48,
      0x20, 0x3E, 0xFB, 0x6C, 0x70, 0xBD, 0xBE, 0x6E, 0xF0, 0x40, 0x06, 0xD2, 0xE0, 0x06, 0x37, 0x78,
      0x20, 0x03, 0x69, 0x70, 0x83, 0xFB, 0x1C, 0xE8, 0x81, 0x0C, 0xA4, 0xC1, 0x0D, 0x5E, 0x5F, 0x83,
      0x07, 0x32, 0x90, 0x06, 0x37, 0xB8, 0xC1, 0x0D, 0x9E, 0x44, 0x00, 0x00, 0x8E, 0xE1, 0x4C, 0x00,
      0x40, 0x00, 0x00, 0x00, 0xBA, 0x0B, 0x00, 0x00, 0xA3, 0xA2, 0xA2, 0xA2, 0xA2, 0x00, 0x00, 0x00,
      0x50, 0xA2, 0x89, 0x02, 0x74, 0x68, 0x93, 0x38, 0x25, 0x7A, 0x28, 0x40, 0x87, 0x3E, 0x89, 0xD3,
      0xA1, 0xDD, 0xDD, 0xFD, 0xD0, 0x00, 0x3D, 0xF4, 0xA1, 0x71, 0xFA, 0xE4, 0x43, 0x03, 0xF4, 0xD0,
      0x87, 0xC6, 0xE9, 0x93, 0x0F, 0x0D, 0xD0, 0x43, 0x1F, 0xDA, 0xDD, 0x00, 0x7D, 0xF2, 0x93, 0x01,
      0x7A, 0xE8, 0x43, 0x03, 0xF4, 0xC9, 0x00, 0x00, 0x45, 0x32, 0x70, 0x00, 0x30, 0x00, 0x00, 0x00,
      0x86, 0x06, 0x00, 0x00, 0x93, 0x54, 0x52, 0x49, 0x25, 0x00, 0x3C, 0x4D, 0x53, 0x55, 0x4D, 0x53,
      0x55, 0x4F, 0x33, 0x55, 0xCF, 0x03, 0x00, 0xF0, 0xFF, 0x8D, 0x8D, 0x55, 0x55, 0xF8, 0x8D, 0x53,
      0x55, 0x8F, 0x8D, 0x55, 0x55, 0x8D, 0x8F, 0x8D, 0x53, 0x92, 0x4A, 0x5A, 0x3D, 0x4D, 0x55, 0x35,
      0x4F, 0x05, 0x00, 0x00,
  };
  static const uint8_t kStdV1[] = {
      0x53, 0x35, 0x53, 0x32, 0x04, 0x00, 0xE2, 0x04, 0x0A, 0x60, 0x91, 0x02, 0xE4, 0x00, 0x00, 0x00,
      0x44, 0x00, 0x08, 0x00, 0x28, 0x00, 0x00, 0x00, 0x55, 0x07, 0x00, 0x00, 0x83, 0x48, 0x52, 0x55,
      0x55, 0x00, 0x30, 0xD4, 0xD0, 0x78, 0x8E, 0xA9, 0x74, 0x8C, 0x29, 0x55, 0x55, 0xD5, 0x47, 0xC8,
      0x10, 0x42, 0x04, 0x00, 0x00, 0x00, 0xCF, 0xBD, 0xFF, 0x81, 0x20, 0x47, 0xA3, 0xE1, 0x68, 0x34,
      0x9F, 0x33, 0x00, 0x00, 0xB2, 0x10, 0x12, 0x00, 0x34, 0x00, 0x00, 0x00, 0x88, 0x08, 0x00, 0x00,
      0xEB, 0xEA, 0x54, 0x03, 0x00, 0xC0, 0x29, 0x78, 0x0B, 0x6F, 0x1F, 0xDA, 0xD0, 0x43, 0xFF, 0xBC,
      0x4A, 0x6A, 0x80, 0x57, 0xA7, 0xBA, 0x5A, 0x78, 0x3C, 0x91, 0xC7, 0x5E, 0x3A, 0xAA, 0x56, 0x13,
      0x43, 0x9D, 0x79, 0xFD, 0x51, 0x48, 0x3F, 0xD5, 0xA5, 0x2E, 0xCB, 0x65, 0xD5, 0x30, 0x47, 0x6E,
      0x07, 0x00, 0x00, 0x00, 0xE7, 0xB0, 0x17, 0x00, 0x34, 0x00, 0x00, 0x00, 0x88, 0x08, 0x00, 0x00,
      0x6B, 0xAD, 0xB5, 0x02, 0x00, 0xB8, 0xA7, 0x1C, 0xC3, 0xA7, 0xFC, 0xE2, 0x97, 0x1C, 0xAB, 0x97,
      0xFC, 0xCA, 0x7F, 0xD4, 0x5A, 0x6B, 0x5D, 0x4C, 0x1E, 0x52, 0xCC, 0x3E, 0x51, 0xEC, 0xBD, 0x31,
      0x6C, 0x1E, 0x31, 0xAC, 0x9D, 0x11, 0xAC, 0xB5, 0x72, 0x37, 0xEC, 0x52, 0x57, 0x04, 0x5B, 0x27,
      0x00, 0x00, 0x00, 0x00, 0x10, 0x11, 0x1C, 0x00, 0x24, 0x00, 0x00, 0x00, 0x64, 0x03, 0x00, 0x00,
      0xDB, 0x66, 0x33, 0x05, 0xE8, 0xFF, 0x9C, 0xAF, 0xBD, 0xEF, 0x8D, 0xF0, 0x00, 0xE0, 0xFF, 0x87,
      0x68, 0x5F, 0xA4, 0xE9, 0x58, 0x9A, 0x29, 0x69, 0x9A, 0xA9, 0x69, 0x52, 0xA3, 0xFE, 0xEF, 0xF3,
      0x02, 0x00, 0x00, 0x00,
  };
  auto fnv = [](const std::vector<uint16_t>& v) {
    uint32_t h = 2166136261U;
    for (uint16_t p : v) { h = (h ^ (p & 0xFFU)) * 16777619U; h = (h ^ (p >> 8)) * 16777619U; }
    return h;
  };
  std::vector<uint16_t> src(40 * 4);
  for (uint32_t y = 0; y < 4; ++y)
    for (uint32_t x = 0; x < 40; ++x)
      src[y * 40 + x] = static_cast<uint16_t>(512U + ((x * 37U + y * 101U + ((x * y) % 13U) * 211U) * 29U) % 40000U);
  auto d1 = decode_s5rv_payload(10, kLl12V1, sizeof kLl12V1, 40, 4, 0);
  CHECK(d1.ok() && fnv(*d1) == 0xCF7FFA31U);
  bool exact = d1.ok();
  for (size_t i = 0; exact && i < src.size(); ++i) exact = (*d1)[i] == static_cast<uint16_t>(src[i] & 0xFFF0U);
  CHECK(exact);
  auto d2 = decode_s5rv_payload(12, kStdV1, sizeof kStdV1, 40, 4, 0);
  CHECK(d2.ok() && fnv(*d2) == 0xDE4EF68CU);
}

void test_s5raw2_lj92_vdng() {
  TempDir td;
  constexpr uint32_t W = 128, H = 96;
  const size_t N = static_cast<size_t>(W) * H;
  std::vector<uint16_t> raw16(N);
  uint32_t rng = 0xCAFEBABEU;
  for (uint32_t y = 0; y < H; ++y) {
    for (uint32_t x = 0; x < W; ++x) {
      rng = rng * 1664525U + 1013904223U;
      uint32_t v = 512U + ((x * 380U + y * 240U) % 58000U);
      int32_t n = static_cast<int32_t>((rng >> 24) & 31U) - 16;
      raw16[y * W + x] = static_cast<uint16_t>(std::clamp<int32_t>(static_cast<int32_t>(v) + n, 0, 65535));
    }
  }

  // 1) LJ92 Lossless JPEG round-trip across 8, 10, 12, and 16 bits (incl. 16-bit -32768 edge!)
  for (uint8_t prec : {uint8_t(8), uint8_t(10), uint8_t(12), uint8_t(16)}) {
    std::vector<uint16_t> src(N);
    uint32_t sh = 16U - prec;
    for (size_t i = 0; i < N; ++i) src[i] = static_cast<uint16_t>(raw16[i] >> sh);
    if (prec == 16) {
      src[0] = 0;
      src[2] = 32768;  // exercises diff == -32768 category 16!
      src[4] = 65535;
    }
    auto enc = lj92_encode_bayer(src.data(), W, H, prec);
    CHECK(enc.ok() && !enc->empty());
    uint8_t got_prec = 0;
    auto dec = lj92_decode_bayer(enc->data(), enc->size(), W, H, &got_prec);
    CHECK(dec.ok() && got_prec == prec && *dec == src);
  }

  // 2) CinemaDNG LJ92 (TIFF Compression = 7) writer: verify tags & compression ratio
  fs::path lj12_path = td.p / "test_lj12.dng";
  fs::path u12_path  = td.p / "test_u12.dng";
  CHECK(write_cinemadng_lj92(lj12_path, raw16.data(), W, H, 512, 0, 24, 1, 12).ok());
  {
    DngFrameParams fp;
    fp.width = W; fp.height = H; fp.dng_bits = 12; fp.dng_lj92 = false;
    auto u12 = build_cinemadng_frame(fp, raw16.data());
    CHECK(u12.ok() && u12->size() == cinemadng_uncompressed_size(fp));
    std::ofstream fo(u12_path, std::ios::binary);
    fo.write(reinterpret_cast<const char*>(u12->data()), static_cast<std::streamsize>(u12->size()));
  }
  CHECK(fs::file_size(lj12_path) < fs::file_size(u12_path));
  {
    std::string d = read_file(lj12_path);
    auto u16at = [&](size_t o) -> uint16_t {
      return static_cast<uint16_t>(static_cast<uint8_t>(d[o]) | (static_cast<uint8_t>(d[o + 1]) << 8));
    };
    auto u32at = [&](size_t o) -> uint32_t {
      return static_cast<uint32_t>(static_cast<uint8_t>(d[o])) |
             (static_cast<uint32_t>(static_cast<uint8_t>(d[o + 1])) << 8) |
             (static_cast<uint32_t>(static_cast<uint8_t>(d[o + 2])) << 16) |
             (static_cast<uint32_t>(static_cast<uint8_t>(d[o + 3])) << 24);
    };
    uint32_t ifd = u32at(4);
    uint16_t nt = u16at(ifd);
    uint16_t comp = 0, bps = 0;
    for (uint16_t t = 0; t < nt; ++t) {
      uint16_t tag = u16at(ifd + 2 + t * 12);
      if (tag == 258) bps  = u16at(ifd + 2 + t * 12 + 8);
      if (tag == 259) comp = u16at(ifd + 2 + t * 12 + 8);
    }
    CHECK(bps == 12 && comp == 7);
  }

  // 3) S5RAW 2 codecs (LOSSLESS10, S5R2_LL12, S5R2_HQ/STD/CMP/V30) via Studio decoder
  s5r2_codec_init();
  std::vector<uint8_t> enc_buf(s5r2_codec_bound(S5RV_CODEC_S5R2_LL12, W, H));
  {
    size_t n10 = s5r2_encode_rows(S5RV_CODEC_LOSSLESS10, 0, raw16.data(), W, 0, H, W * 2, enc_buf.data(), enc_buf.size(), nullptr, false);
    CHECK(n10 > 0);
    auto d10 = decode_s5rv_payload(9, enc_buf.data(), n10, W, H, 0);
    CHECK(d10.ok() && d10->size() == N);
    bool exact10 = d10.ok();
    for (size_t i = 0; exact10 && i < N; ++i)
      if ((*d10)[i] != static_cast<uint16_t>((raw16[i] >> 6) << 6)) exact10 = false;
    CHECK(exact10);

    size_t n12 = s5r2_encode_rows(S5RV_CODEC_S5R2_LL12, 0, raw16.data(), W, 0, H, W * 2, enc_buf.data(), enc_buf.size(), nullptr, false);
    auto d12 = decode_s5rv_payload(10, enc_buf.data(), n12, W, H, 0);
    CHECK(d12.ok() && d12->size() == N);
    bool exact12 = d12.ok();
    for (size_t i = 0; exact12 && i < N; ++i)
      if ((*d12)[i] != static_cast<uint16_t>((raw16[i] >> 4) << 4)) exact12 = false;
    CHECK(exact12);

    size_t prev_sz = n12;
    for (uint8_t cid : {uint8_t(11), uint8_t(12), uint8_t(13), uint8_t(14)}) {
      size_t nl = s5r2_encode_rows(static_cast<s5rv_codec_t>(cid), 0, raw16.data(), W, 0, H, W * 2, enc_buf.data(), enc_buf.size(), nullptr, false);
      auto dl = decode_s5rv_payload(cid, enc_buf.data(), nl, W, H, 0);
      CHECK(nl > 0 && dl.ok() && dl->size() == N && nl <= prev_sz);
      prev_sz = nl;
    }

    // Long Rice codes: a block whose whole residual sits in one sample can have a unary run
    // of 33 zeros, more than one decoder refill guarantees (RAW118 frame 183). Mixed with
    // noise blocks every bit alignment occurs; LL12 is exact, so it must round-trip.
    {
      const uint32_t LW = 512, LH = 256;
      std::vector<uint16_t> lr(size_t(LW) * LH);
      uint32_t rs = 12345;
      auto rnd = [&] { rs = rs * 1103515245u + 12345u; return (rs >> 16) & 0x7FFF; };
      for (uint32_t y = 0; y < LH; ++y) {
        int32_t c[2] = {600, 600};
        for (uint32_t x = 0; x < LW; x += 16) {
          const bool step = rnd() % 3 != 0;
          const uint32_t at = x + 2 * (rnd() % 8);
          for (uint32_t i = x; i < x + 16; ++i) {
            int32_t& ch = c[i & 1];
            if (step) {
              if (i == at) ch += (rnd() & 1) ? 17 : -17;  // -17: z = 33 at k = 0, a 33-zero run
            } else {
              ch += int32_t(rnd() % 7) - 3;
            }
            ch = std::clamp(ch, 300, 3800);
            lr[size_t(y) * LW + i] = uint16_t(ch << 4);
          }
        }
      }
      std::vector<uint8_t> lbuf(s5r2_codec_bound(S5RV_CODEC_S5R2_LL12, LW, LH));
      size_t ln = s5r2_encode_rows(S5RV_CODEC_S5R2_LL12, 0, lr.data(), LW, 0, LH, LW * 2, lbuf.data(), lbuf.size(), nullptr, false);
      auto ld = decode_s5rv_payload(10, lbuf.data(), ln, LW, LH, 0);
      CHECK(ln > 0 && ld.ok());
      CHECK(ld.ok() && *ld == lr);
    }

    // Noise model v3: a frame at its own k (AUTO) reports it, decodes to its bins' middles,
    // de-bands inside its bins, and gives every frame the same uncompressed DNG size.
    std::vector<uint16_t> enc3(S5R2_V3_LUT_SIZE), rec3(S5R2_V3_MAX_CODES), lo3(S5R2_V3_MAX_CODES);
    for (uint16_t k : {uint16_t(1250), uint16_t(2800), uint16_t(4000), uint16_t(5000), uint16_t(6000)}) {
      size_t nl = s5r2_encode_rows(S5RV_CODEC_S5R2_STD, k, raw16.data(), W, 0, H, W * 2, enc_buf.data(), enc_buf.size(), nullptr, false);
      uint32_t curve = 0;
      auto dl = decode_s5rv_payload(12, enc_buf.data(), nl, W, H, 0, &curve);
      CHECK(dl.ok() && curve == (12U | (uint32_t(k) << 8) | kS5rvCurveV3));
      const uint32_t nc = s5r2_build_v3_lut(k, enc3.data(), rec3.data(), lo3.data(), nullptr);
      bool mid_ok = dl.ok() && nc > 100;
      for (size_t i = 0; mid_ok && i < N; ++i) mid_ok = (*dl)[i] == rec3[enc3[s5r2_v3_index(raw16[i])]];
      CHECK(mid_ok);
      CHECK(s5rv_white_level(curve) == rec3[enc3[s5r2_v3_index(3999U << 4)]]);
      if (dl.ok()) {
        std::vector<uint16_t> db = *dl;
        s5rv_deband(db.data(), curve, W, H);
        bool inside = true;
        for (size_t i = 0; inside && i < N; ++i) inside = enc3[s5r2_v3_index(db[i])] == enc3[s5r2_v3_index((*dl)[i])];
        CHECK(inside);
        if (k == 2800) {
          // A gentle, noise-free ramp in the shadows shows 2.8 sigma steps, and de-band smooths them.
          std::vector<uint16_t> ramp(N);
          for (uint32_t y = 0; y < H; ++y)
            for (uint32_t x = 0; x < W; ++x) ramp[y * W + x] = static_cast<uint16_t>(600U + x * 3U);
          size_t nr = s5r2_encode_rows(S5RV_CODEC_S5R2_STD, k, ramp.data(), W, 0, H, W * 2, enc_buf.data(), enc_buf.size(), nullptr, false);
          uint32_t rc = 0;
          auto dr = decode_s5rv_payload(12, enc_buf.data(), nr, W, H, 0, &rc);
          CHECK(dr.ok());
          if (dr.ok()) {
            std::vector<uint16_t> sm = *dr;
            s5rv_deband(sm.data(), rc, W, H);
            bool in_bins = true;
            for (size_t i = 0; in_bins && i < N; ++i) in_bins = enc3[s5r2_v3_index(sm[i])] == enc3[s5r2_v3_index((*dr)[i])];
            CHECK(sm != *dr && in_bins);
          }
        }
        DngFrameParams fp;
        fp.width = W; fp.height = H; fp.dng_bits = 12; fp.codec_id = curve; fp.debanded = true;
        auto u12 = build_cinemadng_frame(fp, db.data());
        DngFrameParams fp0 = fp;
        fp0.codec_id = 12;  // Virtual DNG sizes a frame before decoding it, from the codec alone
        CHECK(u12.ok() && u12->size() == cinemadng_uncompressed_size(fp0));
      }
    }

    // ISO noise models: Lightbulb's ISO setting picks sigma^2 = 25 + ISO/4000 * (v - 512); every
    // slice names it, decodes to that model's bins, and Studio keys bins, white level, export
    // depth and the clip's ISO by it.
    {
      CHECK(s5r2_iso_model_of(640) == 12 && s5r2_iso_of_model(12) == 640);
      CHECK(s5r2_iso_model_of(4000) == 20 && s5r2_iso_of_model(20) == 4000);
      CHECK(s5r2_iso_model_of(700) == 12 && s5r2_iso_model_of(0) == 0 && s5r2_iso_of_model(0) == 0);
      CHECK(s5r2_iso_model_of(1000000U) == S5R2_ISO_STEPS && s5r2_iso_of_model(S5R2_ISO_STEPS + 1) == 0);
      std::vector<uint16_t> e(S5R2_V3_LUT_SIZE), r(S5R2_V3_MAX_CODES), l(S5R2_V3_MAX_CODES);
      // Every model's codes fit, even ISO 50 at k 0.5 (its step widens until they do), and the
      // last code reaches the top of the range.
      bool fit = true;
      for (uint32_t m = 0; m <= S5R2_ISO_STEPS; ++m) {
        uint8_t cb = 0;
        uint32_t n = s5r2_build_model_lut(static_cast<uint8_t>(m), 500, e.data(), r.data(), l.data(), &cb);
        fit = fit && n >= 2 && n <= S5R2_V3_MAX_CODES && cb <= 12 && e[S5R2_V3_LUT_SIZE - 1] == n - 1;
      }
      CHECK(fit);
      // Bins are k x the model's sigma wide (ISO 640 and 4000 at k 1.25, 20000 above black).
      for (uint8_t m : {uint8_t(12), uint8_t(20)}) {
        (void)s5r2_build_model_lut(m, 1250, e.data(), r.data(), l.data(), nullptr);
        uint32_t c = e[s5r2_v3_index(20512U)];
        double width = static_cast<double>(l[c + 1] - l[c]);
        double sigma = std::sqrt(25.0 + 20000.0 * s5r2_iso_of_model(m) / 4000.0);
        CHECK(std::abs(width - 1.25 * sigma) <= 5.0);
      }

      s5r2_set_encode_noise_model(12);
      CHECK(s5r2_encode_noise_model() == 12);
      size_t ni = s5r2_encode_rows(S5RV_CODEC_S5R2_STD, 1250, raw16.data(), W, 0, H, W * 2, enc_buf.data(), enc_buf.size(), nullptr, false);
      std::vector<uint8_t> iso_frame(enc_buf.begin(), enc_buf.begin() + static_cast<std::ptrdiff_t>(ni));
      s5r2_set_encode_noise_model(0);  // the decoder must not depend on the encoder's tables
      std::vector<s5r2_slice_info_t> sl(128);
      int ns = s5r2_index_slices(iso_frame.data(), iso_frame.size(), H, sl.data(), sl.size());
      bool named = ns > 0;
      for (int i = 0; named && i < ns; ++i)
        named = (sl[i].hdr.flags & S5R2_SLICE_FLAG_NOISE_ISO) && !(sl[i].hdr.flags & S5R2_SLICE_FLAG_NOISE_V3) &&
                sl[i].noise_model == 12 && sl[i].hdr.k_x1000 == 1250;
      CHECK(named);
      const uint32_t want_curve = 12U | (1250U << 8) | kS5rvCurveV3 | (12U << kS5rvCurveModelShift);
      (void)s5r2_build_model_lut(12, 1250, e.data(), r.data(), l.data(), nullptr);
      auto exact = [&](const std::vector<uint8_t>& f, uint32_t want, const std::vector<uint16_t>& ee,
                       const std::vector<uint16_t>& rr) {
        uint32_t curve = 0;
        auto d = decode_s5rv_payload(12, f.data(), f.size(), W, H, 0, &curve);
        bool ok = d.ok() && curve == want;
        for (size_t i = 0; ok && i < N; ++i) ok = (*d)[i] == rr[ee[s5r2_v3_index(raw16[i])]];
        return ok;
      };
      CHECK(exact(iso_frame, want_curve, e, r));
      CHECK(s5rv_curve_noise_model(want_curve) == 12);
      CHECK(s5rv_white_level(want_curve) == r[e[s5r2_v3_index(3999U << 4)]]);
      // A model v3 frame between two ISO frames decodes with its own bins (per-thread table cache).
      size_t n3 = s5r2_encode_rows(S5RV_CODEC_S5R2_STD, 1250, raw16.data(), W, 0, H, W * 2, enc_buf.data(), enc_buf.size(), nullptr, false);
      std::vector<uint8_t> v3_frame(enc_buf.begin(), enc_buf.begin() + static_cast<std::ptrdiff_t>(n3));
      std::vector<uint16_t> e3(S5R2_V3_LUT_SIZE), r3(S5R2_V3_MAX_CODES);
      (void)s5r2_build_v3_lut(1250, e3.data(), r3.data(), nullptr, nullptr);
      CHECK(exact(v3_frame, 12U | (1250U << 8) | kS5rvCurveV3, e3, r3));
      CHECK(exact(iso_frame, want_curve, e, r));
      CHECK(v3_frame.size() + static_cast<size_t>(ns) * S5R2_SLICE_EXT_BYTES != iso_frame.size());  // other bins
      // De-band keeps every pixel inside its ISO-model bin.
      uint32_t ic = 0;
      auto di = decode_s5rv_payload(12, iso_frame.data(), iso_frame.size(), W, H, 0, &ic);
      if (di.ok()) {
        std::vector<uint16_t> db = *di;
        s5rv_deband(db.data(), ic, W, H);
        bool inside = true;
        for (size_t i = 0; inside && i < N; ++i) inside = e[s5r2_v3_index(db[i])] == e[s5r2_v3_index((*di)[i])];
        CHECK(inside);
        // The export depth has the same table size for every model (Virtual DNG sizes from the codec).
        for (uint8_t bits : {uint8_t(12), uint8_t(10)}) {
          DngFrameParams fp;
          fp.width = W; fp.height = H; fp.dng_bits = bits; fp.dng_lj92 = false; fp.codec_id = ic; fp.debanded = true;
          if (bits == 10) fp.dng_lj92 = true;
          auto dng = build_cinemadng_frame(fp, db.data());
          CHECK(dng.ok());
          if (bits == 12) {
            DngFrameParams fp0 = fp;
            fp0.codec_id = 12;
            CHECK(dng.ok() && dng->size() == cinemadng_uncompressed_size(fp0));
          }
        }
      }
      // A slice naming no model, or one past the series, is refused.
      std::vector<uint8_t> bad = iso_frame;
      bad[16] = 0;
      CHECK(!decode_s5rv_payload(12, bad.data(), bad.size(), W, H).ok());
      bad[16] = static_cast<uint8_t>(S5R2_ISO_STEPS + 1);
      CHECK(!decode_s5rv_payload(12, bad.data(), bad.size(), W, H).ok());

      // A clip of ISO frames: inspection reports ISO 640, and Virtual DNG writes it (EXIF and
      // TIFF/EP) with a file size that matches what it serves.
      auto pu16 = [](std::vector<uint8_t>& b, uint16_t v) { b.push_back(uint8_t(v & 0xFF)); b.push_back(uint8_t(v >> 8)); };
      auto pu32 = [](std::vector<uint8_t>& b, uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back(uint8_t(v >> (8 * i))); };
      auto pu64 = [](std::vector<uint8_t>& b, uint64_t v) { for (int i = 0; i < 8; ++i) b.push_back(uint8_t(v >> (8 * i))); };
      auto crc = [](const uint8_t* p, size_t len) {
        uint32_t c = 0xFFFFFFFFU;
        for (size_t i = 0; i < len; ++i) { c ^= p[i]; for (int b = 0; b < 8; ++b) c = (c >> 1) ^ (0xEDB88320U & -(c & 1U)); }
        return ~c;
      };
      std::vector<uint8_t> bin;
      pu32(bin, 0x56523553U); pu16(bin, 1); pu16(bin, 64);
      pu32(bin, W); pu32(bin, H); pu16(bin, 16); pu16(bin, 512);
      bin.push_back(0); bin.push_back(12); bin.push_back(0); bin.push_back(0);  // codec 12 = S5R2_STD
      pu32(bin, 24000000U); pu32(bin, 0x300U); pu32(bin, 0x200U); pu32(bin, 0U);
      pu64(bin, 100000ULL); pu32(bin, 24); pu32(bin, 1); pu32(bin, 2400U);
      pu32(bin, crc(bin.data(), 60));
      for (uint32_t fi = 0; fi < 2; ++fi) {
        std::vector<uint8_t> fh;
        pu32(fh, 0x52463553U); pu32(fh, fi); pu64(fh, 100000ULL + fi * 1000000ULL);
        pu32(fh, static_cast<uint32_t>(iso_frame.size())); pu32(fh, 0);
        pu16(fh, 500); pu16(fh, 0);
        pu32(fh, crc(fh.data(), 28));
        bin.insert(bin.end(), fh.begin(), fh.end());
        bin.insert(bin.end(), iso_frame.begin(), iso_frame.end());
      }
      fs::path idir = td.p / "isocard" / "DATA";
      fs::create_directories(idir);
      {
        std::ofstream fo(idir / "RAW098.BIN", std::ios::binary);
        fo.write(reinterpret_cast<const char*>(bin.data()), static_cast<std::streamsize>(bin.size()));
      }
      auto idet = inspect_s5rv_clip_detailed(idir / "RAW098.BIN");
      CHECK(idet.ok() && idet->iso == 640 && idet->frames.size() == 2);
      VirtualDngFs ivfs;
      VirtualDngOptions ivo;
      ivo.dng_bits = 12; ivo.dng_lj92 = false;
      CHECK(ivfs.open(td.p / "isocard", ivo).ok());
      auto ist = ivfs.stat("/RAW098/RAW098_000000.dng");
      std::vector<uint8_t> idng(ist.exists ? ist.size : 0);
      size_t igot = 0;
      while (igot < idng.size()) {
        int rr = ivfs.read("/RAW098/RAW098_000000.dng", igot, idng.data() + igot, idng.size() - igot);
        if (rr <= 0) break;
        igot += static_cast<size_t>(rr);
      }
      CHECK(ist.exists && igot == idng.size() && igot > 0);
      uint16_t iso_tag = 0;
      if (igot > 8) {
        auto g16 = [&](size_t o) { return static_cast<uint16_t>(idng[o] | (idng[o + 1] << 8)); };
        uint32_t ifd = idng[4] | (idng[5] << 8) | (idng[6] << 16) | (uint32_t(idng[7]) << 24);
        uint16_t nt = g16(ifd);
        for (uint16_t t = 0; t < nt; ++t)
          if (g16(ifd + 2 + t * 12) == 34855) iso_tag = g16(ifd + 2 + t * 12 + 8);
      }
      CHECK(iso_tag == 640);
    }
  }

  // 4) VirtualDngFs end-to-end on a LOSSLESS10 S5RV .BIN clip (both uncompressed O(1) and LJ92 modes!)
  {
    auto push_u16 = [](std::vector<uint8_t>& b, uint16_t v) {
      b.push_back(uint8_t(v & 0xFF)); b.push_back(uint8_t(v >> 8));
    };
    auto push_u32 = [](std::vector<uint8_t>& b, uint32_t v) {
      for (int i = 0; i < 4; ++i) b.push_back(uint8_t(v >> (8 * i)));
    };
    auto push_u64 = [](std::vector<uint8_t>& b, uint64_t v) {
      for (int i = 0; i < 8; ++i) b.push_back(uint8_t(v >> (8 * i)));
    };
    auto crc32_local = [](const uint8_t* p, size_t l) -> uint32_t {
      uint32_t c = 0xFFFFFFFFU;
      for (size_t i = 0; i < l; ++i) {
        c ^= p[i];
        for (int b = 0; b < 8; ++b) c = (c >> 1) ^ (0xEDB88320U & -(c & 1U));
      }
      return ~c;
    };

    size_t pay_len = s5r2_encode_rows(S5RV_CODEC_LOSSLESS10, 0, raw16.data(), W, 0, H, W * 2,
                                      enc_buf.data(), enc_buf.size(), nullptr, false);
    std::vector<uint8_t> bin;
    push_u32(bin, 0x56523553U); push_u16(bin, 1); push_u16(bin, 64);
    push_u32(bin, W); push_u32(bin, H); push_u16(bin, 16); push_u16(bin, 512);
    bin.push_back(0); bin.push_back(9); bin.push_back(0); bin.push_back(0);  // codec 9 = LOSSLESS10
    push_u32(bin, 24000000U); push_u32(bin, 0x300U); push_u32(bin, 0x200U); push_u32(bin, 4U);  // audio flag
    push_u64(bin, 100000ULL); push_u32(bin, 24); push_u32(bin, 1); push_u32(bin, 2400U);
    push_u32(bin, crc32_local(bin.data(), 60));

    // 2 video frames + 1 audio chunk
    for (uint32_t fi = 0; fi < 2; ++fi) {
      std::vector<uint8_t> fh;
      push_u32(fh, 0x52463553U); push_u32(fh, fi); push_u64(fh, 100000ULL + fi * 1000000ULL);
      push_u32(fh, static_cast<uint32_t>(pay_len)); push_u32(fh, 0);
      push_u16(fh, 500); push_u16(fh, 0);
      push_u32(fh, crc32_local(fh.data(), 28));
      bin.insert(bin.end(), fh.begin(), fh.end());
      bin.insert(bin.end(), enc_buf.begin(), enc_buf.begin() + static_cast<std::ptrdiff_t>(pay_len));
    }
    std::vector<uint8_t> ah;
    push_u32(ah, 0x55413553U); push_u32(ah, 0); push_u64(ah, 100000ULL);
    push_u32(ah, 4096U); push_u32(ah, 0U); push_u16(ah, 1024U); push_u16(ah, 0U);
    push_u32(ah, crc32_local(ah.data(), 28));
    bin.insert(bin.end(), ah.begin(), ah.end());
    bin.insert(bin.end(), 4096U, 0x11);

    fs::path vsrc = td.p / "card" / "DATA";
    fs::create_directories(vsrc);
    {
      std::ofstream fo(vsrc / "RAW099.BIN", std::ios::binary);
      fo.write(reinterpret_cast<const char*>(bin.data()), static_cast<std::streamsize>(bin.size()));
    }

    // Mode A: 12-bit uncompressed (O(1) stat)
    VirtualDngFs vfs;
    VirtualDngOptions vo;
    vo.dng_bits = 12; vo.dng_lj92 = false;
    CHECK(vfs.open(td.p / "card", vo).ok() && vfs.clip_count() == 1);
    auto root_ents = vfs.readdir("/");
    CHECK(root_ents.size() == 1 && root_ents[0] == "RAW099");
    auto st0 = vfs.stat("/RAW099/RAW099_000000.dng");
    CHECK(st0.exists && !st0.is_dir && st0.size > 0);
    // Partial chunked reads just like FUSE kernel does
    std::vector<uint8_t> full_dng(st0.size);
    size_t got = 0;
    while (got < full_dng.size()) {
      int r = vfs.read("/RAW099/RAW099_000000.dng", got, full_dng.data() + got, std::min<size_t>(4096, full_dng.size() - got));
      CHECK(r > 0);
      if (r <= 0) break;
      got += static_cast<size_t>(r);
    }
    CHECK(got == full_dng.size() && full_dng[0] == 'I' && full_dng[1] == 'I');
    // Broadcast WAV check (bext chunk present!)
    auto wst = vfs.stat("/RAW099/RAW099.wav");
    CHECK(wst.exists && wst.size > 650);
    std::vector<uint8_t> whdr(64);
    CHECK(vfs.read("/RAW099/RAW099.wav", 0, whdr.data(), whdr.size()) == 64);
    CHECK(std::memcmp(whdr.data(), "RIFF", 4) == 0 && std::memcmp(whdr.data() + 12, "bext", 4) == 0);

    // Mode B: 10-bit LJ92 compressed virtual DNG
    VirtualDngFs vfs_lj;
    VirtualDngOptions vo_lj;
    vo_lj.dng_bits = 10; vo_lj.dng_lj92 = true;
    CHECK(vfs_lj.open(td.p / "card", vo_lj).ok());
    auto st_lj = vfs_lj.stat("/RAW099/RAW099_000000.dng");
    CHECK(st_lj.exists && st_lj.size > 200 && st_lj.size < st0.size);

    // Mode C: anti-alias keeps the O(1) sizes (only the pixels change) and reads back whole
    for (auto strength : {kAntiAliasLight, kBayerLowPass}) {
      VirtualDngFs vfs_aa;
      VirtualDngOptions vo_aa;
      vo_aa.dng_bits = 12; vo_aa.dng_lj92 = false; vo_aa.antialias = strength;
      CHECK(vfs_aa.open(td.p / "card", vo_aa).ok());
      auto st_aa = vfs_aa.stat("/RAW099/RAW099_000000.dng");
      CHECK(st_aa.exists && st_aa.size == st0.size);
      std::vector<uint8_t> aa_dng(st_aa.size);
      size_t aa_got = 0;
      while (aa_got < aa_dng.size()) {
        int r = vfs_aa.read("/RAW099/RAW099_000000.dng", aa_got, aa_dng.data() + aa_got, aa_dng.size() - aa_got);
        if (r <= 0) break;
        aa_got += static_cast<size_t>(r);
      }
      CHECK(aa_got == aa_dng.size() && aa_dng[0] == 'I');
    }
  }
}

// A card driver left over from a pulled card (more drivers than mounts) is found; one with a
// mount of its own is not.
void test_stale_card_driver() {
#if defined(__linux__) && !defined(__ANDROID__)
  const std::string dev = "/dev/lb-test-card-" + std::to_string(::getpid());
  CHECK(lb::platform::stale_card_driver(dev, 0) == 0);
  // a process named mount.exfat with the device among its arguments, and no mount of it
  pid_t pid = ::fork();
  if (pid == 0) {
    ::setpgid(0, 0);
    ::execlp("sh", "mount.exfat", "-c", "sleep 20; :", dev.c_str(), static_cast<char*>(nullptr));
    ::_exit(127);
  }
  bool found = false;
  for (int i = 0; i < 50 && !found; ++i) {
    found = lb::platform::stale_card_driver(dev, 0) == pid;
    if (!found) ::usleep(20000);
  }
  CHECK(found);
  CHECK(lb::platform::stale_card_driver(dev, 3600) == 0);  // too young to call stale
  CHECK(lb::platform::stale_card_driver(dev + "x", 0) == 0);
  ::kill(-pid, SIGKILL);  // the fake driver and its sleep
  int st = 0;
  ::waitpid(pid, &st, 0);
  for (int i = 0; i < 50 && lb::platform::stale_card_driver(dev, 0) != 0; ++i) ::usleep(20000);
  CHECK(lb::platform::stale_card_driver(dev, 0) == 0);
#endif
}

// Anti-alias: false colour from detail above the Bayer limit goes, flat noise and clipped
// highlights stay as recorded, every CFA phase.
void test_antialias() {
  const uint32_t W = 256, H = 128;
  const uint16_t black = 512;
  std::mt19937 rng(7);
  auto noisy = [&](double v) {
    std::normal_distribution<double> nd(0.0, std::sqrt(36.0 + 0.45 * std::max(0.0, v - black)));
    return static_cast<uint16_t>(std::clamp(std::lround(v + nd(rng)), 0L, 65535L));
  };
  // grey (equal raw R, G, B) diagonal grating just under the full-resolution limit: a Bayer
  // sensor without a low-pass filter turns it into false colour
  auto grating = [&](uint8_t phase, std::vector<uint16_t>& px) {
    (void)phase;
    px.resize(static_cast<size_t>(W) * H);
    const double f = 0.40, ang = 0.35;
    for (uint32_t y = 0; y < H; ++y)
      for (uint32_t x = 0; x < W; ++x)
        px[static_cast<size_t>(y) * W + x] = noisy(black + 6000.0 +
            4000.0 * std::sin(2 * 3.14159265358979 * f * (x * std::cos(ang) + y * std::sin(ang))));
  };
  // bilinear demosaic false colour: mean |R - G| + |B - G| inside the frame
  auto false_colour = [&](const std::vector<uint16_t>& px, uint8_t phase) {
    const int ox = phase & 1, oy = (phase >> 1) & 1;
    auto v = [&](int x, int y) { return static_cast<double>(px[static_cast<size_t>(y) * W + x]) - black; };
    auto colour = [&](int x, int y) { int cx = (x + ox) & 1, cy = (y + oy) & 1; return cx == cy ? (cx ? 2 : 0) : 1; };
    double sum = 0; int n = 0;
    for (int y = 8; y < static_cast<int>(H) - 8; ++y)
      for (int x = 8; x < static_cast<int>(W) - 8; ++x) {
        double acc[3] = {0, 0, 0}, wsum[3] = {0, 0, 0};
        for (int dy = -1; dy <= 1; ++dy)
          for (int dx = -1; dx <= 1; ++dx) {
            const int c = colour(x + dx, y + dy);
            const double w = (dx ? 1 : 2) * (dy ? 1 : 2);
            acc[c] += w * v(x + dx, y + dy); wsum[c] += w;
          }
        const double r = acc[0] / wsum[0], g = acc[1] / wsum[1], b = acc[2] / wsum[2];
        sum += std::fabs(r - g) + std::fabs(b - g); ++n;
      }
    return sum / n;
  };
  for (uint8_t phase = 0; phase < 4; ++phase) {
    std::vector<uint16_t> px;
    grating(phase, px);
    const double before = false_colour(px, phase);
    auto light = px, strong = px;
    s5rv_antialias(light.data(), S5RV_CODEC_LOSSLESS10, W, H, black, phase, kAntiAliasLight, 2);
    s5rv_antialias(strong.data(), S5RV_CODEC_LOSSLESS10, W, H, black, phase, kAntiAliasStrong, 1);
    const double fl = false_colour(light, phase), fs = false_colour(strong, phase);
    std::printf("    anti-alias phase %u: false colour %.0f -> light %.0f, strong %.0f\n",
                static_cast<unsigned>(phase), before, fl, fs);
    CHECK(fl < 0.6 * before);
    CHECK(fs < fl);
  }
  {  // flat noise: as recorded
    std::vector<uint16_t> px(static_cast<size_t>(W) * H);
    for (auto& p : px) p = noisy(black + 3000.0);
    auto out = px;
    s5rv_antialias(out.data(), S5RV_CODEC_LOSSLESS10, W, H, black, 0, kAntiAliasStrong, 3);
    size_t changed = 0;
    for (size_t i = 0; i < px.size(); ++i) changed += out[i] != px[i];
    std::printf("    anti-alias flat noise: %.2f%% of pixels changed\n", 100.0 * changed / px.size());
    CHECK(changed < px.size() / 50);
  }
  {  // clipped highlights and their surroundings stay
    std::vector<uint16_t> px;
    grating(0, px);
    const uint16_t white = s5rv_white_level(S5RV_CODEC_LOSSLESS10);
    for (uint32_t y = 40; y < 60; ++y)
      for (uint32_t x = 100; x < 140; ++x) px[static_cast<size_t>(y) * W + x] = white;
    auto out = px;
    s5rv_antialias(out.data(), S5RV_CODEC_LOSSLESS10, W, H, black, 0, kAntiAliasStrong, 2);
    bool kept = true, changed_far = false;
    for (uint32_t y = 34; y < 66; ++y)
      for (uint32_t x = 94; x < 146; ++x) kept &= out[static_cast<size_t>(y) * W + x] == px[static_cast<size_t>(y) * W + x];
    for (uint32_t x = 0; x < 60; ++x) changed_far |= out[80 * W + x] != px[80 * W + x];
    CHECK(kept);
    CHECK(changed_far);
    bool in_range = true;
    for (size_t i = 0; i < out.size(); ++i) in_range &= out[i] <= white;
    CHECK(in_range);
  }
  {  // off and tiny frames are left alone
    std::vector<uint16_t> px;
    grating(0, px);
    auto out = px;
    s5rv_antialias(out.data(), S5RV_CODEC_LOSSLESS10, W, H, black, 0, kAntiAliasOff, 2);
    CHECK(out == px);
    CHECK(std::string(antialias_name(kAntiAliasLight)) == "light");
  }
}

void test_pdaf_row_correction() {
  const uint32_t W = 256, H = 192;
  const uint16_t blk = 512;
  std::vector<uint16_t> clean(W * H);
  for (uint32_t y = 0; y < H; ++y) {
    for (uint32_t x = 0; x < W; ++x) {
      // Smooth RGGB gradient (R=high, G=mid, B=lower)
      uint32_t base = blk + 2000 + y * 20 + x * 10;
      if ((y & 1U) == 0U && (x & 1U) == 0U) clean[y * W + x] = static_cast<uint16_t>(base + 1200);
      else if ((y & 1U) == 1U && (x & 1U) == 1U) clean[y * W + x] = static_cast<uint16_t>(base);
      else clean[y * W + x] = static_cast<uint16_t>(base + 600);
    }
  }
  // 1. Clean frame (like hardware-corrected SRO0): detector returns -1 and leaves every pixel identical.
  auto untouched = clean;
  CHECK(lb::s5rv_correct_pdaf_rows(untouched.data(), W, H, blk, 0) == -1);
  CHECK(untouched == clean);

  // 2. Synthetic IMX410 1x1 SEN frame with 2.4x Blue PDAF pixels on y % 12 == 5.
  auto pdaf = clean;
  for (uint32_t y = 5; y < H; y += 12) {
    for (uint32_t x = 1; x < W; x += 2) {
      uint32_t sig = pdaf[y * W + x] - blk;
      pdaf[y * W + x] = static_cast<uint16_t>(blk + (sig * 24U) / 10U);
    }
  }
  int phase = lb::s5rv_correct_pdaf_rows(pdaf.data(), W, H, blk, 0);
  CHECK(phase == 5);
  int max_err_b = 0;
  bool non_b_exact = true;
  for (uint32_t y = 0; y < H; ++y) {
    for (uint32_t x = 0; x < W; ++x) {
      if ((y % 12U) == 5U && (x & 1U) == 1U) {
        int e = std::abs(static_cast<int>(pdaf[y * W + x]) - static_cast<int>(clean[y * W + x]));
        if (e > max_err_b) max_err_b = e;
      } else if (pdaf[y * W + x] != clean[y * W + x]) {
        non_b_exact = false;
      }
    }
  }
  // Negative blue offset, explicit binned/oversampled exclusions and a
  // tagged full-width crop whose first PDAF site falls on the top edge.
  for (int tap : {0, 1, 3}) {
    std::vector<uint16_t> dark(W * H, blk + 150);
    for (unsigned y = 5; y < H; y += 12)
      for (unsigned x = 1; x < W; x += 2) dark[y * W + x] = blk + 120;
    CHECK(lb::s5rv_correct_pdaf_rows(dark.data(), W, H, blk, 0, tap << 4) == (tap ? -1 : 5));
    CHECK(dark[W * 5 + 1] == (tap ? blk + 120 : blk + 150));
  }
  std::vector<uint16_t> scope(5952 * 2496, blk + 12);
  for (int offset : {-4, 0, 8, 100}) {
    for (unsigned y = 1; y < 2496; y += 12)
      for (unsigned x = 1; x < 5952; x += 2) scope[y * 5952 + x] = blk + 12 + offset;
    CHECK(lb::s5rv_correct_pdaf_rows(scope.data(), 5952, 2496, blk, 0, 2U << 4) == 1);
    CHECK(scope[5953] == blk + 12 && scope[13 * 5952 + 1] == blk + 12);
  }
  CHECK(non_b_exact && max_err_b <= 1);
}

void test_hot_pixel_correction() {
  const uint32_t W = 256, H = 192;
  const uint16_t blk = 512;
  std::vector<uint16_t> clean(W * H);
  for (uint32_t y = 0; y < H; ++y) {
    for (uint32_t x = 0; x < W; ++x) {
      // Smooth gradient with a sharp horizontal step edge at y == 96
      uint32_t base = blk + (y < 96 ? 120U : 1800U) + x * 4U;
      clean[y * W + x] = static_cast<uint16_t>(base + (((y & 1U) == 0 && (x & 1U) == 0) ? 40U : 0U));
    }
  }
  // Real pinpoint optical highlight centered at (160, 48): lifts R AND its 4 adjacent G neighbors.
  clean[48 * W + 160] = 6000;
  clean[47 * W + 160] = 2400;
  clean[49 * W + 160] = 2400;
  clean[48 * W + 159] = 2400;
  clean[48 * W + 161] = 2400;

  // 1. Clean frame + optical highlight + sharp step edge must remain 100% untouched.
  auto untouched = clean;
  CHECK(lb::s5rv_correct_hot_pixels(untouched.data(), W, H, blk, 2U << 4, 2) == 0);
  CHECK(untouched == clean);

  // 2. Inject isolated hot pixels (R in shadow, Gr on midtone, R right on horizontal step edge) + 1 dead pixel.
  auto dirty = clean;
  const size_t hot_r  = 40 * W + 64;   // R hot pixel in shadow (+1400)
  const size_t hot_gr = 140 * W + 81;  // Gr hot pixel in midtone (+2400)
  const size_t hot_gb = 96 * W + 120;  // hot pixel on bright side of sharp horizontal step edge (+3500)
  const size_t dead_b = 151 * W + 191; // B dead pixel in midtone (dropped to black)
  dirty[hot_r]  = static_cast<uint16_t>(clean[hot_r] + 1400U);
  dirty[hot_gr] = static_cast<uint16_t>(clean[hot_gr] + 2400U);
  dirty[hot_gb] = static_cast<uint16_t>(clean[hot_gb] + 3500U);
  dirty[dead_b] = blk;

  // 3. SRO0 should repair obvious residual defects but preserve small differences.
  auto sro0 = dirty;
  CHECK(lb::s5rv_correct_hot_pixels(sro0.data(), W, H, blk, 1U << 4, 1) == 4);
  auto mild = clean;
  mild[hot_r] += 300;
  CHECK(lb::s5rv_correct_hot_pixels(mild.data(), W, H, blk, 1U << 4, 1) == 0);
  CHECK(mild[hot_r] == clean[hot_r] + 300);

  // 4. 1x1 SEN tap (tap == 2): single-threaded and 4-threaded produce identical, exact repairs
  // while leaving the optical highlight and all non-defective pixels untouched.
  auto fixed1 = dirty;
  auto fixed4 = dirty;
  size_t n1 = lb::s5rv_correct_hot_pixels(fixed1.data(), W, H, blk, 2U << 4, 1);
  size_t n4 = lb::s5rv_correct_hot_pixels(fixed4.data(), W, H, blk, 2U << 4, 4);
  CHECK(n1 == 4 && n4 == 4);
  CHECK(fixed1 == fixed4);
  CHECK(sro0 == fixed1);
  CHECK(fixed1[hot_r] == clean[hot_r]);
  CHECK(fixed1[hot_gr] == clean[hot_gr]);
  CHECK(std::abs(static_cast<int>(fixed1[hot_gb]) - static_cast<int>(clean[hot_gb])) <= 4);
  CHECK(fixed1[dead_b] == clean[dead_b]);
  CHECK(fixed1[48 * W + 160] == 6000);  // real pinpoint highlight preserved
}

void test_display_file_name() {
  CHECK(lb::display_file_name("82DF-5E33%3ADATA%2FRAW006.BIN") == "RAW006.BIN");
  CHECK(lb::display_file_name("primary%3ADownload%2FRAW001.BIN") == "RAW001.BIN");
  CHECK(lb::display_file_name("RAW002.BIN") == "RAW002.BIN");
  CHECK(lb::display_file_name("RAW%20003.BIN") == "RAW 003.BIN");
  CHECK(lb::display_file_name("RAW004%2") == "RAW004%2");
  CHECK(lb::display_file_name("50%") == "50%");
}

static void test_fast_raw_studio_offload() {
  using namespace lb;
  auto push_u16 = [](std::vector<uint8_t>& v, uint16_t x) {
    v.push_back(static_cast<uint8_t>(x & 0xFF));
    v.push_back(static_cast<uint8_t>(x >> 8));
  };
  auto push_u32 = [](std::vector<uint8_t>& v, uint32_t x) {
    for (int i = 0; i < 4; ++i) v.push_back(static_cast<uint8_t>((x >> (i * 8)) & 0xFF));
  };
  auto push_u64 = [](std::vector<uint8_t>& v, uint64_t x) {
    for (int i = 0; i < 8; ++i) v.push_back(static_cast<uint8_t>((x >> (i * 8)) & 0xFF));
  };
  auto crc32 = [](const uint8_t* p, size_t n) {
    uint32_t c = 0xFFFFFFFFU;
    for (size_t i = 0; i < n; ++i) {
      c ^= p[i];
      for (int b = 0; b < 8; ++b) c = (c >> 1) ^ (0xEDB88320U & -(c & 1U));
    }
    return ~c;
  };

  // 1) LOG7_RAW (15) & LOG6_RAW (16) decoding + malformed payload rejection
  {
    const uint32_t W = 20, H = 4;  // intentionally non-multiple-of-8 width
    const size_t rb7 = (W * 7U + 7U) / 8U;
    std::vector<uint8_t> p7(rb7 * H, 0);
    for (uint32_t y = 0; y < H; ++y) {
      uint8_t* row = p7.data() + y * rb7;
      for (uint32_t x = 0; x < W; ++x) {
        uint8_t code = static_cast<uint8_t>((x * 5U + y * 13U) & 0x7FU);
        uint32_t bit = x * 7U;
        uint32_t bi = bit >> 3, bo = bit & 7U;
        row[bi] |= static_cast<uint8_t>(code << bo);
        if (bo > 1U) row[bi + 1] |= static_cast<uint8_t>(code >> (8U - bo));
      }
    }
    auto d7 = decode_s5rv_payload(15, p7.data(), p7.size(), W, H);
    CHECK(d7.ok() && d7->size() == W * H);
    if (d7.ok()) {
      CHECK((*d7)[19] > (*d7)[0]);
      CHECK((*d7)[W + 19] > (*d7)[W]);
    }
    CHECK(!decode_s5rv_payload(15, p7.data(), p7.size() - 1, W, H).ok());

    const size_t rb6 = (W * 6U + 7U) / 8U;
    std::vector<uint8_t> p6(rb6 * H, 0);
    for (uint32_t y = 0; y < H; ++y) {
      uint8_t* row = p6.data() + y * rb6;
      for (uint32_t x = 0; x < W; ++x) {
        uint8_t code = static_cast<uint8_t>((x * 3U + y * 7U) & 0x3FU);
        uint32_t bit = x * 6U;
        uint32_t bi = bit >> 3, bo = bit & 7U;
        row[bi] |= static_cast<uint8_t>(code << bo);
        if (bo > 2U) row[bi + 1] |= static_cast<uint8_t>(code >> (8U - bo));
      }
    }
    auto d6 = decode_s5rv_payload(16, p6.data(), p6.size(), W, H);
    CHECK(d6.ok() && d6->size() == W * H);
    if (d6.ok()) {
      CHECK((*d6)[19] > (*d6)[0]);
    }
    CHECK(!decode_s5rv_payload(16, p6.data(), p6.size() - 1, W, H).ok());

    // LOG10_RAW (17): 10-bit PWL (4 px -> 5 B LE per row), 1:1 shadows on 0..255
    const size_t rb10 = (W * 10U + 7U) / 8U;
    std::vector<uint8_t> p10(rb10 * H, 0);
    for (uint32_t y = 0; y < H; ++y) {
      uint8_t* row = p10.data() + y * rb10;
      for (uint32_t x = 0; x < W; x += 4U) {
        uint64_t acc = 0;
        for (uint32_t i = 0; i < 4U; ++i) {
          uint32_t c = (y == 0) ? (x + i) : ((x + i) * 45U + y * 50U);
          if (c > 1007U) c = 1007U;
          acc |= (static_cast<uint64_t>(c) << (i * 10U));
        }
        uint8_t* dst = row + (x / 4U) * 5U;
        for (int b = 0; b < 5; ++b) dst[b] = static_cast<uint8_t>((acc >> (b * 8)) & 0xFFU);
      }
    }
    auto d10 = decode_s5rv_payload(17, p10.data(), p10.size(), W, H);
    CHECK(d10.ok() && d10->size() == W * H);
    if (d10.ok()) {
      // Row 0 encodes codes 0..19 -> must reconstruct 1:1 exact to (c << 4)!
      for (uint32_t x = 0; x < W; ++x) CHECK((*d10)[x] == static_cast<uint16_t>(x << 4));
      CHECK((*d10)[W + 19] > (*d10)[W]);
    }
    CHECK(!decode_s5rv_payload(17, p10.data(), p10.size() - 1, W, H).ok());
  }

  // 2) Full Studio offload pipeline for a synthetic SEN 1x1 LOG7_RAW clip with PDAF Blue rows + S5AU audio:
  //    inspect -> decode + auto PDAF repair -> deband -> 8-bit LOG DNG & 12-bit LJ92 DNG + synced WAV!
  {
    const uint32_t W = 256, H = 96;
    const size_t rb7 = (W * 7U) / 8U;
    std::vector<uint8_t> frame_pay(rb7 * H, 0);
    // Clean pixels at LOG7 code 60 (midtone), IMX410 PDAF Blue sites at y%12==5, x odd boosted to code 100
    for (uint32_t y = 0; y < H; ++y) {
      uint8_t* row = frame_pay.data() + y * rb7;
      for (uint32_t x = 0; x < W; x += 8U) {
        uint64_t acc = 0;
        for (uint32_t i = 0; i < 8U; ++i) {
          uint32_t c = ((y % 12U) == 5U && ((x + i) & 1U) == 1U) ? 100U : 60U;
          acc |= (static_cast<uint64_t>(c) << (i * 7U));
        }
        uint8_t* dst = row + (x / 8U) * 7U;
        for (int b = 0; b < 7; ++b) dst[b] = static_cast<uint8_t>((acc >> (b * 8)) & 0xFFU);
      }
    }

    std::vector<uint8_t> clip;
    push_u32(clip, 0x56523553U);  // "S5RV"
    push_u16(clip, 1);
    push_u16(clip, 64);
    push_u32(clip, W);
    push_u32(clip, H);
    push_u16(clip, 12);           // bits_in
    push_u16(clip, 512);          // black_level
    clip.push_back(0);            // RGGB
    clip.push_back(15);           // S5RV_CODEC_LOG7_RAW
    clip.push_back(0);            // STREAM
    clip.push_back(4);            // S5RV_CROP_5K_239
    push_u32(clip, 24000000U);    // cntvct_hz
    push_u32(clip, 0x200U);       // p2m_ctl
    push_u32(clip, 0x200U);       // p2m_ofs
    push_u32(clip, (1U << 2) | (2U << 4));  // AUDIO_CHUNKS | TAP_SEN_1X1
    push_u64(clip, 1000000ULL);   // start_ticks
    push_u32(clip, 24000U);       // fps_num
    push_u32(clip, 1001U);        // fps_den
    push_u32(clip, 2398U);        // sensor_meta
    push_u32(clip, crc32(clip.data(), 60));

    // Write 2 frames (23.976 fps -> 1,001,000 ticks) + 1 interleaved S5AU audio chunk
    for (uint32_t fi = 0; fi < 2U; ++fi) {
      std::vector<uint8_t> fh;
      push_u32(fh, 0x52463553U);
      push_u32(fh, fi);
      push_u64(fh, 1000000ULL + static_cast<uint64_t>(fi) * 1001000ULL);
      push_u32(fh, static_cast<uint32_t>(frame_pay.size()));
      push_u32(fh, 0U);
      push_u16(fh, 12000U);
      push_u16(fh, 0U);
      push_u32(fh, crc32(fh.data(), 28));
      clip.insert(clip.end(), fh.begin(), fh.end());
      clip.insert(clip.end(), frame_pay.begin(), frame_pay.end());

      if (fi == 0U) {
        std::vector<uint8_t> pcm(4096U * 4U, 0);
        for (size_t s = 0; s < 4096U; ++s) {
          int16_t v = static_cast<int16_t>((s & 63U) * 200 - 6400);
          pcm[s * 4 + 0] = static_cast<uint8_t>(v & 0xFF);
          pcm[s * 4 + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
          pcm[s * 4 + 2] = pcm[s * 4 + 0];
          pcm[s * 4 + 3] = pcm[s * 4 + 1];
        }
        std::vector<uint8_t> ah;
        push_u32(ah, 0x55413553U);
        push_u32(ah, 0U);
        push_u64(ah, 1000000ULL);
        push_u32(ah, static_cast<uint32_t>(pcm.size()));
        push_u32(ah, 0U);
        push_u16(ah, 1024U);
        push_u16(ah, 0U);
        push_u32(ah, crc32(ah.data(), 28));
        clip.insert(clip.end(), ah.begin(), ah.end());
        clip.insert(clip.end(), pcm.begin(), pcm.end());
      }
    }
    const uint64_t total_before_end = clip.size();
    std::vector<uint8_t> eh;
    push_u32(eh, 0x4E453553U);
    push_u32(eh, 2U);
    push_u64(eh, total_before_end);
    push_u64(eh, 3002000ULL);
    push_u32(eh, 0U);
    push_u32(eh, crc32(eh.data(), 28));
    clip.insert(clip.end(), eh.begin(), eh.end());

    fs::path tmp = fs::temp_directory_path() / "lb_fast_raw_test";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp, ec);
    fs::path cpath = tmp / "RAW777.BIN";
    {
      std::ofstream fo(cpath, std::ios::binary);
      fo.write(reinterpret_cast<const char*>(clip.data()), static_cast<std::streamsize>(clip.size()));
    }

    auto det = inspect_s5rv_clip_detailed(cpath);
    CHECK(det.ok());
    if (det.ok()) {
      CHECK(det->info.codec_id == 15 && det->info.codec_name == "LOG7_RAW");
      CHECK(det->info.tap_id == 2 && det->info.audio_in_clip && det->info.frame_count == 2);
      CHECK(det->info.has_footer && !det->info.truncated);

      uint32_t fcurve = 0;
      auto pix = decode_s5rv_frame_at(*det, 0, nullptr, &fcurve);
      CHECK(pix.ok() && pix->size() == W * H && fcurve == 15U);
      if (pix.ok()) {
        // PDAF row y=41 (41%12==5), x=41 (Blue) must have been interpolated cleanly to match clean Blue neighbor!
        CHECK((*pix)[41U * W + 41U] == (*pix)[39U * W + 41U]);
      }

      // Export 8-bit LOG + LinearizationTable DNG + synced WAV
      RawExportOptions o8;
      o8.dng_bits = 8; o8.dng_lj92 = false; o8.write_audio = true;
      o8.folder_name = "out_log8";
      auto e8 = export_s5rv_to_cinemadng(cpath, tmp, {}, o8);
      CHECK(e8.ok() && e8->frames_exported == 2 && e8->audio_copied && e8->audio_samples > 0);
      if (e8.ok()) {
        CHECK(fs::exists(e8->out_dir / "RAW777_000000.dng"));
        CHECK(fs::exists(e8->out_dir / "RAW777.wav"));
      }

      // Export 12-bit LJ92 CinemaDNG + deband + synced WAV
      RawExportOptions o12;
      o12.dng_bits = 12; o12.dng_lj92 = true; o12.deband = true; o12.write_audio = true;
      o12.folder_name = "out_lj92";
      auto e12 = export_s5rv_to_cinemadng(cpath, tmp, {}, o12);
      CHECK(e12.ok() && e12->frames_exported == 2 && e12->audio_copied);
      if (e12.ok()) {
        CHECK(fs::exists(e12->out_dir / "RAW777_000000.dng"));
      }
    }

    // 3) Full Studio offload for ARRI-style SEN 1x1 LOG10_RAW (17) clip with PDAF Blue rows:
    //    auto PDAF repair + 10-bit LJ92 exact LinearizationTable DNG + 12-bit LJ92 DNG!
    {
      const size_t rb10 = (W * 10U) / 8U;
      std::vector<uint8_t> pay10(rb10 * H, 0);
      for (uint32_t y = 0; y < H; ++y) {
        uint8_t* row = pay10.data() + y * rb10;
        for (uint32_t x = 0; x < W; x += 4U) {
          uint64_t acc = 0;
          for (uint32_t i = 0; i < 4U; ++i) {
            // Normal pixel at code 180 (inside 1:1 shadow zone!) or 520, PDAF Blue boosted to 900
            uint32_t c = ((y % 12U) == 5U && ((x + i) & 1U) == 1U) ? 900U : ((x + i) < 128U ? 180U : 520U);
            acc |= (static_cast<uint64_t>(c) << (i * 10U));
          }
          uint8_t* dst = row + (x / 4U) * 5U;
          for (int b = 0; b < 5; ++b) dst[b] = static_cast<uint8_t>((acc >> (b * 8)) & 0xFFU);
        }
      }
      std::vector<uint8_t> c10;
      push_u32(c10, 0x56523553U);
      push_u16(c10, 1); push_u16(c10, 64);
      push_u32(c10, W); push_u32(c10, H);
      push_u16(c10, 12); push_u16(c10, 512);
      c10.push_back(0); c10.push_back(17); c10.push_back(0); c10.push_back(6);  // LOG10_RAW, 4K_239
      push_u32(c10, 24000000U); push_u32(c10, 0x200U); push_u32(c10, 0x200U);
      push_u32(c10, (2U << 4));  // TAP_SEN_1X1
      push_u64(c10, 2000000ULL);
      push_u32(c10, 24000U); push_u32(c10, 1001U); push_u32(c10, 2398U);
      push_u32(c10, crc32(c10.data(), 60));
      std::vector<uint8_t> fh;
      push_u32(fh, 0x52463553U); push_u32(fh, 0U); push_u64(fh, 2000000ULL);
      push_u32(fh, static_cast<uint32_t>(pay10.size())); push_u32(fh, 0U);
      push_u16(fh, 12000U); push_u16(fh, 0U); push_u32(fh, crc32(fh.data(), 28));
      c10.insert(c10.end(), fh.begin(), fh.end());
      c10.insert(c10.end(), pay10.begin(), pay10.end());
      const uint64_t end_off = c10.size();
      std::vector<uint8_t> eh;
      push_u32(eh, 0x4E453553U); push_u32(eh, 1U); push_u64(eh, end_off);
      push_u64(eh, 3001000ULL); push_u32(eh, 0U); push_u32(eh, crc32(eh.data(), 28));
      c10.insert(c10.end(), eh.begin(), eh.end());

      fs::path p10 = tmp / "RAW778.BIN";
      {
        std::ofstream fo(p10, std::ios::binary);
        fo.write(reinterpret_cast<const char*>(c10.data()), static_cast<std::streamsize>(c10.size()));
      }
      auto det10 = inspect_s5rv_clip_detailed(p10);
      CHECK(det10.ok());
      if (det10.ok()) {
        CHECK(det10->info.codec_id == 17 && det10->info.codec_name == "LOG10_RAW");
        uint32_t fc10 = 0;
        auto px10 = decode_s5rv_frame_at(*det10, 0, nullptr, &fc10);
        CHECK(px10.ok() && px10->size() == W * H && fc10 == 17U);
        if (px10.ok()) {
          // 1:1 shadow value at code 180 -> exact 180 << 4; PDAF Blue at y=41,x=41 repaired!
          CHECK((*px10)[0] == static_cast<uint16_t>(180U << 4));
          CHECK((*px10)[41U * W + 41U] == (*px10)[39U * W + 41U]);
        }
        RawExportOptions o10;
        o10.dng_bits = 10; o10.dng_lj92 = true; o10.deband = false; o10.write_audio = false;
        o10.folder_name = "out_log10_lj92";
        auto e10 = export_s5rv_to_cinemadng(p10, tmp, {}, o10);
        CHECK(e10.ok() && e10->frames_exported == 1);
        if (e10.ok()) {
          CHECK(fs::exists(e10->out_dir / "RAW778_000000.dng"));
        }
      }
    }
    fs::remove_all(tmp, ec);
  }
}

// Encode a mosaic the way RCM does, for comparing the two decoders.
static std::vector<uint8_t> rcm_encode_test(const std::vector<uint16_t>& v, unsigned w, unsigned h,
                                            lb::rcm::Profile prof, int clip, uint64_t& bits) {
  const auto& codes = lb::rcm::codebook(prof);
  std::vector<uint8_t> out;
  bits = 0;
  auto put = [&](uint32_t word, unsigned n) {
    for (unsigned k = n; k-- > 0;) {
      if (bits % 8 == 0) out.push_back(0);
      if ((word >> k) & 1U) out.back() |= uint8_t(1U << (bits % 8));
      ++bits;
    }
  };
  for (unsigned y = 0; y < h; y += 2)
    for (unsigned x = 0; x < w; ++x)
      for (unsigned dy = 0; dy < 2; ++dy) {
        const size_t p = size_t(y + dy) * w + x;
        int pred = x >= 2 ? v[p - 2] : y ? v[p - size_t(2) * w] : 0;
        if (clip >= 0 && pred > clip) pred = clip;
        const int d = int(v[p]) - pred;
        const unsigned mag = unsigned(d < 0 ? -d : d);
        const unsigned cat = mag ? unsigned(std::bit_width(mag)) : 0U;
        put(codes[cat].word, codes[cat].length);
        put(d < 0 ? unsigned(d + (1 << cat) - 1) : unsigned(d), cat);
      }
  return out;
}

static void test_rcm_fast_decoder() {
  using lb::rcm::Profile;
  std::mt19937 rng(1234);
  const struct { Profile p; int clip; unsigned max; } cases[] = {
      {Profile::Bounded12, 4095, 4095}, {Profile::Bounded12, -1, 4095},
      {Profile::Bounded12High, 4095, 4095}, {Profile::Bounded12High, -1, 4095},
      {Profile::Video12, -1, 4095}, {Profile::Still14, -1, 16383}};
  unsigned compared = 0, errors = 0;
  bool same = true;
  for (const auto& c : cases) {
    constexpr unsigned w = 96, h = 24;
    std::vector<uint16_t> img(w * h);
    for (unsigned i = 0; i < img.size(); ++i)
      img[i] = uint16_t(i % 7 == 0 ? rng() % (c.max + 1) : (200 + (i % w) * 9 + rng() % 40) % (c.max + 1));
    uint64_t bits = 0;
    auto bytes = rcm_encode_test(img, w, h, c.p, c.clip, bits);
    for (unsigned trial = 0; trial < 300; ++trial) {
      auto b = bytes;
      uint64_t n = bits;
      if (trial % 3 == 1) b[rng() % b.size()] ^= uint8_t(1U << (rng() % 8));
      if (trial % 3 == 2) n -= rng() % 64;
      if (trial == 0) n = bits;
      std::vector<uint16_t> a(w * h, 7), r(w * h, 7);
      auto sa = lb::rcm::decode(b, n, c.p, a, w, w, h, c.clip);
      auto sr = lb::rcm::decode_reference(b, n, c.p, r, w, w, h, c.clip);
      if (sa.ok() != sr.ok() || (!sa.ok() && sa.error() != sr.error()) || (sa.ok() && a != r)) same = false;
      if (trial == 0 && (!sa.ok() || a != img)) same = false;
      errors += !sr.ok();
      ++compared;
    }
  }
  CHECK(same);
  CHECK(compared == 1800 && errors > 450);
}

static void test_rcm_scope_at(unsigned h) {
  constexpr unsigned w = 5952, split = 2992;
  s5rv_rcm_pair_t pair{2U*split*h, 2, 4, 4095, 2U*(w-split)*h+1, 4056, split, 0, S5RV_RCM_PAIR_MAGIC};
  std::vector<uint8_t> data(pair.skip + s5rv_rcm_span(pair.left_bits) + s5rv_rcm_span(pair.right_bits));
  // All deltas zero except +1 (011 in transmission order) on the first right pixel.
  data[pair.skip+s5rv_rcm_span(pair.left_bits)] = 6;
  auto decode_pair = [&]() {
    memcpy(data.data(), &pair, sizeof(pair));
    return decode_s5rv_payload(18, data.data(), data.size(), w, h, 0);
  };
  auto px = decode_pair();
  CHECK(px.ok());
  if (px.ok()) {
    CHECK((*px)[split-2] == 0 && (*px)[split] == 16 && (*px)[split+1] == 0);
    CHECK((*px)[w+split] == 0 && (*px)[(h-2)*w+w-2] == 16);
  }
  pair.split -= 1;
  CHECK(!decode_pair().ok());
  pair.split += 1;
  pair.right_bits--;
  CHECK(!decode_pair().ok());
  pair.right_bits++;
  data.pop_back();
  CHECK(!decode_pair().ok());
}

static void test_rcm_scope() {
  test_rcm_scope_at(2496);  // 2.39:1
  test_rcm_scope_at(3968);  // open gate
  std::vector<uint8_t> data(4096);
  s5rv_rcm_pair_t pair{2U*2992U*3348U, 2, 4, 4095, 2U*2960U*3348U, 4096, 2992, 0, S5RV_RCM_PAIR_MAGIC};
  memcpy(data.data(), &pair, sizeof(pair));
  CHECK(!decode_s5rv_payload(18, data.data(), data.size(), 5952, 3348, 0).ok());

  // Profile 3 (Bounded12High) two-stripe round-trip + detailed overflow diagnostic check.
  {
    constexpr unsigned w = 128, h = 64, split = 64;
    std::vector<uint16_t> left_img(split * h), right_img((w - split) * h);
    std::mt19937 rng(4242);
    for (auto& v : left_img) v = uint16_t(500 + (rng() % 180));
    for (auto& v : right_img) v = uint16_t(1200 + (rng() % 240));
    uint64_t lbits = 0, rbits = 0;
    auto lenc = rcm_encode_test(left_img, split, h, lb::rcm::Profile::Bounded12High, -1, lbits);
    auto renc = rcm_encode_test(right_img, w - split, h, lb::rcm::Profile::Bounded12High, -1, rbits);
    const size_t lspan = s5rv_rcm_span(uint32_t(lbits));
    const size_t rspan = s5rv_rcm_span(uint32_t(rbits));
    s5rv_rcm_pair_t p3{uint32_t(lbits), 3, 4, 4095, uint32_t(rbits), 4096, split, 0, S5RV_RCM_PAIR_MAGIC};
    std::vector<uint8_t> pay(p3.skip + lspan + rspan, 0);
    memcpy(pay.data(), &p3, sizeof(p3));
    memcpy(pay.data() + p3.skip, lenc.data(), lenc.size());
    memcpy(pay.data() + p3.skip + lspan, renc.data(), renc.size());
    auto px = decode_s5rv_payload(18, pay.data(), pay.size(), w, h, 0);
    CHECK(px.ok());
    if (px.ok()) {
      bool match = true;
      for (unsigned y = 0; y < h && match; ++y) {
        for (unsigned x = 0; x < split; ++x)
          if ((*px)[y * w + x] != uint16_t(left_img[y * split + x] << 4)) match = false;
        for (unsigned x = 0; x < w - split; ++x)
          if ((*px)[y * w + split + x] != uint16_t(right_img[y * (w - split) + x] << 4)) match = false;
      }
      CHECK(match);
    }
    // Force an overflow in the right stripe and verify rich diagnostics (stripe, p3, x=, y=, bit=).
    // In Bounded12High, cat=12 is {13, 4} (1101) followed by 12 bits of +4095 (all 1s) -> 0xBFFF?
    // Even simpler: flip a byte early in right stripe until decode fails with predictor overflow.
    bool saw_diag = false;
    for (size_t off = 0; off < 16 && !saw_diag; ++off) {
      auto bad = pay;
      bad[p3.skip + lspan + off] ^= 0xFFU;
      auto rbad = decode_s5rv_payload(18, bad.data(), bad.size(), w, h, 0);
      if (!rbad.ok() && rbad.error().find("RCM predictor overflow") != std::string::npos &&
          rbad.error().find("right stripe p3") != std::string::npos &&
          rbad.error().find("bit=") != std::string::npos) {
        saw_diag = true;
      }
    }
    CHECK(saw_diag);
  }
}

void test_hw_rcm_s5rv_decode_and_export() {
  using namespace lb;
  auto wr_u16 = [](std::vector<uint8_t>& b, uint16_t v) {
    b.push_back(uint8_t(v & 0xFFU)); b.push_back(uint8_t(v >> 8));
  };
  auto wr_u32 = [](std::vector<uint8_t>& b, uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(uint8_t((v >> (8 * i)) & 0xFFU));
  };
  auto wr_u64 = [](std::vector<uint8_t>& b, uint64_t v) {
    for (int i = 0; i < 8; ++i) b.push_back(uint8_t((v >> (8 * i)) & 0xFFU));
  };
  auto patch_crc = [](std::vector<uint8_t>& b, size_t start, size_t len) {
    uint32_t c = raw_crc32(b.data() + start, len);
    for (int i = 0; i < 4; ++i) b[start + len + i] = uint8_t((c >> (8 * i)) & 0xFFU);
  };
  auto encode_rcm = [](const std::vector<uint16_t>& px, uint32_t w, uint32_t h, bool is14, uint32_t& bits_out) {
    const auto& tbl = lb::rcm::codebook(is14 ? lb::rcm::Profile::Still14 : lb::rcm::Profile::Bounded12);
    const unsigned max_cat = is14 ? 14U : 12U;
    std::vector<uint8_t> out;
    uint64_t bitpos = 0;
    auto push_bit = [&](uint32_t bit) {
      size_t bi = size_t(bitpos >> 3);
      if (bi >= out.size()) out.resize(bi + 1, 0);
      if (bit) out[bi] |= uint8_t(1U << (bitpos & 7U));
      ++bitpos;
    };
    for (uint32_t y = 0; y < h; y += 2) {
      for (uint32_t x = 0; x < w; ++x) {
        for (uint32_t dy = 0; dy < 2; ++dy) {
          size_t p = size_t(y + dy) * w + x;
          int pred = x >= 2 ? px[p - 2] : y ? px[p - size_t(2) * w] : 0;
          int diff = int(px[p]) - pred;
          uint32_t ad = diff < 0 ? uint32_t(-diff) : uint32_t(diff);
          uint32_t cat = 0;
          while (ad >= (1U << cat) && cat < max_cat) ++cat;
          for (uint32_t i = 0; i < tbl[cat].length; ++i)
            push_bit((tbl[cat].word >> (tbl[cat].length - 1U - i)) & 1U);
          if (cat) {
            uint32_t enc = diff >= 0 ? uint32_t(diff) : uint32_t(diff + (1 << cat) - 1);
            for (uint32_t i = 0; i < cat; ++i)
              push_bit((enc >> (cat - 1U - i)) & 1U);
          }
        }
      }
    }
    bits_out = uint32_t(bitpos);
    return out;
  };

  const uint32_t w = 64, h = 32;
  fs::path tmp = fs::temp_directory_path() / "lb_hw_rcm_test";
  std::error_code ec;
  fs::remove_all(tmp, ec);
  fs::create_directories(tmp, ec);

  for (int mode = 0; mode < 2; ++mode) {
    const bool is14 = (mode == 1);
    const uint8_t codec_id = is14 ? 19 : 18;
    const uint16_t bits_in = is14 ? 14 : 12;
    const uint16_t clip = is14 ? 0x3FFF : 0x0FFF;
    const unsigned sh = is14 ? 2U : 4U;

    std::vector<uint8_t> file;
    wr_u32(file, 0x56523553U); wr_u16(file, 1); wr_u16(file, 64);
    wr_u32(file, w); wr_u32(file, h);
    wr_u16(file, bits_in); wr_u16(file, 0);
    file.push_back(0); file.push_back(codec_id); file.push_back(0); file.push_back(0);
    wr_u32(file, 24000000U); wr_u32(file, 0); wr_u32(file, 0);
    wr_u32(file, (1U << 4));  // S5RV_FLAG_TAP_SRO0_BIN
    wr_u64(file, 1000);
    wr_u32(file, 24000); wr_u32(file, 1001); wr_u32(file, 2398); wr_u32(file, 0);
    patch_crc(file, 0, 60);

    std::vector<std::vector<uint16_t>> refs(2, std::vector<uint16_t>(w * h));
    for (uint32_t f = 0; f < 2; ++f) {
      for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x) {
          uint32_t v = (f * 31U + y * (is14 ? 180U : 45U) + x * (is14 ? 120U : 30U) +
                        (((y & 1U) << 1) | (x & 1U)) * (is14 ? 200U : 50U)) & clip;
          refs[f][y * w + x] = uint16_t(v);
        }
      uint32_t bits = 0;
      auto bs = encode_rcm(refs[f], w, h, is14, bits);
      std::vector<uint8_t> payload;
      wr_u32(payload, bits);
      payload.push_back(is14 ? 1 : 0);
      payload.push_back(is14 ? 2 : 4);
      wr_u16(payload, clip);
      payload.insert(payload.end(), bs.begin(), bs.end());

      size_t fh_pos = file.size();
      wr_u32(file, 0x52463553U); wr_u32(file, f);
      wr_u64(file, 1000 + uint64_t(f) * 1001000ULL);
      wr_u32(file, uint32_t(payload.size()));
      wr_u32(file, 0);
      wr_u16(file, 24000); wr_u16(file, 0); wr_u32(file, 0);
      patch_crc(file, fh_pos, 28);
      file.insert(file.end(), payload.begin(), payload.end());
    }
    size_t eh_pos = file.size();
    wr_u32(file, 0x4E453553U); wr_u32(file, 2); wr_u64(file, eh_pos);
    wr_u64(file, 2002000); wr_u32(file, 0); wr_u32(file, 0);
    patch_crc(file, eh_pos, 28);

    fs::path cp = tmp / (is14 ? "RAW901.BIN" : "RAW900.BIN");
    {
      std::ofstream fo(cp, std::ios::binary | std::ios::trunc);
      fo.write(reinterpret_cast<const char*>(file.data()), std::streamsize(file.size()));
    }

    auto info = inspect_s5rv_clip(cp);
    CHECK(info.ok());
    if (!info.ok()) continue;
    CHECK(info->codec_id == codec_id);
    CHECK(info->bits_in == bits_in);
    CHECK(info->black_level == 0);
    CHECK(info->frame_count == 2);
    CHECK(info->codec_name == (is14 ? "HW_RCM14" : "HW_RCM12"));

    auto det = inspect_s5rv_clip_detailed(cp);
    CHECK(det.ok() && det->frames.size() == 2);
    auto rdr = RawFileReader::open(cp);
    CHECK(rdr.ok());
    if (det.ok() && rdr.ok()) {
      for (size_t f = 0; f < 2; ++f) {
        std::vector<uint8_t> pl(det->frames[f].payload_bytes);
        CHECK((*rdr)->read_at(det->frames[f].payload_offset, pl.data(), pl.size()));
        auto dec = decode_s5rv_payload(codec_id, pl.data(), pl.size(), w, h, info->file_flags);
        CHECK(dec.ok());
        if (dec.ok()) {
          bool exact = true;
          for (size_t i = 0; i < w * h; ++i)
            if ((*dec)[i] != uint16_t(refs[f][i] << sh)) { exact = false; break; }
          CHECK(exact);
        }
      }
    }

    RawExportOptions o16;
    o16.dng_bits = 16; o16.dng_lj92 = false; o16.deband = false; o16.write_audio = false;
    o16.folder_name = is14 ? "out_rcm14_16" : "out_rcm12_16";
    auto e16 = export_s5rv_to_cinemadng(cp, tmp, {}, o16);
    CHECK(e16.ok() && e16->frames_exported == 2);

    RawExportOptions o12;
    o12.dng_bits = 12; o12.dng_lj92 = true; o12.deband = false; o12.write_audio = false;
    o12.folder_name = is14 ? "out_rcm14_lj92" : "out_rcm12_lj92";
    auto e12 = export_s5rv_to_cinemadng(cp, tmp, {}, o12);
    CHECK(e12.ok() && e12->frames_exported == 2);
  }
  fs::remove_all(tmp, ec);
}

static void test_ram_dumper() {
  // 1. Params pack & status unpack roundtrip
  auto params = pack_ram_dump_params(0x10F800000ull, 0x11800000ull, 0x400000u, 0x40000000u, "A:\\", "ram");
  CHECK(params.size() == 64);
  CHECK(params[0] == 0x52 && params[1] == 0x44 && params[2] == 0x4D && params[3] == 0x50);
  CHECK(std::string(reinterpret_cast<const char*>(&params[32])) == "A:\\");
  CHECK(std::string(reinterpret_cast<const char*>(&params[48])) == "ram");

  std::vector<uint8_t> raw_st(64, 0);
  auto put32 = [](uint8_t* p, uint32_t v) {
    for (int i = 0; i < 4; ++i) p[i] = static_cast<uint8_t>((v >> (8 * i)) & 0xFFu);
  };
  auto put64 = [](uint8_t* p, uint64_t v) {
    for (int i = 0; i < 8; ++i) p[i] = static_cast<uint8_t>((v >> (8 * i)) & 0xFFu);
  };
  put32(&raw_st[0], 0x44444444u);
  put32(&raw_st[4], 0u);
  put64(&raw_st[8], 0x400000ull);
  put64(&raw_st[16], 0x10FD26000ull);
  put32(&raw_st[24], 1u);
  put32(&raw_st[28], 2u);
  put32(&raw_st[32], 3u);
  put32(&raw_st[36], 1u);
  put32(&raw_st[40], 0x12345678u);
  put32(&raw_st[44], 128u);
  auto ust = unpack_ram_dump_status(raw_st);
  CHECK(ust.ok() && ust->ok() && ust->bytes_written == 0x400000ull && ust->chunks_written == 1 &&
        ust->chunks_skipped == 2 && ust->hole_pages == 3 && ust->files_created == 1 && ust->last_fnv == 0x12345678u);

  auto no_sleep = [](std::chrono::milliseconds) {};

  // 2. Mock Service Mode USB pipe for S5 II (3.7) and S5 IIX (2.7)
  struct MockServiceState {
    std::map<uint64_t, uint16_t> mem16;
    std::vector<std::vector<uint8_t>> rx_queue;
    uint64_t handler_va = 0;
    uint32_t handler_stock = 0xAA0003E4u;
    uint32_t handler_branch = 0;
    uint64_t status_va = 0x11FC16FC0ull;
    uint32_t sim_status = 0;
    bool drop_trigger_reply = false;
    bool still_running = false;
    bool pacing_violation = false;
    int required_gap_ms = 0;
    int64_t clock_ms = 0, last_ms = -1000;
    uint64_t timeout_read = 0, timeout_write = 0;
    int timeouts_left = 0;
    int read_starts = 0, second_window = 0;
    int triggers = 0;
    int writes = 0;

    void set16(uint64_t va, uint16_t v) { mem16[va] = v; }
    void set32(uint64_t va, uint32_t v) {
      set16(va, static_cast<uint16_t>(v & 0xFFFFu));
      set16(va + 2, static_cast<uint16_t>(v >> 16));
    }
    void set64(uint64_t va, uint64_t v) {
      set32(va, static_cast<uint32_t>(v & 0xFFFFFFFFu));
      set32(va + 4, static_cast<uint32_t>(v >> 32));
    }
    uint32_t get32(uint64_t va) const {
      auto lo = mem16.count(va) ? mem16.at(va) : 0u;
      auto hi = mem16.count(va + 2) ? mem16.at(va + 2) : 0u;
      return static_cast<uint32_t>(lo) | (static_cast<uint32_t>(hi) << 16);
    }

    static std::shared_ptr<MockServiceState> make(DumpCamera cam) {
      auto s = std::make_shared<MockServiceState>();
      if (cam == DumpCamera::S5II) {
        s->set16(0x10F93601Cull, 0x0157u);
        s->set16(0x10F936008ull, 0x0374u);
        s->set16(0x10F936018ull, 0x2018u);
        s->set16(0x10F93601Aull, 0x0210u);
        s->handler_va = 0x11FCF02D0ull;
        s->handler_branch = 0x17FC984Cu;
        s->set32(0x11CF325D0ull, 0xD10943FFu);
        s->set32(0x11CF32A40ull, 0xD10983FFu);
        s->set32(0x11CF32750ull, 0xD108C3FFu);
        s->set64(0x115D48A38ull, 0x115D90000ull);
      } else {
        s->set16(0x10F93601Cull, 0x0160u);
        s->set16(0x10F936008ull, 0x0274u);
        s->set16(0x10F936018ull, 0x2019u);
        s->set16(0x10F93601Aull, 0x0210u);
        s->handler_va = 0x11FCEFD50ull;
        s->handler_branch = 0x17FC99ACu;
        s->set32(0x11CF35F90ull, 0xD10943FFu);
        s->set32(0x11CF36240ull, 0xD10983FFu);  // read and write share a prologue
        s->set32(0x11CF3638Cull, 0x52800140u);
        s->set32(0x11CF36400ull, 0xD10983FFu);
        s->set32(0x11CF3654Cull, 0x52800180u);
        s->set32(0x11CF36110ull, 0xD108C3FFu);
        s->set64(0x115D48B78ull, 0x115D90000ull);
      }
      s->set32(s->handler_va, s->handler_stock);
      s->set32(s->handler_va + 4, 0x39401001u);
      return s;
    }
  };
  struct MockServicePipe final : public UsbPipe {
    std::shared_ptr<MockServiceState> st;
    explicit MockServicePipe(std::shared_ptr<MockServiceState> s) : st(std::move(s)) {}

    Status control(uint16_t, int) override { return {}; }
    Status bulk_out(const std::vector<uint8_t>& data, int) override {
      if (data.size() < 16) return err("short frame");
      uint8_t op = data[3];
      if (st->clock_ms - st->last_ms < st->required_gap_ms) st->pacing_violation = true;
      st->last_ms = st->clock_ms;
      if (op == s5::OP_READ16) {
        uint32_t idx = uint32_t(data[4]) | (uint32_t(data[5]) << 8) | (uint32_t(data[6]) << 16) |
                       (uint32_t(data[7]) << 24);
        uint64_t va = s5::CACHE_BASE + uint64_t(idx) * 2ull;
        if (va == 0x11FC16400ull) ++st->read_starts;
        if (va == 0x11FC16800ull) ++st->second_window;
        if (va == st->timeout_read && st->timeouts_left > 0) {
          --st->timeouts_left;
          return err("timeout (simulated read)");
        }
        uint16_t v = st->mem16.count(va) ? st->mem16[va] : 0u;
        st->rx_queue.push_back({0x08});
        st->rx_queue.push_back(s5::build_frame(0x08, s5::OP_READ16_REPLY,
                                               {static_cast<uint8_t>(v & 0xFFu), static_cast<uint8_t>(v >> 8)}));
      } else if (op == s5::OP_WRITE16) {
        uint32_t idx = uint32_t(data[4]) | (uint32_t(data[5]) << 8) | (uint32_t(data[6]) << 16) |
                       (uint32_t(data[7]) << 24);
        uint16_t v = uint16_t(data[8]) | (uint16_t(data[9]) << 8);
        uint64_t va = s5::CACHE_BASE + uint64_t(idx) * 2ull;
        if (va == st->timeout_write && st->timeouts_left > 0) {
          --st->timeouts_left;
          return err("timeout (simulated write)");
        }
        st->mem16[va] = v;
        ++st->writes;
        st->rx_queue.push_back({0x08});
        st->rx_queue.push_back(s5::build_frame(0x08, s5::OP_WRITE16_REPLY, {0x00, 0x00}));
      } else if (op == 0x66) {
        ++st->triggers;
        if (st->get32(st->handler_va) == st->handler_branch) {
          st->set32(st->handler_va, st->handler_stock);
          st->set32(st->status_va + 0, st->still_running ? 0x52554E31u : 0x44444444u);
          st->set32(st->status_va + 4, st->sim_status);
          st->set64(st->status_va + 8, st->sim_status == 0 ? 0x400000ull : 0ull);
          st->set64(st->status_va + 16, 0x10FD26000ull);
          st->set32(st->status_va + 24, st->sim_status == 0 ? 1u : 0u);
          st->set32(st->status_va + 36, st->sim_status == 0 ? 1u : 0u);
        }
        if (!st->drop_trigger_reply) {
          st->rx_queue.push_back({0x08});
          st->rx_queue.push_back(s5::build_frame(0x08, 0x66, {0x00}));
        }
      }
      return {};
    }
    Result<std::vector<uint8_t>> bulk_in(size_t, int) override {
      if (st->rx_queue.empty()) return err("timeout (bulk in)");
      auto v = std::move(st->rx_queue.front());
      st->rx_queue.erase(st->rx_queue.begin());
      return v;
    }
    size_t max_packet() const override { return 512; }
    std::string describe() const override { return "mock-service-usb"; }
  };

  RamDumpOptions fast_opt;
  fast_opt.timeout_sec = 5;
  fast_opt.trigger_timeout_ms = 50;
  fast_opt.poll_interval_ms = 10;
  fast_opt.write_pace_us = 0;
  fast_opt.read_pace_us = 0;
  fast_opt.sleep = no_sleep;

  CHECK(!dump_profile_available(DumpCamera::S5IIX, DumpProfile::Full4G));
  CHECK(dump_profile_available(DumpCamera::S5II, DumpProfile::Full4G));
  CHECK(dump_profile_available(DumpCamera::S5IIX, DumpProfile::Rtos));
  CHECK(dump_profile_available(DumpCamera::S5IIX, DumpProfile::Smoke));
  {
    auto st = MockServiceState::make(DumpCamera::S5IIX);
    auto r = run_service_ram_dump(std::make_unique<MockServicePipe>(st), DumpCamera::S5IIX, DumpProfile::Full4G, {},
                                  fast_opt);
    CHECK(!r.ok() && !st->writes && !st->triggers);
  }

  // Only an exact match with explicit opt-in may progress beyond identity reads.
  for (int test = 0; test < 3; ++test) {
    auto st = MockServiceState::make(DumpCamera::S5IIX);
    auto* body = lb_body(LB_MODEL_S5IIX, LB_FW_S5IIX_27);
    CHECK(body && body->experimental && !Settings{}.experimental_cameras);
    st->set16(fw::kS5IIX.tdnr_nr10_va, fw::kS5IIX.tdnr_nr10_stock);
    st->set32(fw::kS5IIX.op66_va, fw::kS5IIX.op66_stock);
    st->set32(fw::kS5IIX.sitea_va, fw::kS5IIX.sitea_stock);
    st->set32(fw::kS5IIX.siteb_va, fw::kS5IIX.siteb_stock);
    st->set64(body->active, body->table + 9 * LB_SENSOR_STRIDE);
    st->set32(body->crop, 2000);
    st->set32(body->crop + 4, 1336);
    if (test == 1) st->set16(LB_FIRMWARE_VA, LB_FW_S5II_37);
    S5Protocol::Options opt;
    opt.sleep = [st](std::chrono::milliseconds ms) { st->clock_ms += ms.count(); };
    auto link = NativeUsbLink::open(LiveConfig{}, [st]() -> Result<std::unique_ptr<UsbPipe>> {
      return std::unique_ptr<UsbPipe>(new MockServicePipe(st));
    }, opt);
    CHECK(link);
    if (!link) continue;
    auto* usb = link->get();
    TempDir tmp;
    auto stable_backup = tmp.p / "backup.json";
    std::ofstream(stable_backup) << R"({"cells":{"stable":12}})";
    Camera cam(std::move(*link), stable_backup, test != 2);
    auto status = cam.status();
    CHECK(!cam.has_backup_cells());
    CHECK(status.ok());
    if (!status) continue;
    if (test != 0) {
      CHECK(!status->pre.layout());
      CHECK(!status->pre.ok && !status->pre.has_os_layout() && !status->pre.body() && usb->protocol()->transfers() == 2);
      CHECK(!cam.apply({{"rec_cs6k", 1}}, false));
      CHECK(!cam.set_modes({}, {}, false) && !cam.check_modes_possible());
      CHECK(!cam.restore_all(false) && !cam.read_logs() && !cam.rig_command(1));
      CHECK(!capture_rt_dump(cam, {}) && !st->writes && !st->triggers);
    } else {
      // Full S5 IIX FW 2.7 parity: preconditions pass, 8 ms USB pacing holds on every read,
      // and stock All-I/ProRes are blocked!
      CHECK(status->pre.ok && status->pre.has_os_layout() && status->pre.body());
      CHECK(status->link_name.find("S5 IIX FW 2.7") != std::string::npos);
      CHECK(status->imx_idx == 9 && status->crop_w == 2000 && status->crop_h == 1336);
      CHECK(status->patch_states.size() == 28 && usb->protocol()->options().read_pace_us >= 8000);
      st->required_gap_ms = 8;
      st->pacing_violation = false;
      st->last_ms = -1000;
      auto status2 = cam.status();
      CHECK(status2.ok() && !st->pacing_violation && status2->patch_states.size() == 28);
      CHECK(!cam.set_modes({"prores_c4k"}, {}, true).ok());
      CHECK(!cam.set_modes({"alli_4k_400"}, {}, true).ok());
      CHECK(!st->writes && !st->triggers);
    }
  }

  // S5 II clean dump
  {
    auto st = MockServiceState::make(DumpCamera::S5II);
    auto r = run_service_ram_dump(std::make_unique<MockServicePipe>(st), DumpCamera::S5II, DumpProfile::Smoke, {}, fast_opt);
    CHECK(r.ok() && r->cleaned_up && r->status.ok() && r->status.bytes_written == 0x400000ull);
    CHECK(st->triggers == 1 && st->get32(0x11FCF02D0ull) == 0xAA0003E4u);
    CHECK(st->get32(0x11FC16400ull) == 0u && st->get32(0x11FC16F80ull) == 0u && st->get32(0x11FC16FC0ull) == 0u);
  }
  // S5 IIX clean dump with lost trigger reply (must poll without re-triggering)
  {
    auto st = MockServiceState::make(DumpCamera::S5IIX);
    st->drop_trigger_reply = true;
    auto r = run_service_ram_dump(std::make_unique<MockServicePipe>(st), DumpCamera::S5IIX, DumpProfile::Rtos, {}, fast_opt);
    CHECK(r.ok() && r->cleaned_up && st->triggers == 1 && st->get32(0x11FCEFD50ull) == 0xAA0003E4u);
    CHECK(st->get32(0x11FC16400ull) == 0u);
  }
  // Model defaults and explicit Slow must pace individual reads, window
  // boundaries and writes alike, even with an injected clock.
  for (int gap : {8, 16}) {
    auto st = MockServiceState::make(DumpCamera::S5IIX);
    st->required_gap_ms = gap;
    st->timeout_read = 0x11FC16902ull;
    st->timeouts_left = 1;
    RamDumpOptions paced;
    if (gap == 16) paced.write_pace_us = paced.read_pace_us = 16000;
    paced.sleep = [st](std::chrono::milliseconds d) { st->clock_ms += d.count(); };
    auto r = run_service_ram_dump(std::make_unique<MockServicePipe>(st), DumpCamera::S5IIX,
                                  gap == 8 ? DumpProfile::Rtos : DumpProfile::Smoke, {}, paced);
    CHECK(r.ok() && r->cleaned_up && !st->pacing_violation && st->triggers == 1);
    CHECK(st->read_starts == 2 && st->second_window == 3 && st->timeouts_left == 0);
    CHECK(st->clock_ms >= 5900 * gap);
  }
  for (auto address : {0x10F93601Cull, 0x11FC164CAull, 0x11FC16538ull}) {
    auto st = MockServiceState::make(DumpCamera::S5IIX);
    st->timeout_read = address;
    st->timeouts_left = 5;
    auto r = run_service_ram_dump(std::make_unique<MockServicePipe>(st), DumpCamera::S5IIX,
                                  DumpProfile::Smoke, {}, fast_opt);
    CHECK(!r.ok() && st->triggers == 0 && st->writes == 0 && st->timeouts_left == 0);
  }
  {
    auto st = MockServiceState::make(DumpCamera::S5IIX);
    st->timeout_write = 0x11FC16902ull;
    st->timeouts_left = 4;
    auto r = run_service_ram_dump(std::make_unique<MockServicePipe>(st), DumpCamera::S5IIX,
                                  DumpProfile::Rtos, {}, fast_opt);
    CHECK(!r.ok() && st->triggers == 0 && st->timeouts_left == 0);
    CHECK(st->get32(0x11FC16400ull) == 0 && st->get32(st->handler_va) == st->handler_stock);
  }
  {
    auto st = MockServiceState::make(DumpCamera::S5IIX);
    st->still_running = true;
    auto r = run_service_ram_dump(std::make_unique<MockServicePipe>(st), DumpCamera::S5IIX, DumpProfile::Smoke,
                                  [](const std::string& msg, float) { return !msg.starts_with("Dumping to SD"); },
                                  fast_opt);
    CHECK(!r.ok() && st->triggers == 1 && st->get32(st->status_va) == 0x52554E31u);
  }
  // S5 IIX wrong model -> refused with zero writes
  {
    auto st = MockServiceState::make(DumpCamera::S5II);  // S5 II identity fed to S5 IIX mode
    auto r = run_service_ram_dump(std::make_unique<MockServicePipe>(st), DumpCamera::S5IIX, DumpProfile::Smoke, {}, fast_opt);
    CHECK(!r.ok() && st->writes == 0);
  }
  // S5 IIX dirty cave -> refused with zero writes
  {
    auto st = MockServiceState::make(DumpCamera::S5IIX);
    st->set16(0x11FC16400ull, 0x1234u);
    auto r = run_service_ram_dump(std::make_unique<MockServicePipe>(st), DumpCamera::S5IIX, DumpProfile::Smoke, {}, fast_opt);
    CHECK(!r.ok() && st->writes == 0);
  }
  // FW 2.7 file read and write have the same first instruction.
  {
    auto st = MockServiceState::make(DumpCamera::S5IIX);
    st->set32(0x11CF3654Cull, 0x52800140u);
    auto r = run_service_ram_dump(std::make_unique<MockServicePipe>(st), DumpCamera::S5IIX,
                                  DumpProfile::Smoke, {}, fast_opt);
    CHECK(!r.ok() && r.error().find("write command mismatch") != std::string::npos);
    CHECK(st->writes == 0 && st->triggers == 0);
  }
  // An EOF reported during a write must never count as a successful dump.
  {
    auto st = MockServiceState::make(DumpCamera::S5IIX);
    st->sim_status = (2u << 16) | 0xA407u;
    std::string last;
    auto r = run_service_ram_dump(std::make_unique<MockServicePipe>(st), DumpCamera::S5IIX,
                                  DumpProfile::Smoke, [&](const std::string& msg, float) {
                                    last = msg;
                                    return true;
                                  }, fast_opt);
    CHECK(!r.ok() && r.error().find("step write") != std::string::npos &&
          r.error().find("0xa407") != std::string::npos && r.error().find("cleanup completed") != std::string::npos);
    CHECK(last.find("step write") != std::string::npos && st->triggers == 1 && st->get32(0x11FC16400ull) == 0);
  }
  // S5 IIX SD open error -> returns error and still cleans up cave & handler
  {
    auto st = MockServiceState::make(DumpCamera::S5IIX);
    st->sim_status = (1u << 16) | 5u;
    auto r = run_service_ram_dump(std::make_unique<MockServicePipe>(st), DumpCamera::S5IIX, DumpProfile::Smoke, {}, fast_opt);
    CHECK(!r.ok() && st->triggers == 1 && st->get32(0x11FCEFD50ull) == 0xAA0003E4u &&
          st->get32(0x11FC16400ull) == 0u);
  }

  // 3. Mock S9 Service Mode USB pipe (selector 0x9340)
  struct MockS9UsbState {
    std::vector<uint8_t> live10 = std::vector<uint8_t>(8192, 0x55);
    std::vector<uint8_t> ee10 = std::vector<uint8_t>(8192, 0xAA);
    std::vector<uint8_t> ee11 = std::vector<uint8_t>(8192, 0xBB);
    std::vector<std::vector<uint8_t>> rx_queue;
    std::string ident = "DSCD641";
    bool bad_fw = false;
    bool corrupt_eeprom_on_write = false;
    MockS9UsbState() { live10[0x680] = 0; }
  };
  struct MockS9UsbPipe final : public UsbPipe {
    std::shared_ptr<MockS9UsbState> st;
    explicit MockS9UsbPipe(std::shared_ptr<MockS9UsbState> s) : st(std::move(s)) {}

    Status control(uint16_t, int) override { return {}; }
    Status bulk_out(const std::vector<uint8_t>& data, int) override {
      if (data.size() == 16 && data[0] == 0x08) {
        uint8_t cmd = data[3];
        std::vector<uint8_t> ops(10, 0);
        if (cmd == 0x02) {
          for (size_t i = 0; i < std::min<size_t>(st->ident.size(), 10); ++i) ops[i] = static_cast<uint8_t>(st->ident[i]);
        } else if (cmd == 0x73) {
          ops = {0x10, 0x02, 0x25, 0x08, 0x14, 0x03, 0x8C, 0x13, 0x00, 0x00};
          if (st->bad_fw) ops[0] = 0x99;
        } else if (cmd == 0x34) {
          uint16_t addr = uint16_t(data[4]) | (uint16_t(data[5]) << 8);
          uint16_t val = uint16_t(data[6]) | (uint16_t(data[7]) << 8);
          if (addr == 0x9340u) st->live10[0x680] = static_cast<uint8_t>(val & 0xFFu);
          if (st->corrupt_eeprom_on_write) st->ee10[0x10] ^= 0x01u;
        }
        st->rx_queue.push_back({0x08});
        st->rx_queue.push_back(s5::build_frame(0x08, cmd, ops));
        return {};
      }
      if (data.size() == 31 && std::memcmp(data.data(), "USBC", 4) == 0 && data[15] == 0x3E) {
        uint8_t bank = data[18];
        bool live = data[19] != 0;
        const auto& src = live ? st->live10 : (bank == 0x10 ? st->ee10 : st->ee11);
        st->rx_queue.push_back(src);
        std::vector<uint8_t> csw = {'U', 'S', 'B', 'S', 0, 1, 2, 3, 0, 0, 0, 0, 0};
        st->rx_queue.push_back(std::move(csw));
        return {};
      }
      return err("unknown S9 USB packet");
    }
    Result<std::vector<uint8_t>> bulk_in(size_t, int) override {
      if (st->rx_queue.empty()) return err("timeout");
      auto v = std::move(st->rx_queue.front());
      st->rx_queue.erase(st->rx_queue.begin());
      return v;
    }
    size_t max_packet() const override { return 512; }
    std::string describe() const override { return "mock-s9-usb"; }
  };

  {
    auto st = std::make_shared<MockS9UsbState>();
    auto r = s9_set_console_selector(std::make_unique<MockS9UsbPipe>(st), true, {}, no_sleep);
    CHECK(r.ok() && r->before_val == 0 && r->after_val == 1 && st->live10[0x680] == 1);
  }
  {
    auto st = std::make_shared<MockS9UsbState>();
    st->ident = "WRONG00";
    auto r = s9_set_console_selector(std::make_unique<MockS9UsbPipe>(st), true, {}, no_sleep);
    CHECK(!r.ok());
  }
  {
    auto st = std::make_shared<MockS9UsbState>();
    st->corrupt_eeprom_on_write = true;
    auto r = s9_set_console_selector(std::make_unique<MockS9UsbPipe>(st), true, {}, no_sleep);
    CHECK(!r.ok() && r.error().find("EEPROM") != std::string::npos);
  }

  // 4. Mock S9 Serial Console Port
  struct MockS9SerialState {
    std::string rx_buf;
    std::string tx_line;
    std::map<uint64_t, uint64_t> mem64;
    int ow9340 = 1;
    int last_stat = 0;
    std::string model = "DC-S9";
    std::string ver = "0210";
    bool migrate_cpu = false;
    int cpu_calls = 0;
    uint32_t sim_dump_status = 0;
    int eq_writes = 0;
    int payload_runs = 0;

    MockS9SerialState() {
      mem64[0x11F60B908ull] = 0x11C758BE0ull;
      mem64[0x10F97C420ull] = 0xD53800A0ull;
      mem64[0x11CEF5AF0ull] = 0xF81F0FFEull;
      mem64[0x11CEF5C10ull] = 0xF81F0FFEull;
      for (uint64_t va = 0x11E5AA400ull; va < 0x11E5AB680ull; va += 8) {
        mem64[va] = 0xA5A5000000000000ull | (va & 0xFFFFull);
      }
    }

    uint64_t get64(uint64_t va) const {
      auto it = mem64.find(va);
      return it == mem64.end() ? 0ull : it->second;
    }

    void handle_cmd(const std::string& cmd) {
      rx_buf += cmd + "\r\n";
      if (cmd.empty()) {
        rx_buf += "> ";
        return;
      }
      if (cmd == "version") {
        rx_buf += "Modelname : " + model + "\r\nVersion   : " + ver + "\r\n> ";
      } else if (cmd == "read_ow 9340") {
        rx_buf += "0x9340 : " + std::to_string(ow9340) + "\r\n> ";
      } else if (cmd == "write_ow 9340 0") {
        ow9340 = 0;
        rx_buf += "OK\r\n> ";
      } else if (cmd.rfind("dq ", 0) == 0) {
        unsigned long long s = 0, e = 0;
        std::sscanf(cmd.c_str() + 3, "%llx %llx", &s, &e);
        for (uint64_t a = s; a <= e; a += 16) {
          char line[128];
          std::snprintf(line, sizeof line, "%016llx: %016llx %016llx\r\n", static_cast<unsigned long long>(a),
                        static_cast<unsigned long long>(get64(a)), static_cast<unsigned long long>(get64(a + 8)));
          rx_buf += line;
        }
        rx_buf += "> ";
      } else if (cmd.rfind("eq ", 0) == 0) {
        unsigned long long a = 0, v = 0;
        std::sscanf(cmd.c_str() + 3, "%llx %llx", &a, &v);
        mem64[a] = v;
        ++eq_writes;
        rx_buf += "> ";
      } else if (cmd.rfind("call ", 0) == 0) {
        unsigned long long fn = 0;
        std::sscanf(cmd.c_str() + 5, "%llx", &fn);
        uint64_t ret = 0;
        if (fn == 0x10F97C420ull) {
          ret = (migrate_cpu && (cpu_calls++ & 1)) ? 1ull : 0ull;
        }
        char line[64];
        std::snprintf(line, sizeof line, "ret = 0x%llx\r\n> ", static_cast<unsigned long long>(ret));
        rx_buf += line;
      } else if (cmd == "avio_lut_read_test") {
        if (get64(0x11F60B908ull) == 0x11E5AA400ull) {
          ++payload_runs;
          mem64[0x11E5AB640ull] = static_cast<uint64_t>(0x44444444u) | (static_cast<uint64_t>(sim_dump_status) << 32);
          mem64[0x11E5AB648ull] = sim_dump_status == 0 ? 0x400000ull : 0ull;
          mem64[0x11E5AB650ull] = 0x10FD26000ull;
          mem64[0x11E5AB658ull] = sim_dump_status == 0 ? 1ull : 0ull;
          mem64[0x11E5AB660ull] = sim_dump_status == 0 ? (1ull << 32) : 0ull;
          last_stat = 0;
        } else {
          last_stat = -10;
        }
        rx_buf += "> ";
      } else if (cmd == "echo LB_S9_STAT_${_STAT}") {
        rx_buf += "LB_S9_STAT_" + std::to_string(last_stat) + "\r\n> ";
      } else {
        rx_buf += "ERR\r\n> ";
      }
    }
  };
  struct MockS9Serial final : public SerialConsolePort {
    std::shared_ptr<MockS9SerialState> st;
    explicit MockS9Serial(std::shared_ptr<MockS9SerialState> s) : st(std::move(s)) {}

    Status write_bytes(std::span<const uint8_t> data) override {
      for (uint8_t b : data) {
        if (b == '\r') {
          st->handle_cmd(st->tx_line);
          st->tx_line.clear();
        } else if (b != '\n') {
          st->tx_line.push_back(static_cast<char>(b));
        }
      }
      return {};
    }
    Result<std::vector<uint8_t>> read_some(size_t max_len, int) override {
      if (st->rx_buf.empty()) return std::vector<uint8_t>{};
      size_t n = std::min(max_len, st->rx_buf.size());
      std::vector<uint8_t> out(st->rx_buf.begin(), st->rx_buf.begin() + static_cast<std::ptrdiff_t>(n));
      st->rx_buf.erase(0, n);
      return out;
    }
    std::string describe() const override { return "mock-s9-serial"; }
  };

  // S9 clean dump: restores 9340=0, executes once, restores callback slot & scratch RAM
  {
    auto st = std::make_shared<MockS9SerialState>();
    uint64_t orig0 = st->get64(0x11E5AA400ull);
    uint64_t orig_p = st->get64(0x11E5AB600ull);
    auto r = run_s9_console_ram_dump(std::make_unique<MockS9Serial>(st), DumpProfile::Smoke, {}, fast_opt);
    CHECK(r.ok() && r->cleaned_up && r->status.ok() && st->ow9340 == 0 && st->payload_runs == 1);
    CHECK(st->get64(0x11F60B908ull) == 0x11C758BE0ull);
    CHECK(st->get64(0x11E5AA400ull) == orig0 && st->get64(0x11E5AB600ull) == orig_p);
  }
  // S9 CPU migration during cache sync -> aborts before running payload and rolls back
  {
    auto st = std::make_shared<MockS9SerialState>();
    st->migrate_cpu = true;
    uint64_t orig0 = st->get64(0x11E5AA400ull);
    auto r = run_s9_console_ram_dump(std::make_unique<MockS9Serial>(st), DumpProfile::Smoke, {}, fast_opt);
    CHECK(!r.ok() && st->payload_runs == 0 && st->get64(0x11F60B908ull) == 0x11C758BE0ull &&
          st->get64(0x11E5AA400ull) == orig0);
  }
  // S9 dump failure -> reports error and restores callback slot & scratch RAM
  {
    auto st = std::make_shared<MockS9SerialState>();
    st->sim_dump_status = (2u << 16) | 0x12u;
    uint64_t orig0 = st->get64(0x11E5AA400ull);
    auto r = run_s9_console_ram_dump(std::make_unique<MockS9Serial>(st), DumpProfile::Smoke, {}, fast_opt);
    CHECK(!r.ok() && st->payload_runs == 1 && st->get64(0x11F60B908ull) == 0x11C758BE0ull &&
          st->get64(0x11E5AA400ull) == orig0);
  }
  // S9 wrong version -> refused with zero eq writes
  {
    auto st = std::make_shared<MockS9SerialState>();
    st->ver = "0200";
    auto r = run_s9_console_ram_dump(std::make_unique<MockS9Serial>(st), DumpProfile::Smoke, {}, fast_opt);
    CHECK(!r.ok() && st->eq_writes == 0);
  }

  // 5. import_rt_dump accepts S9 A:\RTDMP00.BIN manifest format with trailing padding newlines
  {
    TempDir sd, out;
    std::vector<uint8_t> seg(4096, 0x3Cu);
    uint32_t h = 2166136261u;
    for (uint8_t b : seg) h = (h ^ b) * 16777619u;
    {
      std::ofstream f(sd.p / "RTDMP00.BIN", std::ios::binary);
      f.write(reinterpret_cast<const char*>(seg.data()), static_cast<std::streamsize>(seg.size()));
    }
    char mtxt[256];
    std::snprintf(mtxt, sizeof mtxt,
                  "file=A:\\RTDMP00.BIN start=0x10f926000 len=0x1000 range=ram0 fnv=0x%08x offset=0x0 chunk=0\n"
                  "summary files=1 chunks=1 bytes=4096 errors=0\n\n\n",
                  h);
    write_file(sd.p / "RTDMP.TXT", mtxt);
    auto imp = import_rt_dump(sd.p, out.p);
    CHECK(imp.ok() && imp->bytes == 4096 && imp->mismatches == 0);
  }
}

static void test_hw_rcm_gm_companding() {
  using namespace lb::rcm;
  // 1. Curve monotonicity and 1:1 shadow preservation (<48) on Gm5_1
  for (uint16_t v = 0; v < 48; ++v) {
    uint16_t c = gm_forward(v, kGm5_1);
    CHECK(c == v && kGm5_1Inv[c] == v);
  }
  uint16_t prev5 = 0, prev8 = 0;
  for (uint16_t v = 0; v < 4096; ++v) {
    uint16_t c5 = gm_forward(v, kGm5_1);
    uint16_t c8 = gm_forward(v, kGm8_1);
    CHECK(c5 >= prev5 && c5 <= 272 && c8 >= prev8 && c8 <= 193);
    prev5 = c5;
    prev8 = c8;
  }

  // 2. Single-stripe live decode (profiles 4 & 5) + dual-stripe 6K decode (profiles 6 & 7)
  constexpr unsigned w = 128, h = 64, split = 64;
  std::vector<uint16_t> lin(w * h);
  std::mt19937 rng(777);
  for (unsigned y = 0; y < h; ++y) {
    for (unsigned x = 0; x < w; ++x) {
      uint32_t v = (x < 32) ? (x + (y & 7)) : (400 + ((x * 29 + y * 17 + (rng() % 90)) % 3500));
      lin[y * w + x] = uint16_t(v);
    }
  }
  // The two old profiles must remain readable alongside all four new qualities.
  for (unsigned y = 18; y < 41; ++y)
    for (unsigned x = 44; x < 82; ++x) lin[y * w + x] = 512;
  lin[28*w+56] = 4095;
  lin[28*w+68] = 0;
  // Legacy (4..7), v1 (8..15), v2 Base-ISO (16..23), and v2 High-ISO (24..31) must all decode cleanly.
  for (unsigned mode = 0; mode < 14; ++mode) {
    const bool old = mode < 2;
    const bool v2 = mode >= 6 && mode < 10;
    const bool hi = mode >= 10;
    const unsigned index = old ? mode + 1 : hi ? mode - 10 : v2 ? mode - 6 : mode - 2;
    const Profile prof = old ? (mode ? Profile::Gm8_1 : Profile::Gm5_1)
                             : (v2 || hi) ? (index == 3 ? Profile::GmTight : Profile::Gm5_1)
                                          : (index < 2 ? Profile::Bounded12 : Profile::Sparse12);
    const GmCurve& curve = hi ? s5rv_gm_curves_hi[index] : v2 ? s5rv_gm_curves_v2[index] : s5rv_gm_curves[index];
    const auto& inv  = hi ? kGmInverseHi[index] : v2 ? kGmInverseV2[index] : kGmInverse[index];
    const auto& mid  = hi ? kGmMid16Hi[index]   : v2 ? kGmMid16V2[index]   : kGmMid16V1[index];
    bool centered = true;
    unsigned first = 0;
    for (unsigned v = 0; v <= 65535; ++v) {
      unsigned code = s5rv_gm_eval16(v, &curve, true);
      if (v < 65535 && s5rv_gm_eval16(v+1, &curve, true) == code) continue;
      centered &= mid[code] == (code ? (first + v + 1U)/2U : 0U) &&
                  s5rv_gm_eval16(mid[code], &curve, true) == code;
      first = v+1;
    }
    CHECK(centered);
    const uint8_t codec_id = s5rv_gm_codecs[index];
    const uint8_t live_prof = old ? uint8_t(mode + 4) : hi ? uint8_t(index + 24) : v2 ? uint8_t(index + 16) : uint8_t(index + 8);
    const uint8_t pair_prof = old ? uint8_t(mode + 6) : hi ? uint8_t(index + 28) : v2 ? uint8_t(index + 20) : uint8_t(index + 12);
    const uint16_t exp_clip = curve.clip;
    bool valid = true;
    unsigned previous = 0;
    for (unsigned v = 0; v < 4096; ++v) {
      const unsigned code = gm_forward(v, curve);
      valid &= code >= previous && code == s5rv_gm_eval(v, &curve, true) &&
               std::abs(int(inv[code]) - int(v)) <= (1 << (curve.slope[5] - 1));
      previous = code;
    }
    CHECK(valid);

    std::vector<uint16_t> comp(w * h);
    for (size_t i = 0; i < lin.size(); ++i) comp[i] = gm_forward(lin[i], curve);

    // Single-stripe live payload (8B header + bitstream)
    uint64_t bits = 0;
    auto stream = rcm_encode_test(comp, w, h, prof, exp_clip, bits);
    std::vector<uint8_t> live_pay(8 + stream.size());
    live_pay[0] = uint8_t(bits);
    live_pay[1] = uint8_t(bits >> 8);
    live_pay[2] = uint8_t(bits >> 16);
    live_pay[3] = uint8_t(bits >> 24);
    live_pay[4] = live_prof;
    live_pay[5] = 4U;
    live_pay[6] = uint8_t(exp_clip & 0xFFU);
    live_pay[7] = uint8_t(exp_clip >> 8);
    std::memcpy(live_pay.data() + 8, stream.data(), stream.size());

    auto dec_live = decode_s5rv_payload(codec_id, live_pay.data(), live_pay.size(), w, h, 0);
    CHECK(dec_live.ok() && dec_live->size() == w * h);
    CHECK(!decode_s5rv_payload(s5rv_gm_codecs[(index+1)%4], live_pay.data(), live_pay.size(), w, h, 0).ok());
    CHECK(!decode_s5rv_payload(codec_id, live_pay.data(), live_pay.size()-1, w, h, 0).ok());
    if (dec_live.ok()) {
      bool in_bin = true;
      for (size_t i = 0; i < lin.size(); ++i) {
        const uint16_t c = comp[i];
        const int diff = std::abs(int((*dec_live)[i]) - int(mid[c]));
        if (diff != 0) { in_bin = false; break; }
      }
      for (unsigned tap : {1U, 2U}) {
        auto repaired = *dec_live;
        lb::s5rv_correct_hot_pixels(repaired.data(), w, h, 0, tap << 4, 1);
        const uint16_t c512 = comp[28*w+54];
        CHECK(std::abs(int(repaired[28*w+56]) - int(mid[c512])) == 0);
        CHECK(std::abs(int(repaired[28*w+68]) - int(mid[c512])) == 0);
      }
      CHECK(in_bin);
    }

    // Dual-stripe 6K payload (s5rv_rcm_pair_t + left + right)
    std::vector<uint16_t> lc(split * h), rc((w - split) * h);
    for (unsigned y = 0; y < h; ++y) {
      std::memcpy(lc.data() + y * split, comp.data() + y * w, split * 2);
      std::memcpy(rc.data() + y * (w - split), comp.data() + y * w + split, (w - split) * 2);
    }
    uint64_t lbits = 0, rbits = 0;
    auto ls = rcm_encode_test(lc, split, h, prof, -1, lbits);
    auto rs = rcm_encode_test(rc, w - split, h, prof, -1, rbits);
    const size_t lspan = s5rv_rcm_span(uint32_t(lbits));
    const size_t rspan = s5rv_rcm_span(uint32_t(rbits));
    s5rv_rcm_pair_t pair{uint32_t(lbits), pair_prof, 4, exp_clip, uint32_t(rbits), 64, uint16_t(split), 0, S5RV_RCM_PAIR_MAGIC};
    std::vector<uint8_t> pair_pay(64 + lspan + rspan, 0);
    std::memcpy(pair_pay.data(), &pair, sizeof(pair));
    std::memcpy(pair_pay.data() + 64, ls.data(), ls.size());
    std::memcpy(pair_pay.data() + 64 + lspan, rs.data(), rs.size());
    auto dec_pair = decode_s5rv_payload(codec_id, pair_pay.data(), pair_pay.size(), w, h, 0);
    CHECK(dec_pair.ok() && dec_pair->size() == w * h);
    CHECK(!decode_s5rv_payload(s5rv_gm_codecs[(index+1)%4], pair_pay.data(), pair_pay.size(), w, h, 0).ok());
    if (dec_pair.ok() && dec_live.ok()) {
      // Single-stripe and dual-stripe decode must match pixel-for-pixel.
      CHECK(*dec_pair == *dec_live);
    }
  }
  // Compact and Economy may use only one bit per sample on black.
  for (unsigned q : {2U, 3U}) {
    std::vector<uint8_t> zero(8 + w*h/8);
    zero[1] = uint8_t(w*h >> 8);
    zero[4] = uint8_t(8 + q);
    zero[5] = 4;
    zero[6] = 255;
    zero[7] = 1;
    auto d = decode_s5rv_payload(s5rv_gm_codecs[q], zero.data(), zero.size(), w, h, 0);
    CHECK(d.ok() && *d == std::vector<uint16_t>(w*h, 0));
    zero[6] = 254;
    CHECK(!decode_s5rv_payload(s5rv_gm_codecs[q], zero.data(), zero.size(), w, h, 0).ok());
  }
  CHECK(std::string(lb::antialias_name(lb::kBayerLowPass)) == "lowpass");
  // Colour planes remain isolated, even on the first and last rows/columns.
  std::vector<uint16_t> pixels(w*h), expected(w*h);
  for (unsigned y = 0; y < h; ++y)
    for (unsigned x = 0; x < w; ++x) {
      const unsigned base = 1000 * (1 + (y%2)*2 + x%2);
      pixels[y*w+x] = base + (x&2 ? 400 : 0) + (y&2 ? 800 : 0);
      expected[y*w+x] = base + (x&2 ? 300 : 100) + (y&2 ? 600 : 200);
    }
  lb::s5rv_antialias(pixels.data(), 0, w, h, 0, 0, lb::kBayerLowPass);
  CHECK(pixels == expected);
}

static void test_audio_ltc_and_export() {
  using namespace lb::ltc;
  // 1. Round-trip SMPTE 12M LTC across 23.976, 24, 25, 29.97 DF (minute rollover!), and 30 fps
  struct Case { int32_t fn, fd, base; uint8_t hh, mm, ss, ff; bool df; int ch; int phase; };
  const Case cases[] = {
      {24000, 1001, 24, 10, 20, 30, 12, false, 0,  1},
      {24,    1,    24, 23, 59, 59, 22, false, 1, -1},
      {25,    1,    25, 05, 11, 44, 23, false, 0, -1},
      {30000, 1001, 30, 01, 00, 59, 28, true,  1,  1},  // crosses 01:00:59;29 -> 01:01:00;02
      {30,    1,    30, 12, 34, 56, 28, false, 0,  1},
  };
  for (const auto& c : cases) {
    std::vector<int16_t> mono;
    int phase = c.phase;
    double cur = 0.0;
    int64_t fn0 = smpte_to_frame_number(c.hh, c.mm, c.ss, c.ff, c.base, c.df);
    for (int f = 0; f < 6; ++f) {
      uint8_t hh, mm, ss, ff;
      frame_number_to_smpte(fn0 + f, c.base, c.df, hh, mm, ss, ff);
      encode_frame_pcm(hh, mm, ss, ff, c.df, c.fn, c.fd, 48000, 14000, phase, cur, mono);
    }
    std::vector<int16_t> stereo(mono.size() * 2, 0);
    for (size_t i = 0; i < mono.size(); ++i) {
      stereo[i * 2 + c.ch] = mono[i];
      stereo[i * 2 + (1 - c.ch)] = static_cast<int16_t>(std::sin(double(i) * 0.05) * 4000.0);
    }
    auto res = decode_pcm_stereo(stereo.data(), mono.size(), 48000, c.fn, c.fd);
    CHECK(res.valid);
    CHECK(res.channel == c.ch);
    CHECK(res.drop_frame == c.df);
    CHECK(res.fps_num == c.fn && res.fps_den == c.fd);
    // Frame 0 lacks a leading edge before sample 0 and frame 5 lacks the trailing edge of bit 79,
    // so frames 1..4 decode completely and frame_number_at_sample(..., 0.0) recovers exact fn0!
    CHECK(res.frames_decoded >= 4);
    int64_t f_at_0 = frame_number_at_sample(res, 0.0, 48000);
    CHECK(f_at_0 == fn0);
    uint8_t eh = 0, em = 0, es = 0, ef = 0;
    frame_number_to_smpte(f_at_0, c.base, c.df, eh, em, es, ef);
    CHECK(eh == c.hh && em == c.mm && es == c.ss && ef == c.ff);
  }

  // 2. Reject pure sine wave & silence cleanly (0 false positives)
  {
    std::vector<int16_t> sine(48000 * 2, 0);
    for (size_t i = 0; i < 48000; ++i) {
      int16_t v = static_cast<int16_t>(std::sin(2.0 * 3.14159265358979 * 1000.0 * double(i) / 48000.0) * 16000.0);
      sine[i * 2] = v;
      sine[i * 2 + 1] = 0;
    }
    auto res = decode_pcm_stereo(sine.data(), 48000, 48000);
    CHECK(!res.valid);
  }

  // 3. End-to-end S5RV .BIN with embedded S5AU audio carrying 29.97 DF LTC on Left + clean tone on Right
  {
    TempDir td;
    const fs::path bin_p = td.p / "RAW777.BIN";
    constexpr uint32_t W = 64, H = 32;
    const uint64_t tick0 = 100000000ULL;
    const uint64_t fstep = 800800ULL;  // 24MHz / (30000/1001) = 800800 ticks/frame exact

    // Build 10 frames of 29.97 DF LTC starting at 01:00:59;28 on Left, clean +7777 DC/square on Right
    std::vector<int16_t> ltc_mono;
    int phase = 1;
    double cur = 0.0;
    const int64_t fn_start = smpte_to_frame_number(1, 0, 59, 28, 30, true);
    for (int f = 0; f < 10; ++f) {
      uint8_t hh, mm, ss, ff;
      frame_number_to_smpte(fn_start + f, 30, true, hh, mm, ss, ff);
      encode_frame_pcm(hh, mm, ss, ff, true, 30000, 1001, 48000, 14000, phase, cur, ltc_mono);
    }
    std::vector<int16_t> aud_lr(ltc_mono.size() * 2);
    for (size_t i = 0; i < ltc_mono.size(); ++i) {
      aud_lr[i * 2 + 0] = ltc_mono[i];
      aud_lr[i * 2 + 1] = 1234;  // clean mono mic channel
    }

    // Write valid S5RV container with 4 RAW16 frames + S5AU audio chunk aligned to frame 0
    s5rv_file_hdr_t fh{};
    fh.magic = S5RV_FILE_MAGIC; fh.version = 1; fh.header_bytes = 64;
    fh.width = W; fh.height = H; fh.bits_in = 16; fh.black_level = 512;
    fh.cfa_phase = 0; fh.codec_id = 0; fh.rec_mode = 0; fh.crop_id = 0;
    fh.cntvct_hz = 24000000; fh.flags = S5RV_FLAG_AUDIO_CHUNKS;
    fh.start_ticks = tick0; fh.fps_num = 30000; fh.fps_den = 1001;
    fh.header_crc32 = raw_crc32(reinterpret_cast<const uint8_t*>(&fh), offsetof(s5rv_file_hdr_t, header_crc32));

    std::ofstream fo(bin_p, std::ios::binary);
    fo.write(reinterpret_cast<const char*>(&fh), sizeof(fh));

    // Interleave S5AU chunk whose sample 0 corresponds to tick0 (block_frames=0)
    s5rv_audio_hdr_t ah{};
    ah.magic = S5RV_AUDIO_MAGIC; ah.seq = 0;
    ah.start_ticks = tick0;
    ah.payload_bytes = static_cast<uint32_t>(aud_lr.size() * 2);
    ah.first_sample = 0; ah.block_frames = 0; ah.flags = 0;
    ah.header_crc32 = raw_crc32(reinterpret_cast<const uint8_t*>(&ah), offsetof(s5rv_audio_hdr_t, header_crc32));
    fo.write(reinterpret_cast<const char*>(&ah), sizeof(ah));
    fo.write(reinterpret_cast<const char*>(aud_lr.data()), static_cast<std::streamsize>(aud_lr.size() * 2));

    std::vector<uint16_t> pix(W * H, 4096);
    for (uint32_t f = 0; f < 4; ++f) {
      s5rv_frame_hdr_t fr{};
      fr.magic = S5RV_FRAME_MAGIC; fr.seq = f; fr.ticks = tick0 + f * fstep;
      fr.payload_bytes = W * H * 2; fr.flags = 0;
      fr.header_crc32 = raw_crc32(reinterpret_cast<const uint8_t*>(&fr), offsetof(s5rv_frame_hdr_t, header_crc32));
      fo.write(reinterpret_cast<const char*>(&fr), sizeof(fr));
      fo.write(reinterpret_cast<const char*>(pix.data()), static_cast<std::streamsize>(pix.size() * 2));
    }
    fo.close();

    auto det = inspect_s5rv_clip_detailed(bin_p);
    CHECK(det.ok() && det->ltc.valid && det->ltc.channel == 0 && det->ltc.drop_frame);
    CHECK(det->ltc_start_tc == "01:00:59;28");

    // Export CinemaDNG + WAV with use_audio_ltc + strip_ltc_audio
    RawExportOptions opt;
    opt.dng_bits = 16; opt.dng_lj92 = false; opt.timecode = true;
    opt.use_audio_ltc = true; opt.strip_ltc_audio = true; opt.write_audio = true;
    auto rep = export_s5rv_to_cinemadng(bin_p, td.p, nullptr, opt);
    CHECK(rep.ok() && rep->frames_exported == 4 && rep->audio_copied);
    if (rep.ok()) {
      // Verify frame 0 DNG tag 51043 has BCD 01:00:59;28 with DF bit 0x40 on frame byte (0x28 | 0x40 = 0x68)
      // and frame 2 DNG tag 51043 rolled over to 01:01:00;02 (frame byte 0x02 | 0x40 = 0x42)!
      auto read_dng_tc = [](const fs::path& dp) -> std::array<uint8_t, 4> {
        std::ifstream f(dp, std::ios::binary);
        std::vector<uint8_t> b((std::istreambuf_iterator<char>(f)), {});
        uint16_t nent = uint16_t(b[8]) | (uint16_t(b[9]) << 8);
        for (uint16_t i = 0; i < nent; ++i) {
          size_t o = 10 + i * 12;
          uint16_t tag = uint16_t(b[o]) | (uint16_t(b[o + 1]) << 8);
          if (tag == 51043) {
            uint32_t voff = uint32_t(b[o + 8]) | (uint32_t(b[o + 9]) << 8) |
                            (uint32_t(b[o + 10]) << 16) | (uint32_t(b[o + 11]) << 24);
            return {b[voff], b[voff + 1], b[voff + 2], b[voff + 3]};
          }
        }
        return {0, 0, 0, 0};
      };
      auto tc0 = read_dng_tc(rep->out_dir / "RAW777_000000.dng");
      auto tc2 = read_dng_tc(rep->out_dir / "RAW777_000002.dng");
      CHECK(tc0[0] == 0x68 && tc0[1] == 0x59 && tc0[2] == 0x00 && tc0[3] == 0x01);
      CHECK(tc2[0] == 0x42 && tc2[1] == 0x00 && tc2[2] == 0x01 && tc2[3] == 0x01);

      // Verify exported WAV has non-zero BWF TimeReference AND Left channel was replaced by clean Right (+1234)
      std::ifstream wf(rep->out_dir / "RAW777.wav", std::ios::binary);
      std::vector<uint8_t> wb((std::istreambuf_iterator<char>(wf)), {});
      CHECK(wb.size() > 660 && std::memcmp(wb.data() + 12, "bext", 4) == 0);
      uint64_t tref = 0;
      std::memcpy(&tref, wb.data() + 20 + 256 + 32 + 32 + 10 + 8, 8);
      CHECK(tref > 48000ULL * 3600ULL);
      // First sample pair after BWF header (12 + 8+602 + 8+16 + 8 = 654)
      int16_t sL = 0, sR = 0;
      std::memcpy(&sL, wb.data() + 654, 2);
      std::memcpy(&sR, wb.data() + 656, 2);
      CHECK(sL == 1234 && sR == 1234);
    }
  }
}

static void test_comp_photo_and_tc_blacklevel() {
  // 1) Focus Stacking: Frame 0 sharp on left half, Frame 1 sharp on right half.
  //    Merged Bayer frame must preserve high-frequency detail on BOTH halves!
  {
    const uint32_t W = 64, H = 64;
    std::vector<uint16_t> f0(W * H, 16000), f1(W * H, 16000);
    for (uint32_t y = 0; y < H; ++y) {
      for (uint32_t x = 0; x < W; ++x) {
        uint16_t hi = (((x / 2) + (y / 2)) & 1) ? 32000 : 8000;
        if (x < W / 2) f0[y * W + x] = hi;
        else           f1[y * W + x] = hi;
      }
    }
    FocusStackOptions fs_opt;
    fs_opt.align = false;
    fs_opt.smooth_radius = 2;
    fs_opt.sharpness_power = 4.0f;
    auto merged = focus_stack_bayer({f0.data(), f1.data()}, W, H, 512, 0, fs_opt);
    CHECK(merged.ok() && merged->size() == W * H);
    auto contrast = [&](const std::vector<uint16_t>& img, uint32_t x0, uint32_t x1) {
      double acc = 0.0;
      for (uint32_t y = 8; y < H - 8; y += 2)
        for (uint32_t x = x0; x + 2 < x1; x += 2)
          acc += std::fabs(double(img[y * W + x + 2]) - double(img[y * W + x]));
      return acc;
    };
    double c_left_m  = contrast(*merged, 4, W / 2 - 4);
    double c_right_m = contrast(*merged, W / 2 + 4, W - 4);
    double c_right_0 = contrast(f0, W / 2 + 4, W - 4);
    double c_left_1  = contrast(f1, 4, W / 2 - 4);
    CHECK(c_left_m > 50000.0 && c_right_m > 50000.0 && c_right_0 < 1.0 && c_left_1 < 1.0);
  }

  // 2) HDR Exposure Merge: Frame 0 (-2 EV, protects bright highlight) + Frame 1 (+2 EV, clean shadows).
  //    Merged Bayer must recover both highlight variation AND clean shadow detail, and estimate ~4 EV span.
  {
    const uint32_t W = 64, H = 64;
    const uint16_t blk = 512;
    std::vector<uint16_t> dark(W * H), bright(W * H);
    for (uint32_t y = 0; y < H; ++y) {
      for (uint32_t x = 0; x < W; ++x) {
        // True scene radiance: left=midtone (8000), center=shadow (1000), right=bright highlight (40000)
        float rad = (x < 22) ? 8000.0f : (x < 44 ? 1000.0f : (x < 54 ? 36000.0f : 56000.0f));
        dark[y * W + x]   = static_cast<uint16_t>(std::clamp(blk + rad * 0.25f, 0.0f, 65535.0f));
        bright[y * W + x] = static_cast<uint16_t>(std::clamp(blk + rad * 4.0f,  0.0f, 65535.0f));
      }
    }
    HdrMergeOptions h_opt;
    h_opt.align = false;
    h_opt.highlight_rolloff = 0.75f;
    std::vector<float> evs;
    auto hdr = hdr_merge_bayer({dark.data(), bright.data()}, W, H, blk, 0, h_opt, nullptr, &evs);
    CHECK(hdr.ok() && hdr->size() == W * H && evs.size() == 2);
    CHECK(std::fabs((evs[1] - evs[0]) - 4.0f) < 0.25f);
    // Right highlight sub-regions (x=48 vs x=58) were both clipped at 65535 in `bright`,
    // yet must remain distinct in the merged HDR output!
    CHECK(bright[32 * W + 48] == 65535 && bright[32 * W + 58] == 65535);
    CHECK((*hdr)[32 * W + 58] > (*hdr)[32 * W + 48] + 200);
  }

  // 3) 16-bit RGB TIFF writer sanity check
  {
    TempDir td;
    RawClipInfo info{};
    info.width = info.height = 16;
    info.black_level = 512;
    std::vector<uint16_t> ramp(16*16);
    for (size_t i = 0; i < ramp.size(); ++i) ramp[i] = uint16_t(512 + 73*i);
    auto rgb16 = render_s5rv_rgb16(ramp.data(), info);
    CHECK(rgb16.size() == 16*16*3 && std::count_if(rgb16.begin(), rgb16.end(),
          [](uint16_t v) { return v % 257 != 0; }) > 500);
    auto p = td.p / "comp_test.tif";
    CHECK(write_tiff_rgb16(p, rgb16.data(), 16, 16).ok());
    std::ifstream f(p, std::ios::binary | std::ios::ate);
    CHECK(f.good() && f.tellg() >= static_cast<std::streamoff>(16 * 16 * 6 + 144));
    f.seekg(0);
    char mag[4] = {};
    f.read(mag, 4);
    CHECK(mag[0] == 'I' && mag[1] == 'I' && mag[2] == 42 && mag[3] == 0);
  }

  // 4) Sidecar TIMECODE_START fallback & per-ISO black level refinement (#15)
  {
    TempDir td;
    const uint32_t W = 32, H = 24;
    auto bin_path = td.p / "RAW777.BIN";
    auto txt_path = td.p / "RAW777.TXT";
    s5rv_file_hdr_t fh{};
    fh.magic = S5RV_FILE_MAGIC; fh.version = S5RV_VERSION; fh.header_bytes = 64;
    fh.width = W; fh.height = H; fh.bits_in = 16; fh.black_level = 512;
    fh.cfa_phase = 0; fh.codec_id = S5RV_CODEC_RAW16;
    fh.cntvct_hz = 24000000; fh.flags = S5RV_FLAG_TAP_SEN_1X1;
    fh.fps_num = 24000; fh.fps_den = 1001;
    fh.header_crc32 = test_crc32(reinterpret_cast<const uint8_t*>(&fh), 60);
    std::vector<uint16_t> px(W * H, 4096);
    s5rv_frame_hdr_t fr{};
    fr.magic = S5RV_FRAME_MAGIC; fr.seq = 0; fr.ticks = 24000000;
    fr.payload_bytes = static_cast<uint32_t>(px.size() * 2);
    fr.header_crc32 = test_crc32(reinterpret_cast<const uint8_t*>(&fr), 28);
    s5rv_end_hdr_t en{};
    en.magic = S5RV_END_MAGIC; en.frame_count = 1; en.total_bytes = 64 + 32 + fr.payload_bytes;
    en.footer_crc32 = test_crc32(reinterpret_cast<const uint8_t*>(&en), 28);
    {
      std::ofstream f(bin_path, std::ios::binary);
      f.write(reinterpret_cast<const char*>(&fh), sizeof(fh));
      f.write(reinterpret_cast<const char*>(&fr), sizeof(fr));
      f.write(reinterpret_cast<const char*>(px.data()), fr.payload_bytes);
      f.write(reinterpret_cast<const char*>(&en), sizeof(en));
    }
    {
      std::ofstream t(txt_path);
      t << "ISO=12800\nTIMECODE_MODE=TOD_FREERUN\nTIMECODE_START=14:22:33:07\n";
    }
    auto det = inspect_s5rv_clip_detailed(bin_path);
    CHECK(det.ok());
    CHECK(det->iso == 12800);
    CHECK(det->info.black_level == 499);  // Issue #15: SEN 1x1 @ ISO 12800 -> 499
    CHECK(det->ltc_start_tc == "14:22:33:07");
    { std::ofstream t(txt_path); t << "ISO=640\nCAMERA_ISO_START=1600\nCAMERA_ISO_NOW=3200\n"; }
    auto actual = inspect_s5rv_clip_detailed(bin_path);
    CHECK(actual && actual->iso == 1600);
    std::filesystem::rename(bin_path, td.p / "COMPFS001.BIN");
    auto stacks = scan_sd_raw_clips(td.p);
    CHECK(stacks.size() == 1 && stacks[0].name == "COMPFS001.BIN");
  }
}

static void test_s5iix_port_parity() {
  using namespace lb;
  // 1. S5 IIX catalog: 28 patches, every op passes S5 IIX guardrails & avoids EEPROM/cave/op66
  const auto& cat = builtin_catalog_for(fw::TargetKind::S5IIX);
  CHECK(cat.fw_target == "MC8223X FW 2.7");
  CHECK(cat.patches.size() == 28);
  for (const auto& p : cat.patches) {
    for (size_t ci = 1; ci < p.choices.size(); ++ci) {
      for (const auto& op : p.choices[ci].ops) {
        for (int k = 0; k < op.count; ++k) {
          uint64_t a = op.addr + uint64_t(k) * op.effective_stride();
          CHECK(addr_allowed(fw::TargetKind::S5IIX, op.kind, a));
          CHECK(a < 0x10F810000ull || a >= 0x10F916400ull);
        }
      }
    }
  }

  // 2. S5 IIX modes: strictly 17 custom modes, ZERO ALL-INTRA / PRORES, verified S5 IIX stub & catalog_id
  const auto& mc = builtin_modes_for(fw::TargetKind::S5IIX);
  CHECK(mc.modes.size() == 17);
  CHECK(mc.cells.size() == 1089);
  CHECK(mc.stub.size() == 496);
  // Check S5 IIX resume PC at stub+0x1e0: movz x11, #0xFD54 (0xD29FAA8B); movk x11, #0x1FCE, lsl #16 (0xF2A3F9CB)
  auto rd32s = [&](size_t o) {
    return uint32_t(mc.stub[o]) | (uint32_t(mc.stub[o + 1]) << 8) |
           (uint32_t(mc.stub[o + 2]) << 16) | (uint32_t(mc.stub[o + 3]) << 24);
  };
  CHECK(rd32s(0x1e0) == 0xD29FAA8Bu && rd32s(0x1e4) == 0xF2A3F9CBu && rd32s(0x1e8) == 0xF2C0002Bu);
  for (const auto& m : mc.modes) {
    CHECK(m.group == "RECORDING MODES");
    CHECK(m.id.rfind("alli_", 0) != 0);
    CHECK(m.id.rfind("prores_", 0) != 0);
  }
  CHECK(mc.find("prores_c4k") == nullptr && mc.find("alli_4k_400") == nullptr);
  for (const auto& c : mc.cells) {
    CHECK(addr_allowed(fw::TargetKind::S5IIX, c.kind, c.addr));
    CHECK(c.addr < 0x10F810000ull || c.addr >= 0x10F916400ull);
  }
  // Verify catalog_id matches KMODES_CATALOG_ID in s5ii_os/kernel/kern_modes_data_s5iix.h (0xE57E7A5F)
  uint32_t h = 2166136261u;
  auto mix = [&](uint32_t v) { h = (h ^ v) * 16777619u; };
  for (const auto& m : mc.modes) {
    for (char ch : m.id) mix(uint8_t(ch));
    for (auto& [i, v] : m.ops) { mix(uint32_t(mc.cells[i].addr)); mix(v); }
    for (int t = 0; t < kMenuTables; ++t)
      for (auto q : m.rows[t]) mix(uint32_t(t) << 16 | q);
    for (const auto& sw : m.swaps) { mix(uint32_t(sw.table) << 16 | sw.offset); mix(sw.word); }
  }
  CHECK(h == 0xE57E7A5Fu);

  // 3. S5 IIX guardrails strictly block ProRes/All-Intra gates, Rec File Format slot, cave, handler & S5 II sites
  CHECK(!addr_allowed(fw::TargetKind::S5IIX, OpKind::Code32, 0x11D070EF8ull));  // S5 IIX ProRes size gate
  CHECK(!addr_allowed(fw::TargetKind::S5IIX, OpKind::Code32, 0x11D070F38ull));  // S5 IIX All-Intra rate gate
  CHECK(!addr_allowed(fw::TargetKind::S5IIX, OpKind::Dram16, 0x10F9FEF48ull));  // ProRes Rec File Format slot
  CHECK(!addr_allowed(fw::TargetKind::S5IIX, OpKind::Code32, 0x11FC16400ull));  // S5 IIX cave
  CHECK(!addr_allowed(fw::TargetKind::S5IIX, OpKind::Code32, 0x11FCEFD50ull));  // S5 IIX op66 handler
  CHECK(!addr_allowed(fw::TargetKind::S5IIX, OpKind::Code32, 0x11D064EC8ull));  // S5 II ProRes gate
  CHECK(!addr_allowed(fw::TargetKind::S5IIX, OpKind::Code32, 0x11DA61544ull));  // S5 II 3DNR Alpha

  // 4. Separate BULB.TXT & BULBX.TXT coexist safely on a shared SD card
  {
    TempDir t;
    fs::path sd = t.p / "sd";
    fs::create_directories(sd / "DCIM");
    fs::path s2_src = t.p / "BULB.TXT", sx_src = t.p / "BULBX.TXT";
    { std::ofstream(s2_src, std::ios::binary) << "S5II-BUILD-V1"; }
    { std::ofstream(sx_src, std::ios::binary) << "S5IIX-BUILD-V1"; }
    Settings cfg;
    BulbConfig shared;
    for (const auto& m : builtin_modes().modes) shared.values["patch." + m.id] = 1;
    auto stable = CardPatchChoices::from(shared);
    auto experimental = CardPatchChoices::from(shared, fw::TargetKind::S5IIX);
    CHECK(stable.modes.size() == builtin_modes().modes.size());
    CHECK(experimental.modes.size() == 17);
    auto changes = experimental.values();
    for (const auto& m : builtin_modes().modes)
      CHECK(changes.contains("patch." + m.id) == bool(mc.find(m.id)));
    cfg.camera_target = 1;
    CHECK(cfg.selected_target() == fw::TargetKind::S5II);
    cfg.preferences(cfg.selected_target()).bulb_override = s2_src.string();
    cfg.preferences(cfg.selected_target()).modes = {"prores_test"};
    cfg.experimental_cameras = true;
    CHECK(cfg.selected_target() == fw::TargetKind::S5IIX);
    CHECK(cfg.preferences(cfg.selected_target()).modes.empty());
    cfg.preferences(cfg.selected_target()).bulb_override = sx_src.string();
    CHECK(cfg.bulb_path(cfg.selected_target()) == sx_src);
    cfg.experimental_cameras = false;
    CHECK(cfg.bulb_path(cfg.selected_target()) == s2_src && cfg.s5ii.modes.size() == 1);
    CHECK(!deploy_bulb(sx_src, sd, nullptr, "BULB.TXT"));
    CHECK(!deploy_bulb(s2_src, sd, nullptr, "BULBX.TXT"));
    CHECK(!deploy_bulb(s2_src, sd, nullptr, "../out.txt"));
    CHECK(!fs::exists(sd / "BULB.TXT") && !fs::exists(sd / "BULBX.TXT"));
    auto r2 = deploy_bulb(s2_src, sd, nullptr, "BULB.TXT");
    auto rx = deploy_bulb(sx_src, sd, nullptr, "BULBX.TXT");
    CHECK(r2.ok() && rx.ok());
    CHECK(r2->dst.filename() == "BULB.TXT" && rx->dst.filename() == "BULBX.TXT");
    platform::Volume vol;
    vol.mount = sd;
    vol.label = "LUMIX";
    vol.fs_type = "exfat";
    vol.removable = true;
    SdCard card = inspect_card(vol, false);
    CHECK(card.has_bulb && card.has_bulbx && card.bulb_sha256 != card.bulbx_sha256);
    { std::ofstream(sx_src, std::ios::binary) << "S5IIX-BUILD-V2"; }
    auto rx2 = deploy_bulb(sx_src, sd, nullptr, "BULBX.TXT");
    CHECK(rx2.ok() && rx2->replaced_existing && rx2->backup.filename() == "BULBX.BAK");
    CHECK(fs::exists(sd / "BULB.TXT") && fs::exists(sd / "BULBX.TXT") && fs::exists(sd / "BULBX.BAK"));
  }

  // 5. Updates parser finds both BULB.TXT and BULBX.TXT
  {
    const std::string base = "https://github.com/LoredCast/lightbulb/releases/download/";
    const std::string sha1(64, 'a'), sha2(64, 'b');
    nlohmann::json j = nlohmann::json::array({
        {{"tag_name", "nightly-1.10.9"}, {"draft", false}, {"prerelease", true},
         {"assets", nlohmann::json::array({
             {{"name", "BULB.TXT"}, {"browser_download_url", base + "nightly-1.10.9/BULB.TXT"}, {"digest", "sha256:" + sha1}, {"size", 1200000}},
             {{"name", "BULBX.TXT"}, {"browser_download_url", base + "nightly-1.10.9/BULBX.TXT"}, {"digest", "sha256:" + sha2}, {"size", 1250000}},
         })}},
    });
    auto rel = parse_releases(j.dump(), "", true);
    CHECK(rel.ok() && rel->os && rel->os_s5iix);
    CHECK(rel->os->sha256 == sha1 && rel->os_s5iix->sha256 == sha2);
  }

  // 6. Native boot plan for S5 IIX
  auto plan = native::boot_plan(fw::TargetKind::S5IIX);
  CHECK(plan.ok && plan.out.find("BULBX.TXT") != std::string::npos && plan.out.find("504 B") != std::string::npos);
}

int main() {
  struct { const char* name; void (*fn)(); } tests[] = {
      {"activity log file and job details", test_log_and_jobs},
      {"RCM linear stripes, CFA predictors and malformed streams", test_rcm_stripes},
      {"sha256", test_sha256},
      {"clip display names", test_display_file_name},
      {"updates from GitHub", test_updates},
      {"catalog", test_catalog},
      {"guardrails", test_guardrails},
      {"recording modes", test_modes},
      {"apply parity with original bridge", test_apply_parity},
      {"status, stock restore, dry run", test_status_and_restore},
      {"safety hardening (all 7 fixes)", test_safety_hardening},
      {"read-modify-write cells: only the patch's bits", test_rmw_owned_bits},
      {"boot flow and logs", test_boot_flow_and_logs},
      {"RIG! mailbox protocol (as rig.py)", test_rig_mailbox},
      {"RTOS snapshot export and import", test_rt_dump},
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
      {"native USB: op 0x75 only when op 0x48 reads are off", test_native_link_no48},
      {"native USB: a lost reply does not restart a block write", test_write_block_resumes},
      {"commit program read back once per USB session", test_commit_program_once_per_session},
      {"export folder name template and _2 suffix", test_export_folder_name},
      {"direct RAW CinemaDNG 1.4 & SD speed benchmark", test_raw_dng},
      {"RAW calibration, cross-block DPCM, 8/12-bit DNG, de-band", test_raw_calibration},
      {"S5RAW2 10b/12b/lossy codecs, LJ92 CinemaDNG & VirtualDngFs", test_s5raw2_lj92_vdng},
      {"S5RAW2 BRICE2 predictors and BRICE clips from before", test_s5raw2_brice2},
      {"anti-alias (false colour, flat noise, clipped highlights, CFA phases)", test_antialias},
      {"IMX410 1x1 SEN PDAF row auto-detection and Blue interpolation", test_pdaf_row_correction},
      {"Binned and 1x1 Bayer hot/dead pixel correction with optical-PSF guard", test_hot_pixel_correction},
      {"Fast-RAW LOG7/LOG6 decode, SEN 1x1 PDAF, deband, WAV sync & DNG export", test_fast_raw_studio_offload},
      {"Two independent hardware RCM scope stripes", test_rcm_scope},
      {"Table RCM decoder matches the bit-serial reference", test_rcm_fast_decoder},
      {"HW RCM12/RCM14 S5RV decode & CinemaDNG export", test_hw_rcm_s5rv_decode_and_export},
      {"leftover card driver after a pulled card", test_stale_card_driver},
      {"bench test harness (plan, faults, recovery, resume, evidence)", test_harness_suite},
      {"whole-RAM to SD dumper (S5 II, S5 IIX, S9 USB & console)", test_ram_dumper},
      {"HW RCM legacy and current GM curves, single and dual-stripe decode", test_hw_rcm_gm_companding},
      {"SMPTE 12M audio LTC decode, DF rollover, CinemaDNG/BWF sync & mute", test_audio_ltc_and_export},
      {"Computational photo (Focus Stack, HDR Merge, TIFF16) + TC/ISO black level", test_comp_photo_and_tc_blacklevel},
      {"S5 IIX (FW 2.7) catalogs, stock exclusions, shared SD & guardrails", test_s5iix_port_parity},
  };
  for (auto& t : tests) {
    int before = g_fail;
    t.fn();
    std::printf("%s %s\n", g_fail == before ? "[ ok ]" : "[FAIL]", t.name);
  }
  std::printf("\n%d checks passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}

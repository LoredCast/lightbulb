#include "core/native_boot.h"

#include <cstdio>
#include <map>
#include <span>

#include "core/log.h"
#include "lb_assets.h"
#include "nlohmann/json.hpp"

namespace lb::native {

using nlohmann::json;
using std::chrono::milliseconds;

namespace {

// rig.py defaults: warp, background mode, hide GR1, audio
constexpr uint32_t PARAM0 = (1u << 16) | (1u << 18) | (1u << 21) | (1u << 22);

std::span<const unsigned char> loader_for(fw::TargetKind target) {
  return target == fw::TargetKind::S5IIX ? assets::loader_s5iix() : assets::loader();
}

std::vector<uint8_t> le(uint64_t v, int n) {
  std::vector<uint8_t> b;
  for (int i = 0; i < n; ++i) b.push_back(uint8_t(v >> (8 * i)));
  return b;
}
uint32_t u32(const std::vector<uint8_t>& b, size_t o) {
  return uint32_t(b[o]) | uint32_t(b[o + 1]) << 8 | uint32_t(b[o + 2]) << 16 | uint32_t(b[o + 3]) << 24;
}
uint16_t u16(const std::vector<uint8_t>& b, size_t o) { return uint16_t(b[o] | b[o + 1] << 8); }

template <typename... A>
std::string fmt(const char* f, A... a) {
  char buf[400];
  std::snprintf(buf, sizeof buf, f, a...);
  return buf;
}

#define NB_READ(var, expr)                   \
  auto var##_r = (expr);                     \
  if (!var##_r) return err(var##_r.error()); \
  auto var = *var##_r

std::string hex_bytes(const std::vector<uint8_t>& v) {
  std::string s;
  for (auto b : v) s += fmt("%02x", b);
  return s;
}

}  // namespace

ToolOutput boot_plan(fw::TargetKind target) {
  const auto& lay = fw::target_layout(target);
  ToolOutput o;
  o.ok = true;
  o.exit_code = 0;
  o.command = "native boot (dry run)";
  o.out = fmt("Target: %s FW %s\nSD binary: \\%s\nLoader: built in, %zu B\nparam0: 0x%08x (background mode, unlimited)\nDry run: nothing was written.",
              lay.name, lay.version, lay.sd_bin_name, loader_for(target).size(), PARAM0);
  return o;
}

Result<ToolOutput> boot(S5Protocol& cam, bool warm, const StepProgress& progress, fw::TargetKind target) {
  ToolOutput o;
  o.command = "native boot";
  auto say = [&](const std::string& s) { o.out += s + "\n"; };
  auto prog = [&](const std::string& s, float f) { if (progress) progress(s, f); };

  const auto& lay = fw::target_layout(target);
  const uint64_t PAYLOAD_VA = lay.cave_va;
  const uint64_t HANDLER_VA = lay.op66_va;
  const uint64_t PARAM0_VA = lay.cave_va + 0x200;
  const uint64_t SITE_A_VA = lay.sitea_va;
  const uint64_t SITE_B_VA = lay.siteb_va;
  const uint32_t HANDLER_STOCK = lay.op66_stock;
  const uint32_t SITE_A_OK = lay.sitea_stock;
  const uint32_t SITE_A_HOOK = lay.sitea_hook;
  const uint32_t SITE_B_OK = lay.siteb_stock;
  const uint32_t BRANCH_WORD = lay.op66_branch;
  auto read_anchor32 = [&](uint64_t va) -> Result<uint32_t> {
    if (target == fw::TargetKind::S5II) return cam.read32_48(va);
    auto b = cam.read_bytes75(va, 4);
    if (!b) return err(b.error());
    cam.pace_read();
    return u32(*b, 0);
  };

  prog("Checking camera state", 0.05f);
  NB_READ(w_h, read_anchor32(HANDLER_VA));
  NB_READ(w_a, read_anchor32(SITE_A_VA));
  NB_READ(w_b, read_anchor32(SITE_B_VA));
  say(fmt("Target: %s FW %s (\\%s)", lay.name, lay.version, lay.sd_bin_name));
  say(fmt("Anchors: op66=0x%08x siteA=0x%08x siteB=0x%08x", w_h, w_a, w_b));
  // The live menu, warm loader and legacy shortcut all use the same branch.
  // Never remove it from the host, even if a stale BOOT marker is present.
  if (w_a == SITE_A_HOOK)
    return err("Lightbulb is running or starting. Wait for startup, then use Exit to Stock before starting again.");
  if (w_h == BRANCH_WORD && w_a == SITE_A_OK && w_b == SITE_B_OK)
    return err("USB patches or recording modes are armed in this camera session. "
               "Switch the camera off and on (or pull the battery for 5 s), then start Lightbulb first.");
  if (w_h != HANDLER_STOCK || w_a != SITE_A_OK || w_b != SITE_B_OK)
    return err("The camera is not in a clean state. Switch it off and on, start service mode again and retry. "
               "(" + fmt("op66 0x%08x, siteA 0x%08x, siteB 0x%08x", w_h, w_a, w_b) + ")");
  // During a warm load the callback restores site A before opening the SD binary.
  // Check its retained status too, before any write to the shared workspace.
  auto check_resume = [&]() -> Status {
    NB_READ(resume, read_anchor32(0x10F937BF0));
    if (resume == 3 || resume == 4 || resume == 6 || resume == 7)
      return err("Camera auto-start is busy. Wait for it to finish before starting Lightbulb.");
    return {};
  };
  LB_TRY(check_resume());
  cam.pause(milliseconds(50));

  auto blob = loader_for(lay.kind);
  std::vector<uint8_t> loader(blob.begin(), blob.end());
  bool skip = false;
  if (warm) {
    prog("Checking warm-boot loader", 0.15f);
    NB_READ(first4, read_anchor32(PAYLOAD_VA));
    NB_READ(path4, read_anchor32(PAYLOAD_VA + 0x210));
    skip = first4 == u32(loader, 0) && path4 == 0x4C55425Cu;  // "\BUL"
    if (skip) say("Warm boot: the loader is already in the camera");
  }
  if (!skip) {
    LB_TRY(cam.write_block(PAYLOAD_VA, loader, [&](size_t done, size_t total) {
      if ((done & 15) == 0 || done == total)
        prog("Uploading loader (" + std::to_string(done) + " / " + std::to_string(total) + " B)",
             0.15f + 0.65f * float(done) / float(std::max<size_t>(1, total)));
    }));
  }
  // Upload can span a USB reconnect. Check ownership again before triggering.
  LB_TRY(check_resume());
  NB_READ(input_now, read_anchor32(SITE_A_VA));
  if (input_now != SITE_A_OK) return err("Camera input changed during startup. Check camera status.");
  prog("Arming boot trigger", 0.85f);
  LB_TRY(cam.write_block(PARAM0_VA, le(PARAM0, 8)));
  LB_TRY(cam.write_block(PAYLOAD_VA + 0x2C0, le(0, 4)));

  NB_READ(hb, cam.read_bytes75(HANDLER_VA, 4));
  {
    if (u32(hb, 0) != HANDLER_STOCK) return err(fmt("Refusing to start: the handler is 0x%08x", u32(hb, 0)));
    LB_TRY(cam.write_block(HANDLER_VA, le(BRANCH_WORD, 4)));
    NB_READ(back, cam.read_bytes75(HANDLER_VA, 4));
    if (u32(back, 0) != BRANCH_WORD) return err("Starting failed: the branch did not read back correctly");
  }

  prog(std::string("Starting ") + lay.sd_bin_name + " on camera", 0.92f);
  auto reply = cam.trigger66(4000);
  o.ok = true;
  o.exit_code = 0;
  if (!reply) {
    say("Start sent, but the camera did not answer in time. Watch the status: it may still be starting.");
    return o;
  }
  prog("Reading loader report", 0.96f);
  auto d = cam.read_bytes75(PAYLOAD_VA + 0x2B0, 24);
  if (!d) {
    say("Start sent. Could not read the loader report: " + d.error());
    return o;
  }
  uint16_t open_rc = u16(*d, 0), read_rc = u16(*d, 4), close_rc = u16(*d, 8);
  uint32_t nbytes = u32(*d, 12), done = u32(*d, 16), rc = u32(*d, 20);
  say(fmt("Loader report: done=0x%08x dfs_open=0x%04x dfs_read=0x%04x dfs_close=0x%04x bytes=%u main_rc=0x%08x", done,
          open_rc, read_rc, close_rc, nbytes, rc));
  auto fail = [&](const std::string& why) {
    say(why);
    o.err = why;
    o.ok = false;
    o.exit_code = 1;
  };
  if (done != 0x44444444) fail("The loader did not finish.");
  else if (open_rc != 0) fail(fmt("The camera could not open %s. Install it on the card in slot 1.", lay.sd_bin_name));
  else if (nbytes == 0) fail(fmt("%s on the card is empty or could not be read.", lay.sd_bin_name));
  else if ((rc > 0 && rc < 0xE000) || (rc >= 0x01000000 && rc < 0x02000000)) say(fmt("Started (%u bytes loaded).", nbytes));
  else if (rc == 0xE004) fail(fmt("%s is built for a different camera model or firmware.", lay.sd_bin_name));
  else fail("Lightbulb was loaded but reported an error.");
  return o;
}

// ------------------------------------------------------------------ ISP audit
namespace {

struct Region { const char* name; uint64_t va; int len; };
constexpr Region kDram[] = {
    {"tdnr_movie_scale_tbl", 0x10F883E7E, 42}, {"tdnr_bldof_packed", 0x10F881BD8, 16}, {"pq_pro_b2b_elf", 0x110C85C68, 0x140},
    {"pq_3dnr_live_ctx", 0x110C89638, 0x90},   {"imx410_mode_ptr", 0x1172B1220, 8}};
constexpr Region kMmio[] = {
    {"b2b_elf_mmio", 0x16200800, 16},   {"b2r_hpf_mmio", 0x16220970, 56},   {"ltm_hf_strength", 0x16240A3C, 4},
    {"ltm_blend_ctrl", 0x16240A90, 4},  {"ltm_blend_lut", 0x16240B3C, 24},  {"tdnr0_frm_ctl", 0x162C0040, 8},
    {"tdnr0_fmden", 0x162C0400, 4},     {"tdnr0_bld", 0x162C0470, 36},      {"tdnr0_wght", 0x162C04B0, 88},
    {"tdnr0_spnr0_en", 0x162C0680, 4},  {"tdnr0_spnr1_en", 0x162C0700, 4},  {"tdnr0_alpha", 0x162C0780, 8},
    {"r2y_ynr", 0x16302F00, 32},        {"r2y_edge_nr", 0x16302F40, 8},     {"r2y_high_edge", 0x16302F80, 40},
    {"r2y_med_edge", 0x16303000, 40},   {"r2y_low_edge", 0x16303080, 32},   {"r2y_edge_detail", 0x16303100, 8},
    {"r2y_edge_comp", 0x16303180, 16}, {"r2y_edge_curve", 0x16303214, 12}, {"r2y_slpf", 0x16303300, 12}, {"r2y_clpf", 0x16303400, 24},
    {"r2y_color_sup", 0x16303480, 64}, {"cnr_otf_c_en", 0x16405000, 4},    {"cnr_otf_c_sub", 0x16405038, 32},
    {"cnr_otf_c_mid", 0x16405080, 4},   {"cnr_otf_c_low", 0x164050B0, 4},   {"cnr_otf_c_edge", 0x16405100, 4},
    {"cnr_otf_y_en", 0x16405D00, 8},    {"cnr_ofl_c_en", 0x16402000, 4},    {"cnr_ofl_y_en", 0x16402D00, 8}};

}  // namespace

Result<ToolOutput> isp_audit(S5Protocol& cam, std::string& raw_json_out) {
  NB_READ(model, cam.read_bytes75(0x10F93601C, 2));
  NB_READ(fw, cam.read_bytes75(0x10F936008, 4));
  std::map<std::string, std::vector<uint8_t>> dram;
  std::map<std::string, std::vector<uint32_t>> mm;
  json jd = json::object(), jm = json::object();
  for (auto& r : kDram) {
    NB_READ(b, cam.read_bytes75(r.va, size_t(r.len)));
    cam.pause(milliseconds(4));
    dram[r.name] = b;
    jd[r.name] = {{"va", fmt("0x%09llx", (unsigned long long)r.va)}, {"len", r.len}, {"bytes", hex_bytes(b)}};
  }
  for (auto& r : kMmio) {
    std::vector<uint8_t> raw;
    for (int off = 0; off < r.len; off += 4) {
      NB_READ(w, cam.read32_48(r.va + uint64_t(off)));
      mm[r.name].push_back(w);
      for (auto x : le(w, 4)) raw.push_back(x);
    }
    jm[r.name] = {{"va", fmt("0x%09llx", (unsigned long long)r.va)}, {"len", r.len}, {"bytes", hex_bytes(raw)}};
  }

  json stages = json::array();
  int active = 0;
  auto add = [&](const char* id, const char* name, bool on, const std::string& summary, const char* va) {
    active += on;
    stages.push_back({{"stage", id}, {"name", name}, {"active", on}, {"summary", summary}, {"va", va}});
  };
  auto nz = [](const std::vector<uint32_t>& v, size_t from) {
    int n = 0;
    for (size_t i = from; i < v.size(); ++i) n += v[i] != 0;
    return n;
  };
  auto& elf = dram["pq_pro_b2b_elf"];
  int scaled = 0;
  for (size_t i = 0; i < 18; ++i) scaled += u16(elf, 0x9E + 2 * i) != 0;
  add("1_B2B_ELF", "PRO/B2B RAW Spatial ELF NR", u32(elf, 0x34) || scaled,
      fmt("elf_en=0x%x scaled_nz=%d/18", u32(elf, 0x34), scaled), "0x1_10C8_5C9C");
  auto& b2r = mm["b2r_hpf_mmio"];
  add("2_B2R_HPF", "B2R Demosaic High-Pass Filter", b2r[0] & 1, fmt("ctl=0x%08x nz=%d/%d", b2r[0], nz(b2r, 0), int(b2r.size())), "0x1622_0970");
  auto& lut = mm["ltm_blend_lut"];
  uint32_t hf = mm["ltm_hf_strength"][0];
  bool ltm = hf != 0;
  for (int i = 0; i < 3; ++i) ltm |= lut[i] != 0 && lut[i] != 0x04000400;
  add("3_LTM", "LTM Local Tone Mapping / HF", ltm, fmt("hf=0x%x bld=0x%x lut0=0x%08x", hf, mm["ltm_blend_ctrl"][0], lut[0]), "0x1624_0A3C");
  auto& al = mm["tdnr0_alpha"];
  add("4a_TDNR_TEMP", "TDNR0 3D Temporal NR", !(al[0] == 1 && al[1] == 0x00FFFFFF),
      fmt("nr0=0x%04x Wght0=%u BLDBD=0x%08x ALPHASEL=%u ALPHAVAL=0x%06x", unsigned(u16(dram["tdnr_movie_scale_tbl"], 0)),
          mm["tdnr0_wght"][0] & 0xFFFF, mm["tdnr0_bld"][8], al[0], al[1]), "0x162C_04B0 / 0x162C_0780");
  uint32_t sp0 = mm["tdnr0_spnr0_en"][0], sp1 = mm["tdnr0_spnr1_en"][0];
  add("4b_TDNR_SPNR", "TDNR0 Spatial NR (SPNR0/1)", sp0 | sp1, fmt("SPNR0EN=0x%x SPNR1EN=0x%x", sp0, sp1), "0x162C_0680 / 0x162C_0700");
  auto& ynr = mm["r2y_ynr"];
  add("5a_R2Y_YNR", "R2Y Luma Noise Reduction", ynr[0] & 3, fmt("ctl=0x%08x params_nz=%d/%d", ynr[0], nz(ynr, 1), int(ynr.size()) - 1), "0x1630_2F00");
  auto& enr = mm["r2y_edge_nr"];
  add("5b_R2Y_EDGENR", "R2Y Edge Noise Reduction", enr[0] & 1, fmt("ctl=0x%08x param=0x%08x", enr[0], enr[1]), "0x1630_2F40");
  uint32_t he = mm["r2y_high_edge"][0], me = mm["r2y_med_edge"][0], lo = mm["r2y_low_edge"][0];
  add("5c_R2Y_EDGE", "R2Y Sharpening (High/Med/Low Edge)", (he | me | lo) & 1,
      fmt("High=0x%08x(%d) Med=0x%08x(%d) Low=0x%08x(%d)", he, int(he & 1), me, int(me & 1), lo, int(lo & 1)), "0x1630_2F80 / 3000 / 3080");
  uint32_t ed = mm["r2y_edge_detail"][0], ec = mm["r2y_edge_curve"][0];
  add("5d_R2Y_EDGEDETAIL", "R2Y Edge Dot-Noise & CRef Edge Adj", (ed & 0x11) | (ec & 1), fmt("detail=0x%08x curve=0x%08x", ed, ec), "0x1630_3100 / 0x1630_3214");
  uint32_t sl = mm["r2y_slpf"][0], cl = mm["r2y_clpf"][0], cs = mm["r2y_color_sup"][0];
  add("5e_R2Y_LPF", "R2Y Skin LPF & Color NR", (sl & 0x1110011) | (cl & 0x11), fmt("SLPF=0x%08x CLPF=0x%08x", sl, cl), "0x1630_3300 / 0x1630_3400");
  add("5f_R2Y_COLORSUP", "R2Y Color Suppression", cs & 1, fmt("ctl=0x%08x", cs), "0x1630_3480");
  uint32_t oc = mm["cnr_otf_c_en"][0], oy = mm["cnr_otf_y_en"][0];
  add("6_CNR_OTF", "Post-R2Y OTF Chroma & Luma NR", (oc | oy) & 1,
      fmt("OTF_C=0x%x (mid=%u low=%u edge=%u) OTF_Y=0x%x", oc, mm["cnr_otf_c_mid"][0], mm["cnr_otf_c_low"][0],
          mm["cnr_otf_c_edge"][0], oy), "0x1640_5000 / 0x1640_5D00");

  json j{{"schema", "s5ii-b22-isp-pipeline-audit-v1"},
         {"timestamp_utc", format_time(std::chrono::system_clock::now(), true)},
         {"label", "studio_native"},
         {"identity",
          {{"model_u16", hex(u16(model, 0), 4)},
           {"fw_u32", hex(u32(fw, 0))},
           {"identity_ok", fw::target_layout(u16(model, 0), uint16_t(u32(fw, 0) & 0xFFFF)) != nullptr}}},
         {"dram", jd},
         {"mmio", jm},
         {"decoded", {{"stage_count", int(stages.size())}, {"active_count", active}, {"stages", stages}}}};
  raw_json_out = j.dump();
  ToolOutput o;
  o.ok = true;
  o.exit_code = 0;
  o.command = "native ISP audit";
  o.out = fmt("%d of %d stages active", active, int(stages.size()));
  return o;
}

}  // namespace lb::native

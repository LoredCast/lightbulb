#include "core/catalog.h"

#include <algorithm>
#include <stdexcept>

#include "lb_assets.h"
#include "nlohmann/json.hpp"

namespace lb {

using nlohmann::json;

std::optional<OpKind> parse_kind(const std::string& s) {
  if (s == "dram16") return OpKind::Dram16;
  if (s == "dram32") return OpKind::Dram32;
  if (s == "dram32_rmw") return OpKind::Dram32Rmw;
  if (s == "code32") return OpKind::Code32;
  if (s == "mmio32") return OpKind::Mmio32;
  if (s == "mmio32_rmw") return OpKind::Mmio32Rmw;
  return std::nullopt;
}

const char* kind_name(OpKind k) {
  switch (k) {
    case OpKind::Dram16: return "dram16";
    case OpKind::Dram32: return "dram32";
    case OpKind::Dram32Rmw: return "dram32_rmw";
    case OpKind::Code32: return "code32";
    case OpKind::Mmio32: return "mmio32";
    case OpKind::Mmio32Rmw: return "mmio32_rmw";
  }
  return "?";
}

const Patch* Catalog::find(const std::string& id) const {
  for (auto& p : patches)
    if (p.id == id) return &p;
  return nullptr;
}

std::vector<std::string> Catalog::groups() const {
  std::vector<std::string> g;
  for (auto& p : patches)
    if (std::find(g.begin(), g.end(), p.group) == g.end()) g.push_back(p.group);
  return g;
}

Result<Catalog> parse_catalog(const std::string& text) {
  try {
    json j = json::parse(text);
    Catalog c;
    c.os_version = j.value("os_version", "");
    c.fw_target = j.value("fw_target", "");
    for (auto& jp : j.at("patches")) {
      Patch p;
      p.id = jp.at("id");
      p.name = jp.at("name");
      p.group = jp.at("group");
      p.desc = jp.value("desc", "");
      auto pk = parse_kind(jp.at("probe").at("kind"));
      if (!pk) return err("Unknown probe kind in patch " + p.id);
      p.probe_kind = *pk;
      p.probe_addr = jp.at("probe").at("addr");
      for (auto& jc : jp.at("choices")) {
        PatchChoice ch;
        ch.label = jc.at("label");
        ch.probe_val = jc.value("probe_val", 0u);
        for (auto& jo : jc.at("ops")) {
          auto k = parse_kind(jo.at("kind"));
          if (!k) return err("Unknown op kind in patch " + p.id);
          PatchOp op{*k, jo.at("addr").get<uint64_t>(), jo.at("val").get<uint32_t>(), std::nullopt};
          if (jo.contains("stock")) op.stock = jo.at("stock").get<uint32_t>();
          op.clear_mask = jo.value("clear_mask", 0u);
          op.count = jo.value("count", 1);
          op.stride = jo.value("stride", 0);
          ch.ops.push_back(op);
        }
        p.choices.push_back(std::move(ch));
      }
      if (p.choices.empty()) return err("Patch " + p.id + " has no choices");
      c.patches.push_back(std::move(p));
    }
    return c;
  } catch (const std::exception& e) {
    return err(std::string("Catalog JSON is invalid: ") + e.what());
  }
}

const Catalog& builtin_catalog() {
  static const Catalog cat = [] {
    auto bytes = lb::assets::catalog_json();
    auto r = parse_catalog(std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
    if (!r) throw std::runtime_error(r.error());  // build-time asset; a failure here is a packaging bug
    return std::move(r.value());
  }();
  return cat;
}

const Catalog& builtin_catalog_for(fw::TargetKind target) {
  if (target != fw::TargetKind::S5IIX) return builtin_catalog();
  static const Catalog cat = [] {
    auto bytes = lb::assets::catalog_s5iix_json();
    auto r = parse_catalog(std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
    if (!r) throw std::runtime_error(r.error());
    return std::move(r.value());
  }();
  return cat;
}

}  // namespace lb

// The Lightbulb OS patch catalog, loaded from the embedded
// assets/catalog/patches.json. The JSON is generated 1:1 from the original
// bridge's build_patch_catalog() by tools/gen_catalog.py, so the data stays
// in one place and parity can be re-checked whenever the firmware side changes.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/camera_consts.h"
#include "core/result.h"

namespace lb {

enum class OpKind { Dram16, Dram32, Dram32Rmw, Code32, Mmio32, Mmio32Rmw };

std::optional<OpKind> parse_kind(const std::string& s);
const char* kind_name(OpKind k);
inline bool is16(OpKind k) { return k == OpKind::Dram16; }

struct PatchOp {
  OpKind kind;
  uint64_t addr;
  uint32_t val;
  std::optional<uint32_t> stock;  // code32: expected original instruction
  uint32_t clear_mask = 0;        // *_rmw
  int count = 1;
  int stride = 0;  // 0 => natural width
  int effective_stride() const { return stride ? stride : (is16(kind) ? 2 : 4); }
};

struct PatchChoice {
  std::string label;
  uint32_t probe_val = 0;
  std::vector<PatchOp> ops;
};

struct Patch {
  std::string id, name, group, desc;
  OpKind probe_kind;
  uint64_t probe_addr;
  std::vector<PatchChoice> choices;
  bool experimental() const { return name.find("[EXP]") != std::string::npos; }
};

struct Catalog {
  std::string os_version, fw_target;
  std::vector<Patch> patches;
  const Patch* find(const std::string& id) const;
  std::vector<std::string> groups() const;  // in catalog order
};

Result<Catalog> parse_catalog(const std::string& json_text);
const Catalog& builtin_catalog();  // parsed once from the embedded asset (S5 II FW 3.7)
const Catalog& builtin_catalog_for(fw::TargetKind target);

}  // namespace lb

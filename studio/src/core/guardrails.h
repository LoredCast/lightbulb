// Hard-coded volatile-RAM write guardrails, mirroring kernel/kern_patches.c and
// the original bridge's _addr_allowed(). Nothing outside these windows is ever
// written, whatever the catalog says.
#pragma once

#include <cstdint>

#include "core/camera_consts.h"
#include "core/catalog.h"

namespace lb {

constexpr uint64_t kUncachedDelta = 0x300000000ull;

bool addr_allowed(OpKind kind, uint64_t addr);
bool addr_allowed(fw::TargetKind target, OpKind kind, uint64_t addr);
// Allows restoring previously backed-up cells even if they are now blocked for new writes
// (e.g. legacy 0x10F870000..0x10F8B0000 backups from older Studio versions), while still
// strictly blocking cave, handler, flash, and arbitrary addresses.
bool restore_addr_allowed(OpKind kind, uint64_t addr);
bool restore_addr_allowed(fw::TargetKind target, OpKind kind, uint64_t addr);
uint64_t to_uncached(uint64_t va);

}  // namespace lb

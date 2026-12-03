// Hard-coded volatile-RAM write guardrails, mirroring kernel/kern_patches.c and
// the original bridge's _addr_allowed(). Nothing outside these windows is ever
// written, whatever the catalog says.
#pragma once

#include <cstdint>

#include "core/catalog.h"

namespace lb {

constexpr uint64_t kUncachedDelta = 0x300000000ull;

bool addr_allowed(OpKind kind, uint64_t addr);
uint64_t to_uncached(uint64_t va);

}  // namespace lb

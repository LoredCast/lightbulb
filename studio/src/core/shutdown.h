// Set once when the app is closing, so slow camera and process work stops at the
// next safe point (between USB transfers, never in the middle of one).
#pragma once
#include <atomic>

namespace lb {
inline std::atomic<bool> g_stopping{false};
inline bool stopping() { return g_stopping.load(std::memory_order_relaxed); }
}  // namespace lb

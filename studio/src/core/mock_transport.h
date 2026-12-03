#pragma once

#include <map>
#include <memory>

#include "core/transport.h"

namespace lb {

// Offline simulator ported from the original MockTransport, plus a little state
// so demo mode can walk through boot -> running -> back to REC.
class MockLink : public Link {
 public:
  MockLink();
  std::string describe() const override { return "Demo camera (simulated)"; }
  bool is_mock() const override { return true; }

  Result<uint32_t> read32(uint64_t va) override;
  Result<std::vector<uint8_t>> read_bytes(uint64_t va, size_t len) override;
  Status write32(uint64_t va, uint32_t val) override;
  Status run_op66() override;

  Result<ToolOutput> boot(bool dry_run, bool warm) override;
  Result<ToolOutput> rig(RigAction a) override;
  Result<ToolOutput> isp_audit(std::string& raw_json_out) override;

  const std::vector<std::pair<uint64_t, uint32_t>>& writes() const { return writes_; }
  void clear_writes() { writes_.clear(); }

 private:
  std::map<uint64_t, uint32_t> mem_;
  std::vector<std::pair<uint64_t, uint32_t>> writes_;
  bool os_running_ = false;
  uint32_t uptime_ms_ = 0;
};

}  // namespace lb

// Live camera over native USB (S5Protocol on a UsbPipe). No Python needed for
// memory access, patches, status, logs or RIG! module commands. Boot and the
// ISP audit still run the s5ii_os tools; the device is released first.
#pragma once

#include <functional>
#include <memory>

#include "core/helper_transport.h"
#include "core/s5_protocol.h"
#include "core/transport.h"

namespace lb {

class NativeUsbLink final : public Link {
 public:
  using PipeOpener = std::function<Result<std::unique_ptr<UsbPipe>>()>;

  static Result<std::unique_ptr<NativeUsbLink>> open(LiveConfig cfg, PipeOpener opener,
                                                     S5Protocol::Options opt = {});

  std::string describe() const override;
  bool is_mock() const override { return false; }
  void configure_monitor(const lb_body_t& body) override {
    if (proto_) proto_->configure_monitor(body);
  }
  void set_target(fw::TargetKind t) override { target_ = t; }
  bool gone() const override { return proto_ && proto_->pipe().gone(); }

  Result<uint16_t> read16(uint64_t va) override;
  Status write16(uint64_t va, uint16_t val) override;
  Result<uint32_t> read32(uint64_t va) override;
  Result<std::vector<uint8_t>> read_bytes(uint64_t va, size_t len) override;
  Status write32(uint64_t va, uint32_t val) override;
  Status write32_changed(uint64_t va, uint32_t old_val, uint32_t new_val) override;
  Status write_block(uint64_t va, const std::vector<uint8_t>& data, const ByteProgress& progress = {}) override;
  Status run_op66() override;

  Result<ToolOutput> boot(bool dry_run, bool warm) override;
  Result<ToolOutput> boot(bool dry_run, bool warm, const StepProgress& progress) override;
  Result<ToolOutput> rig(RigAction a) override;
  Result<ToolOutput> isp_audit(std::string& raw_json_out) override;

  void release() { proto_.reset(); new_epoch(); }
  const S5Protocol* protocol() const { return proto_.get(); }

 private:
  NativeUsbLink(LiveConfig cfg, PipeOpener o, S5Protocol::Options opt)
      : cfg_(std::move(cfg)), opener_(std::move(o)), opt_(std::move(opt)) {}
  Result<S5Protocol*> proto();

  LiveConfig cfg_;
  PipeOpener opener_;
  S5Protocol::Options opt_;
  std::unique_ptr<S5Protocol> proto_;
  fw::TargetKind target_ = fw::TargetKind::S5II;
  std::string last_pipe_ = "not connected";
};

}  // namespace lb

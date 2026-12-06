// Starting Lightbulb and the ISP audit without Python (phones, or a PC without the
// Lightbulb folder). Straight ports of rig.py cmd_boot (background mode, default
// options) and b22_isp_pipeline_audit.py; tests compare every USB transfer.
#pragma once

#include <string>

#include "core/s5_protocol.h"
#include "core/transport.h"

namespace lb::native {

Result<ToolOutput> boot(S5Protocol& cam, bool warm, const StepProgress& progress = {}, bool headless = false);
ToolOutput boot_plan();  // what a dry run prints
Result<ToolOutput> isp_audit(S5Protocol& cam, std::string& raw_json_out);

}  // namespace lb::native

#ifndef CROSSDESK_GUI_FEATURES_AGENT_TELEMETRY_H_
#define CROSSDESK_GUI_FEATURES_AGENT_TELEMETRY_H_

#include <string>

#include "features/account/account_client.h"

namespace crossdesk::telemetry {

struct CommandExecResult {
  std::string status = "completed";  // completed or failed
  std::string output;
  int exit_code = 0;
};

// Collects lightweight system health metrics (CPU, RAM, Disk, OS, uptime, user, local IP).
account::TelemetryPayload CollectSystemTelemetry(
    const std::string& device_id, const std::string& app_version);

// Executes a headless diagnostic or shell command safely with output capture.
CommandExecResult ExecuteHeadlessCommand(const std::string& command_type,
                                         const std::string& command_arg);

}  // namespace crossdesk::telemetry

#endif  // CROSSDESK_GUI_FEATURES_AGENT_TELEMETRY_H_

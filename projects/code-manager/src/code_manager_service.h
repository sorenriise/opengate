// The stub Code Manager service (docs/REQ-CODE-MANAGER.md), separate from
// main() so that tests can run it against a fake or a real MQTT client.
#ifndef OPENGATE_CODE_MANAGER_SERVICE_H
#define OPENGATE_CODE_MANAGER_SERVICE_H

#include <cstdint>
#include <string>

#include "opengate/code_manager.h"
#include "opengate/config.h"
#include "opengate/diagnostic.h"
#include "opengate/mqtt_client.h"
#include "opengate/posix/connection_report.h"
#include "opengate/posix/console.h"

namespace opengate::code_manager {

// The manager's MQTT settings: the inventory subscription, and an inbound
// queue for the retained inventories of several Validators.
ManagedMqttConfig code_manager_mqtt_config(const NodeConfig& config);

class CodeManagerService : private CodeManagerObserver {
 public:
  // `config` must be a valid code_manager configuration. All references must
  // outlive the service.
  CodeManagerService(const NodeConfig& config, MqttClient& client, WallClock& wall_clock,
                     MonotonicClock& monotonic_clock, IdGenerator& ids, posix::Console& console);

  // One turn of the service loop. Never blocks on the broker.
  void poll();

  const CodeManagerCounters& counters() const { return manager_.counters(); }
  std::uint64_t unexpected_messages() const { return unexpected_messages_; }
  // One line with the counters, for the service log.
  std::string summary() const;

 private:
  void inventory_rejected(const char* reason) override;
  void inventory_compared(std::string_view validator_id, bool retained, std::size_t mismatches,
                          std::size_t published) override;

  void report_connection();

  MqttClient& client_;
  posix::Console& console_;
  posix::ConnectionReport connection_;
  StubDesiredBlocks desired_;
  DiagnosticPublisher diagnostics_;
  CodeManager manager_;

  std::uint32_t reported_generation_ = 0;
  std::uint64_t unexpected_messages_ = 0;
};

}  // namespace opengate::code_manager

#endif  // OPENGATE_CODE_MANAGER_SERVICE_H

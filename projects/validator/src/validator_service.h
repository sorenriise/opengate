// The Keycode Validator service (docs/REQ-KEYCODE-VALIDATOR.md), separate
// from main() so that tests can run it against a fake or a real MQTT client.
//
// The service keeps its local block table provisioned and reports what is
// installed (§3), and decides keypad events against that table (§4): feedback
// to the keypad, the open command for an accepted code, and an audit record.
#ifndef OPENGATE_VALIDATOR_SERVICE_H
#define OPENGATE_VALIDATOR_SERVICE_H

#include <cstdint>
#include <string>

#include "opengate/config.h"
#include "opengate/credential_table.h"
#include "opengate/diagnostic.h"
#include "opengate/mqtt_client.h"
#include "opengate/posix/connection_report.h"
#include "opengate/posix/console.h"
#include "opengate/validator_credentials.h"
#include "opengate/validator_decisions.h"

namespace opengate::validator {

// The Validator's MQTT settings: the block and keypad event subscriptions, and
// an inbound queue that holds a complete repair (50 blocks) arriving at once.
ManagedMqttConfig validator_mqtt_config(const NodeConfig& config);

class ValidatorService : private ValidatorCredentialsObserver,
                         private ValidatorDecisionsObserver {
 public:
  // `config` must be a valid validator configuration and `table` already
  // recovered. All references must outlive the service.
  ValidatorService(const NodeConfig& config, MqttClient& client, WallClock& wall_clock,
                   MonotonicClock& monotonic_clock, CredentialTable& table,
                   posix::Console& console);

  // One turn of the service loop. Never blocks on the broker.
  void poll();

  const ValidatorCredentialCounters& counters() const { return credentials_.counters(); }
  const ValidatorDecisionCounters& decision_counters() const { return decisions_.counters(); }
  std::uint64_t unexpected_messages() const { return unexpected_messages_; }
  // One line with the counters, for the service log.
  std::string summary() const;

 private:
  void block_installed(std::size_t index) override;
  void block_rejected(const char* reason) override;
  void block_persist_failed(std::size_t index) override;
  void event_decided(const KeycodeDecision& decision) override;
  void retained_event_discarded() override;

  void report_connection();
  void report_recovery_faults();

  MqttClient& client_;
  CredentialTable& table_;
  posix::Console& console_;
  posix::ConnectionReport connection_;
  DiagnosticPublisher diagnostics_;
  ValidatorCredentials credentials_;
  ValidatorDecisions decisions_;

  std::uint32_t reported_generation_ = 0;
  bool recovery_faults_reported_ = false;
  std::uint64_t unexpected_messages_ = 0;
};

}  // namespace opengate::validator

#endif  // OPENGATE_VALIDATOR_SERVICE_H

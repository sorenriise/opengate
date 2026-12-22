#include "validator_service.h"

#include <utility>
#include <vector>

namespace opengate::validator {
namespace {

// Indices of the blocks whose stored copy was unusable at startup.
Json faulty_block_indices(const CredentialTable& table) {
  Json indices = Json::array();
  for (std::size_t index = 0; index < kBlockCount; ++index) {
    if (table.fault(index) != BlockFault::None) {
      indices.push_back(index);
    }
  }
  return indices;
}

}  // namespace

ManagedMqttConfig validator_mqtt_config(const NodeConfig& config) {
  // Keypad events last, see ValidatorDecisions::subscriptions().
  std::vector<MqttSubscription> subscriptions = ValidatorCredentials::subscriptions(config.area);
  for (MqttSubscription& subscription : ValidatorDecisions::subscriptions(config.area)) {
    subscriptions.push_back(std::move(subscription));
  }
  ManagedMqttConfig mqtt = node_mqtt_config(config, std::move(subscriptions));
  mqtt.inbound_queue_capacity = 128;
  return mqtt;
}

ValidatorService::ValidatorService(const NodeConfig& config, MqttClient& client,
                                   WallClock& wall_clock, MonotonicClock& monotonic_clock,
                                   CredentialTable& table, posix::Console& console)
    : client_(client),
      table_(table),
      console_(console),
      diagnostics_(client, wall_clock, monotonic_clock, config.area, config.node_id),
      credentials_(client, wall_clock, monotonic_clock, table, config.area, config.node_id,
                   this),
      decisions_(client, wall_clock, table, config.area, config.node_id, this) {
  const CredentialTable::Recovery& recovery = table_.recovery();
  Json details = Json::object();
  details["blocks_restored"] = recovery.restored;
  details["storage_faults"] = recovery.faults;
  diagnostics_.set_boot_record("Keycode Validator started", std::move(details));

  console_.info("restored " + std::to_string(recovery.restored) +
                " stored credential blocks; the other indices are empty");
  for (std::size_t index = 0; index < kBlockCount; ++index) {
    if (table_.fault(index) != BlockFault::None) {
      console_.error("stored block " + std::to_string(index) + " is unusable (" +
                     block_fault_name(table_.fault(index)) +
                     "); it is treated as empty until the Code Manager replaces it");
    }
  }
  recovery_faults_reported_ = recovery.faults == 0;
}

void ValidatorService::poll() {
  client_.poll();
  report_connection();
  diagnostics_.poll();
  report_recovery_faults();

  MqttMessage message;
  while (client_.receive(message)) {
    if (!credentials_.handle(message) && !decisions_.handle(message)) {
      ++unexpected_messages_;
    }
  }
  credentials_.poll();
}

void ValidatorService::report_connection() {
  const MqttStatus status = client_.status();
  if (status.connected != was_connected_) {
    was_connected_ = status.connected;
    if (status.connected) {
      console_.info("connected to the broker");
    } else {
      console_.warning(std::string("broker connection lost (") +
                       mqtt_failure_name(status.last_failure) +
                       "); reconnecting. Installed blocks stay in use");
    }
  }
  if (status.subscriptions_settled && status.generation != reported_generation_) {
    reported_generation_ = status.generation;
    if (status.subscriptions_refused > 0) {
      // Both subscriptions are required: without them corrections cannot
      // arrive, or no events do. Nothing is authorized or reported.
      console_.error("the broker refused a required subscription; no code is accepted and "
                     "no inventory is reported on this connection");
    }
  }
}

// Storage faults found at startup are reported once, on the first connection
// that takes the record. Block indices only: never bytes or digests.
void ValidatorService::report_recovery_faults() {
  if (recovery_faults_reported_ || !diagnostics_.boot_reported()) {
    return;
  }
  Json details = Json::object();
  details["operation"] = "recover";
  details["block_indices"] = faulty_block_indices(table_);
  recovery_faults_reported_ =
      diagnostics_.report(DiagnosticLevel::Error, "storage_fault",
                          "Stored credential blocks were unusable and are treated as empty",
                          std::move(details));
}

void ValidatorService::block_installed(std::size_t index) {
  console_.info("installed credential block " + std::to_string(index));
}

void ValidatorService::block_rejected(const char* reason) {
  console_.warning(std::string("rejected a credential block message (") + reason +
                   "); installed blocks are unchanged");
}

void ValidatorService::block_persist_failed(std::size_t index) {
  console_.error("cannot store credential block " + std::to_string(index) +
                 "; the previous block stays in use");
  Json details = Json::object();
  details["operation"] = "store";
  details["block_indices"] = Json::array({index});
  diagnostics_.report(DiagnosticLevel::Error, "storage_fault",
                      "A credential block could not be stored; the previous block stays in use",
                      std::move(details));
}

// Never the submitted code: the decision does not carry it.
void ValidatorService::event_decided(const KeycodeDecision& decision) {
  const KeycodeAudit& audit = decision.audit;
  std::string text = (audit.accepted ? "accepted" : "rejected") + std::string(" a code from ") +
                     (audit.node_id ? "keypad " + *audit.node_id : "an unidentified keypad") +
                     " (" + audit.reason + ")";
  if (audit.accepted) {
    text += decision.command_sent
                ? "; open command sent"
                : "; no open command sent (deadline passed or connection lost)";
  }
  if (!decision.audit_sent) {
    text += "; the audit record could not be published";
  }
  if (audit.accepted && !decision.command_sent) {
    console_.warning(text);
  } else {
    console_.info(text);
  }
}

void ValidatorService::retained_event_discarded() {
  console_.warning("discarded a retained keypad event");
}

std::string ValidatorService::summary() const {
  const ValidatorCredentialCounters& counters = credentials_.counters();
  const ValidatorDecisionCounters& decisions = decisions_.counters();
  const MqttCounters mqtt = client_.counters();
  return "blocks installed " + std::to_string(counters.blocks_installed) + ", unchanged " +
         std::to_string(counters.blocks_unchanged) + ", rejected " +
         std::to_string(counters.blocks_rejected_invalid + counters.blocks_rejected_retained) +
         ", storage failures " + std::to_string(counters.persist_failures) +
         ", inventories published " + std::to_string(counters.inventories_published) +
         ", codes accepted " + std::to_string(decisions.accepted) + ", rejected " +
         std::to_string(decisions.rejected) + ", open commands sent " +
         std::to_string(decisions.commands_published) +
         ", dropped (queue full) " + std::to_string(mqtt.dropped_queue_full);
}

}  // namespace opengate::validator

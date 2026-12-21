#include "code_manager_service.h"

namespace opengate::code_manager {

ManagedMqttConfig code_manager_mqtt_config(const NodeConfig& config) {
  ManagedMqttConfig mqtt = node_mqtt_config(config, CodeManager::subscriptions(config.area));
  mqtt.inbound_queue_capacity = 64;
  return mqtt;
}

CodeManagerService::CodeManagerService(const NodeConfig& config, MqttClient& client,
                                       WallClock& wall_clock, MonotonicClock& monotonic_clock,
                                       IdGenerator& ids, posix::Console& console)
    : client_(client),
      console_(console),
      diagnostics_(client, wall_clock, monotonic_clock, config.area, config.node_id),
      manager_(client, wall_clock, ids, desired_, config.area, config.node_id, this) {
  Json details = Json::object();
  details["version"] = std::string(desired_.version());
  diagnostics_.set_boot_record("Stub Code Manager started", std::move(details));
}

void CodeManagerService::poll() {
  client_.poll();
  report_connection();
  diagnostics_.poll();

  MqttMessage message;
  while (client_.receive(message)) {
    if (!manager_.handle(message)) {
      ++unexpected_messages_;  // only the area's inventories are subscribed
    }
  }
  manager_.poll();
}

void CodeManagerService::report_connection() {
  const MqttStatus status = client_.status();
  if (status.connected != was_connected_) {
    was_connected_ = status.connected;
    if (status.connected) {
      console_.info("connected to the broker");
    } else {
      console_.warning(std::string("broker connection lost (") +
                       mqtt_failure_name(status.last_failure) + "); reconnecting");
    }
  }
  if (status.subscriptions_settled && status.generation != reported_generation_) {
    reported_generation_ = status.generation;
    if (status.subscriptions_refused > 0) {
      console_.error("the broker refused the inventory subscription; "
                     "Validators cannot be reconciled on this connection");
    }
  }
}

void CodeManagerService::inventory_rejected(const char* reason) {
  console_.warning(std::string("ignored an inventory report (") + reason + ")");
}

void CodeManagerService::inventory_compared(std::string_view validator_id, bool retained,
                                            std::size_t mismatches, std::size_t published) {
  const std::string source = std::string(retained ? "retained inventory of " : "inventory of ") +
                             std::string(validator_id);
  if (mismatches == 0) {
    console_.info(source + " matches the desired table");
  } else {
    console_.info(source + " differs in " + std::to_string(mismatches) + " blocks; published " +
                  std::to_string(published) + " replacements");
  }
}

std::string CodeManagerService::summary() const {
  const CodeManagerCounters& counters = manager_.counters();
  return "Block 0 pushes " + std::to_string(counters.initial_pushes) + ", repairs published " +
         std::to_string(counters.repairs_published) + ", inventories matching " +
         std::to_string(counters.inventories_matching) + ", differing " +
         std::to_string(counters.inventories_mismatching) + ", ignored " +
         std::to_string(counters.inventories_rejected) + ", publish failures " +
         std::to_string(counters.publish_failures);
}

}  // namespace opengate::code_manager

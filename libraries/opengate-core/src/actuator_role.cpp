#include "opengate/actuator_role.h"

namespace opengate {

std::vector<MqttSubscription> ActuatorRole::subscriptions(const NodeConfig& config) {
  return ActuatorNode::subscriptions(config.area);
}

void ActuatorRole::start(const NodeConfig& config, NodeServices services) {
  player_.emplace(hardware_, services.monotonic_clock, config.actuator->tx_gpio);
  node_.emplace(services.mqtt, services.wall_clock, services.monotonic_clock, *player_,
                services.diagnostics, *config.actuator, config.area);
  if (const std::optional<RfSchedule> schedule = build_rf_schedule(*config.actuator)) {
    sequence_us_ = schedule->total_us;
  }
}

void ActuatorRole::interrupt() {
  if (node_) {
    node_->interrupt();
  }
}

bool ActuatorRole::idle() {
  return !player_ || player_->status() != RfStatus::Transmitting;
}

void ActuatorRole::force_safe() {
  if (player_) {
    player_->force_low();
  } else {
    hardware_.cut();
  }
}

Json ActuatorRole::overview() {
  const ActuatorCounters counters = node_ ? node_->counters() : ActuatorCounters{};
  Json out = Json::object();
  out["transmissions_started"] = counters.started;
  out["completed"] = counters.completed;
  out["cut_short_by_a_lost_connection"] = counters.aborted;
  out["hardware_faults"] = counters.faults;
  out["commands_refused"] = counters.rejected;
  out["configured_length_us"] = sequence_us_ ? Json(*sequence_us_) : Json(nullptr);
  const std::optional<std::uint64_t> last =
      player_ ? player_->last_sequence_us() : std::nullopt;
  out["last_measured_length_us"] = last ? Json(*last) : Json(nullptr);
  return out;
}

std::vector<std::string> ActuatorRole::problems() {
  if (!player_ || player_->problem().empty()) {
    return {};
  }
  return {player_->problem() + " Nothing is transmitted until the device is restarted."};
}

}  // namespace opengate

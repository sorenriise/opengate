#include "opengate/actuator_node.h"

#include <utility>

#include "opengate/topics.h"

namespace opengate {

ActuatorNode::ActuatorNode(MqttClient& client, WallClock& wall_clock,
                           MonotonicClock& monotonic_clock, RfTransmitter& rf,
                           DiagnosticPublisher& diagnostics, const ActuatorConfig& config,
                           std::string_view area)
    : client_(client),
      wall_clock_(wall_clock),
      monotonic_clock_(monotonic_clock),
      rf_(rf),
      schedule_(build_rf_schedule(config)),
      command_topic_(open_command_topic(area)),
      result_topic_(actuator_result_topic(area)),
      state_topic_(actuator_state_topic(area)),
      diagnostics_(diagnostics),
      consumed_(config.consumed_id_capacity) {
  rf_.force_low();
  if (!schedule_) {
    enter_fault();  // unusable settings inhibit RF
  }
}

std::vector<MqttSubscription> ActuatorNode::subscriptions(std::string_view area) {
  return {MqttSubscription{open_command_topic(area), 1}};
}

void ActuatorNode::poll() {
  supervise_rf();  // before the client cleans up after a lost connection
  client_.poll();
  now_utc();  // fixes the boot time as soon as the clock is valid
  supervise_rf();
  if (client_.status().connected) {
    diagnostics_.poll();
    publish_abort_report();
  }
  publish_state();
  MqttMessage message;
  while (client_.receive(message)) {
    if (message.topic == command_topic_) {
      supervise_rf();
      handle_command(message);
    } else {
      ++counters_.unexpected_messages;
    }
  }
}

std::optional<std::int64_t> ActuatorNode::now_utc() {
  const std::optional<std::int64_t> now = wall_clock_.now_utc_ms();
  if (now && !boot_utc_ms_) {
    boot_utc_ms_ = *now - static_cast<std::int64_t>(monotonic_clock_.now_ms());
  }
  return now;
}

// --- RF ----------------------------------------------------------------------

// Notices the end of a sequence, a hardware fault and a lost connection.
void ActuatorNode::supervise_rf() {
  const RfStatus rf = rf_.status();
  if (rf == RfStatus::Fault && !fault_) {
    const std::optional<Transmission> interrupted = std::exchange(transmission_, std::nullopt);
    enter_fault();
    if (interrupted && client_.status().generation == interrupted->generation) {
      publish_result(interrupted->cmd_id, interrupted->source_event_id,
                     ActuatorReason::HardwareFault);
    }
    publish_state();
    return;
  }
  if (!transmission_) {
    return;
  }
  const MqttStatus status = client_.status();
  const bool same_connection = status.connected && status.generation == transmission_->generation;
  if (rf == RfStatus::Idle) {
    const Transmission done = *std::exchange(transmission_, std::nullopt);
    ++counters_.completed;
    if (same_connection) {
      publish_result(done.cmd_id, done.source_event_id, ActuatorReason::Completed);
    } else {
      ++counters_.results_dropped;  // an outcome is not replayed on a later connection
    }
    publish_state();
  } else if (!same_connection) {
    abort_transmission();
  }
}

void ActuatorNode::interrupt() {
  supervise_rf();
  if (transmission_) {
    abort_transmission();
  }
}

void ActuatorNode::abort_transmission() {
  rf_.force_low();
  ++counters_.aborted;
  aborted_cmd_id_ = std::exchange(transmission_, std::nullopt)->cmd_id;
}

void ActuatorNode::enter_fault() {
  rf_.force_low();
  fault_ = true;
  fault_report_due_ = true;
  ++counters_.faults;
}

// --- commands ----------------------------------------------------------------

void ActuatorNode::handle_command(const MqttMessage& message) {
  const OpenCommandParseResult parsed = parse_open_command(message.payload);
  const std::optional<ActuatorReason> refusal = admit(parsed, message);
  if (refusal) {
    ++counters_.rejected;
    publish_result(parsed.cmd_id, parsed.source_event_id, *refusal);
  }
  publish_state();  // `transmitting` or `fault`; a rejection changes nothing
}

std::optional<ActuatorReason> ActuatorNode::admit(const OpenCommandParseResult& parsed,
                                                  const MqttMessage& message) {
  // Step 1: the payload, the delivery and local readiness.
  if (!parsed.ok) {
    return ActuatorReason::Malformed;
  }
  if (message.retain) {
    return ActuatorReason::Retained;
  }
  const OpenCommand& command = parsed.command;
  const std::optional<std::int64_t> now = now_utc();
  if (!now) {
    return ActuatorReason::ClockUnavailable;
  }
  if (!client_.is_current(message) || !client_.status().subscriptions_active) {
    return ActuatorReason::Disconnected;
  }

  // Step 2: the time guards.
  if (command.issued_at < *boot_utc_ms_ + kBootGuardMs) {
    return ActuatorReason::IssuedBeforeBoot;
  }
  if (command.expires_at <= command.issued_at ||
      command.expires_at - command.issued_at > kOpenCommandLifetimeMs ||
      command.issued_at > *now + kMaxFutureSkewMs) {
    return ActuatorReason::InvalidTime;
  }
  if (*now >= command.expires_at) {
    return ActuatorReason::Expired;
  }

  // Steps 3 and 4: at most once. The ID is consumed before anything else can
  // happen, also when the command is then refused as busy.
  consumed_.prune(*now);
  if (consumed_.contains(command.cmd_id)) {
    return ActuatorReason::Duplicate;
  }
  if (!consumed_.insert(command.cmd_id, command.expires_at)) {
    return ActuatorReason::Capacity;
  }

  // Step 5.
  if (transmission_) {
    return ActuatorReason::Busy;
  }
  if (const std::optional<ActuatorReason> reason = not_ready(command, message)) {
    return reason;
  }
  if (!rf_.start(*schedule_)) {
    enter_fault();
    return ActuatorReason::HardwareFault;
  }
  ++counters_.started;
  transmission_ = Transmission{command.cmd_id, command.source_event_id, message.generation};
  return std::nullopt;
}

// Readiness once more, immediately before RF starts.
std::optional<ActuatorReason> ActuatorNode::not_ready(const OpenCommand& command,
                                                      const MqttMessage& message) {
  if (fault_) {
    return ActuatorReason::HardwareFault;
  }
  const std::optional<std::int64_t> now = now_utc();
  if (!now) {
    return ActuatorReason::ClockUnavailable;
  }
  if (!client_.is_current(message)) {
    return ActuatorReason::Disconnected;
  }
  if (*now >= command.expires_at) {
    return ActuatorReason::Expired;
  }
  return std::nullopt;
}

// --- reports -----------------------------------------------------------------

void ActuatorNode::publish_result(const std::optional<std::string>& cmd_id,
                                  const std::optional<std::string>& source_event_id,
                                  ActuatorReason reason) {
  const std::optional<std::int64_t> now = now_utc();
  std::optional<std::string> payload;
  if (now) {  // a result without a time is suppressed, not invented
    payload = serialize_actuator_result(ActuatorResult{cmd_id, source_event_id, *now, reason});
  }
  if (!payload || client_.publish(result_topic_, *payload, 1, /*retain=*/false) !=
                      PublishResult::Accepted) {
    ++counters_.results_dropped;
  }
}

ActuatorState ActuatorNode::state() {
  if (fault_) {
    return ActuatorState::Fault;
  }
  if (transmission_) {
    return ActuatorState::Transmitting;
  }
  return now_utc() ? ActuatorState::Idle : ActuatorState::NotReady;
}

// Publishes the state on every new connection and whenever it has changed. A
// refused publication is tried again on the next poll().
void ActuatorNode::publish_state() {
  const MqttStatus status = client_.status();
  if (!status.connected) {
    return;
  }
  ActuatorStateMessage message;
  message.state = state();
  if (message.state == ActuatorState::Transmitting) {
    message.cmd_id = transmission_->cmd_id;
  }
  const std::string cmd_id = message.cmd_id.value_or("");
  if (state_generation_ == status.generation && published_state_ == message.state &&
      published_cmd_id_ == cmd_id) {
    return;
  }
  message.timestamp = now_utc();
  const std::optional<std::string> payload = serialize_actuator_state(message);
  if (payload && client_.publish(state_topic_, *payload, 1, /*retain=*/true) ==
                     PublishResult::Accepted) {
    state_generation_ = status.generation;
    published_state_ = message.state;
    published_cmd_id_ = cmd_id;
  }
}

// Best effort, on the connection after the one that was lost: one diagnostic,
// never an `aborted` result.
void ActuatorNode::publish_abort_report() {
  if (aborted_cmd_id_) {
    Json details = Json::object();
    details["cmd_id"] = *aborted_cmd_id_;
    if (diagnostics_.report(DiagnosticLevel::Warning, "rf_aborted",
                            "The connection was lost during a transmission; it was stopped",
                            std::move(details))) {
      aborted_cmd_id_.reset();
    }
  }
  if (fault_report_due_ &&
      diagnostics_.report(DiagnosticLevel::Error, "hardware_fault",
                          "The RF output cannot be used until the node is repaired and restarted")) {
    fault_report_due_ = false;
  }
}

}  // namespace opengate

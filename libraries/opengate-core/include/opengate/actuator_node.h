// The Gate Actuator's role logic (REQ-GATE-ACTUATOR §4): admits an open
// command at most once, plays one RF sequence for it, and reports state and
// results.
//
// Portable. The firmware (or a test) owns the main loop and calls poll(), which
// drives the MQTT client and never waits. The RF output is behind
// RfTransmitter.
#ifndef OPENGATE_ACTUATOR_NODE_H
#define OPENGATE_ACTUATOR_NODE_H

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "opengate/clock.h"
#include "opengate/config.h"
#include "opengate/consumed_ids.h"
#include "opengate/diagnostic.h"
#include "opengate/gate_messages.h"
#include "opengate/mqtt.h"
#include "opengate/rf_schedule.h"

namespace opengate {

// A command must have been issued at least this long after boot.
inline constexpr std::int64_t kBootGuardMs = 1000;

struct ActuatorCounters {
  std::uint64_t started = 0;    // RF sequences
  std::uint64_t completed = 0;
  std::uint64_t aborted = 0;    // by a lost connection
  std::uint64_t faults = 0;
  std::uint64_t rejected = 0;   // commands, for any reason
  std::uint64_t results_dropped = 0;  // no clock or no connection; never sent later
  std::uint64_t unexpected_messages = 0;
};

class ActuatorNode {
 public:
  // Forces the output LOW. `monotonic_clock` must count from the device's boot
  // (or, on a host, the program's start). All references must outlive the node.
  ActuatorNode(MqttClient& client, WallClock& wall_clock, MonotonicClock& monotonic_clock,
               RfTransmitter& rf, DiagnosticPublisher& diagnostics, const ActuatorConfig& config,
               std::string_view area);

  // The area's open command topic at QoS 1.
  static std::vector<MqttSubscription> subscriptions(std::string_view area);

  void poll();

  // The connection is over or about to be closed: stops a running sequence now
  // and counts it as aborted, so that slower cleanup can follow with the output
  // LOW. A sequence that has already been played to its end stays completed.
  void interrupt();

  ActuatorState state();
  const ActuatorCounters& counters() const { return counters_; }
  const ConsumedIds& consumed_ids() const { return consumed_; }

 private:
  struct Transmission {
    std::string cmd_id;
    std::string source_event_id;
    std::uint32_t generation = 0;  // the connection that delivered the command
  };

  std::optional<std::int64_t> now_utc();
  void supervise_rf();
  void abort_transmission();
  void enter_fault();
  void handle_command(const MqttMessage& message);
  // Every guard of §4.3 in order; nullopt when RF was started.
  std::optional<ActuatorReason> admit(const OpenCommandParseResult& parsed,
                                      const MqttMessage& message);
  std::optional<ActuatorReason> not_ready(const OpenCommand& command, const MqttMessage& message);
  void publish_result(const std::optional<std::string>& cmd_id,
                      const std::optional<std::string>& source_event_id, ActuatorReason reason);
  void publish_state();
  void publish_abort_report();

  MqttClient& client_;
  WallClock& wall_clock_;
  MonotonicClock& monotonic_clock_;
  RfTransmitter& rf_;
  std::optional<RfSchedule> schedule_;
  std::string command_topic_;
  std::string result_topic_;
  std::string state_topic_;
  DiagnosticPublisher& diagnostics_;
  ConsumedIds consumed_;
  ActuatorCounters counters_;

  std::optional<std::int64_t> boot_utc_ms_;  // fixed when the clock is first valid
  std::optional<Transmission> transmission_;
  bool fault_ = false;  // until the next restart
  bool fault_report_due_ = false;
  std::optional<std::string> aborted_cmd_id_;  // to be reported on the next connection

  std::uint32_t state_generation_ = 0;  // connection that has the state below
  ActuatorState published_state_ = ActuatorState::Idle;
  std::string published_cmd_id_;
};

}  // namespace opengate

#endif  // OPENGATE_ACTUATOR_NODE_H

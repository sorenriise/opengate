// The Validator's authorization path (REQ-KEYCODE-VALIDATOR §4): decides each
// keypad event against the installed blocks, answers the keypad, publishes the
// open command for an accepted code and one credential-free audit record.
//
// Portable role logic. The service owns the main loop: it polls the MQTT
// client and passes every received message to handle().
//
// It keeps no record of earlier events. The command for an event is derived
// from the event alone, so an event processed twice gives the same cmd_id and
// the same times, and the Actuator's consumed-ID store admits it once.
#ifndef OPENGATE_VALIDATOR_DECISIONS_H
#define OPENGATE_VALIDATOR_DECISIONS_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "opengate/clock.h"
#include "opengate/credential_table.h"
#include "opengate/gate_messages.h"
#include "opengate/mqtt.h"

namespace opengate {

// Diagnostic reasons in feedback and audit records. No consumer branches on
// them.
inline constexpr char kReasonKeycodeMatch[] = "keycode_match";
inline constexpr char kReasonInvalidCode[] = "invalid_code";
inline constexpr char kReasonMalformedEvent[] = "malformed_event";
inline constexpr char kReasonStaleEvent[] = "stale_event";
inline constexpr char kReasonNotReady[] = "not_ready";

struct ValidatorDecisionCounters {
  std::uint64_t accepted = 0;
  std::uint64_t rejected = 0;
  std::uint64_t retained_discarded = 0;
  std::uint64_t commands_published = 0;
  // Accepted, but no command was sent: the deadline passed or the connection
  // ended in the meantime. It is not sent later.
  std::uint64_t commands_withheld = 0;
  // Feedback and audit records that could not be sent. Never queued.
  std::uint64_t feedback_dropped = 0;
  std::uint64_t audits_dropped = 0;
};

// What happened to one event. Never carries the submitted code.
struct KeycodeDecision {
  KeycodeAudit audit;
  bool feedback_sent = false;
  bool command_sent = false;
  bool audit_sent = false;
};

class ValidatorDecisionsObserver {
 public:
  virtual ~ValidatorDecisionsObserver() = default;
  virtual void event_decided(const KeycodeDecision& /*decision*/) {}
  virtual void retained_event_discarded() {}
};

class ValidatorDecisions {
 public:
  // All references must outlive this object.
  ValidatorDecisions(MqttClient& client, WallClock& wall_clock, const CredentialTable& table,
                     std::string_view area, std::string_view validator_id,
                     ValidatorDecisionsObserver* observer = nullptr);

  // The QoS 1 subscription this module needs: the area's keypad events. Put it
  // after the Validator's other subscriptions: the broker answers in order, so
  // no event can arrive while another subscription is still unanswered.
  static std::vector<MqttSubscription> subscriptions(std::string_view area);

  // True when the message was on the keypad event topic (and has been dealt
  // with). Never waits for the Actuator or the Logger.
  bool handle(const MqttMessage& message);

  const ValidatorDecisionCounters& counters() const { return counters_; }

 private:
  // nullptr when the code matches, otherwise why the event is rejected.
  const char* rejection(const KeypadEventParseResult& parsed, std::optional<std::int64_t> now,
                        const MqttMessage& message,
                        std::optional<CredentialTable::Match>& match);
  bool publish(const MqttMessage& cause, const std::string& topic,
               const std::optional<std::string>& payload);

  MqttClient& client_;
  WallClock& wall_clock_;
  const CredentialTable& table_;
  ValidatorDecisionsObserver* observer_;
  std::string validator_id_;
  std::string event_topic_;
  std::string feedback_topic_;
  std::string command_topic_;
  std::string audit_topic_;
  ValidatorDecisionCounters counters_;
};

}  // namespace opengate

#endif  // OPENGATE_VALIDATOR_DECISIONS_H

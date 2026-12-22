#include "opengate/validator_decisions.h"

#include "opengate/topics.h"

namespace opengate {

ValidatorDecisions::ValidatorDecisions(MqttClient& client, WallClock& wall_clock,
                                       const CredentialTable& table, std::string_view area,
                                       std::string_view validator_id,
                                       ValidatorDecisionsObserver* observer)
    : client_(client),
      wall_clock_(wall_clock),
      table_(table),
      observer_(observer),
      validator_id_(validator_id),
      event_topic_(keypad_event_topic(area)),
      feedback_topic_(keypad_feedback_topic(area)),
      command_topic_(open_command_topic(area)),
      audit_topic_(audit_keycode_topic(area)) {}

std::vector<MqttSubscription> ValidatorDecisions::subscriptions(std::string_view area) {
  return {MqttSubscription{keypad_event_topic(area), 1}};
}

const char* ValidatorDecisions::rejection(const KeypadEventParseResult& parsed,
                                          std::optional<std::int64_t> now,
                                          const MqttMessage& message,
                                          std::optional<CredentialTable::Match>& match) {
  if (!parsed.ok) {
    return kReasonMalformedEvent;
  }
  if (!now || !table_.recovered() || !client_.is_current(message) ||
      !client_.status().subscriptions_active) {
    return kReasonNotReady;
  }
  const std::int64_t timestamp = parsed.event.timestamp;
  if (*now >= timestamp + kOpenCommandLifetimeMs || timestamp > *now + kMaxFutureSkewMs) {
    return kReasonStaleEvent;
  }
  if (const std::optional<CodeValue> code = parse_code(parsed.event.code)) {
    match = table_.find(*code);
  }
  return match ? nullptr : kReasonInvalidCode;
}

bool ValidatorDecisions::handle(const MqttMessage& message) {
  if (message.topic != event_topic_) {
    return false;
  }
  // A retained event is not a current user attempt, whatever it contains: no
  // feedback, command or audit record.
  if (message.retain) {
    ++counters_.retained_discarded;
    if (observer_ != nullptr) {
      observer_->retained_event_discarded();
    }
    return true;
  }

  const KeypadEventParseResult parsed = parse_keypad_event(message.payload);
  const std::optional<std::int64_t> now = wall_clock_.now_utc_ms();
  std::optional<CredentialTable::Match> match;
  const char* const rejected = rejection(parsed, now, message, match);

  KeycodeDecision decision;
  KeycodeAudit& audit = decision.audit;
  audit.event_id = parsed.event_id;
  audit.node_id = parsed.node_id;
  audit.timestamp = now;
  audit.accepted = rejected == nullptr;
  audit.reason = audit.accepted ? kReasonKeycodeMatch : rejected;
  audit.validator_id = validator_id_;
  if (match) {
    audit.block_index = match->block_index;
    audit.entry_meta = match->entry_meta;
  }
  ++(audit.accepted ? counters_.accepted : counters_.rejected);

  // Feedback goes out at once. It needs both identifiers and a decision time;
  // an event that cannot be correlated gets none.
  if (now && parsed.event_id && parsed.node_id) {
    decision.feedback_sent = publish(
        message, feedback_topic_,
        serialize_keypad_feedback(KeypadFeedback{*parsed.event_id, *parsed.node_id,
                                                 audit.accepted, audit.reason, *now}));
  }
  if (!decision.feedback_sent) {
    ++counters_.feedback_dropped;
  }

  if (audit.accepted) {
    const OpenCommand command = open_command_for_event(parsed.event, validator_id_);
    // The deadline again, immediately before the command leaves.
    const std::optional<std::int64_t> sending = wall_clock_.now_utc_ms();
    decision.command_sent = sending && *sending < command.expires_at &&
                            publish(message, command_topic_, serialize_open_command(command));
    ++(decision.command_sent ? counters_.commands_published : counters_.commands_withheld);
  }

  decision.audit_sent = publish(message, audit_topic_, serialize_keycode_audit(audit));
  if (!decision.audit_sent) {
    ++counters_.audits_dropped;
  }
  if (observer_ != nullptr) {
    observer_->event_decided(decision);
  }
  return true;
}

// QoS 1, never retained, and only on the connection that delivered the event.
bool ValidatorDecisions::publish(const MqttMessage& cause, const std::string& topic,
                                 const std::optional<std::string>& payload) {
  return payload && client_.is_current(cause) &&
         client_.publish(topic, *payload, 1, /*retain=*/false) == PublishResult::Accepted;
}

}  // namespace opengate

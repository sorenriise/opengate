#include "opengate/gate_messages.h"

#include <utility>

#include "message_fields.h"
#include "opengate/credential.h"
#include "opengate/credential_constants.h"
#include "opengate/json.h"
#include "opengate/topics.h"

namespace opengate {
namespace {

using fields::is_text;
using fields::is_timestamp;
using fields::text_member;
using fields::timestamp_member;

constexpr char kEventTypeKeypad[] = "keypad";
constexpr char kAccepted[] = "accepted";
constexpr char kRejected[] = "rejected";

// The payload as a JSON object, or null (which has no members).
Json parse_object(std::string_view payload) {
  JsonParseResult parsed = parse_json(payload);
  if (!parsed.ok() || !parsed.value.is_object()) {
    return Json();
  }
  return std::move(parsed.value);
}

Json string_or_null(const std::optional<std::string>& text) {
  return text ? Json(*text) : Json(nullptr);
}

bool is_id_or_null(const std::optional<std::string>& id) {
  return !id || is_text(*id, kMaxEventIdBytes);
}

}  // namespace

// --- keypad event ------------------------------------------------------------

KeypadEventParseResult parse_keypad_event(std::string_view payload) {
  KeypadEventParseResult result;
  const Json object = parse_object(payload);
  result.event_id = text_member(object, "event_id", kMaxEventIdBytes);
  result.node_id = fields::node_id_member(object, "node_id");
  const std::optional<std::int64_t> timestamp = timestamp_member(object);
  const std::optional<std::string> type = fields::string_member(object, "type");
  std::optional<std::string> code = fields::string_member(object, "code");
  if (!result.event_id || !result.node_id || !timestamp || type != kEventTypeKeypad || !code ||
      !parse_code(*code)) {
    return result;
  }
  result.event.event_id = *result.event_id;
  result.event.timestamp = *timestamp;
  result.event.node_id = *result.node_id;
  result.event.code = std::move(*code);
  result.ok = true;
  return result;
}

std::optional<std::string> serialize_keypad_event(const KeypadEvent& event) {
  if (!is_text(event.event_id, kMaxEventIdBytes) || !is_timestamp(event.timestamp) ||
      !is_valid_identifier(event.node_id) || !parse_code(event.code)) {
    return std::nullopt;
  }
  Json object = Json::object();
  object["event_id"] = event.event_id;
  object["timestamp"] = event.timestamp;
  object["node_id"] = event.node_id;
  object["type"] = kEventTypeKeypad;
  object["code"] = event.code;
  return to_compact_json(object);
}

// --- keypad feedback ---------------------------------------------------------

std::optional<KeypadFeedback> parse_keypad_feedback(std::string_view payload) {
  const Json object = parse_object(payload);
  std::optional<std::string> event_id = text_member(object, "event_id", kMaxEventIdBytes);
  std::optional<std::string> node_id = fields::node_id_member(object, "node_id");
  const std::optional<std::string> status = fields::string_member(object, "status");
  std::optional<std::string> reason = text_member(object, "reason", kMaxReasonBytes);
  const std::optional<std::int64_t> timestamp = timestamp_member(object);
  if (!event_id || !node_id || (status != kAccepted && status != kRejected) || !reason ||
      !timestamp) {
    return std::nullopt;
  }
  KeypadFeedback feedback;
  feedback.event_id = std::move(*event_id);
  feedback.node_id = std::move(*node_id);
  feedback.accepted = status == kAccepted;
  feedback.reason = std::move(*reason);
  feedback.timestamp = *timestamp;
  return feedback;
}

std::optional<std::string> serialize_keypad_feedback(const KeypadFeedback& feedback) {
  if (!is_text(feedback.event_id, kMaxEventIdBytes) || !is_valid_identifier(feedback.node_id) ||
      !is_text(feedback.reason, kMaxReasonBytes) || !is_timestamp(feedback.timestamp)) {
    return std::nullopt;
  }
  Json object = Json::object();
  object["event_id"] = feedback.event_id;
  object["node_id"] = feedback.node_id;
  object["status"] = feedback.accepted ? kAccepted : kRejected;
  object["reason"] = feedback.reason;
  object["timestamp"] = feedback.timestamp;
  return to_compact_json(object);
}

// --- open command ------------------------------------------------------------

OpenCommandParseResult parse_open_command(std::string_view payload) {
  OpenCommandParseResult result;
  const Json object = parse_object(payload);
  result.cmd_id = text_member(object, "cmd_id", kMaxEventIdBytes);
  result.source_event_id = text_member(object, "source_event_id", kMaxEventIdBytes);
  const std::optional<std::int64_t> issued_at = timestamp_member(object, "issued_at");
  const std::optional<std::int64_t> expires_at = timestamp_member(object, "expires_at");
  std::optional<std::string> validator_id =
      text_member(object, "validator_id", kMaxProducerIdBytes);
  std::optional<std::string> reason = text_member(object, "reason", kMaxReasonBytes);
  if (!result.cmd_id || !result.source_event_id || !issued_at || !expires_at || !validator_id ||
      !reason) {
    return result;
  }
  result.command.cmd_id = *result.cmd_id;
  result.command.issued_at = *issued_at;
  result.command.expires_at = *expires_at;
  result.command.source_event_id = *result.source_event_id;
  result.command.validator_id = std::move(*validator_id);
  result.command.reason = std::move(*reason);
  result.ok = true;
  return result;
}

std::optional<std::string> serialize_open_command(const OpenCommand& command) {
  if (!is_text(command.cmd_id, kMaxEventIdBytes) || !is_timestamp(command.issued_at) ||
      !is_timestamp(command.expires_at) || command.expires_at <= command.issued_at ||
      command.expires_at - command.issued_at > kOpenCommandLifetimeMs ||
      !is_text(command.source_event_id, kMaxEventIdBytes) ||
      !is_text(command.validator_id, kMaxProducerIdBytes) ||
      !is_text(command.reason, kMaxReasonBytes)) {
    return std::nullopt;
  }
  Json object = Json::object();
  object["cmd_id"] = command.cmd_id;
  object["issued_at"] = command.issued_at;
  object["expires_at"] = command.expires_at;
  object["source_event_id"] = command.source_event_id;
  object["validator_id"] = command.validator_id;
  object["reason"] = command.reason;
  return to_compact_json(object);
}

OpenCommand open_command_for_event(const KeypadEvent& event, std::string_view validator_id) {
  OpenCommand command;
  command.cmd_id = event.event_id;
  command.issued_at = event.timestamp;
  command.expires_at = event.timestamp + kOpenCommandLifetimeMs;
  command.source_event_id = event.event_id;
  command.validator_id = std::string(validator_id);
  command.reason = "keycode_match";
  return command;
}

// --- actuator result and state -----------------------------------------------

const char* actuator_reason_name(ActuatorReason reason) {
  switch (reason) {
    case ActuatorReason::Completed:
      return "completed";
    case ActuatorReason::Malformed:
      return "malformed";
    case ActuatorReason::Retained:
      return "retained";
    case ActuatorReason::ClockUnavailable:
      return "clock_unavailable";
    case ActuatorReason::Disconnected:
      return "disconnected";
    case ActuatorReason::IssuedBeforeBoot:
      return "issued_before_boot";
    case ActuatorReason::InvalidTime:
      return "invalid_time";
    case ActuatorReason::Expired:
      return "expired";
    case ActuatorReason::Duplicate:
      return "duplicate";
    case ActuatorReason::Capacity:
      return "capacity";
    case ActuatorReason::Busy:
      return "busy";
    case ActuatorReason::HardwareFault:
      return "hardware_fault";
  }
  return "hardware_fault";
}

const char* actuator_result_status(ActuatorReason reason) {
  switch (reason) {
    case ActuatorReason::Completed:
      return "completed";
    case ActuatorReason::HardwareFault:
      return "fault";
    default:
      return kRejected;
  }
}

std::optional<std::string> serialize_actuator_result(const ActuatorResult& result) {
  if (!is_id_or_null(result.cmd_id) || !is_id_or_null(result.source_event_id) ||
      !is_timestamp(result.timestamp)) {
    return std::nullopt;
  }
  Json object = Json::object();
  object["cmd_id"] = string_or_null(result.cmd_id);
  object["source_event_id"] = string_or_null(result.source_event_id);
  object["timestamp"] = result.timestamp;
  object["status"] = actuator_result_status(result.reason);
  object["reason"] = actuator_reason_name(result.reason);
  return to_compact_json(object);
}

const char* actuator_state_name(ActuatorState state) {
  switch (state) {
    case ActuatorState::Idle:
      return "idle";
    case ActuatorState::Transmitting:
      return "transmitting";
    case ActuatorState::NotReady:
      return "not_ready";
    case ActuatorState::Fault:
      return "fault";
  }
  return "fault";
}

std::optional<std::string> serialize_actuator_state(const ActuatorStateMessage& message) {
  if (message.cmd_id.has_value() != (message.state == ActuatorState::Transmitting) ||
      !is_id_or_null(message.cmd_id) ||
      (message.timestamp && !is_timestamp(*message.timestamp))) {
    return std::nullopt;
  }
  Json object = Json::object();
  object["state"] = actuator_state_name(message.state);
  object["cmd_id"] = string_or_null(message.cmd_id);
  switch (message.state) {
    case ActuatorState::Idle:
    case ActuatorState::Transmitting:
      object["reason"] = nullptr;
      break;
    case ActuatorState::NotReady:
      object["reason"] = actuator_reason_name(ActuatorReason::ClockUnavailable);
      break;
    case ActuatorState::Fault:
      object["reason"] = actuator_reason_name(ActuatorReason::HardwareFault);
      break;
  }
  if (message.timestamp) {
    object["timestamp"] = *message.timestamp;
  }
  return to_compact_json(object);
}

// --- audit record ------------------------------------------------------------

std::optional<std::string> serialize_keycode_audit(const KeycodeAudit& audit) {
  const bool matched = audit.block_index.has_value() && audit.entry_meta.has_value();
  const bool unmatched = !audit.block_index && !audit.entry_meta;
  if (!is_id_or_null(audit.event_id) || (audit.node_id && !is_valid_identifier(*audit.node_id)) ||
      (audit.timestamp && !is_timestamp(*audit.timestamp)) ||
      !is_text(audit.reason, kMaxReasonBytes) || !(audit.accepted ? matched : unmatched) ||
      (matched && (*audit.block_index >= kBlockCount || *audit.entry_meta > kEntryMetaMax)) ||
      !is_valid_identifier(audit.validator_id)) {
    return std::nullopt;
  }
  Json object = Json::object();
  object["event_id"] = string_or_null(audit.event_id);
  object["node_id"] = string_or_null(audit.node_id);
  if (audit.timestamp) {
    object["timestamp"] = *audit.timestamp;
  }
  object["decision"] = audit.accepted ? kAccepted : kRejected;
  object["reason"] = audit.reason;
  object["block_index"] = audit.block_index ? Json(*audit.block_index) : Json(nullptr);
  object["entry_meta"] = audit.entry_meta ? Json(*audit.entry_meta) : Json(nullptr);
  object["validator_id"] = audit.validator_id;
  return to_compact_json(object);
}

}  // namespace opengate

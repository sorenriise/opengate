// Wire messages of the authorization path (REQ-KEYPAD-ESP32 §5,
// REQ-KEYCODE-VALIDATOR §5, REQ-GATE-ACTUATOR §4): keypad event, keypad
// feedback, open command, actuator result and state, and the audit record.
//
// Each contract exists once, here, for every node. Parsers accept unknown
// members and reject duplicate ones. Serializers return nullopt instead of
// producing a message that breaks its contract.
#ifndef OPENGATE_GATE_MESSAGES_H
#define OPENGATE_GATE_MESSAGES_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace opengate {

inline constexpr std::size_t kMaxEventIdBytes = 128;     // event_id, cmd_id, source_event_id
inline constexpr std::size_t kMaxReasonBytes = 128;
inline constexpr std::size_t kMaxProducerIdBytes = 64;   // validator_id of a command

// An event is admitted, and its open command valid, strictly before its
// timestamp + 5000 ms. It is also the maximum lifetime of any open command.
inline constexpr std::int64_t kOpenCommandLifetimeMs = 5000;
// How far a sender's clock may be ahead, inclusive.
inline constexpr std::int64_t kMaxFutureSkewMs = 1000;

// --- hoa/gate/<area>/keypad/event -------------------------------------------

struct KeypadEvent {
  std::string event_id;
  std::int64_t timestamp = 0;  // UTC ms at submission; never refreshed
  std::string node_id;         // the originating keypad
  std::string code;            // 4-6 ASCII digits. Never log or republish it.
};

struct KeypadEventParseResult {
  bool ok = false;
  KeypadEvent event;  // meaningful only when ok
  // The identifiers that are usable by themselves, also in a malformed event,
  // so that a rejection can be correlated.
  std::optional<std::string> event_id;
  std::optional<std::string> node_id;
};

KeypadEventParseResult parse_keypad_event(std::string_view payload);
std::optional<std::string> serialize_keypad_event(const KeypadEvent& event);

// --- hoa/gate/<area>/keypad/feedback ----------------------------------------

struct KeypadFeedback {
  std::string event_id;  // of the event it answers
  std::string node_id;   // the originating keypad, not the Validator
  bool accepted = false;
  std::string reason;          // free-form diagnostic, never the code
  std::int64_t timestamp = 0;  // UTC ms of the decision
};

std::optional<KeypadFeedback> parse_keypad_feedback(std::string_view payload);
std::optional<std::string> serialize_keypad_feedback(const KeypadFeedback& feedback);

// --- hoa/gate/<area>/actuator/cmd/open --------------------------------------

struct OpenCommand {
  std::string cmd_id;
  std::int64_t issued_at = 0;   // UTC ms of the original request
  std::int64_t expires_at = 0;  // UTC ms, fixed at original creation
  std::string source_event_id;
  std::string validator_id;     // the command producer
  std::string reason;
};

struct OpenCommandParseResult {
  // Shape and ranges only. Whether the times make sense is decided by the
  // Actuator's time guards (`invalid_time`, `expired`, ...).
  bool ok = false;
  OpenCommand command;  // meaningful only when ok
  std::optional<std::string> cmd_id;  // usable by itself, see above
  std::optional<std::string> source_event_id;
};

OpenCommandParseResult parse_open_command(std::string_view payload);
std::optional<std::string> serialize_open_command(const OpenCommand& command);

// The command for an accepted keypad event: IDs and times come from the event
// alone, so processing the same event again gives the same command.
OpenCommand open_command_for_event(const KeypadEvent& event, std::string_view validator_id);

// --- hoa/gate/<area>/actuator/result and .../actuator/state -----------------

// The outcome of a command attempt; the names are the wire reason codes.
enum class ActuatorReason {
  Completed,         // status `completed`
  Malformed,         // status `rejected` from here ...
  Retained,
  ClockUnavailable,
  Disconnected,
  IssuedBeforeBoot,
  InvalidTime,
  Expired,
  Duplicate,
  Capacity,
  Busy,              // ... to here
  HardwareFault,     // status `fault`
};

const char* actuator_reason_name(ActuatorReason reason);
const char* actuator_result_status(ActuatorReason reason);

struct ActuatorResult {
  std::optional<std::string> cmd_id;  // null when the command had no usable one
  std::optional<std::string> source_event_id;
  std::int64_t timestamp = 0;
  ActuatorReason reason = ActuatorReason::Completed;  // also gives the status
};

std::optional<std::string> serialize_actuator_result(const ActuatorResult& result);

enum class ActuatorState { Idle, Transmitting, NotReady, Fault };

const char* actuator_state_name(ActuatorState state);

struct ActuatorStateMessage {
  ActuatorState state = ActuatorState::Idle;
  std::optional<std::string> cmd_id;      // exactly while transmitting
  std::optional<std::int64_t> timestamp;  // omitted without a valid clock
};

// `reason` follows from the state: null, `clock_unavailable` or
// `hardware_fault`.
std::optional<std::string> serialize_actuator_state(const ActuatorStateMessage& message);

// --- hoa/gate/<area>/audit/keycode ------------------------------------------

// One credential decision. There is deliberately no place for the code.
struct KeycodeAudit {
  std::optional<std::string> event_id;  // null when missing or malformed
  std::optional<std::string> node_id;
  std::optional<std::int64_t> timestamp;  // decision time; omitted without a clock
  bool accepted = false;
  std::string reason;
  std::optional<std::size_t> block_index;  // of the match; both null on rejection
  std::optional<std::uint16_t> entry_meta;
  std::string validator_id;
};

std::optional<std::string> serialize_keycode_audit(const KeycodeAudit& audit);

}  // namespace opengate

#endif  // OPENGATE_GATE_MESSAGES_H

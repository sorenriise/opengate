// MQTT topic names, filters and matching (HOA_Gate_Architecture §4).
#ifndef OPENGATE_TOPICS_H
#define OPENGATE_TOPICS_H

#include <string>
#include <string_view>

namespace opengate {

inline constexpr char kStatusOnline[] = "online";
inline constexpr char kStatusOffline[] = "offline";

// Syntax shared by `area`, `node_id` and `client_id`: a single topic level of
// 1-64 ASCII letters, digits, underscores or hyphens.
bool is_valid_identifier(std::string_view text);

// Topic-level names a node_id must not use, so that
// hoa/gate/<area>/<node_id>/status never collides with a functional topic.
bool is_reserved_node_id(std::string_view node_id);

// "hoa/gate/<area>"
std::string area_topic_root(std::string_view area);
// "hoa/gate/<area>/<node_id>/status": retained `online` / `offline`.
std::string status_topic(std::string_view area, std::string_view node_id);
// "hoa/gate/<area>/log/<node_id>": the node's own diagnostic topic.
std::string diagnostic_topic(std::string_view area, std::string_view node_id);

// "hoa/gate/<area>/auth/codes/block": full credential blocks from the Code
// Manager (REQ-KEYCODE-VALIDATOR §3.1).
std::string code_block_topic(std::string_view area);
// "hoa/gate/<area>/auth/codes/inventory/<validator_id>": a Validator's
// retained block hashes (REQ-KEYCODE-VALIDATOR §3.3).
std::string inventory_topic(std::string_view area, std::string_view validator_id);
// "hoa/gate/<area>/auth/codes/inventory/+": every Validator of the area.
std::string inventory_filter(std::string_view area);
// The <validator_id> level of an inventory topic of `area`; empty when
// `topic` is not such a topic or the level is not a valid identifier.
std::string_view inventory_topic_validator_id(std::string_view area, std::string_view topic);

// "hoa/gate/<area>/keypad/event": completed entries, Keypad -> Validator.
// Carries the submitted code; never logged.
std::string keypad_event_topic(std::string_view area);
// "hoa/gate/<area>/keypad/feedback": credential decisions, Validator -> Keypad.
std::string keypad_feedback_topic(std::string_view area);
// "hoa/gate/<area>/actuator/cmd/open": open commands (REQ-GATE-ACTUATOR §4.2).
std::string open_command_topic(std::string_view area);
// "hoa/gate/<area>/actuator/result": outcome of each command attempt.
std::string actuator_result_topic(std::string_view area);
// "hoa/gate/<area>/actuator/state": the Actuator's retained state.
std::string actuator_state_topic(std::string_view area);
// "hoa/gate/<area>/audit/keycode": credential-free decision records.
std::string audit_keycode_topic(std::string_view area);

// A topic a message can be published to: non-empty valid UTF-8 of at most
// 65535 bytes without NUL or the wildcard characters `+` and `#`.
bool is_valid_publish_topic(std::string_view topic);

// A subscription filter: like a topic, but a level may be exactly `+`, and
// the last level may be exactly `#`.
bool is_valid_topic_filter(std::string_view filter);

// MQTT 3.1.1 matching of a topic name against a filter (section 4.7).
bool topic_matches_filter(std::string_view filter, std::string_view topic);

// True when some topic name is matched by both filters.
bool topic_filters_overlap(std::string_view first, std::string_view second);

}  // namespace opengate

#endif  // OPENGATE_TOPICS_H

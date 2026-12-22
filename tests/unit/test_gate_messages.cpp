// The wire contracts of the authorization path against the shared fixtures.
#include <string>
#include <utility>

#include <gtest/gtest.h>

#include "fixture_files.h"
#include "opengate/gate_messages.h"

namespace {

using namespace opengate;
using namespace opengate::testing;

const char kId[] = "3f2c9a1e-5b7d-4e8a-9c1f-0a2b4c6d8e01";

template <typename Accepts>
void check_fixtures(const std::string& kind, const Accepts& accepts) {
  const auto good = message_fixtures(kind + "/well-formed");
  const auto bad = message_fixtures(kind + "/malformed");
  EXPECT_FALSE(good.empty());
  EXPECT_FALSE(bad.empty());
  for (const auto& [name, payload] : good) {
    EXPECT_TRUE(accepts(payload)) << kind << " " << name;
  }
  for (const auto& [name, payload] : bad) {
    EXPECT_FALSE(accepts(payload)) << kind << " " << name;
  }
}

TEST(GateMessages, ParsersAgreeWithEveryFixture) {
  check_fixtures("keypad-event", [](const std::string& p) { return parse_keypad_event(p).ok; });
  check_fixtures("keypad-feedback",
                 [](const std::string& p) { return parse_keypad_feedback(p).has_value(); });
  check_fixtures("open-command", [](const std::string& p) { return parse_open_command(p).ok; });
}

TEST(GateMessages, KeypadEventRoundTrip) {
  const std::string payload = message_fixture("keypad-event/well-formed/four-digit-code");
  const KeypadEventParseResult parsed = parse_keypad_event(payload);
  ASSERT_TRUE(parsed.ok);
  EXPECT_EQ(parsed.event.event_id, kId);
  EXPECT_EQ(parsed.event.timestamp, 1766016000000);
  EXPECT_EQ(parsed.event.node_id, "keypad-main");
  EXPECT_EQ(parsed.event.code, "1882");
  EXPECT_EQ(serialize_keypad_event(parsed.event), payload);

  KeypadEvent bad = parsed.event;
  bad.code = "123";
  EXPECT_FALSE(serialize_keypad_event(bad));
  bad = parsed.event;
  bad.event_id = std::string(129, 'x');
  EXPECT_FALSE(serialize_keypad_event(bad));
}

// A rejection is correlated through whichever identifiers are usable.
TEST(GateMessages, MalformedEventsStillYieldTheirUsableIdentifiers) {
  const auto ids = [](const std::string& name) {
    const KeypadEventParseResult parsed =
        parse_keypad_event(message_fixture("keypad-event/malformed/" + name));
    EXPECT_FALSE(parsed.ok) << name;
    return std::make_pair(parsed.event_id.has_value(), parsed.node_id.has_value());
  };
  EXPECT_EQ(ids("code-letter"), std::make_pair(true, true));
  EXPECT_EQ(ids("timestamp-null"), std::make_pair(true, true));
  EXPECT_EQ(ids("event-id-129-bytes"), std::make_pair(false, true));
  EXPECT_EQ(ids("node-id-slash"), std::make_pair(true, false));
  EXPECT_EQ(ids("array"), std::make_pair(false, false));
  // Nothing in an ambiguous document is trusted.
  EXPECT_EQ(ids("duplicate-member"), std::make_pair(false, false));
}

TEST(GateMessages, FeedbackRoundTrip) {
  const std::string payload = message_fixture("keypad-feedback/well-formed/accepted");
  const std::optional<KeypadFeedback> feedback = parse_keypad_feedback(payload);
  ASSERT_TRUE(feedback);
  EXPECT_TRUE(feedback->accepted);
  EXPECT_EQ(serialize_keypad_feedback(*feedback), payload);
  KeypadFeedback bad = *feedback;
  bad.reason = std::string(129, 'r');
  EXPECT_FALSE(serialize_keypad_feedback(bad));
  bad.reason.clear();
  EXPECT_FALSE(serialize_keypad_feedback(bad));
}

TEST(GateMessages, TheCommandOfAnEventIsDerivedFromTheEventAlone) {
  const KeypadEvent event{kId, 1766016000000, "keypad-main", "1882"};
  const OpenCommand command = open_command_for_event(event, "validator-main");
  const std::string payload = message_fixture("open-command/well-formed/keypad-triggered");
  EXPECT_EQ(serialize_open_command(command), payload);
  EXPECT_EQ(command.expires_at - command.issued_at, 5000);

  OpenCommand bad = command;
  bad.expires_at = bad.issued_at + 5001;
  EXPECT_FALSE(serialize_open_command(bad));
  bad.expires_at = bad.issued_at;
  EXPECT_FALSE(serialize_open_command(bad));
}

TEST(GateMessages, ActuatorResultsMatchTheFixtures) {
  const std::string dir = "actuator-result/well-formed/";
  ActuatorResult result{std::string(kId), std::string(kId), 1766016000480,
                        ActuatorReason::Completed};
  EXPECT_EQ(serialize_actuator_result(result), message_fixture(dir + "completed"));
  EXPECT_EQ(serialize_actuator_result(
                ActuatorResult{std::nullopt, std::nullopt, 1766016000150, ActuatorReason::Malformed}),
            message_fixture(dir + "rejected-malformed-null-identifiers"));
  EXPECT_STREQ(actuator_result_status(ActuatorReason::HardwareFault), "fault");
  EXPECT_STREQ(actuator_result_status(ActuatorReason::Capacity), "rejected");
  result.cmd_id = "";
  EXPECT_FALSE(serialize_actuator_result(result));
}

TEST(GateMessages, ActuatorStatesMatchTheFixtures) {
  const std::string dir = "actuator-state/well-formed/";
  const std::int64_t now = 1766016000120;
  EXPECT_EQ(serialize_actuator_state({ActuatorState::Idle, std::nullopt, now}),
            message_fixture(dir + "idle"));
  EXPECT_EQ(serialize_actuator_state({ActuatorState::Transmitting, std::string(kId), now}),
            message_fixture(dir + "transmitting"));
  EXPECT_EQ(serialize_actuator_state({ActuatorState::NotReady, std::nullopt, std::nullopt}),
            message_fixture(dir + "not-ready-without-clock"));
  EXPECT_EQ(serialize_actuator_state({ActuatorState::Fault, std::nullopt, now}),
            message_fixture(dir + "fault"));
  EXPECT_FALSE(serialize_actuator_state({ActuatorState::Transmitting, std::nullopt, now}));
  EXPECT_FALSE(serialize_actuator_state({ActuatorState::Idle, std::string(kId), now}));
}

TEST(GateMessages, AuditRecordsMatchTheFixtures) {
  const std::string dir = "keycode-audit/well-formed/";
  KeycodeAudit audit;
  audit.event_id = kId;
  audit.node_id = "keypad-main";
  audit.timestamp = 1766016000120;
  audit.accepted = true;
  audit.reason = "keycode_match";
  audit.block_index = 0;
  audit.entry_meta = std::uint16_t{1};
  audit.validator_id = "validator-main";
  EXPECT_EQ(serialize_keycode_audit(audit), message_fixture(dir + "accepted"));

  // A decision and its matched fields always go together.
  KeycodeAudit bad = audit;
  bad.accepted = false;
  EXPECT_FALSE(serialize_keycode_audit(bad));
  bad = audit;
  bad.entry_meta.reset();
  EXPECT_FALSE(serialize_keycode_audit(bad));

  audit.accepted = false;
  audit.reason = "invalid_code";
  audit.block_index.reset();
  audit.entry_meta.reset();
  EXPECT_EQ(serialize_keycode_audit(audit), message_fixture(dir + "rejected"));
  audit.timestamp.reset();
  audit.reason = "not_ready";
  EXPECT_EQ(serialize_keycode_audit(audit), message_fixture(dir + "rejected-without-clock"));
}

}  // namespace

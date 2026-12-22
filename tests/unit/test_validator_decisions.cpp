// The Validator's keypad decisions with a scripted MQTT client and injected
// clock (REQ-KEYCODE-VALIDATOR §4-§6).
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "fakes.h"
#include "fixture_files.h"
#include "opengate/code_manager.h"
#include "opengate/json.h"
#include "opengate/validator_decisions.h"

namespace {

using namespace opengate;
using namespace opengate::testing;

const char kEventTopic[] = "hoa/gate/main/keypad/event";
const char kFeedbackTopic[] = "hoa/gate/main/keypad/feedback";
const char kCommandTopic[] = "hoa/gate/main/actuator/cmd/open";
const char kAuditTopic[] = "hoa/gate/main/audit/keycode";
const char kId[] = "3f2c9a1e-5b7d-4e8a-9c1f-0a2b4c6d8e01";
constexpr std::int64_t kSubmitted = 1766016000000;

std::string text(const Json& object, const char* name) {
  const Json* value = json_member(object, name);
  return value != nullptr ? json_string(*value).value_or("(not a string)") : "(missing)";
}
bool is_null(const Json& object, const char* name) {
  const Json* value = json_member(object, name);
  return value != nullptr && value->is_null();
}
std::int64_t number(const Json& object, const char* name) {
  const Json* value = json_member(object, name);
  return value != nullptr ? json_int(*value).value_or(-1) : -2;
}

std::string event(const std::string& code, std::int64_t timestamp = kSubmitted,
                  const std::string& id = kId, const std::string& node = "keypad-main") {
  return serialize_keypad_event(KeypadEvent{id, timestamp, node, code}).value_or("");
}

struct Recorder final : ValidatorDecisionsObserver {
  void event_decided(const KeycodeDecision& decision) override { decisions.push_back(decision); }
  void retained_event_discarded() override { ++retained; }
  std::vector<KeycodeDecision> decisions;
  int retained = 0;
};

struct Fixture {
  Fixture() : table(store), decisions(client, wall, table, "main", "validator-main", &events) {
    store.blocks[0] = make_stub_block0();
    table.recover();
    wall.now = kSubmitted + 120;
    client.connect();
  }
  void deliver(const std::string& payload, bool retain = false, bool dup = false) {
    client.push(kEventTopic, payload, retain, dup);
    MqttMessage message;
    while (client.receive(message)) {
      EXPECT_TRUE(decisions.handle(message));
    }
  }
  // The published payloads on a topic; every one is QoS 1 and not retained.
  std::vector<Json> on(const std::string& topic) const {
    std::vector<Json> out;
    for (const MqttMessage& message : client.published) {
      EXPECT_EQ(message.qos, 1);
      EXPECT_FALSE(message.retain);
      if (message.topic == topic) {
        out.push_back(parse_json(message.payload).value);
      }
    }
    return out;
  }
  // Exactly one correlated rejection, and no command.
  void expect_rejected(const std::string& why) {
    const std::vector<Json> feedback = on(kFeedbackTopic);
    const std::vector<Json> audit = on(kAuditTopic);
    ASSERT_EQ(feedback.size(), 1u) << why;
    ASSERT_EQ(audit.size(), 1u) << why;
    EXPECT_EQ(text(feedback[0], "status"), "rejected") << why;
    EXPECT_EQ(text(audit[0], "decision"), "rejected") << why;
    EXPECT_EQ(text(feedback[0], "reason"), text(audit[0], "reason")) << why;
    EXPECT_TRUE(is_null(audit[0], "block_index")) << why;
    EXPECT_TRUE(is_null(audit[0], "entry_meta")) << why;
    EXPECT_TRUE(on(kCommandTopic).empty()) << why;
  }

  MemoryBlockStore store;
  FakeMqttClient client;
  FakeWallClock wall;
  CredentialTable table;
  Recorder events;
  ValidatorDecisions decisions;
};

TEST(ValidatorDecisions, SubscribesToKeypadEventsAndIgnoresOtherTopics) {
  const std::vector<MqttSubscription> subscriptions = ValidatorDecisions::subscriptions("main");
  ASSERT_EQ(subscriptions.size(), 1u);
  EXPECT_EQ(subscriptions[0].filter, kEventTopic);
  EXPECT_EQ(subscriptions[0].qos, 1);
  Fixture f;
  EXPECT_FALSE(f.decisions.handle(MqttMessage{kFeedbackTopic, event("1882"), 1, false, false, 1}));
  EXPECT_FALSE(f.decisions.handle(
      MqttMessage{"hoa/gate/other/keypad/event", event("1882"), 1, false, false, 1}));
  EXPECT_TRUE(f.client.published.empty());
}

TEST(ValidatorDecisions, FreshMatchPublishesFeedbackCommandAndAuditInThatOrder) {
  Fixture f;
  f.deliver(event("1882"));
  ASSERT_EQ(f.client.published.size(), 3u);
  EXPECT_EQ(f.client.published[0].topic, kFeedbackTopic);
  EXPECT_EQ(f.client.published[0].payload,
            message_fixture("keypad-feedback/well-formed/accepted"));
  EXPECT_EQ(f.client.published[1].topic, kCommandTopic);
  EXPECT_EQ(f.client.published[1].payload,
            message_fixture("open-command/well-formed/keypad-triggered"));
  EXPECT_EQ(f.client.published[2].topic, kAuditTopic);
  EXPECT_EQ(f.client.published[2].payload, message_fixture("keycode-audit/well-formed/accepted"));
  for (const MqttMessage& message : f.client.published) {
    EXPECT_EQ(message.qos, 1);
    EXPECT_FALSE(message.retain);
  }
  ASSERT_EQ(f.events.decisions.size(), 1u);
  EXPECT_TRUE(f.events.decisions[0].command_sent);
}

TEST(ValidatorDecisions, OtherLengthsAndOtherDigitsAreRejected) {
  for (const char* code : {"1883", "01882", "001882", "0000", "11222", "111223"}) {
    Fixture f;
    f.deliver(event(code));
    f.expect_rejected(code);
    for (const MqttMessage& message : f.client.published) {
      EXPECT_EQ(message.payload.find(code), std::string::npos) << "the code is never republished";
    }
  }
}

TEST(ValidatorDecisions, LeadingZeroesAndLengthAreSignificant) {
  Fixture f;
  BlockBytes block{};
  set_block_word(block, 7, *pack_entry(9, *parse_code("0042")));
  ASSERT_EQ(f.table.install(12, block), CredentialTable::InstallResult::Installed);
  f.deliver(event("0042", kSubmitted, "a"));
  f.deliver(event("00042", kSubmitted, "b"));
  const std::vector<Json> audit = f.on(kAuditTopic);
  ASSERT_EQ(audit.size(), 2u);
  EXPECT_EQ(text(audit[0], "decision"), "accepted");
  EXPECT_EQ(number(audit[0], "block_index"), 12);
  EXPECT_EQ(number(audit[0], "entry_meta"), 9);
  EXPECT_EQ(text(audit[1], "decision"), "rejected");
  EXPECT_EQ(f.on(kCommandTopic).size(), 1u);
}

TEST(ValidatorDecisions, TheFirstOfDuplicateEntriesIsAudited) {
  Fixture f;
  BlockBytes block{};
  set_block_word(block, 3, *pack_entry(30, *parse_code("4711")));
  set_block_word(block, 4, *pack_entry(40, *parse_code("4711")));
  f.table.install(8, block);
  set_block_word(block, 3, *pack_entry(50, *parse_code("4711")));
  f.table.install(2, block);
  f.deliver(event("4711"));
  const std::vector<Json> audit = f.on(kAuditTopic);
  ASSERT_EQ(audit.size(), 1u);
  EXPECT_EQ(number(audit[0], "block_index"), 2);
  EXPECT_EQ(number(audit[0], "entry_meta"), 50);
}

TEST(ValidatorDecisions, FreshnessBoundariesFromTheSharedCases) {
  const std::vector<Json> cases = time_boundary_cases("keypad_event");
  ASSERT_GE(cases.size(), 5u);
  for (const Json& item : cases) {
    Fixture f;
    f.wall.now = number(item, "now_ms");
    f.deliver(to_compact_json(*json_member(item, "event")));
    const bool admitted = json_bool(*json_member(item, "admitted")).value_or(false);
    EXPECT_EQ(f.on(kCommandTopic).size(), admitted ? 1u : 0u) << text(item, "name");
    if (!admitted) {
      f.expect_rejected(text(item, "name"));
    }
  }
}

TEST(ValidatorDecisions, MalformedEventsNeverOpenAndNeverInventIdentifiers) {
  for (const auto& [name, payload] : message_fixtures("keypad-event/malformed")) {
    Fixture f;
    f.deliver(payload);
    EXPECT_TRUE(f.on(kCommandTopic).empty()) << name;
    const KeypadEventParseResult parsed = parse_keypad_event(payload);
    const std::vector<Json> feedback = f.on(kFeedbackTopic);
    const bool correlated = parsed.event_id && parsed.node_id;
    EXPECT_EQ(feedback.size(), correlated ? 1u : 0u) << name;
    const std::vector<Json> audit = f.on(kAuditTopic);
    ASSERT_EQ(audit.size(), 1u) << name;
    EXPECT_EQ(text(audit[0], "decision"), "rejected") << name;
    EXPECT_EQ(is_null(audit[0], "event_id"), !parsed.event_id) << name;
    EXPECT_EQ(is_null(audit[0], "node_id"), !parsed.node_id) << name;
    EXPECT_EQ(json_member(audit[0], "code"), nullptr) << name;
  }
}

TEST(ValidatorDecisions, UnknownMembersAreIgnored) {
  Fixture f;
  f.deliver(message_fixture("keypad-event/well-formed/unknown-extra-member"));
  EXPECT_EQ(f.on(kCommandTopic).size(), 1u);
}

TEST(ValidatorDecisions, RetainedEventsAreDiscardedSilently) {
  Fixture f;
  f.deliver(event("1882"), /*retain=*/true);
  f.deliver("not json", /*retain=*/true);
  EXPECT_TRUE(f.client.published.empty());
  EXPECT_TRUE(f.events.decisions.empty());
  EXPECT_EQ(f.events.retained, 2);
  EXPECT_EQ(f.decisions.counters().retained_discarded, 2u);
}

TEST(ValidatorDecisions, ARepeatedEventGivesTheSameCommand) {
  Fixture f;
  f.deliver(event("1882"));
  *f.wall.now += 3000;
  f.deliver(event("1882"), false, /*dup=*/true);
  // A second Validator processing the same event.
  ValidatorDecisions other(f.client, f.wall, f.table, "main", "validator-b");
  other.handle(MqttMessage{kEventTopic, event("1882"), 1, false, false, 1});
  const std::vector<Json> commands = f.on(kCommandTopic);
  ASSERT_EQ(commands.size(), 3u);
  EXPECT_EQ(f.client.published_on(kCommandTopic)[0], f.client.published_on(kCommandTopic)[1]);
  for (const Json& command : commands) {
    EXPECT_EQ(text(command, "cmd_id"), kId);
    EXPECT_EQ(number(command, "issued_at"), kSubmitted);
    EXPECT_EQ(number(command, "expires_at"), kSubmitted + 5000);
  }
  // Past the deadline the same event is not a new request.
  *f.wall.now = kSubmitted + 5000;
  f.deliver(event("1882"), false, true);
  EXPECT_EQ(f.on(kCommandTopic).size(), 3u);
}

TEST(ValidatorDecisions, TheDeadlineIsCheckedAgainBeforeTheCommandLeaves) {
  Fixture f;
  f.wall.now = kSubmitted + 4999;
  f.wall.advance_per_read = 1;  // the decision itself takes the last millisecond
  f.deliver(event("1882"));
  EXPECT_TRUE(f.on(kCommandTopic).empty());
  EXPECT_EQ(f.decisions.counters().commands_withheld, 1u);
  ASSERT_EQ(f.on(kAuditTopic).size(), 1u);
  ASSERT_EQ(f.events.decisions.size(), 1u);
  EXPECT_FALSE(f.events.decisions[0].command_sent);
}

TEST(ValidatorDecisions, WithoutAClockOnlyAnUntimedAuditRecordIsPublished) {
  Fixture f;
  f.wall.now.reset();
  f.deliver(event("1882"));
  EXPECT_TRUE(f.on(kFeedbackTopic).empty()) << "feedback needs a decision time";
  EXPECT_TRUE(f.on(kCommandTopic).empty());
  ASSERT_EQ(f.client.published.size(), 1u);
  EXPECT_EQ(f.client.published[0].payload,
            message_fixture("keycode-audit/well-formed/rejected-without-clock"));
}

TEST(ValidatorDecisions, NothingIsAcceptedBeforeRecoveryOrWithoutBothSubscriptions) {
  Fixture f;
  MemoryBlockStore store;
  store.blocks[0] = make_stub_block0();
  CredentialTable unrecovered(store);
  ValidatorDecisions early(f.client, f.wall, unrecovered, "main", "validator-main");
  early.handle(MqttMessage{kEventTopic, event("1882"), 1, false, false, 1});
  f.expect_rejected("not recovered");

  Fixture g;
  g.client.current.subscriptions_active = false;
  g.deliver(event("1882"));
  g.expect_rejected("subscriptions");
}

TEST(ValidatorDecisions, ALostConnectionLeavesNothingToSendLater) {
  // Lost before the event was handled.
  Fixture f;
  const MqttMessage message{kEventTopic, event("1882"), 1, false, false, 1};
  f.client.disconnect();
  f.decisions.handle(message);
  EXPECT_TRUE(f.client.published.empty());
  EXPECT_EQ(f.decisions.counters().audits_dropped, 1u);
  ASSERT_EQ(f.events.decisions.size(), 1u) << "reported locally";
  EXPECT_FALSE(f.events.decisions[0].audit.accepted);
  // On the next connection the old delivery is still not acted on.
  f.client.connect();
  f.decisions.handle(message);
  EXPECT_TRUE(f.client.published.empty());

  // Lost between the feedback and the command.
  Fixture g;
  g.client.before_publish = [&](std::string_view topic) {
    if (topic == kCommandTopic) {
      g.client.disconnect();
    }
  };
  g.deliver(event("1882"));
  EXPECT_EQ(g.client.published.size(), 1u);
  EXPECT_EQ(g.decisions.counters().commands_withheld, 1u);
  g.client.before_publish = nullptr;
  g.client.connect();
  g.deliver(event("1883", kSubmitted, "next"));
  EXPECT_TRUE(g.on(kCommandTopic).empty());
}

TEST(ValidatorDecisions, UnprovisionedAndCorruptBlocksNeverMatch) {
  Fixture f;
  MemoryBlockStore store;
  store.blocks[0] = make_stub_block0();
  store.load_faults[0] = BlockStore::LoadResult::Corrupt;
  CredentialTable table(store);
  table.recover();
  ValidatorDecisions decisions(f.client, f.wall, table, "main", "validator-main");
  int id = 0;
  for (const char* code : {"1882", "111222", "0000", "00000", "000000"}) {
    decisions.handle(MqttMessage{
        kEventTopic, event(code, kSubmitted, "id" + std::to_string(++id)), 1, false, false, 1});
  }
  EXPECT_TRUE(f.on(kCommandTopic).empty());
  EXPECT_EQ(decisions.counters().rejected, 5u);
}

}  // namespace

// The keypad's entry state machine and feedback window (REQ-KEYPAD-ESP32 §3
// and §6) with a scripted MQTT client and injected clocks and IDs.
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "fakes.h"
#include "fixture_files.h"
#include "opengate/gate_messages.h"
#include "opengate/keypad_node.h"

namespace {

using namespace opengate;
using namespace opengate::testing;

const char kEventTopic[] = "hoa/gate/main/keypad/event";
const char kFeedbackTopic[] = "hoa/gate/main/keypad/feedback";
constexpr std::int64_t kStart = 1766016000000;

struct Fixture {
  Fixture()
      : diagnostics(client, wall, monotonic, "main", "keypad-main"),
        node(client, wall, monotonic, ids, diagnostics, "main", "keypad-main") {
    wall.now = kStart;
    monotonic.now = 5000;
    client.connect();
    node.poll();
  }
  void press(char key) { node.poll(KeyInput{key}); }
  void type(const std::string& keys) {
    for (const char key : keys) {
      press(key);
    }
  }
  void advance(std::uint64_t ms) {
    pass(ms);
    node.poll();
  }
  void pass(std::uint64_t ms) {  // time only
    monotonic.now += ms;
    if (wall.now) {
      *wall.now += static_cast<std::int64_t>(ms);
    }
  }
  std::vector<KeypadEvent> events() const {
    std::vector<KeypadEvent> out;
    for (const MqttMessage& message : client.published) {
      if (message.topic == kEventTopic) {
        EXPECT_EQ(message.qos, 1);
        EXPECT_FALSE(message.retain);
        const KeypadEventParseResult parsed = parse_keypad_event(message.payload);
        EXPECT_TRUE(parsed.ok) << message.payload;
        out.push_back(parsed.event);
      }
    }
    return out;
  }
  // Feedback decided `age` ms ago.
  std::string feedback(bool accepted, std::int64_t age = 0, const std::string& event_id = "",
                       const std::string& node_id = "keypad-main") const {
    const std::string id = event_id.empty() ? events().back().event_id : event_id;
    return serialize_keypad_feedback(KeypadFeedback{id, node_id, accepted,
                                                    accepted ? "keycode_match" : "invalid_code",
                                                    *wall.now - age})
        .value_or("");
  }
  void deliver(const std::string& payload, bool retain = false) {
    client.push(kFeedbackTopic, payload, retain);
    node.poll();
  }
  void expect(KeypadState state, BacklightPattern pattern, const std::string& why = "") {
    EXPECT_EQ(node.state(), state) << why;
    EXPECT_EQ(node.backlight_pattern(), pattern) << why;
  }
  void expect_rejection_then_idle(const std::string& why = "") {
    expect(KeypadState::ShowResult, BacklightPattern::Rejected, why);
    advance(599);
    EXPECT_EQ(node.state(), KeypadState::ShowResult) << why;
    advance(1);
    expect(KeypadState::Idle, BacklightPattern::Steady, why);
    EXPECT_TRUE(node.backlight_on()) << why;
  }

  FakeMqttClient client;
  FakeWallClock wall;
  FakeMonotonicClock monotonic;
  SequenceIdGenerator ids;
  DiagnosticPublisher diagnostics;
  KeypadNode node;
};

TEST(KeypadNode, SubscribesToItsAreaFeedbackAndStartsIdle) {
  const std::vector<MqttSubscription> subscriptions = KeypadNode::subscriptions("main");
  ASSERT_EQ(subscriptions.size(), 1u);
  EXPECT_EQ(subscriptions[0].filter, kFeedbackTopic);
  EXPECT_EQ(subscriptions[0].qos, 1);
  Fixture f;
  f.expect(KeypadState::Idle, BacklightPattern::Steady);
  EXPECT_TRUE(f.node.backlight_on());
  ASSERT_EQ(f.client.published.size(), 1u) << "the boot record";
  EXPECT_EQ(f.client.published[0].topic, "hoa/gate/main/log/keypad-main");
}

TEST(KeypadNode, FewerThanFourDigitsThenHashIsRejectedLocally) {
  for (const char* keys : {"#", "1#", "12#", "123#"}) {
    Fixture f;
    f.type(keys);
    EXPECT_TRUE(f.events().empty()) << keys;
    f.expect_rejection_then_idle(keys);
  }
}

TEST(KeypadNode, FourAndFiveDigitsNeedHashAndSixSubmitAtOnce) {
  for (const char* code : {"1882", "0042", "12345", "00000"}) {
    Fixture f;
    f.type(code);
    f.expect(KeypadState::Collecting, BacklightPattern::KeyPulse, code);
    EXPECT_TRUE(f.events().empty()) << code;
    f.press('#');
    f.expect(KeypadState::AwaitingFeedback, BacklightPattern::KeyPulse, code);
    ASSERT_EQ(f.events().size(), 1u) << code;
    EXPECT_EQ(f.events()[0].code, code);
    EXPECT_EQ(f.events()[0].event_id, "id-1");
    EXPECT_EQ(f.events()[0].timestamp, kStart);
    EXPECT_EQ(f.events()[0].node_id, "keypad-main");
  }
  Fixture f;
  f.type("001122");
  EXPECT_EQ(f.node.state(), KeypadState::AwaitingFeedback);
  ASSERT_EQ(f.events().size(), 1u);
  EXPECT_EQ(f.events()[0].code, "001122");
}

TEST(KeypadNode, StarClearsTheEntry) {
  Fixture f;
  f.type("99*");
  f.expect(KeypadState::Idle, BacklightPattern::KeyPulse);
  f.type("1882#");
  ASSERT_EQ(f.events().size(), 1u);
  EXPECT_EQ(f.events()[0].code, "1882");
}

TEST(KeypadNode, InactivityClearsTheEntryAtFifteenSeconds) {
  Fixture f;
  f.type("18");
  f.advance(14999);
  EXPECT_EQ(f.node.state(), KeypadState::Collecting);
  f.type("8");  // restarts the timer
  f.advance(14999);
  EXPECT_EQ(f.node.state(), KeypadState::Collecting);
  // A key at exactly 15,000 ms starts a new entry.
  f.pass(1);
  f.type("2#");
  EXPECT_TRUE(f.events().empty());
  f.expect_rejection_then_idle();
}

TEST(KeypadNode, TrailingHashAfterSixDigitsIsIgnoredWhileWaitingAndShowing) {
  Fixture f;
  f.type("111222");
  f.advance(60);
  f.type("##");
  f.expect(KeypadState::AwaitingFeedback, BacklightPattern::Steady, "no blink");
  f.deliver(f.feedback(true));
  f.expect(KeypadState::ShowResult, BacklightPattern::Accepted);
  f.advance(1000);
  f.press('#');
  f.expect(KeypadState::ShowResult, BacklightPattern::Accepted);
  f.advance(1499);
  EXPECT_EQ(f.node.state(), KeypadState::ShowResult) << "the pattern was not restarted";
  f.advance(1);
  f.expect(KeypadState::Idle, BacklightPattern::Steady);
  EXPECT_EQ(f.events().size(), 1u);
  f.press('#');  // a new operation now
  f.expect(KeypadState::ShowResult, BacklightPattern::Rejected);
}

TEST(KeypadNode, OtherKeysAfterSubmissionRejectWithoutASecondEvent) {
  for (const char key : {'5', '*', '#', kMultipleKeys}) {
    Fixture f;
    f.type("1882#");
    const std::string answer = f.feedback(true);
    f.press(key);
    f.expect(KeypadState::ShowResult, BacklightPattern::Rejected);
    f.deliver(answer);  // suppressed by the local error
    f.expect(KeypadState::ShowResult, BacklightPattern::Rejected);
    f.advance(300);
    f.press(key);  // coalesced, not restarted
    f.advance(299);
    EXPECT_EQ(f.node.state(), KeypadState::ShowResult);
    f.advance(1);
    EXPECT_EQ(f.node.state(), KeypadState::Idle);
    EXPECT_EQ(f.events().size(), 1u);
  }
  // During the accepted pattern as well.
  Fixture f;
  f.type("1882#");
  f.deliver(f.feedback(true));
  f.advance(700);
  f.press('1');
  f.expect_rejection_then_idle();
  EXPECT_EQ(f.events().size(), 1u);
}

TEST(KeypadNode, SeveralKeysAtOnceClearTheEntry) {
  Fixture f;
  f.type("188");
  f.press(kMultipleKeys);
  f.expect_rejection_then_idle();
  f.type("2#");
  EXPECT_TRUE(f.events().empty());
}

TEST(KeypadNode, FeedbackDecidesThePattern) {
  Fixture f;
  f.type("1882#");
  f.advance(400);
  f.deliver(f.feedback(true));
  f.expect(KeypadState::ShowResult, BacklightPattern::Accepted);
  f.deliver(f.feedback(true));  // a duplicate changes nothing
  f.advance(2499);
  EXPECT_EQ(f.node.state(), KeypadState::ShowResult);
  f.advance(1);
  f.expect(KeypadState::Idle, BacklightPattern::Steady);
  f.type("1883#");
  ASSERT_EQ(f.events().size(), 2u);
  EXPECT_NE(f.events()[0].event_id, f.events()[1].event_id);
  f.deliver(f.feedback(true, 0, "id-1"));  // late answer to the first entry
  EXPECT_EQ(f.node.state(), KeypadState::AwaitingFeedback);
  f.deliver(f.feedback(false));
  f.expect_rejection_then_idle();
  EXPECT_EQ(f.node.counters().accepted, 1u);
  EXPECT_EQ(f.node.counters().rejected, 1u);
  EXPECT_EQ(f.node.counters().feedback_ignored, 2u);
}

TEST(KeypadNode, FeedbackWindowBoundariesFromTheSharedCases) {
  const std::vector<Json> cases = time_boundary_cases("keypad_feedback");
  ASSERT_GE(cases.size(), 7u);
  for (const Json& item : cases) {
    const std::string name = *json_string(*json_member(item, "name"));
    Fixture f;
    f.type("1882#");
    f.monotonic.now += *json_safe_uint(*json_member(item, "elapsed_since_submit_ms"));
    f.wall.now = json_int(*json_member(item, "now_ms"));
    Json feedback = *json_member(item, "feedback");
    feedback["event_id"] = "id-1";
    f.client.push(kFeedbackTopic, to_compact_json(feedback));
    f.node.poll();
    const bool admitted = *json_bool(*json_member(item, "admitted"));
    EXPECT_EQ(f.node.counters().accepted, admitted ? 1u : 0u) << name;
  }
}

TEST(KeypadNode, UnusableFeedbackNeitherBlinksNorExtendsTheDeadline) {
  Fixture f;
  f.type("1882#");
  f.advance(1000);
  f.deliver(f.feedback(true), /*retain=*/true);
  f.deliver(f.feedback(true, 0, "someone-elses"));
  f.deliver(f.feedback(true, 0, "", "keypad-other"));
  f.deliver(f.feedback(true, 2000));
  f.deliver(f.feedback(true, -1001));
  for (const auto& [name, payload] : message_fixtures("keypad-feedback/malformed")) {
    f.deliver(payload);
    EXPECT_EQ(f.node.state(), KeypadState::AwaitingFeedback) << name;
  }
  f.expect(KeypadState::AwaitingFeedback, BacklightPattern::Steady);
  f.advance(999);
  EXPECT_EQ(f.node.state(), KeypadState::AwaitingFeedback);
  // At 2,000 ms the timeout comes before a valid answer.
  f.pass(1);
  f.deliver(f.feedback(true));
  f.expect_rejection_then_idle();
  EXPECT_EQ(f.node.counters().feedback_missed, 1u);
  EXPECT_EQ(f.node.counters().accepted, 0u);
  EXPECT_EQ(f.events().size(), 1u) << "a timeout never submits again";
}

TEST(KeypadNode, AKeyIsProcessedBeforeFeedbackOfTheSameInstant) {
  Fixture f;
  f.type("1882#");
  f.client.push(kFeedbackTopic, f.feedback(true));
  f.press('7');
  f.expect(KeypadState::ShowResult, BacklightPattern::Rejected);
  EXPECT_EQ(f.node.counters().accepted, 0u);
}

TEST(KeypadNode, NotReadyMeansNoEventNowOrLater) {
  const auto check = [](const std::string& why, const std::function<void(Fixture&)>& prepare) {
    for (const char* keys : {"1882#", "111222"}) {
      Fixture f;
      prepare(f);
      f.type(keys);
      f.expect(KeypadState::ShowResult, BacklightPattern::Rejected, why);
      f.client.publish_result = PublishResult::Accepted;
      f.client.connect();
      f.wall.now = kStart + 1000;
      f.advance(3000);
      EXPECT_TRUE(f.events().empty()) << why;
      EXPECT_EQ(f.node.state(), KeypadState::Idle) << why;
      EXPECT_EQ(f.node.counters().submissions_refused, 1u) << why;
    }
  };
  check("disconnected", [](Fixture& f) { f.client.disconnect(); });
  check("not subscribed", [](Fixture& f) { f.client.current.subscriptions_active = false; });
  check("no clock", [](Fixture& f) { f.wall.now.reset(); });
  check("refused", [](Fixture& f) { f.client.publish_result = PublishResult::TransportRefused; });
}

TEST(KeypadNode, LosingTheConnectionOrTheClockEndsTheWait) {
  Fixture f;
  f.type("1882#");
  const std::string answer = f.feedback(true);
  f.client.disconnect();
  f.node.poll();
  f.expect(KeypadState::ShowResult, BacklightPattern::Rejected);
  f.client.connect();
  f.deliver(answer);
  f.expect(KeypadState::ShowResult, BacklightPattern::Rejected);
  EXPECT_EQ(f.events().size(), 1u);

  // A loss and reconnection between two polls is noticed as well.
  Fixture g;
  g.type("1882#");
  const std::string old_answer = g.feedback(true);
  g.client.disconnect();
  g.client.connect();
  g.deliver(old_answer);
  g.expect(KeypadState::ShowResult, BacklightPattern::Rejected);

  Fixture h;
  h.type("1882#");
  h.wall.now.reset();
  h.node.poll();
  h.expect(KeypadState::ShowResult, BacklightPattern::Rejected);
}

}  // namespace

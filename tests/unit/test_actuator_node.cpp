// The Actuator's RF schedule, command guards, consumed IDs, state and results
// (REQ-GATE-ACTUATOR §3-§5) with injected clocks and a simulated transmitter.
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "fakes.h"
#include "fixture_files.h"
#include "opengate/actuator_node.h"
#include "simulated_rf.h"

namespace {

using namespace opengate;
using namespace opengate::testing;

const char kCommandTopic[] = "hoa/gate/main/actuator/cmd/open";
const char kResultTopic[] = "hoa/gate/main/actuator/result";
const char kStateTopic[] = "hoa/gate/main/actuator/state";
const char kLogTopic[] = "hoa/gate/main/log/actuator-main";
constexpr std::int64_t kNow = 1766016000000;

// --- RF schedule -------------------------------------------------------------

ActuatorConfig rf_config(std::uint8_t key = 0xA5) {
  ActuatorConfig config;
  config.tx_gpio = 3;
  config.rf_key = key;
  return config;
}

std::vector<std::pair<bool, std::uint32_t>> segments(const RfSchedule& schedule) {
  std::vector<std::pair<bool, std::uint32_t>> out;
  for (const RfSegment& segment : schedule.segments) {
    out.emplace_back(segment.high, segment.duration_us);
  }
  return out;
}

TEST(RfSchedule, DefaultTimingBitByBit) {
  // Not symmetric, so that a reversed bit order would show.
  const std::optional<RfSchedule> schedule = build_rf_schedule(rf_config(0xD1));
  ASSERT_TRUE(schedule);
  std::vector<std::pair<bool, std::uint32_t>> expected{{true, 5000}, {false, 5000}};
  for (int frame = 0; frame < 5; ++frame) {
    if (frame > 0) {
      expected.emplace_back(false, 40000);
    }
    for (const int bit : {1, 1, 0, 1, 0, 0, 0, 1}) {
      expected.emplace_back(true, bit != 0 ? 2200 : 600);
      expected.emplace_back(false, bit != 0 ? 1800 : 3400);
    }
  }
  EXPECT_EQ(segments(*schedule), expected);
  EXPECT_EQ(schedule->total_us, 330000u);
  EXPECT_FALSE(schedule->segments.back().high);
}

TEST(RfSchedule, EveryKeyLastsTheSameAndBitOrderIsConfigurable) {
  for (int key = 0; key < 256; ++key) {
    const auto schedule = build_rf_schedule(rf_config(static_cast<std::uint8_t>(key)));
    ASSERT_TRUE(schedule);
    std::uint64_t sum = 0;
    for (const RfSegment& segment : schedule->segments) {
      sum += segment.duration_us;
    }
    EXPECT_EQ(sum, 330000u) << key;
    EXPECT_EQ(schedule->total_us, sum);
  }
  ActuatorConfig lsb = rf_config(0x01);
  lsb.bit_order = BitOrder::LsbFirst;
  EXPECT_EQ(segments(*build_rf_schedule(lsb)), segments(*build_rf_schedule(rf_config(0x80))));
}

TEST(RfSchedule, RefusesUnusableSettings) {
  const auto refused = [](void (*change)(ActuatorConfig&)) {
    ActuatorConfig config = rf_config();
    change(config);
    return !build_rf_schedule(config);
  };
  EXPECT_TRUE(refused([](ActuatorConfig& c) { c.repeat_count = 0; }));
  EXPECT_TRUE(refused([](ActuatorConfig& c) { c.repeat_count = 21; }));
  EXPECT_TRUE(refused([](ActuatorConfig& c) { c.one_low_us = 1801; }));
  EXPECT_TRUE(refused([](ActuatorConfig& c) { c.preamble_high_us = 0; }));
  EXPECT_TRUE(refused([](ActuatorConfig& c) { c.inter_frame_gap_us = 4000000000u; }));
}

// --- the node ----------------------------------------------------------------

struct Fixture {
  explicit Fixture(ActuatorConfig node_config = rf_config()) : config(node_config), rf(monotonic) {
    boot();
    monotonic.now = 60000;  // up for a minute
    wall.now = kNow;
    client.connect();
    node->poll();
  }
  // A restart: RAM is lost, uptime starts again.
  void boot() {
    node.reset();
    monotonic.now = 0;
    diagnostic = std::make_unique<DiagnosticPublisher>(client, wall, monotonic, "main",
                                                       "actuator-main");
    node = std::make_unique<ActuatorNode>(client, wall, monotonic, rf, *diagnostic, config,
                                          "main");
  }
  OpenCommand command(const std::string& id, std::int64_t age = 100) const {
    return open_command_for_event(KeypadEvent{id, *wall.now - age, "keypad-main", "1882"},
                                  "validator-main");
  }
  void deliver(const std::string& payload, bool retain = false, bool dup = false) {
    client.push(kCommandTopic, payload, retain, dup);
    node->poll();
  }
  void deliver(const OpenCommand& open, bool retain = false, bool dup = false) {
    deliver(serialize_open_command(open).value_or(""), retain, dup);
  }
  void advance(std::uint64_t ms) {
    monotonic.now += ms;
    if (wall.now) {
      *wall.now += static_cast<std::int64_t>(ms);
    }
    node->poll();
  }
  std::vector<std::string> results() const {  // "status/reason/cmd_id"
    std::vector<std::string> out;
    for (const MqttMessage& message : client.published) {
      if (message.topic == kResultTopic) {
        EXPECT_EQ(message.qos, 1);
        EXPECT_FALSE(message.retain);
        const Json object = parse_json(message.payload).value;
        const auto text = [&](const char* name) {
          const Json* value = json_member(object, name);
          return value != nullptr ? json_string(*value).value_or("null") : "missing";
        };
        out.push_back(text("status") + "/" + text("reason") + "/" + text("cmd_id"));
      }
    }
    return out;
  }
  std::string last_result() const { return results().empty() ? "none" : results().back(); }
  std::vector<std::string> states() const {
    std::vector<std::string> out;
    for (const MqttMessage& message : client.published) {
      if (message.topic == kStateTopic) {
        EXPECT_EQ(message.qos, 1);
        EXPECT_TRUE(message.retain);
        out.push_back(*json_string(*json_member(parse_json(message.payload).value, "state")));
      }
    }
    return out;
  }
  std::vector<Json> diagnostics(const std::string& event) const {
    std::vector<Json> out;
    for (const std::string& payload : client.published_on(kLogTopic)) {
      const Json object = parse_json(payload).value;
      if (json_string(*json_member(object, "event")) == event) {
        out.push_back(object);
      }
    }
    return out;
  }

  ActuatorConfig config;
  FakeMqttClient client;
  FakeWallClock wall;
  FakeMonotonicClock monotonic;
  SimulatedRf rf;
  std::unique_ptr<DiagnosticPublisher> diagnostic;
  std::unique_ptr<ActuatorNode> node;
};

using States = std::vector<std::string>;

TEST(ActuatorNode, SubscribesToOpenCommandsOnlyAndBootsLow) {
  const std::vector<MqttSubscription> subscriptions = ActuatorNode::subscriptions("main");
  ASSERT_EQ(subscriptions.size(), 1u);
  EXPECT_EQ(subscriptions[0].filter, kCommandTopic);
  EXPECT_EQ(subscriptions[0].qos, 1);
  Fixture f;
  EXPECT_EQ(f.rf.forced_low, 1);
  EXPECT_EQ(f.states(), States{"idle"});
  EXPECT_EQ(f.diagnostics("boot").size(), 1u);
}

TEST(ActuatorNode, OneCommandGivesOneSequenceStatesAndAResult) {
  Fixture f;
  const OpenCommand open = f.command("cmd-1");
  f.deliver(open);
  EXPECT_EQ(f.node->state(), ActuatorState::Transmitting);
  EXPECT_TRUE(f.rf.output_high());
  EXPECT_TRUE(f.node->consumed_ids().contains("cmd-1"));
  f.advance(329);
  EXPECT_EQ(f.results().size(), 0u);
  f.advance(1);
  EXPECT_FALSE(f.rf.output_high());
  ASSERT_EQ(f.rf.schedules.size(), 1u);
  EXPECT_EQ(f.rf.schedules[0].total_us, 330000u);
  EXPECT_EQ(f.results(), States{"completed/completed/cmd-1"});
  EXPECT_EQ(f.states(), (States{"idle", "transmitting", "idle"}));
  const std::vector<std::string> states = f.client.published_on(kStateTopic);
  EXPECT_EQ(states[1], R"({"state":"transmitting","cmd_id":"cmd-1","reason":null,"timestamp":)" +
                           std::to_string(kNow) + "}");
}

TEST(ActuatorNode, DuplicatesNeverStartRfAgain) {
  Fixture f;
  const OpenCommand open = f.command("cmd-1");
  f.deliver(open);
  f.deliver(open, false, /*dup=*/true);
  EXPECT_EQ(f.last_result(), "rejected/duplicate/cmd-1") << "duplicate, not busy";
  f.advance(330);
  f.deliver(open);
  f.deliver(open, false, true);
  EXPECT_EQ(f.last_result(), "rejected/duplicate/cmd-1");

  // Across a reconnect of the same boot.
  f.client.disconnect();
  f.node->poll();
  f.client.connect();
  f.node->poll();
  f.deliver(open, false, true);
  EXPECT_EQ(f.last_result(), "rejected/duplicate/cmd-1");
  EXPECT_EQ(f.rf.schedules.size(), 1u);
  f.deliver(f.command("cmd-2"));
  EXPECT_EQ(f.rf.schedules.size(), 2u) << "a new ID may execute";
}

TEST(ActuatorNode, MalformedAndRetainedCommandsAreRejected) {
  for (const auto& [name, payload] : message_fixtures("open-command/malformed")) {
    Fixture f;
    f.deliver(payload);
    const OpenCommandParseResult parsed = parse_open_command(payload);
    EXPECT_EQ(f.last_result(), "rejected/malformed/" + parsed.cmd_id.value_or("null")) << name;
    EXPECT_TRUE(f.rf.schedules.empty()) << name;
    f.deliver(payload, /*retain=*/true);
    EXPECT_EQ(f.last_result(), "rejected/malformed/" + parsed.cmd_id.value_or("null")) << name;
  }
  Fixture f;
  f.deliver(f.command("cmd-1"), /*retain=*/true);
  EXPECT_EQ(f.last_result(), "rejected/retained/cmd-1");
  f.deliver(f.command("cmd-1"));
  EXPECT_EQ(f.rf.schedules.size(), 1u) << "a retained delivery does not consume the ID";
  EXPECT_EQ(f.states(), (States{"idle", "transmitting"})) << "rejections change no state";
}

TEST(ActuatorNode, TimeGuardsFromTheSharedCases) {
  const std::vector<Json> cases = time_boundary_cases("open_command");
  ASSERT_GE(cases.size(), 15u);
  for (const Json& item : cases) {
    const std::string name = *json_string(*json_member(item, "name"));
    const std::int64_t now = *json_int(*json_member(item, "now_ms"));
    const std::int64_t boot = *json_int(*json_member(item, "boot_utc_ms"));
    Fixture f;
    f.boot();
    f.wall.now = now;
    f.monotonic.now = static_cast<std::uint64_t>(now - boot);
    f.node->poll();
    f.deliver(to_compact_json(*json_member(item, "command")));
    const bool admitted = *json_bool(*json_member(item, "admitted"));
    EXPECT_EQ(f.rf.schedules.size(), admitted ? 1u : 0u) << name;
    EXPECT_EQ(f.node->consumed_ids().size(), admitted ? 1u : 0u) << name;
    if (!admitted) {
      EXPECT_NE(f.last_result().find("/" + *json_string(*json_member(item, "reason")) + "/"),
                std::string::npos)
          << name << ": " << f.last_result();
    }
  }
}

TEST(ActuatorNode, AnyProducerIsTrustedAndUnknownMembersAreIgnored) {
  Fixture f;
  OpenCommand open = f.command("cmd-1");
  open.validator_id = "front-desk";
  f.deliver(open);
  f.advance(400);
  Json object = parse_json(*serialize_open_command(f.command("cmd-2"))).value;
  object["trace"] = "t-1";
  f.deliver(to_compact_json(object));
  EXPECT_EQ(f.rf.schedules.size(), 2u);
}

TEST(ActuatorNode, ABusyCommandIsConsumedAndCannotOpenLater) {
  Fixture f;
  f.deliver(f.command("cmd-1"));
  f.advance(100);
  const OpenCommand second = f.command("cmd-2");
  f.deliver(second);
  EXPECT_EQ(f.last_result(), "rejected/busy/cmd-2");
  EXPECT_EQ(f.states(), (States{"idle", "transmitting"}));
  f.advance(300);
  f.deliver(second);
  EXPECT_EQ(f.last_result(), "rejected/duplicate/cmd-2");
  EXPECT_EQ(f.rf.schedules.size(), 1u);
  EXPECT_FALSE(f.rf.overlapped);
}

TEST(ActuatorNode, AFullStoreRefusesNewCommandsAndEvictsNothing) {
  ActuatorConfig config = rf_config();
  config.consumed_id_capacity = 2;
  Fixture f(config);
  const OpenCommand first = f.command("cmd-1", 0);  // expires at +5000
  f.deliver(first);
  f.advance(1000);
  f.deliver(f.command("cmd-2", 0));
  f.advance(1000);
  f.deliver(f.command("cmd-3", 0));
  EXPECT_EQ(f.last_result(), "rejected/capacity/cmd-3");
  EXPECT_EQ(f.rf.schedules.size(), 2u);
  EXPECT_TRUE(f.node->consumed_ids().contains("cmd-1"));

  // cmd-1 is pruned exactly 60 s after its expiry, cmd-2 a second later.
  f.advance(5000 + 60000 - 2000 - 1);
  f.deliver(f.command("cmd-4", 0));
  EXPECT_EQ(f.last_result(), "rejected/capacity/cmd-4");
  f.advance(1);
  f.deliver(f.command("cmd-5", 0));
  EXPECT_EQ(f.rf.schedules.size(), 3u);
  EXPECT_FALSE(f.node->consumed_ids().contains("cmd-1"));
  EXPECT_TRUE(f.node->consumed_ids().contains("cmd-2"));
}

TEST(ActuatorNode, LosingTheConnectionDuringRfStopsItForGood) {
  Fixture f;
  const OpenCommand open = f.command("cmd-1");
  f.deliver(open);
  f.advance(100);
  f.client.disconnect();
  f.node->poll();
  EXPECT_EQ(f.rf.cut_short, 1);
  EXPECT_FALSE(f.rf.output_high());
  EXPECT_EQ(f.node->state(), ActuatorState::Idle);
  f.client.connect();
  f.node->poll();
  f.advance(1000);
  EXPECT_TRUE(f.results().empty()) << "no late result for the interrupted command";
  const std::vector<Json> aborted = f.diagnostics("rf_aborted");
  ASSERT_EQ(aborted.size(), 1u);
  EXPECT_EQ(json_string(*json_member(aborted[0], "level")), "warning");
  EXPECT_EQ(to_compact_json(*json_member(aborted[0], "details")), R"({"cmd_id":"cmd-1"})");
  EXPECT_EQ(f.states().back(), "idle");
  f.deliver(open);
  EXPECT_EQ(f.last_result(), "rejected/duplicate/cmd-1");
  EXPECT_EQ(f.rf.schedules.size(), 1u);
  EXPECT_EQ(f.diagnostics("rf_aborted").size(), 1u);
  EXPECT_EQ(f.diagnostics("boot").size(), 1u);
}

TEST(ActuatorNode, ALossAndReconnectionBetweenTwoPollsIsNoticed) {
  Fixture f;
  f.deliver(f.command("cmd-1"));
  f.client.disconnect();
  f.client.connect();
  f.advance(10);
  EXPECT_EQ(f.rf.cut_short, 1);
  EXPECT_EQ(f.diagnostics("rf_aborted").size(), 1u);

  // The sequence ended by itself, but on the old connection: no result.
  Fixture g;
  g.deliver(g.command("cmd-1"));
  g.client.disconnect();
  g.client.connect();
  g.advance(400);
  EXPECT_EQ(g.rf.cut_short, 0);
  EXPECT_TRUE(g.results().empty());
  EXPECT_TRUE(g.diagnostics("rf_aborted").empty()) << "it was not stopped";
  EXPECT_EQ(g.states().back(), "idle");
}

TEST(ActuatorNode, ACommandConsumedAsTheConnectionEndsNeverStarts) {
  // Cuts the connection at the first clock reading after the ID was consumed:
  // the one immediately before RF would start.
  struct CuttingClock final : WallClock {
    std::optional<std::int64_t> now_utc_ms() override {
      if (node != nullptr && !cut && node->consumed_ids().contains("cmd-1")) {
        cut = true;
        client->disconnect();
      }
      return kNow;
    }
    ActuatorNode* node = nullptr;
    FakeMqttClient* client = nullptr;
    bool cut = false;
  };
  Fixture f;
  CuttingClock wall;
  DiagnosticPublisher diagnostics(f.client, wall, f.monotonic, "main", "actuator-main");
  ActuatorNode node(f.client, wall, f.monotonic, f.rf, diagnostics, f.config, "main");
  wall.client = &f.client;
  wall.node = &node;
  node.poll();
  const std::string payload = *serialize_open_command(f.command("cmd-1"));
  f.client.push(kCommandTopic, payload);
  node.poll();
  EXPECT_TRUE(wall.cut);
  EXPECT_TRUE(f.rf.schedules.empty());
  f.client.connect();
  f.client.push(kCommandTopic, payload, false, /*dup=*/true);
  node.poll();
  EXPECT_TRUE(f.rf.schedules.empty());
  EXPECT_EQ(f.results(), States{"rejected/duplicate/cmd-1"});
  EXPECT_TRUE(f.diagnostics("rf_aborted").empty()) << "RF had not started";
}

TEST(ActuatorNode, AHardwareFaultLatchesUntilRestart) {
  Fixture f;
  f.deliver(f.command("cmd-1"));
  f.advance(50);
  f.rf.fault = true;
  f.advance(1);
  EXPECT_EQ(f.last_result(), "fault/hardware_fault/cmd-1");
  EXPECT_EQ(f.states(), (States{"idle", "transmitting", "fault"}));
  EXPECT_FALSE(f.rf.output_high());
  f.rf.fault = false;  // the peripheral looks fine again: still latched
  f.deliver(f.command("cmd-2"));
  EXPECT_EQ(f.last_result(), "fault/hardware_fault/cmd-2");
  f.advance(1000);
  EXPECT_EQ(f.rf.schedules.size(), 1u);
  EXPECT_EQ(f.states().back(), "fault");
  EXPECT_EQ(f.diagnostics("hardware_fault").size(), 1u);
  f.boot();
  f.monotonic.now = 60000;
  f.node->poll();
  EXPECT_EQ(f.states().back(), "idle");
}

TEST(ActuatorNode, AFailedStartOrUnusableSettingsAreAFault) {
  Fixture f;
  f.rf.fail_start = true;
  f.deliver(f.command("cmd-1"));
  EXPECT_EQ(f.last_result(), "fault/hardware_fault/cmd-1");
  EXPECT_EQ(f.states(), (States{"idle", "fault"}));

  ActuatorConfig config = rf_config();
  config.one_low_us = 1;
  Fixture g(config);
  EXPECT_EQ(g.states(), States{"fault"});
  g.deliver(g.command("cmd-1"));
  EXPECT_TRUE(g.rf.schedules.empty());
}

TEST(ActuatorNode, WithoutAClockNothingIsTransmittedOrTimestamped) {
  Fixture f;
  f.boot();
  f.wall.now.reset();
  f.client.published.clear();
  f.node->poll();
  EXPECT_EQ(f.client.published_on(kStateTopic),
            std::vector<std::string>{message_fixture("actuator-state/well-formed/not-ready-without-clock")});
  OpenCommand open = open_command_for_event(KeypadEvent{"cmd-1", kNow, "k", "1882"}, "v");
  f.deliver(open);
  EXPECT_TRUE(f.results().empty()) << "suppressed rather than given an invented time";
  EXPECT_EQ(f.node->counters().rejected, 1u);
  EXPECT_FALSE(f.node->consumed_ids().contains("cmd-1"));

  // The clock becomes valid after 10 s of uptime. The boot time counts from the
  // real boot, and no extra waiting time applies.
  f.monotonic.now = 10000;
  f.wall.now = kNow + 100;
  f.node->poll();
  EXPECT_EQ(f.states().back(), "idle");
  f.deliver(open);
  EXPECT_EQ(f.rf.schedules.size(), 1u);
}

TEST(ActuatorNode, ARestartForgetsIdsButRejectsCommandsFromBefore) {
  Fixture f;
  const OpenCommand open = f.command("cmd-1", 0);
  f.deliver(open);
  f.advance(100);
  // Power cycle in the middle of the sequence.
  f.client.disconnect();
  f.boot();
  EXPECT_FALSE(f.rf.output_high());
  EXPECT_EQ(f.node->consumed_ids().size(), 0u);
  f.client.connect();
  f.advance(1500);
  EXPECT_EQ(f.rf.schedules.size(), 1u) << "nothing is resumed";
  f.deliver(open);  // still unexpired
  EXPECT_EQ(f.last_result(), "rejected/issued_before_boot/cmd-1");
  f.advance(10000);
  f.deliver(open);  // and after expiry
  EXPECT_EQ(f.last_result(), "rejected/issued_before_boot/cmd-1");
  EXPECT_TRUE(f.diagnostics("rf_aborted").empty()) << "the restart is the boot record";
  EXPECT_EQ(f.diagnostics("boot").size(), 2u);
  f.deliver(f.command("cmd-2", 0));
  EXPECT_EQ(f.rf.schedules.size(), 2u);
}

TEST(ActuatorNode, StateIsPublishedOnEveryConnectAndRetriedWhenRefused) {
  Fixture f;
  f.client.disconnect();
  f.node->poll();
  f.client.connect();
  f.client.publish_result = PublishResult::TransportRefused;
  f.node->poll();
  EXPECT_EQ(f.states().size(), 1u);
  f.client.publish_result = PublishResult::Accepted;
  f.node->poll();
  f.node->poll();
  EXPECT_EQ(f.states(), (States{"idle", "idle"}));
}

}  // namespace

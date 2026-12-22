// From a key press to a simulated RF sequence through a real broker
// (IMPLEMENTATION-PLAN M3): the Validator, Code Manager and Logger services, and
// virtual keypads and actuators that run the firmware's portable logic. Only
// synthetic test codes; nothing here can transmit.
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "opengate/code_manager.h"
#include "opengate/gate_messages.h"
#include "opengate/json.h"
#include "opengate/topics.h"
#include "probe_client.h"
#include "running_services.h"
#include "service_program.h"
#include "tcp_proxy.h"
#include "temp_dir.h"
#include "virtual_nodes.h"

namespace {

using namespace opengate;
using namespace opengate::testing;

std::string text(const Json& object, const char* name) {
  const Json* value = json_member(object, name);
  return value != nullptr ? json_string(*value).value_or("(not a string)") : "(missing)";
}

class GatePath : public ::testing::Test {
 protected:
  void SetUp() override {
    area_ = unique_area();
    root_ = area_topic_root(area_);
    watcher_ = probe("watcher");
    ASSERT_TRUE(watcher_->subscribe(root_ + "/keypad/#"));
    ASSERT_TRUE(watcher_->subscribe(root_ + "/actuator/#"));
    ASSERT_TRUE(watcher_->subscribe(root_ + "/audit/#"));
    ASSERT_TRUE(watcher_->subscribe(root_ + "/log/#"));
  }
  void TearDown() override {
    loops_.clear();
    keypads_.clear();
    actuator_.reset();
    validator_.reset();
    manager_.reset();
    logger_.reset();
  }

  std::uint16_t port() const { return shared_broker().port(); }
  std::unique_ptr<ProbeClient> probe(const std::string& name) {
    auto client = std::make_unique<ProbeClient>(area_ + "-" + name, port(),
                                                shared_broker().username(),
                                                shared_broker().password());
    EXPECT_EQ(client->connect(), 0);
    return client;
  }

  // Installs the stub codes before the Validator starts, so that no Code
  // Manager is needed.
  void preload_stub_codes() {
    posix::FileBlockStore store(dir_.file("data"));
    ASSERT_EQ(store.open(area_, "validator-main"), posix::FileBlockStore::OpenResult::Ok);
    ASSERT_TRUE(store.store(0, make_stub_block0()));
  }
  RunningValidator& start_validator(std::uint16_t broker_port = 0) {
    validator_ = std::make_unique<RunningValidator>(
        validator_config(area_, "validator-main", broker_port != 0 ? broker_port : port(),
                         dir_.file("data")),
        dir_.file("console-validator.txt"));
    RunningValidator* running = validator_.get();
    loops_["validator"] = [running] { running->poll(); };
    return *validator_;
  }
  VirtualKeypad& start_keypad(const std::string& node_id = "keypad-main",
                              std::uint16_t broker_port = 0, const std::string& area = "") {
    keypads_.push_back(std::make_unique<VirtualKeypad>(factory_, area.empty() ? area_ : area,
                                                       node_id,
                                                       broker_port != 0 ? broker_port : port()));
    VirtualKeypad* keypad = keypads_.back().get();
    loops_["keypad-" + std::to_string(keypads_.size())] = [keypad] { keypad->node.poll(); };
    return *keypad;
  }
  VirtualActuator& start_actuator(std::uint16_t broker_port = 0, std::uint64_t uptime_ms = 60000,
                                  std::size_t queue_capacity = 16) {
    loops_.erase("actuator");
    actuator_.reset();
    actuator_ = std::make_unique<VirtualActuator>(
        factory_, area_, broker_port != 0 ? broker_port : port(), uptime_ms, queue_capacity);
    VirtualActuator* actuator = actuator_.get();
    loops_["actuator"] = [actuator] { actuator->node->poll(); };
    return *actuator_;
  }
  RunningLogger& start_logger(const std::string& file) {
    NodeConfig config = logger_config(area_, port(), file);
    logger_ = std::make_unique<RunningLogger>(config, dir_.file("console-logger.txt"));
    RunningLogger* running = logger_.get();
    loops_["logger"] = [running] { running->service.poll(); };
    return *logger_;
  }

  // Turns every running node's main loop until `done`.
  bool run_until(const std::function<bool()>& done, int timeout_ms = 10000) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (true) {
      for (const auto& [name, loop] : loops_) {
        loop();
      }
      if (done()) {
        return true;
      }
      if (std::chrono::steady_clock::now() >= deadline) {
        return false;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  }
  void run_for(int duration_ms) {
    run_until([] { return false; }, duration_ms);
  }
  bool run_until_ready() {
    return run_until([&] {
      bool ready = (!validator_ || validator_->client.status().subscriptions_active) &&
                   (!actuator_ || actuator_->ready()) &&
                   (!logger_ || logger_->client.status().subscriptions_active);
      for (const auto& keypad : keypads_) {
        ready = ready && keypad->ready();
      }
      return ready;
    });
  }

  // Messages the watcher saw on "<root>/<suffix>", oldest first.
  std::vector<ProbeMessage> seen(const std::string& suffix) {
    return watcher_->messages_on(root_ + "/" + suffix);
  }
  std::vector<Json> objects(const std::string& suffix, bool retain = false) {
    std::vector<Json> out;
    for (const ProbeMessage& message : seen(suffix)) {
      EXPECT_EQ(message.qos, 1) << suffix;
      EXPECT_EQ(message.retain, retain) << suffix;
      const JsonParseResult parsed = parse_json(message.payload);
      EXPECT_TRUE(parsed.ok() && parsed.value.is_object()) << message.payload;
      out.push_back(parsed.value);
    }
    return out;
  }
  std::vector<std::string> results() {  // "status/reason"
    std::vector<std::string> out;
    for (const Json& result : objects("actuator/result")) {
      out.push_back(text(result, "status") + "/" + text(result, "reason"));
    }
    return out;
  }
  std::vector<std::string> states() {  // published live, so without the retain flag
    std::vector<std::string> out;
    for (const Json& state : objects("actuator/state")) {
      out.push_back(text(state, "state"));
    }
    return out;
  }
  std::size_t diagnostics(const std::string& node_id, const std::string& event) {
    std::size_t count = 0;
    for (const Json& record : objects("log/" + node_id)) {
      count += text(record, "event") == event ? 1u : 0u;
    }
    return count;
  }

  std::string command(const std::string& id, std::int64_t age_ms = 0,
                      const std::string& producer = "test-producer") {
    const std::int64_t issued = *posix::SystemWallClock().now_utc_ms() - age_ms;
    return serialize_open_command(OpenCommand{id, issued, issued + 5000, id, producer, "test"})
        .value_or("");
  }
  std::string command_topic() const { return open_command_topic(area_); }

  void expect_no_code_anywhere_but_the_event() {
    for (const ProbeMessage& message : watcher_->messages()) {
      if (message.topic != keypad_event_topic(area_)) {
        EXPECT_EQ(message.payload.find("\"code\""), std::string::npos) << message.topic;
      }
    }
  }

  HarnessFactory factory_ = &make_mosquitto_harness;
  TempDir dir_;
  std::string area_;
  std::string root_;
  std::unique_ptr<ProbeClient> watcher_;
  std::map<std::string, std::function<void()>> loops_;
  std::unique_ptr<RunningValidator> validator_;
  std::unique_ptr<RunningManager> manager_;
  std::unique_ptr<RunningLogger> logger_;
  std::unique_ptr<VirtualActuator> actuator_;
  std::vector<std::unique_ptr<VirtualKeypad>> keypads_;
};

// --- the whole path, with the virtual nodes on either MQTT library -----------

struct Adapter {
  const char* name;
  HarnessFactory factory;
};
class GatePathOnAdapter : public GatePath, public ::testing::WithParamInterface<Adapter> {
 protected:
  void SetUp() override {
    factory_ = GetParam().factory;
    GatePath::SetUp();
  }
};

TEST_P(GatePathOnAdapter, SyntheticCodesOpenAndWrongCodesDoNot) {
  const std::string log_file = dir_.file("main.jsonl");
  start_logger(log_file);
  ASSERT_TRUE(run_until_ready()) << "listening before the other nodes start";
  // The codes arrive through the Code Manager, as in a deployment.
  manager_ = std::make_unique<RunningManager>(
      base_config(Role::CodeManager, area_, "code-manager-main", port()),
      dir_.file("console-manager.txt"));
  loops_["manager"] = [this] { manager_->poll(); };
  RunningValidator& validator = start_validator();
  VirtualActuator& actuator = start_actuator();
  VirtualKeypad& keypad = start_keypad();
  ASSERT_TRUE(run_until_ready());
  ASSERT_TRUE(run_until([&] { return validator.service->counters().blocks_installed == 1; }));

  // A four-digit code with `#`.
  keypad.type("1882#");
  ASSERT_EQ(keypad.node.state(), KeypadState::AwaitingFeedback);
  ASSERT_TRUE(run_until([&] { return keypad.node.state() == KeypadState::ShowResult; }));
  EXPECT_EQ(keypad.node.backlight_pattern(), BacklightPattern::Accepted);
  ASSERT_TRUE(run_until([&] { return results().size() == 1; }));
  EXPECT_EQ(results()[0], "completed/completed");
  EXPECT_EQ(actuator.rf.schedules.size(), 1u);
  EXPECT_EQ(actuator.rf.schedules[0].total_us, 330000u);

  // IDs and times of the event go through the whole chain unchanged.
  const KeypadEventParseResult event = parse_keypad_event(seen("keypad/event").at(0).payload);
  ASSERT_TRUE(event.ok);
  const OpenCommandParseResult open = parse_open_command(seen("actuator/cmd/open").at(0).payload);
  ASSERT_TRUE(open.ok);
  EXPECT_EQ(open.command.cmd_id, event.event.event_id);
  EXPECT_EQ(open.command.source_event_id, event.event.event_id);
  EXPECT_EQ(open.command.issued_at, event.event.timestamp);
  EXPECT_EQ(open.command.expires_at, event.event.timestamp + 5000);
  EXPECT_EQ(open.command.validator_id, "validator-main");
  EXPECT_EQ(text(objects("actuator/result")[0], "cmd_id"), event.event.event_id);
  const Json audit = objects("audit/keycode").at(0);
  EXPECT_EQ(text(audit, "event_id"), event.event.event_id);
  EXPECT_EQ(text(audit, "decision"), "accepted");
  EXPECT_EQ(json_int(*json_member(audit, "entry_meta")), 1);

  // A six-digit code with the habitual `#` after it.
  keypad.clock.skip(2500);
  run_for(20);
  ASSERT_EQ(keypad.node.state(), KeypadState::Idle);
  keypad.type("111222#");
  ASSERT_TRUE(run_until([&] { return results().size() == 2; }));
  EXPECT_EQ(keypad.node.backlight_pattern(), BacklightPattern::Accepted);
  EXPECT_EQ(actuator.rf.schedules.size(), 2u);

  // Wrong codes, among them the right digits with a leading zero.
  std::size_t rejected = 0;
  for (const char* keys : {"1883#", "01882#", "001882"}) {
    keypad.clock.skip(2500);
    run_for(20);
    keypad.type(keys);
    ++rejected;
    ASSERT_TRUE(run_until([&] { return keypad.node.counters().rejected == rejected; })) << keys;
    EXPECT_EQ(keypad.node.backlight_pattern(), BacklightPattern::Rejected) << keys;
  }
  // Entries the keypad refuses by itself never leave it.
  for (const char* keys : {"188#", "#"}) {
    keypad.clock.skip(2500);
    run_for(20);
    keypad.type(keys);
    EXPECT_EQ(keypad.node.backlight_pattern(), BacklightPattern::Rejected) << keys;
  }
  keypad.clock.skip(2500);
  run_for(20);
  keypad.press_mask(static_cast<KeyMask>(mask_of('1') | mask_of('2')));
  EXPECT_EQ(keypad.node.backlight_pattern(), BacklightPattern::Rejected);
  run_for(400);
  EXPECT_EQ(seen("keypad/event").size(), 5u);
  EXPECT_EQ(objects("audit/keycode").size(), 5u);
  EXPECT_EQ(seen("actuator/cmd/open").size(), 2u);
  EXPECT_EQ(actuator.rf.schedules.size(), 2u) << "no RF for a rejected attempt";
  EXPECT_EQ(states(), (std::vector<std::string>{"idle", "transmitting", "idle", "transmitting",
                                                "idle"}));
  expect_no_code_anywhere_but_the_event();

  // The log: every decision, command and result with the site, and no code.
  const auto records = [&](const char* member) {
    std::size_t count = 0;
    for (const std::string& line : read_lines(log_file)) {
      const Json record = parse_json(line).value;
      EXPECT_EQ(text(record, "site"), "hoa-demo") << line;
      EXPECT_EQ(json_member(record, "code"), nullptr) << line;
      count += json_member(record, member) != nullptr ? 1u : 0u;
    }
    return count;
  };
  ASSERT_TRUE(run_until([&] { return records("decision") == 5; }));
  EXPECT_EQ(records("issued_at"), 2u);
  EXPECT_EQ(records("status"), 2u);
  EXPECT_EQ(records("event"), 4u) << "one boot record of each publishing node";
}

const Adapter kAdapters[] = {
    {"Mosquitto", &make_mosquitto_harness},
#if OPENGATE_HAVE_ESPMQTTCLIENT
    {"EspMqttClient", &make_esp_mqtt_harness},
#endif
};

std::string adapter_name(const ::testing::TestParamInfo<Adapter>& param) {
  return param.param.name;
}

INSTANTIATE_TEST_SUITE_P(Nodes, GatePathOnAdapter, ::testing::ValuesIn(kAdapters), adapter_name);

// --- several nodes -----------------------------------------------------------

TEST_F(GatePath, OnlyTheOriginatingKeypadShowsTheAnswer) {
  preload_stub_codes();
  start_validator();
  VirtualKeypad& first = start_keypad("keypad-a");
  VirtualKeypad& second = start_keypad("keypad-b");
  ASSERT_TRUE(run_until_ready());
  first.type("1882#");
  second.type("1883#");
  ASSERT_TRUE(run_until([&] {
    return first.node.counters().accepted + first.node.counters().rejected == 1 &&
           second.node.counters().accepted + second.node.counters().rejected == 1 &&
           first.node.counters().feedback_ignored + second.node.counters().feedback_ignored == 2;
  }));
  EXPECT_EQ(first.node.backlight_pattern(), BacklightPattern::Accepted);
  EXPECT_EQ(second.node.backlight_pattern(), BacklightPattern::Rejected);
}

TEST_F(GatePath, AreasAreIsolated) {
  preload_stub_codes();
  start_validator();
  VirtualActuator& actuator = start_actuator();
  VirtualKeypad& foreign = start_keypad("keypad-main", 0, unique_area());
  ASSERT_TRUE(run_until_ready());
  foreign.type("1882#");
  run_for(500);
  EXPECT_EQ(validator_->service->decision_counters().accepted, 0u);
  EXPECT_TRUE(actuator.rf.schedules.empty());
  foreign.clock.skip(2000);
  run_for(20);
  EXPECT_EQ(foreign.node.backlight_pattern(), BacklightPattern::Rejected);
  EXPECT_TRUE(seen("keypad/event").empty());
}

// --- replay, freshness and reconnects ----------------------------------------

TEST_F(GatePath, RepeatedDeliveriesOpenOnce) {
  preload_stub_codes();
  start_validator();
  VirtualActuator& actuator = start_actuator();
  VirtualKeypad& keypad = start_keypad();
  ASSERT_TRUE(run_until_ready());
  keypad.type("1882#");
  ASSERT_TRUE(run_until([&] { return results().size() == 1; }));

  // The event again, as a QoS 1 redelivery would bring it, and the command.
  auto replayer = probe("replayer");
  const std::string event = seen("keypad/event").at(0).payload;
  ASSERT_TRUE(replayer->publish(keypad_event_topic(area_), event));
  ASSERT_TRUE(replayer->publish(command_topic(), seen("actuator/cmd/open").at(0).payload));
  ASSERT_TRUE(run_until([&] { return results().size() == 3; }));
  EXPECT_EQ(results()[1], "rejected/duplicate");
  EXPECT_EQ(results()[2], "rejected/duplicate");
  const std::vector<ProbeMessage> commands = seen("actuator/cmd/open");
  ASSERT_EQ(commands.size(), 3u);
  EXPECT_EQ(commands[1].payload, commands[0].payload) << "same ID, same times";
  EXPECT_EQ(actuator.rf.schedules.size(), 1u);
  EXPECT_EQ(keypad.node.counters().accepted, 1u) << "no second animation";
}

TEST_F(GatePath, RetainedLeftoversAreNeverActedOn) {
  auto legacy = probe("legacy");
  const std::int64_t now = *posix::SystemWallClock().now_utc_ms();
  ASSERT_TRUE(legacy->publish(command_topic(), command("legacy"), 1, /*retain=*/true));
  ASSERT_TRUE(legacy->publish(
      keypad_event_topic(area_),
      *serialize_keypad_event(KeypadEvent{"legacy-event", now, "keypad-main", "1882"}), 1, true));
  preload_stub_codes();
  RunningValidator& validator = start_validator();
  VirtualActuator& actuator = start_actuator();
  ASSERT_TRUE(run_until([&] {
    return validator.service->decision_counters().retained_discarded == 1 && !results().empty();
  }));
  run_for(200);
  EXPECT_EQ(results(), std::vector<std::string>{"rejected/retained"});
  EXPECT_TRUE(actuator.rf.schedules.empty());
  EXPECT_TRUE(seen("keypad/feedback").empty());
  EXPECT_TRUE(seen("audit/keycode").empty());
  // Remove them from the shared broker.
  ASSERT_TRUE(legacy->publish(command_topic(), "", 1, true));
  ASSERT_TRUE(legacy->publish(keypad_event_topic(area_), "", 1, true));
}

TEST_F(GatePath, StaleMalformedAndBusyCommandsFromAnyProducer) {
  VirtualActuator& actuator = start_actuator();
  ASSERT_TRUE(run_until_ready());
  auto producer = probe("producer");
  ASSERT_TRUE(producer->publish(command_topic(), command("old", 5000)));
  ASSERT_TRUE(producer->publish(command_topic(), "{}"));
  ASSERT_TRUE(producer->publish(command_topic(), command("one", 0, "front-desk")));
  ASSERT_TRUE(run_until([&] { return actuator.rf.schedules.size() == 1; }));
  ASSERT_TRUE(producer->publish(command_topic(), command("two", 0, "intercom")));
  ASSERT_TRUE(run_until([&] { return results().size() == 4; }));
  EXPECT_EQ(results(), (std::vector<std::string>{"rejected/expired", "rejected/malformed",
                                                 "rejected/busy", "completed/completed"}));
  ASSERT_TRUE(producer->publish(command_topic(), command("three", 0, "intercom")));
  ASSERT_TRUE(run_until([&] { return results().size() == 5; }));
  EXPECT_EQ(results().back(), "completed/completed");
  EXPECT_EQ(actuator.rf.schedules.size(), 2u);
}

TEST_F(GatePath, LosingTheConnectionDuringRfStopsItAndReportsOnce) {
  TcpProxy proxy(port());
  VirtualActuator& actuator = start_actuator(proxy.port());
  ASSERT_TRUE(run_until_ready());
  auto producer = probe("producer");
  const std::string first = command("one");
  ASSERT_TRUE(producer->publish(command_topic(), first));
  ASSERT_TRUE(run_until([&] { return actuator.rf.schedules.size() == 1; }));
  proxy.drop_connections();
  ASSERT_TRUE(run_until([&] { return actuator.node->counters().aborted == 1; }));
  EXPECT_EQ(actuator.rf.cut_short, 1);
  EXPECT_FALSE(actuator.rf.output_high());

  ASSERT_TRUE(run_until([&] { return actuator.ready(); }));
  ASSERT_TRUE(run_until([&] { return diagnostics("actuator-main", "rf_aborted") == 1; }));
  run_for(500);
  EXPECT_TRUE(results().empty()) << "the interrupted outcome is not published later";
  ASSERT_TRUE(producer->publish(command_topic(), first));
  ASSERT_TRUE(producer->publish(command_topic(), command("two")));
  ASSERT_TRUE(run_until([&] { return results().size() == 2; }));
  EXPECT_EQ(results(), (std::vector<std::string>{"rejected/duplicate", "completed/completed"}));
  EXPECT_EQ(actuator.rf.schedules.size(), 2u);
  EXPECT_EQ(diagnostics("actuator-main", "rf_aborted"), 1u);
  EXPECT_EQ(diagnostics("actuator-main", "boot"), 1u);
}

TEST_F(GatePath, ALossIsSeenThroughAFullQueueAndOldCommandsAreDropped) {
  TcpProxy proxy(port());
  VirtualActuator& actuator = start_actuator(proxy.port(), 60000, /*queue_capacity=*/2);
  ASSERT_TRUE(run_until_ready());
  auto producer = probe("producer");
  ASSERT_TRUE(producer->publish(command_topic(), command("one")));
  ASSERT_TRUE(run_until([&] { return actuator.rf.schedules.size() == 1; }));

  // The main loop stands still while commands arrive and the connection ends.
  for (int i = 0; i < 6; ++i) {
    ASSERT_TRUE(producer->publish(command_topic(), command("flood-" + std::to_string(i))));
  }
  ASSERT_TRUE(wait_until([&] {
    return actuator.mqtt.client->counters().dropped_queue_full == 4;
  }));
  proxy.drop_connections();
  ASSERT_TRUE(wait_until([&] { return actuator.mqtt.client->status().losses == 1; }));
  ASSERT_TRUE(run_until([&] { return actuator.node->counters().aborted == 1; }));
  ASSERT_TRUE(run_until([&] { return actuator.ready(); }));
  run_for(500);
  EXPECT_EQ(actuator.rf.schedules.size(), 1u) << "nothing from the old connection is executed";
  EXPECT_TRUE(results().empty());
}

TEST_F(GatePath, UnacknowledgedMessagesAreNotSentOnTheNextConnection) {
  preload_stub_codes();
  TcpProxy keypad_proxy(port());
  TcpProxy validator_proxy(port());
  start_validator(validator_proxy.port());
  VirtualActuator& actuator = start_actuator();
  VirtualKeypad& keypad = start_keypad("keypad-main", keypad_proxy.port());
  ASSERT_TRUE(run_until_ready());

  // The keypad's event never reaches the broker.
  keypad_proxy.set_swallow_client_bytes(true);
  keypad.type("1882#");
  ASSERT_EQ(keypad.node.state(), KeypadState::AwaitingFeedback);
  run_for(100);
  keypad_proxy.drop_connections();
  ASSERT_TRUE(run_until([&] { return keypad.node.state() == KeypadState::ShowResult; }));
  EXPECT_EQ(keypad.node.backlight_pattern(), BacklightPattern::Rejected);
  // While disconnected an entry is refused, not kept.
  keypad_proxy.set_refuse_connections(true);
  keypad.clock.skip(1000);
  run_for(50);
  keypad.type("1882#");
  EXPECT_EQ(keypad.node.counters().submissions_refused, 1u);
  keypad_proxy.set_swallow_client_bytes(false);
  keypad_proxy.set_refuse_connections(false);
  ASSERT_TRUE(run_until([&] { return keypad.ready(); }));
  run_for(700);
  EXPECT_TRUE(seen("keypad/event").empty());

  // The Validator's feedback, command and audit record never reach it.
  validator_proxy.set_swallow_client_bytes(true);
  keypad.type("1882#");
  ASSERT_TRUE(run_until(
      [&] { return validator_->service->decision_counters().commands_published == 1; }));
  run_for(100);
  validator_proxy.drop_connections();
  validator_proxy.set_swallow_client_bytes(false);
  ASSERT_TRUE(run_until([&] { return validator_->client.status().generation == 2; }));
  ASSERT_TRUE(run_until_ready());
  run_for(700);
  EXPECT_TRUE(seen("keypad/feedback").empty());
  EXPECT_TRUE(seen("actuator/cmd/open").empty());
  EXPECT_TRUE(seen("audit/keycode").empty());
  EXPECT_TRUE(actuator.rf.schedules.empty());

  // A new entry works.
  keypad.clock.skip(2000);
  run_for(50);
  keypad.clock.skip(600);
  run_for(50);
  ASSERT_EQ(keypad.node.state(), KeypadState::Idle);
  keypad.type("1882#");
  ASSERT_TRUE(run_until([&] { return results().size() == 1; }));
  EXPECT_EQ(actuator.rf.schedules.size(), 1u);
}

TEST_F(GatePath, ARestartedActuatorRefusesWhatWasIssuedBefore) {
  start_actuator();
  ASSERT_TRUE(run_until_ready());
  auto producer = probe("producer");
  const std::string first = command("one");
  ASSERT_TRUE(producer->publish(command_topic(), first));
  ASSERT_TRUE(run_until([&] { return actuator_->rf.schedules.size() == 1; }));

  // Restarted in the middle of the sequence, with an empty ID store.
  VirtualActuator& restarted = start_actuator(0, /*uptime_ms=*/0);
  ASSERT_TRUE(run_until_ready());
  EXPECT_EQ(restarted.node->consumed_ids().size(), 0u);
  ASSERT_TRUE(producer->publish(command_topic(), first));
  ASSERT_TRUE(run_until([&] { return results().size() == 1; }));
  EXPECT_EQ(results()[0], "rejected/issued_before_boot");
  run_for(1100);
  EXPECT_TRUE(restarted.rf.schedules.empty()) << "nothing is resumed";
  ASSERT_TRUE(producer->publish(command_topic(), command("two")));
  ASSERT_TRUE(run_until([&] { return results().size() == 2; }));
  EXPECT_EQ(results()[1], "completed/completed");
  EXPECT_EQ(diagnostics("actuator-main", "boot"), 2u);
}

TEST_F(GatePath, AnActuatorWithoutAClockWaitsForIt) {
  VirtualActuator& actuator = start_actuator();
  actuator.wall.valid = false;
  ASSERT_TRUE(run_until_ready());
  auto producer = probe("producer");
  ASSERT_TRUE(producer->publish(command_topic(), command("one")));
  ASSERT_TRUE(run_until([&] { return actuator.node->counters().rejected == 1; }));
  ASSERT_TRUE(run_until([&] { return !states().empty(); }));
  EXPECT_EQ(states(), std::vector<std::string>{"not_ready"});
  run_for(100);
  EXPECT_TRUE(results().empty());
  actuator.wall.valid = true;
  ASSERT_TRUE(run_until([&] { return states().size() == 2; }));
  EXPECT_EQ(states().back(), "idle");
  ASSERT_TRUE(producer->publish(command_topic(), command("two")));
  ASSERT_TRUE(run_until([&] { return results().size() == 1; }));
  EXPECT_EQ(results()[0], "completed/completed");
}

TEST_F(GatePath, AKeypadClockMayBeOneSecondAheadButNotMore) {
  preload_stub_codes();
  start_validator();
  VirtualActuator& actuator = start_actuator();
  VirtualKeypad& keypad = start_keypad();
  ASSERT_TRUE(run_until_ready());
  keypad.wall.offset_ms = 700;
  keypad.type("1882#");
  ASSERT_TRUE(run_until([&] { return results().size() == 1; }));
  EXPECT_EQ(keypad.node.counters().accepted, 1u);
  keypad.clock.skip(2500);
  run_for(20);
  keypad.wall.offset_ms = 1900;
  keypad.type("1882#");
  ASSERT_TRUE(run_until([&] {
    return keypad.node.counters().rejected == 1 && seen("audit/keycode").size() == 2;
  }));
  EXPECT_EQ(text(objects("audit/keycode").at(1), "reason"), "stale_event");
  EXPECT_EQ(actuator.rf.schedules.size(), 1u);
}

// --- feedback ----------------------------------------------------------------

TEST_F(GatePath, LateMissingAndForeignFeedback) {
  VirtualKeypad& keypad = start_keypad();  // no Validator: the test answers
  ASSERT_TRUE(run_until_ready());
  auto answerer = probe("answerer");
  const auto answer = [&](const std::string& event_id, const std::string& node_id) {
    const std::int64_t now = *posix::SystemWallClock().now_utc_ms();
    return answerer->publish(
        keypad_feedback_topic(area_),
        *serialize_keypad_feedback(KeypadFeedback{event_id, node_id, true, "keycode_match", now}));
  };
  keypad.type("1882#");
  ASSERT_TRUE(run_until([&] { return seen("keypad/event").size() == 1; }));
  const std::string id = parse_keypad_event(seen("keypad/event")[0].payload).event.event_id;
  ASSERT_TRUE(answer("another-event", "keypad-main"));
  ASSERT_TRUE(answer(id, "keypad-other"));
  ASSERT_TRUE(run_until([&] { return keypad.node.counters().feedback_ignored == 2; }));
  EXPECT_EQ(keypad.node.state(), KeypadState::AwaitingFeedback);

  keypad.clock.skip(2000);
  run_for(20);
  EXPECT_EQ(keypad.node.state(), KeypadState::ShowResult);
  EXPECT_EQ(keypad.node.backlight_pattern(), BacklightPattern::Rejected);
  ASSERT_TRUE(answer(id, "keypad-main"));  // too late
  ASSERT_TRUE(run_until([&] { return keypad.node.counters().feedback_ignored == 3; }));
  EXPECT_EQ(keypad.node.counters().accepted, 0u);
  EXPECT_EQ(seen("keypad/event").size(), 1u) << "a timeout does not submit again";

  // The same answer twice for the next entry: one animation.
  keypad.clock.skip(600);
  run_for(20);
  keypad.type("1882#");
  ASSERT_TRUE(run_until([&] { return seen("keypad/event").size() == 2; }));
  const std::string next = parse_keypad_event(seen("keypad/event")[1].payload).event.event_id;
  EXPECT_NE(next, id);
  ASSERT_TRUE(answer(next, "keypad-main"));
  ASSERT_TRUE(answer(next, "keypad-main"));
  ASSERT_TRUE(run_until([&] { return keypad.node.counters().feedback_ignored == 4; }));
  EXPECT_EQ(keypad.node.counters().accepted, 1u);
}

// --- independence from the Logger, and the real programs ---------------------

TEST_F(GatePath, TheGateWorksWithoutALogger) {
  preload_stub_codes();
  start_validator();
  VirtualActuator& actuator = start_actuator();
  VirtualKeypad& keypad = start_keypad();
  // First with a Logger that cannot write, then with none.
  RunningLogger& logger = start_logger(dir_.file("no-such-directory") + "/main.jsonl");
  ASSERT_TRUE(run_until_ready());
  keypad.type("1882#");
  ASSERT_TRUE(run_until([&] { return results().size() == 1; }));
  ASSERT_TRUE(run_until([&] { return logger.service.counters().write_failures >= 3; }));
  loops_.erase("logger");
  logger_.reset();
  keypad.clock.skip(2500);
  run_for(20);
  keypad.type("1882#");
  ASSERT_TRUE(run_until([&] { return results().size() == 2; }));
  EXPECT_EQ(actuator.rf.schedules.size(), 2u);
}

TEST_F(GatePath, TheRealProgramsOpenForACodeFromAVirtualKeypad) {
  const std::string log_file = dir_.file("main.jsonl");
  const auto program = [&](const char* binary, const std::string& name, const NodeConfig& config) {
    write_text_file(dir_.file(name + ".json"),
                    to_compact_json(node_config_to_json(config, SecretMode::Include)));
    return std::make_unique<ServiceProgram>(binary, dir_.file(name + ".json"),
                                            dir_.file(name + ".txt"));
  };
  auto statuses = probe("statuses");
  ASSERT_TRUE(statuses->subscribe(root_ + "/+/status"));
  ASSERT_TRUE(statuses->subscribe(inventory_filter(area_)));
  auto logger = program(OPENGATE_LOGGER_BINARY, "logger", logger_config(area_, port(), log_file));
  auto validator =
      program(OPENGATE_VALIDATOR_BINARY, "validator",
              validator_config(area_, "validator-main", port(), dir_.file("data")));
  auto manager = program(OPENGATE_CODE_MANAGER_BINARY, "manager",
                         base_config(Role::CodeManager, area_, "code-manager-main", port()));
  VirtualActuator& actuator = start_actuator();
  VirtualKeypad& keypad = start_keypad();
  ASSERT_TRUE(run_until_ready());
  // All five nodes are online and the Validator holds Block 0.
  ASSERT_TRUE(run_until(
      [&] {
        return statuses->messages_on(status_topic(area_, "logger-main")).size() == 1 &&
               read_text_file(dir_.file("validator.txt")).find("installed credential block 0") !=
                   std::string::npos;
      },
      20000));

  keypad.type("1882#");
  ASSERT_TRUE(run_until([&] { return results().size() == 1; }));
  EXPECT_EQ(results()[0], "completed/completed");
  EXPECT_EQ(keypad.node.counters().accepted, 1u);
  keypad.clock.skip(2500);
  run_for(20);
  keypad.type("4711#");
  ASSERT_TRUE(run_until([&] { return keypad.node.counters().rejected == 1; }));
  EXPECT_EQ(actuator.rf.schedules.size(), 1u);

  const auto logged = [&](const std::string& part) {
    return read_text_file(log_file).find(part) != std::string::npos;
  };
  ASSERT_TRUE(run_until([&] {
    return logged(R"("decision":"accepted")") && logged(R"("decision":"rejected")") &&
           logged(R"("status":"completed")");
  }));
  EXPECT_EQ(validator->terminate(), 0);
  EXPECT_EQ(manager->terminate(), 0);
  EXPECT_EQ(logger->terminate(), 0);
  EXPECT_FALSE(logged("\"code\""));
  const std::string service_log = read_text_file(dir_.file("validator.txt"));
  EXPECT_NE(service_log.find("accepted a code from keypad keypad-main"), std::string::npos)
      << service_log;
  EXPECT_NE(service_log.find("codes accepted 1, rejected 1, open commands sent 1"),
            std::string::npos)
      << service_log;
  EXPECT_EQ(service_log.find("1882"), std::string::npos) << service_log;
  EXPECT_EQ(service_log.find("4711"), std::string::npos) << service_log;
  expect_no_code_anywhere_but_the_event();
}

}  // namespace

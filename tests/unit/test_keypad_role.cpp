// The keypad firmware as a whole on simulated switches: typing at the matrix,
// the backlight, and being out of service (REQ-KEYPAD-ESP32, REQ-ESP32-COMMON).
#include <algorithm>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "esp32_node_fixture.h"
#include "opengate/gate_messages.h"
#include "opengate/random_id.h"

namespace {

using namespace opengate;
using namespace opengate::testing;

const char kEventTopic[] = "hoa/gate/main/keypad/event";
const char kFeedbackTopic[] = "hoa/gate/main/keypad/feedback";

struct Fixture : Esp32NodeFixture<SimulatedKeypadRole> {
  void press(KeyMask keys) {
    role->pins.matrix.closed = keys;
    run(50);
    role->pins.matrix.closed = 0;
    run(50);
  }
  void type(const std::string& keys) {
    for (const char key : keys) {
      press(mask_of(key));
    }
  }
  std::vector<KeypadEvent> events() const {
    std::vector<KeypadEvent> out;
    for (const std::string& payload : published(kEventTopic)) {
      out.push_back(parse_keypad_event(payload).event);
    }
    return out;
  }
  void answer(bool yes) {
    KeypadFeedback feedback;
    feedback.event_id = events().back().event_id;
    feedback.node_id = "keypad-main";
    feedback.reason = "test";
    feedback.timestamp = *wall.now;
    feedback.accepted = yes;
    transport->deliver(kFeedbackTopic, *serialize_keypad_feedback(feedback));
  }
  // The light every 10 ms: '-' on, '.' off.
  std::string light(std::uint64_t ms) {
    std::string out;
    for (std::uint64_t t = 0; t < ms; t += 10) {
      step();
      out += role->pins.light ? '-' : '.';
    }
    return out;
  }
};

std::string times(std::size_t n, const std::string& text) {
  std::string out;
  for (std::size_t i = 0; i < n; ++i) {
    out += text;
  }
  return out;
}

TEST(KeypadRole, FromTheSwitchesToTheBrokerAndBackToTheLight) {
  Fixture f;
  f.boot_configured();
  ASSERT_TRUE(f.role->pins.configured);
  EXPECT_EQ(f.role->pins.configured->row_gpios, (std::array<int, 4>{0, 1, 3, 4}));
  EXPECT_EQ(f.role->pins.configured->backlight_gpio, 10);
  f.run_until_ready();
  f.run(200);
  EXPECT_TRUE(f.role->pins.light) << "steady when nothing happens";

  f.type("1882#");
  ASSERT_EQ(f.events().size(), 1u);
  EXPECT_EQ(f.events()[0].code, "1882");
  EXPECT_EQ(f.events()[0].node_id, "keypad-main");
  EXPECT_EQ(f.events()[0].event_id.size(), 32u);
  f.answer(true);
  EXPECT_EQ(f.light(2600), times(5, std::string(25, '.') + std::string(25, '-')) +
                               std::string(10, '-'));

  f.type("1883#");
  ASSERT_EQ(f.events().size(), 2u);
  EXPECT_NE(f.events()[0].event_id, f.events()[1].event_id);
  f.answer(false);
  EXPECT_EQ(f.light(700), times(3, std::string(10, '.') + std::string(10, '-')) +
                              std::string(10, '-'));
  EXPECT_EQ(f.role->pins.matrix.most_rows_driven, 1);
}

TEST(KeypadRole, OneKeyGivesOneShortBlink) {
  Fixture f;
  f.boot_configured();
  f.run_until_ready();
  f.run(200);
  f.role->pins.matrix.closed = mask_of('5');
  const std::string light = f.light(300);
  EXPECT_NE(light.find("-.....-"), std::string::npos) << light;
  EXPECT_EQ(std::count(light.begin(), light.end(), '.'), 5) << "50 ms, also while held";
}

TEST(KeypadRole, WorksThroughANetworkLossButSendsNothingLater) {
  Fixture f;
  f.boot_configured();
  f.run_until_ready();
  const SimulatedRadio::Ap site = *f.radio.find(1);
  f.radio.remove(1);
  f.run(1000);
  f.type("1882#");
  EXPECT_TRUE(f.events().empty());
  f.radio.air.push_back(site);
  f.run(30000);
  ASSERT_TRUE(f.ready());
  EXPECT_TRUE(f.events().empty());
  f.login();
  const Json operation = f.get("/api/overview")["operation"];
  EXPECT_EQ(operation["entries_not_sent"], Json(1)) << to_compact_json(operation);
  EXPECT_EQ(operation["entries_sent"], Json(0));
  EXPECT_EQ(operation["key_presses"], Json(5)) << "every key was read";
  EXPECT_EQ(operation["longest_time_between_key_scans_ms"], Json(8.0));
  EXPECT_EQ(operation["longest_main_loop_pause_ms"], Json(10));
  // Nothing on the page tells which keys were pressed.
  EXPECT_EQ(to_compact_json(f.get("/api/overview")).find("1882"), std::string::npos);
}

TEST(KeypadRole, DarkAndDeafWhileOutOfService) {
  Fixture f;
  f.boot(5000);  // not configured
  f.run(1000);
  EXPECT_FALSE(f.role->pins.configured) << "the pins are not known";
  EXPECT_EQ(f.role->pins.rows_driven, 0);

  Fixture g;
  g.boot_configured();
  g.run_until_ready();
  g.type("18");
  const SimulatedRadio::Ap site = *g.radio.find(1);
  g.radio.remove(1);
  g.run(125000);  // step() checks the pins all the time in recovery
  ASSERT_EQ(g.node->wifi_mode(), WifiMode::Recovery);
  const int rows_driven = g.role->pins.rows_driven;
  g.type("1882#");
  EXPECT_EQ(g.role->pins.rows_driven, rows_driven);
  EXPECT_FALSE(g.role->pins.light);

  g.radio.air.push_back(site);
  g.run(300000);
  ASSERT_TRUE(g.ready());
  EXPECT_TRUE(g.role->pins.light) << "back in service";
  EXPECT_TRUE(g.events().empty());
  g.type("4711#");
  ASSERT_EQ(g.events().size(), 1u);
  EXPECT_EQ(g.events()[0].code, "4711");
}

TEST(KeypadRole, AnUpdateWaitsForTheEntryAndThenTurnsTheKeypadOff) {
  Fixture f;
  f.boot_configured();
  f.run_until_ready();
  f.type("18");
  f.updater.current = FirmwareUpdater::State::Requested;
  f.type("82#");
  EXPECT_TRUE(f.updater.answers.empty()) << "somebody is typing";
  ASSERT_EQ(f.events().size(), 1u);
  f.answer(true);
  f.run(2400);
  EXPECT_TRUE(f.updater.answers.empty()) << "the result is still shown";
  f.run(300);
  EXPECT_EQ(f.updater.answers, std::vector<bool>{true});
  EXPECT_TRUE(f.node->installing());
  f.type("1882#");
  EXPECT_EQ(f.events().size(), 1u);
}

TEST(KeypadRole, ReportsBrokenHardware) {
  Fixture f;
  f.boot_configured();
  f.run_until_ready();
  f.login();
  EXPECT_EQ(f.get("/api/overview")["ready"], Json(true));
  f.role->pins.matrix.closed = mask_of('7');
  f.run(61000);
  const Json overview = f.get("/api/overview");
  EXPECT_EQ(overview["ready"], Json(false));
  EXPECT_NE(to_compact_json(overview["problems"]).find("closed for more than a minute"),
            std::string::npos);
}

struct KeypadWithoutPins final : KeypadBoard, KeypadRole {
  static constexpr Role kRole = Role::Keypad;
  explicit KeypadWithoutPins(MonotonicClock&) : KeypadRole(pins) { pins.fail_begin = true; }
  void expect_out_of_service() const {}
};

TEST(KeypadRole, WithoutItsPinsTheNodeStaysReachable) {
  Esp32NodeFixture<KeypadWithoutPins> f;
  f.boot_configured();
  f.run_until_ready();
  f.login();
  const Json overview = f.get("/api/overview");
  EXPECT_EQ(overview["ready"], Json(false));
  EXPECT_NE(to_compact_json(overview["problems"]).find("could not be set up"), std::string::npos);
  EXPECT_EQ(f.role->pins.rows_driven, 0);
}

TEST(RandomIds, AreHexAndDifferent) {
  CountingRandom random;
  RandomIds ids(random);
  const std::string first = ids.next_id();
  EXPECT_EQ(first.size(), 32u);
  EXPECT_EQ(first.find_first_not_of("0123456789abcdef"), std::string::npos);
  EXPECT_NE(ids.next_id(), first);
}

}  // namespace

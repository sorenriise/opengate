// A whole ESP32 node on simulated hardware for the tests: power it on, let time
// pass, talk to it as a broker and as a browser.
#ifndef OPENGATE_TESTS_ESP32_NODE_FIXTURE_H
#define OPENGATE_TESTS_ESP32_NODE_FIXTURE_H

#include <cstdint>
#include <fstream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "simulated_esp32.h"
#include "simulated_pins.h"

namespace opengate::testing {

inline constexpr std::int64_t kBuildDate = 1798761600000;  // 2027-01-01 00:00 UTC
inline constexpr std::int64_t kNow = kBuildDate + 86400000;
inline constexpr char kAdminPassword[] = "correct horse battery";

// The example configuration with a password and a network that exist here.
inline Json example_config(Role role) {
  std::ifstream in(std::string(OPENGATE_CONFIG_EXAMPLES_DIR) + "/" + role_name(role) + ".json",
                   std::ios::binary);
  std::ostringstream out;
  out << in.rdbuf();
  Json config = parse_json(out.str(), JsonLimits{65536, 16}).value;
  config["web_admin_password"] = kAdminPassword;
  config["wifi_candidates"] = Json::array({Json{{"ssid", "Gate"}, {"password", "gate-password"}}});
  return config;
}

// The firmware's roles with their pins. The hardware must exist before the
// role, so it is a base class.
struct ActuatorPins {
  explicit ActuatorPins(MonotonicClock& clock) : rf(clock) {}
  SimulatedPulses rf;
  struct {
    void run_to(std::uint64_t) {}  // no timer of its own
  } pins;
};
struct SimulatedActuator final : ActuatorPins, ActuatorRole {
  static constexpr Role kRole = Role::Actuator;
  explicit SimulatedActuator(MonotonicClock& clock) : ActuatorPins(clock), ActuatorRole(rf) {}
  void poll() override {
    ++polls;
    ActuatorRole::poll();
  }
  void expect_out_of_service() const {
    EXPECT_FALSE(rf.output_high());
    EXPECT_FALSE(rf.playing());
  }
  int polls = 0;
};

struct KeypadBoard {
  SimulatedKeypad pins;
};
struct SimulatedKeypadRole final : KeypadBoard, KeypadRole {
  static constexpr Role kRole = Role::Keypad;
  explicit SimulatedKeypadRole(MonotonicClock&) : KeypadRole(pins) {}
  void expect_out_of_service() const {
    EXPECT_FALSE(pins.any_row_low());
    EXPECT_FALSE(pins.light);
  }
};

template <typename SimulatedRole>
struct Esp32NodeFixture {
  Esp32NodeFixture() { radio.add("Gate", 1, -60, "gate-password"); }

  // Power on: everything in RAM is new, flash and the surroundings stay.
  void boot(std::optional<std::int64_t> wall_ms = kNow, bool new_firmware = false) {
    node.reset();
    transport = nullptr;
    monotonic.now = 0;
    wall.now = wall_ms;
    role = std::make_unique<SimulatedRole>(monotonic);
    radio.restart();
    radio.attempts.clear();
    network = FakeNetworkServices{};
    updater = FakeUpdater{};
    device = FakeDevice{};
    device.on_trial = new_firmware;
    cookie.clear();
    Esp32Platform platform{monotonic, wall, flash, radio, random, network, updater, device,
                           [this](const MqttConnectOptions&) {
                             auto made = std::make_unique<FakeTransport>();
                             transport = made.get();
                             return made;
                           }};
    node = std::make_unique<Esp32Node>(
        std::move(platform), NodeIdentity{"A1B2C3D4E5F6", "1.2.3", kBuildDate, "power_on"},
        *role);
    node->begin();
  }
  void boot_configured() {
    ConfigStore store(flash, SimulatedRole::kRole);
    store.load();
    const ConfigParseResult parsed =
        parse_node_config(example_config(SimulatedRole::kRole), SimulatedRole::kRole,
                          Platform::Esp32);
    ASSERT_TRUE(parsed.ok());
    ASSERT_EQ(store.commit(*parsed.config), ConfigStore::CommitResult::Saved);
    flash.writes = 0;
    boot();
  }

  void step() {
    monotonic.now += 10;
    if (wall.now) {
      *wall.now += 10;
    }
    role->pins.run_to(monotonic.now);
    node->poll();
    broker();
    if (node->wifi_mode() != WifiMode::Station || node->installing() || node->restarting()) {
      role->expect_out_of_service();
    }
  }
  void run(std::uint64_t ms) {
    for (const std::uint64_t end = monotonic.now + ms; monotonic.now < end;) {
      step();
    }
  }
  // A broker that accepts every connection and subscription.
  void broker() {
    if (transport == nullptr || !broker_up) {
      return;
    }
    if (transport->connects.size() > accepted) {
      accepted = transport->connects.size();
      granted = transport->subscriptions.size();
      transport->sink().on_transport_connected(transport->current_attempt);
    }
    for (; granted < transport->subscriptions.size(); ++granted) {
      transport->sink().on_transport_suback(transport->current_attempt,
                                            static_cast<std::uint16_t>(granted + 1), 1);
    }
  }
  bool ready() { return node->mqtt() != nullptr && node->mqtt()->status().subscriptions_active; }
  void run_until_ready() {
    for (int i = 0; i < 3000 && !ready(); ++i) {
      step();
    }
    ASSERT_TRUE(ready());
  }

  std::vector<std::string> published(const std::string& topic) const {
    std::vector<std::string> out;
    for (const FakeTransport::Publication& publication : transport->publications) {
      if (publication.topic == topic) {
        out.push_back(publication.payload);
      }
    }
    return out;
  }
  std::vector<Json> diagnostics(const std::string& event) const {
    std::vector<Json> out;
    for (const std::string& payload : published(std::string("hoa/gate/main/log/") + role_name(SimulatedRole::kRole) + "-main")) {
      const Json object = parse_json(payload).value;
      if (object["event"] == Json(event)) {
        out.push_back(object);
      }
    }
    return out;
  }

  // A browser on the node's page.
  HttpResponse request(HttpRequest::Method method, const std::string& path,
                       const Json& body = Json::object()) {
    HttpRequest request;
    request.method = method;
    request.path = path;
    request.cookie = cookie;
    request.csrf_token = token;
    request.content_type = "application/json";
    if (method == HttpRequest::Method::Post) {
      request.body = to_compact_json(body);
    }
    HttpResponse response = node->handle_web(request);
    for (const auto& [name, value] : response.headers) {
      if (name == "Set-Cookie") {
        cookie = value.substr(0, value.find(';'));
        token = *json_string(parse_json(response.body).value["token"]);
      }
    }
    return response;
  }
  Json get(const std::string& path) {
    const HttpResponse response = request(HttpRequest::Method::Get, path);
    EXPECT_EQ(response.status, 200) << path << response.body;
    return parse_json(response.body, JsonLimits{65536, 16}).value;
  }
  int post(const std::string& path, const Json& body = Json::object()) {
    return request(HttpRequest::Method::Post, path, body).status;
  }
  void login() { ASSERT_EQ(post("/api/login", Json{{"password", kAdminPassword}}), 200); }
  void type(const std::string& line) {
    for (const char c : line + "\n") {
      node->console_input(c);
    }
  }

  FakeMonotonicClock monotonic;
  FakeWallClock wall;
  SimulatedRadio radio{monotonic};
  MemoryConfigFlash flash;
  CountingRandom random;
  FakeNetworkServices network;
  FakeUpdater updater;
  FakeDevice device;
  FakeTransport* transport = nullptr;
  std::unique_ptr<SimulatedRole> role;
  std::unique_ptr<Esp32Node> node;
  bool broker_up = true;
  std::size_t accepted = 0;
  std::size_t granted = 0;
  std::string cookie;
  std::string token;
};

}  // namespace opengate::testing

#endif  // OPENGATE_TESTS_ESP32_NODE_FIXTURE_H

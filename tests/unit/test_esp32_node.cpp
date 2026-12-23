// A whole ESP32 node on simulated hardware (REQ-ESP32-COMMON): provisioning,
// recovery, clock, firmware update, serial commands and restarts, with the
// real actuator logic as its role. Restarts keep only what flash keeps.
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "opengate/gate_messages.h"
#include "simulated_esp32.h"

namespace {

using namespace opengate;
using namespace opengate::testing;

constexpr std::int64_t kBuildDate = 1798761600000;  // 2027-01-01 00:00 UTC
constexpr std::int64_t kNow = kBuildDate + 86400000;
const char kCommandTopic[] = "hoa/gate/main/actuator/cmd/open";
const char kStatusTopic[] = "hoa/gate/main/actuator-main/status";
const char kLogTopic[] = "hoa/gate/main/log/actuator-main";
const char kAdminPassword[] = "correct horse battery";

Json actuator_config() {
  std::ifstream in(std::string(OPENGATE_CONFIG_EXAMPLES_DIR) + "/actuator.json",
                   std::ios::binary);
  std::ostringstream out;
  out << in.rdbuf();
  Json config = parse_json(out.str(), JsonLimits{65536, 16}).value;
  config["web_admin_password"] = kAdminPassword;
  config["wifi_candidates"] = Json::array({Json{{"ssid", "Gate"}, {"password", "gate-password"}}});
  return config;
}

struct Fixture {
  Fixture() { radio.add("Gate", 1, -60, "gate-password"); }

  // Power on: everything in RAM is new, flash and the surroundings stay.
  void boot(std::optional<std::int64_t> wall_ms = kNow, bool new_firmware = false) {
    node.reset();
    transport = nullptr;
    monotonic.now = 0;
    wall.now = wall_ms;
    role = std::make_unique<SimulatedActuatorRole>(monotonic);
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
    ConfigStore store(flash, Role::Actuator);
    store.load();
    const ConfigParseResult parsed =
        parse_node_config(actuator_config(), Role::Actuator, Platform::Esp32);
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
    node->poll();
    broker();
    if (node->wifi_mode() != WifiMode::Station || node->installing() || node->restarting()) {
      EXPECT_FALSE(role->rf.output_high());
      EXPECT_NE(role->rf.status(), RfStatus::Transmitting);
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

  void deliver_open(const std::string& id, std::int64_t age_ms = 100) {
    const OpenCommand open = open_command_for_event(
        KeypadEvent{id, *wall.now - age_ms, "keypad-main", "1882"}, "validator-main");
    transport->deliver(kCommandTopic, *serialize_open_command(open));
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
    for (const std::string& payload : published(kLogTopic)) {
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
  std::unique_ptr<SimulatedActuatorRole> role;
  std::unique_ptr<Esp32Node> node;
  bool broker_up = true;
  std::size_t accepted = 0;
  std::size_t granted = 0;
  std::string cookie;
  std::string token;
};

// --- provisioning ------------------------------------------------------------

TEST(Esp32Node, FirstBootOffersSetupAndNothingElse) {
  Fixture f;
  f.boot(5000);
  f.run(600000);
  EXPECT_EQ(f.node->wifi_mode(), WifiMode::Setup);
  EXPECT_TRUE(f.radio.ap_on);
  EXPECT_EQ(f.radio.ap_ssid, "OpenGate-A1B2C3D4E5F6");
  EXPECT_EQ(f.radio.ap_password, "12345678");
  EXPECT_TRUE(f.radio.attempts.empty());
  EXPECT_EQ(f.transport, nullptr) << "no MQTT client at all";
  EXPECT_EQ(f.role->polls, 0);
  EXPECT_FALSE(f.updater.enabled);
  EXPECT_EQ(f.flash.writes + f.flash.erases, 0);

  f.get("/api/session");
  const Json overview = f.get("/api/overview");
  EXPECT_EQ(overview["ready"], Json(false));
  EXPECT_EQ(overview["configuration"], Json("empty"));
  EXPECT_EQ(overview["wifi"]["mode"], Json("setup"));
  EXPECT_EQ(overview["problems"][0], Json("This device has not been configured yet."));
}

TEST(Esp32Node, SetupInTheBrowserThenARestartGivesAWorkingNode) {
  Fixture f;
  f.boot(5000);
  f.get("/api/session");  // the page's first request brings the token
  EXPECT_EQ(f.post("/api/scan"), 202);
  f.run(3000);
  EXPECT_EQ(f.get("/api/scan")["networks"][0]["ssid"], Json("Gate"));

  Json wrong = actuator_config();
  wrong["tx_gpio"] = 99;
  EXPECT_EQ(f.post("/api/config", Json{{"config", wrong}}), 422);
  EXPECT_TRUE(f.flash.slots.empty());
  EXPECT_FALSE(f.node->restarting());

  ASSERT_EQ(f.post("/api/config", Json{{"config", actuator_config()}}), 200);
  EXPECT_EQ(f.flash.writes, 1);
  f.run(1000);
  EXPECT_EQ(f.device.restarts, 0) << "the answer must reach the browser first";
  EXPECT_TRUE(f.radio.ap_on);
  EXPECT_EQ(f.post("/api/config", Json{{"config", actuator_config()}}), 409);
  f.run(1000);
  EXPECT_EQ(f.device.restarts, 1);
  EXPECT_TRUE(f.radio.attempts.empty()) << "no attempt before the restart";

  f.boot();
  f.run_until_ready();
  EXPECT_FALSE(f.radio.ap_on);
  EXPECT_EQ(f.network.mdns_name, "actuator-main");
  EXPECT_EQ(f.updater.password, "REPLACE_OTA_PASSWORD");
  f.login();
  const Json overview = f.get("/api/overview");
  EXPECT_EQ(overview["ready"], Json(true)) << to_compact_json(overview);
  EXPECT_EQ(overview["wifi"]["ip"], Json("192.168.50.21"));
  EXPECT_EQ(overview["broker"]["address"], Json("192.168.50.10:1883"));
}

TEST(Esp32Node, FromBlankFlashToAnOpenGate) {
  Fixture f;
  f.boot_configured();
  f.run_until_ready();
  f.deliver_open("cmd-1");
  f.step();
  EXPECT_EQ(f.role->rf.schedules.size(), 1u);
  f.run(1000);
  EXPECT_EQ(f.role->rf.cut_short, 0);
  EXPECT_EQ(f.published(kStatusTopic), std::vector<std::string>{"online"});
  EXPECT_EQ(f.diagnostics("boot").size(), 1u);
  EXPECT_EQ(f.diagnostics("boot")[0]["details"]["reset_reason"], Json("power_on"));
  EXPECT_EQ(f.diagnostics("boot")[0]["details"]["firmware"], Json("1.2.3"));
  EXPECT_EQ(f.flash.writes, 0) << "operation never writes flash";
}

TEST(Esp32Node, AnUnusableConfigurationLeadsToSetupAndStaysAsItIs) {
  Fixture f;
  Json document = actuator_config();
  document["tx_gpio"] = 99;  // e.g. refused by a newer firmware
  document["setup_ap_password"] = "my-ap-password";
  f.flash.slots[1] = encode_config_record(4, to_compact_json(document));
  const auto before = f.flash.slots;
  f.boot();
  f.run(10000);
  EXPECT_EQ(f.node->wifi_mode(), WifiMode::Setup);
  EXPECT_EQ(f.radio.ap_password, "my-ap-password") << "still protected by the changed password";
  EXPECT_EQ(f.flash.slots, before);
  EXPECT_TRUE(f.device.logged("tx_gpio"));
  EXPECT_FALSE(f.device.logged(kAdminPassword));
  EXPECT_EQ(f.get("/api/session")["logged_in"], Json(false)) << "still asks for the login";

  f.flash.slots[1][20] ^= 1;
  f.boot();
  EXPECT_EQ(f.node->store().current().state, StoredConfig::State::Damaged);
  EXPECT_EQ(f.radio.ap_password, "12345678");
}

TEST(Esp32Node, ANodeKeepsWorkingWhenSavingFails) {
  Fixture f;
  f.boot_configured();
  f.run_until_ready();
  f.login();
  f.flash.fail_writes = true;
  Json changed = actuator_config();
  changed["repeat_count"] = 4;
  EXPECT_EQ(f.post("/api/config", Json{{"config", changed}}), 500);
  f.run(5000);
  EXPECT_EQ(f.device.restarts, 0);
  EXPECT_TRUE(f.ready()) << "back in operation with the old configuration";
  EXPECT_EQ(f.get("/api/config")["values"]["repeat_count"], Json(5));
}

// --- recovery ----------------------------------------------------------------

TEST(Esp32Node, RecoveryStopsOperationAndKeepsWhatIsInMemory) {
  Fixture f;
  f.boot_configured();
  f.run_until_ready();
  f.deliver_open("cmd-1");
  f.run(1000);
  ASSERT_EQ(f.role->rf.schedules.size(), 1u);

  const SimulatedRadio::Ap site = *f.radio.find(1);
  f.radio.remove(1);
  f.run(125000);
  EXPECT_EQ(f.node->wifi_mode(), WifiMode::Recovery);
  EXPECT_TRUE(f.radio.ap_on);
  EXPECT_FALSE(f.network.running);
  EXPECT_FALSE(f.updater.enabled);
  const int polls = f.role->polls;
  const std::size_t connects = f.transport->connects.size();
  f.run(10000);
  EXPECT_EQ(f.role->polls, polls) << "the role rests in recovery";
  EXPECT_EQ(f.transport->connects.size(), connects);
  f.login();
  EXPECT_EQ(f.get("/api/overview")["wifi"]["access_point"], Json("OpenGate-A1B2C3D4E5F6"));

  f.radio.air.push_back(site);
  f.run(300000);  // past the time in which the login counts as someone working
  EXPECT_EQ(f.node->wifi_mode(), WifiMode::Station);
  ASSERT_TRUE(f.ready());
  EXPECT_FALSE(f.radio.ap_on);
  EXPECT_EQ(f.network.starts, 2);
  EXPECT_EQ(f.device.restarts, 0);
  EXPECT_EQ(f.diagnostics("wifi_recovered").size(), 1u);
  EXPECT_EQ(f.diagnostics("boot").size(), 1u);
  EXPECT_EQ(f.flash.writes, 0);

  EXPECT_TRUE(f.role->node->consumed_ids().contains("cmd-1"));
}

TEST(Esp32Node, LosingWifiEndsATransmissionAtOnce) {
  Fixture f;
  f.boot_configured();
  f.run_until_ready();
  f.deliver_open("cmd-1");
  f.step();
  f.run(100);
  ASSERT_EQ(f.role->rf.status(), RfStatus::Transmitting);
  f.radio.remove(1);
  f.step();
  EXPECT_NE(f.role->rf.status(), RfStatus::Transmitting);
  EXPECT_EQ(f.role->rf.cut_short, 1);
  f.radio.add("Gate", 2, -50, "gate-password");
  f.run(10000);
  EXPECT_TRUE(f.ready());
  EXPECT_EQ(f.role->rf.schedules.size(), 1u) << "and it is not resumed";
  f.deliver_open("cmd-1");
  f.run(1000);
  EXPECT_EQ(f.role->rf.schedules.size(), 1u) << "nor repeated";
}

TEST(Esp32Node, WalksToTheNextBrokerWhileWifiStays) {
  Fixture f;
  f.broker_up = false;
  Json config = actuator_config();
  config["mqtt_brokers"].push_back(Json{{"host", "192.168.50.11"}, {"port", 1883}});
  f.flash.slots[0] = encode_config_record(1, to_compact_json(config));
  f.boot();
  f.run(60000);
  ASSERT_GE(f.transport->connects.size(), 2u);
  EXPECT_EQ(f.transport->connects[0].host, "192.168.50.10");
  EXPECT_EQ(f.transport->connects[1].host, "192.168.50.11");
  EXPECT_EQ(f.node->wifi_mode(), WifiMode::Station) << "a missing broker is no Wi-Fi problem";
  EXPECT_EQ(f.radio.attempts.size(), 1u);
  f.login();
  EXPECT_EQ(f.get("/api/overview")["ready"], Json(false));
}

// --- clock -------------------------------------------------------------------

TEST(Esp32Node, AClockBeforeTheBuildDateIsNotReady) {
  FakeWallClock chip;
  BuildDateClock clock(chip, kBuildDate);
  chip.now = std::nullopt;
  EXPECT_FALSE(clock.now_utc_ms());
  chip.now = 0;
  EXPECT_FALSE(clock.now_utc_ms());
  chip.now = kBuildDate - 1;
  EXPECT_FALSE(clock.now_utc_ms());
  chip.now = kBuildDate;
  EXPECT_EQ(clock.now_utc_ms(), kBuildDate);
}

TEST(Esp32Node, NothingIsTransmittedBeforeTheClockIsSynchronized) {
  Fixture f;
  f.boot_configured();
  f.boot(1200);  // a power cut: the clock starts at 1970
  f.run_until_ready();
  f.login();
  EXPECT_EQ(f.get("/api/overview")["ready"], Json(false));
  EXPECT_EQ(f.get("/api/overview")["clock"]["utc_ms"], Json(nullptr));
  const OpenCommand early = open_command_for_event(
      KeypadEvent{"cmd-1", kNow - 100, "keypad-main", "1882"}, "validator-main");
  f.transport->deliver(kCommandTopic, *serialize_open_command(early));
  f.run(1000);
  EXPECT_TRUE(f.role->rf.schedules.empty());

  f.wall.now = kNow;  // NTP answered
  f.network.synced_ms = f.monotonic.now;
  f.run(1000);
  EXPECT_EQ(f.diagnostics("clock_ready").size(), 1u);
  EXPECT_EQ(f.get("/api/overview")["ready"], Json(true));
  f.deliver_open("cmd-2");
  f.run(1000);
  EXPECT_EQ(f.role->rf.schedules.size(), 1u);
}

// --- firmware update ---------------------------------------------------------

TEST(Esp32Node, AnUpdateWaitsForTheTransmissionAndEndsOperation) {
  Fixture f;
  f.boot_configured();
  f.run_until_ready();
  f.deliver_open("cmd-1");
  f.step();
  f.updater.current = FirmwareUpdater::State::Requested;
  f.run(200);
  EXPECT_TRUE(f.updater.answers.empty()) << "not during a transmission";
  f.run(500);
  EXPECT_EQ(f.updater.answers, std::vector<bool>{true});
  EXPECT_EQ(f.role->rf.cut_short, 0);
  EXPECT_TRUE(f.node->installing());
  EXPECT_FALSE(f.node->mqtt()->status().connected);
  EXPECT_EQ(f.published(kStatusTopic).back(), "offline");
  f.login();
  EXPECT_EQ(f.post("/api/restart"), 409);
  f.run(130000);
  EXPECT_EQ(f.radio.scans_started, 1) << "no roaming scan during the transfer";
  EXPECT_EQ(f.role->rf.schedules.size(), 1u);

  f.updater.current = FirmwareUpdater::State::Finished;
  f.run(2000);
  EXPECT_EQ(f.device.restarts, 1);
}

TEST(Esp32Node, AFailedUpdateLeavesTheNodeWorking) {
  Fixture f;
  f.boot_configured();
  f.run_until_ready();
  f.updater.current = FirmwareUpdater::State::Requested;
  f.step();
  ASSERT_TRUE(f.node->installing());
  f.updater.current = FirmwareUpdater::State::Failed;
  f.run(1000);
  EXPECT_FALSE(f.node->installing());
  EXPECT_TRUE(f.ready());
  EXPECT_EQ(f.device.restarts, 0);
  EXPECT_EQ(f.updater.current, FirmwareUpdater::State::Ready);
  EXPECT_EQ(f.diagnostics("update_failed").size(), 1u);
  f.deliver_open("cmd-1");
  f.step();
  EXPECT_EQ(f.role->rf.schedules.size(), 1u);
}

TEST(Esp32Node, AnUpdateThatNeverEndsLeadsToARestart) {
  Fixture f;
  f.boot_configured();
  f.run_until_ready();
  f.updater.current = FirmwareUpdater::State::Requested;
  f.step();
  ASSERT_TRUE(f.node->installing());
  f.run(599000);
  EXPECT_EQ(f.device.restarts, 0);
  f.run(2000);
  EXPECT_EQ(f.device.restarts, 1);
}

TEST(Esp32Node, ANewFirmwareStaysAfterThirtySeconds) {
  Fixture f;
  f.boot_configured();
  f.boot(kNow, /*new_firmware=*/true);
  f.run(29000);
  EXPECT_EQ(f.device.confirmed, 0) << "a crash until now brings the old one back";
  f.run(60000);
  EXPECT_EQ(f.device.confirmed, 1);
  EXPECT_EQ(f.device.rejected, 0);

  f.boot(kNow, /*new_firmware=*/true);
  f.run_until_ready();
  f.type("restart");
  f.step();
  EXPECT_EQ(f.device.confirmed, 1) << "a wanted restart is no failure";

  f.boot();
  f.run(60000);
  EXPECT_EQ(f.device.confirmed, 0) << "an ordinary start has nothing to confirm";
}

TEST(Esp32Node, AFirmwareThatCannotUseTheConfigurationIsRejected) {
  Fixture f;
  Json document = actuator_config();
  document["role"] = "keypad";  // the other role's firmware was installed
  f.flash.slots[0] = encode_config_record(1, to_compact_json(document));
  f.boot(kNow, /*new_firmware=*/true);
  f.run(60000);
  EXPECT_EQ(f.device.rejected, 1);
  EXPECT_EQ(f.device.confirmed, 0);
  EXPECT_FALSE(f.radio.ap_on);
}

TEST(Esp32Node, RefusesAnUpdateWhenNotOperating) {
  Fixture f;
  f.boot_configured();
  f.run_until_ready();
  f.type("setup");
  f.updater.current = FirmwareUpdater::State::Requested;
  f.step();
  EXPECT_EQ(f.updater.answers, std::vector<bool>{false});
  EXPECT_FALSE(f.node->installing());
}

// --- serial console ----------------------------------------------------------

TEST(Esp32Node, TheSerialConsoleForcesSetupUntilTheNextRestart) {
  Fixture f;
  f.boot_configured();
  f.run_until_ready();
  f.deliver_open("cmd-1");
  f.step();
  f.type("setup");
  EXPECT_NE(f.role->rf.status(), RfStatus::Transmitting);
  f.run(600000);
  EXPECT_EQ(f.node->wifi_mode(), WifiMode::Setup);
  EXPECT_TRUE(f.radio.ap_on);
  EXPECT_FALSE(f.node->operational());
  EXPECT_FALSE(f.node->mqtt()->status().connected);
  EXPECT_EQ(f.radio.attempts.size(), 1u);
  EXPECT_EQ(f.flash.writes, 0);
  f.type("restart");
  f.step();
  EXPECT_EQ(f.device.restarts, 1);
  f.boot();
  f.run_until_ready();
}

TEST(Esp32Node, ResettingThePasswordNeedsConfirmationAndANewPassword) {
  Fixture f;
  f.boot_configured();
  f.run_until_ready();
  f.type("reset-credentials");
  f.run(3000);
  EXPECT_EQ(f.flash.writes, 0);
  EXPECT_TRUE(f.ready());
  f.type("reset-credentials confirm");
  f.run(3000);
  EXPECT_EQ(f.device.restarts, 1);

  f.boot();
  f.run(5000);
  EXPECT_EQ(f.node->wifi_mode(), WifiMode::Setup);
  EXPECT_EQ(f.get("/api/session")["password_set"], Json(false));
  Json submitted = f.get("/api/config")["values"];  // everything else is still there
  EXPECT_EQ(submitted["node_id"], Json("actuator-main"));
  submitted["wifi_candidates"][0].erase("password_saved");
  EXPECT_EQ(f.post("/api/config", Json{{"config", submitted}}), 422);
  submitted["web_admin_password"] = "a new long password";
  submitted["setup_ap_password"] = "12345678";
  EXPECT_EQ(f.post("/api/config", Json{{"config", submitted}}), 200);
  f.boot();
  f.run_until_ready();
}

TEST(Esp32Node, TheConsoleTakesOnlyKnownCommandsAndEchoesNothing) {
  Fixture f;
  f.boot_configured();
  f.device.lines.clear();
  f.type("my secret");
  f.type(std::string(5000, 'x') + "restart");
  f.type("");
  f.type("RESTART");
  EXPECT_EQ(f.device.lines, std::vector<std::string>(3, "Unknown command. Type help."));
  f.type("statusx\b");
  EXPECT_TRUE(f.device.logged("OpenGate actuator 1.2.3"));
  f.type("  help ");
  EXPECT_TRUE(f.device.logged("reset-credentials"));
  f.run(100);
  EXPECT_EQ(f.device.restarts, 0);
}

}  // namespace

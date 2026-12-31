// A whole ESP32 node on simulated hardware (REQ-ESP32-COMMON): provisioning,
// recovery, clock, firmware update, serial commands and restarts, with the
// real actuator logic as its role. Restarts keep only what flash keeps.
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "esp32_node_fixture.h"
#include "opengate/gate_messages.h"

namespace {

using namespace opengate;
using namespace opengate::testing;

const char kCommandTopic[] = "hoa/gate/main/actuator/cmd/open";
const char kStatusTopic[] = "hoa/gate/main/actuator-main/status";

Json actuator_config() {
  return example_config(Role::Actuator);
}

struct Fixture : Esp32NodeFixture<SimulatedActuator> {
  void deliver_open(const std::string& id, std::int64_t age_ms = 100) {
    const OpenCommand open = open_command_for_event(
        KeypadEvent{id, *wall.now - age_ms, "keypad-main", "1882"}, "validator-main");
    transport->deliver(kCommandTopic, *serialize_open_command(open));
  }
  std::vector<std::string> results() const {  // "status/reason/cmd_id"
    std::vector<std::string> out;
    for (const std::string& payload : published("hoa/gate/main/actuator/result")) {
      const Json result = parse_json(payload).value;
      out.push_back(*json_string(result["status"]) + "/" + *json_string(result["reason"]) + "/" +
                    *json_string(result["cmd_id"]));
    }
    return out;
  }
  // From now on, whoever cleans up the network, the radio or the MQTT
  // connection must find the output LOW.
  void expect_low_before_cleanup() {
    const auto check = [this] {
      ++cleanups;
      EXPECT_FALSE(role->rf.playing());
      EXPECT_FALSE(role->rf.output_high());
    };
    network.on_stop = check;
    radio.on_use = check;
    transport->on_abandon = check;
  }
  int cleanups = 0;
};

// --- provisioning ------------------------------------------------------------

TEST(Esp32Node, AConfigurationThatCannotBeReadNeverLooksLikeANewDevice) {
  Fixture f;
  f.boot_configured();
  const auto stored = f.flash.slots;
  f.flash.failing_reads = {3, 1};  // four attempts in all
  f.flash.erases = 0;
  f.boot();
  EXPECT_EQ(f.node->store().current().state, StoredConfig::State::Unreadable);
  EXPECT_TRUE(f.device.logged("cannot be read"));
  int reads = f.flash.reads;
  f.run(6000);  // tried again after 1 and 3 s
  EXPECT_EQ(f.flash.reads, reads + 2);
  EXPECT_EQ(f.node->wifi_mode(), WifiMode::Off);
  EXPECT_EQ(f.radio.ap_starts, 0) << "no setup with the shared password";
  EXPECT_TRUE(f.radio.attempts.empty());
  EXPECT_EQ(f.role->polls, 0);
  f.role->expect_out_of_service();
  EXPECT_FALSE(f.updater.enabled);

  // Nor can anybody ask for it, or save something else.
  f.type("setup");
  f.type("reset-credentials confirm");
  f.get("/api/session");
  EXPECT_EQ(f.get("/api/overview")["configuration"], Json("unreadable"));
  EXPECT_EQ(f.post("/api/config", Json{{"config", actuator_config()}}), 409);
  EXPECT_EQ(f.node->wifi_mode(), WifiMode::Off);
  EXPECT_EQ(f.flash.writes + f.flash.erases, 0);
  EXPECT_EQ(f.flash.slots, stored);

  f.run_until_ready();  // the storage answers again
  EXPECT_EQ(f.radio.ap_starts, 0);
  EXPECT_EQ(f.device.restarts, 0);
  EXPECT_EQ(f.flash.slots, stored);
  reads = f.flash.reads;
  f.deliver_open("cmd-1");
  f.run(60000);
  EXPECT_EQ(f.role->rf.schedules.size(), 1u);
  EXPECT_EQ(f.flash.reads, reads);
}

TEST(Esp32Node, ABlankDeviceWithAReadErrorStillGetsItsSetup) {
  Fixture f;
  f.flash.failing_reads = {1, 0};
  f.boot(5000);
  EXPECT_EQ(f.node->wifi_mode(), WifiMode::Off);
  f.run(1100);
  EXPECT_EQ(f.node->wifi_mode(), WifiMode::Setup);
  EXPECT_EQ(f.radio.ap_password, "12345678");
}

TEST(Esp32Node, AStorageFaultCanBeEndedByARestart) {
  Fixture f;
  f.boot_configured();
  f.flash.failing_reads = {1000, 1000};
  f.boot();
  f.run(600000);
  EXPECT_EQ(f.node->wifi_mode(), WifiMode::Off);
  EXPECT_LT(f.flash.reads, 40) << "with growing pauses";
  f.type("restart");
  f.step();
  EXPECT_EQ(f.device.restarts, 1);
  f.flash.failing_reads = {};
  f.boot();
  f.run_until_ready();
}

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
  EXPECT_EQ(overview["broker"]["address"], Json("opengate-pi5.local:1883"));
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
  f.run(125100);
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

  EXPECT_TRUE(f.role->node()->consumed_ids().contains("cmd-1"));
}

TEST(Esp32Node, ServicesStartOnceTheRecoveryAccessPointIsOff) {
  for (const char* station_ip : {"192.168.50.21", "192.168.1.77"}) {  // also the same subnet
    Fixture f;
    f.radio.station_ip = station_ip;
    f.boot_configured();
    const SimulatedRadio::Ap site = *f.radio.find(1);
    f.radio.remove(1);
    f.run(125100);
    ASSERT_EQ(f.node->wifi_mode(), WifiMode::Recovery);
    f.radio.refuse_ap_stop = true;
    f.radio.air.push_back(site);
    while (!f.node->wifi().closing_ap()) {
      f.step();
      ASSERT_LT(f.monotonic.now, 300000u);
    }
    EXPECT_FALSE(f.device.logged("still on")) << "it may only need a moment";
    f.run(5000);
    EXPECT_TRUE(f.device.logged("still on"));
    EXPECT_TRUE(f.radio.ap_on);
    EXPECT_FALSE(f.node->wifi().online());
    EXPECT_EQ(f.transport->connects.size(), 0u);
    EXPECT_FALSE(f.updater.enabled);
    EXPECT_FALSE(f.network.running);
    f.login();
    EXPECT_NE(to_compact_json(f.get("/api/overview")["problems"]).find("still on"),
              std::string::npos);
    f.radio.refuse_ap_stop = false;
    f.run_until_ready();
    EXPECT_FALSE(f.radio.ap_on);
    f.run(60000);
    EXPECT_EQ(f.network.starts, 1);
    EXPECT_EQ(f.transport->connects.size(), 1u);
    EXPECT_TRUE(f.updater.enabled);
    EXPECT_EQ(f.node->wifi().counters().connections, 1u);
    EXPECT_EQ(f.device.restarts, 0);
  }
}

// Whatever ends the connection, the transmission ends first, counts as cut
// short and is reported once, and its command never opens again.
TEST(Esp32Node, LosingTheConnectionEndsATransmissionBeforeAnyCleanup) {
  enum class Loss { Wifi, Address, Broker };
  for (const Loss loss : {Loss::Wifi, Loss::Address, Loss::Broker}) {
    Fixture f;
    f.boot_configured();
    f.run_until_ready();
    f.deliver_open("cmd-1");
    f.step();
    f.run(100);
    ASSERT_TRUE(f.role->rf.playing());
    f.expect_low_before_cleanup();
    switch (loss) {
      case Loss::Wifi:
        f.radio.remove(1);
        break;
      case Loss::Address:
        f.radio.station_ip = "192.168.50.99";
        break;
      case Loss::Broker:
        f.transport->sink().on_transport_disconnected(f.transport->current_attempt,
                                                      MqttFailure::Network);
        break;
    }
    f.step();
    EXPECT_GT(f.cleanups, 0);
    EXPECT_FALSE(f.role->rf.playing());
    EXPECT_EQ(f.role->rf.cut_short, 1);
    f.radio.on_use = nullptr;
    if (loss == Loss::Wifi) {
      f.radio.add("Gate", 2, -50, "gate-password");
    }
    f.run(10000);
    ASSERT_TRUE(f.ready());
    const ActuatorCounters& counters = f.role->node()->counters();
    EXPECT_EQ(counters.started, 1u);
    EXPECT_EQ(counters.aborted, 1u);
    EXPECT_EQ(counters.completed, 0u);
    EXPECT_EQ(counters.faults, 0u);
    ASSERT_EQ(f.diagnostics("rf_aborted").size(), 1u);
    EXPECT_EQ(f.diagnostics("rf_aborted")[0]["details"]["cmd_id"], Json("cmd-1"));
    EXPECT_TRUE(f.results().empty());
    f.deliver_open("cmd-1");
    f.run(1000);
    EXPECT_EQ(f.role->rf.schedules.size(), 1u) << "neither resumed nor repeated";
    EXPECT_EQ(f.results(), std::vector<std::string>{"rejected/duplicate/cmd-1"});
    EXPECT_EQ(f.device.restarts, 0);
  }
}

TEST(Esp32Node, GoingOutOfServiceEndsATransmissionBeforeAnyCleanup) {
  enum class Reason { Setup, Restart, Save };
  for (const Reason reason : {Reason::Setup, Reason::Restart, Reason::Save}) {
    Fixture f;
    f.boot_configured();
    f.run_until_ready();
    f.login();
    f.deliver_open("cmd-1");
    f.step();
    ASSERT_TRUE(f.role->rf.playing());
    f.expect_low_before_cleanup();
    if (reason == Reason::Save) {
      Json changed = actuator_config();
      changed["repeat_count"] = 4;
      EXPECT_EQ(f.post("/api/config", Json{{"config", changed}}), 200);
    } else {
      f.type(reason == Reason::Setup ? "setup" : "restart");
    }
    EXPECT_GT(f.cleanups, 0);
    EXPECT_EQ(f.role->rf.cut_short, 1);
    EXPECT_EQ(f.role->node()->counters().aborted, 1u);
    EXPECT_EQ(f.role->node()->counters().completed, 0u);
    f.run(1000);
    EXPECT_TRUE(f.results().empty());
    f.radio.on_use = nullptr;
    f.network.on_stop = nullptr;
  }
}

TEST(Esp32Node, ATransmissionThatWasOverBeforeTheLossStaysCompleted) {
  Fixture f;
  f.boot_configured();
  f.run_until_ready();
  f.deliver_open("cmd-1");
  f.step();
  f.monotonic.now += 340;  // the main loop was busy; then both show at once
  f.radio.remove(1);
  f.step();
  EXPECT_EQ(f.role->rf.cut_short, 0);
  EXPECT_EQ(f.role->node()->counters().completed, 1u);
  EXPECT_EQ(f.role->node()->counters().aborted, 0u);
}

TEST(Esp32Node, ANewAddressRenewsTheServicesOnceAndKeepsWhatIsInMemory) {
  Fixture f;
  f.boot_configured();
  f.run_until_ready();
  f.deliver_open("cmd-1");
  f.run(1000);
  f.login();
  ASSERT_EQ(f.results(), std::vector<std::string>{"completed/completed/cmd-1"});
  ASSERT_EQ(f.transport->connects.size(), 1u);
  const std::size_t subscriptions = f.transport->subscriptions.size();
  const std::uint32_t generation = f.node->mqtt()->status().generation;

  f.radio.station_ip = "192.168.50.99";  // associated and with an address all the time
  f.step();
  EXPECT_FALSE(f.ready()) << "the old connection is not used any more";
  EXPECT_TRUE(f.node->wifi().online());
  f.run(60000);
  ASSERT_TRUE(f.ready());
  EXPECT_EQ(f.node->mqtt()->status().generation, generation + 1);
  EXPECT_EQ(f.transport->connects.size(), 2u);
  EXPECT_EQ(f.transport->subscriptions.size(), 2 * subscriptions);
  EXPECT_EQ(f.network.stops, 1);
  EXPECT_EQ(f.network.starts, 2);
  EXPECT_EQ(f.network.announcements, 2);
  EXPECT_EQ(f.network.mdns_name, "actuator-main");
  EXPECT_TRUE(f.updater.enabled);
  EXPECT_EQ(f.get("/api/overview")["wifi"]["ip"], Json("192.168.50.99"));
  EXPECT_EQ(f.get("/api/overview")["ready"], Json(true));
  EXPECT_EQ(f.node->wifi().counters().losses, 0u);
  EXPECT_EQ(f.radio.attempts.size(), 1u) << "Wi-Fi itself is left alone";
  EXPECT_EQ(f.device.restarts, 0);

  EXPECT_TRUE(f.role->node()->consumed_ids().contains("cmd-1"));
  f.deliver_open("cmd-1");
  f.run(1000);
  EXPECT_EQ(f.role->rf.schedules.size(), 1u);
  f.deliver_open("cmd-2");
  f.run(1000);
  EXPECT_EQ(f.role->rf.schedules.size(), 2u);

  // The same with half a second without any address in between.
  f.radio.find(1)->hands_out_address = false;
  f.run(500);
  f.radio.station_ip = "192.168.50.100";
  f.radio.find(1)->hands_out_address = true;
  f.run(5000);
  ASSERT_TRUE(f.ready());
  EXPECT_EQ(f.transport->connects.size(), 3u);
  EXPECT_EQ(f.network.starts, 3);
  EXPECT_EQ(f.network.announcements, 3);
  EXPECT_EQ(f.radio.attempts.size(), 1u);
  EXPECT_TRUE(f.role->node()->consumed_ids().contains("cmd-2"));
}

TEST(Esp32Node, AFailedNameRegistrationIsRepeatedWithoutTouchingAnythingElse) {
  Fixture f;
  f.boot_configured();
  f.network.failing_announcements = 3;
  f.run_until_ready();
  f.login();
  const std::uint64_t since = f.monotonic.now;
  Json overview = f.get("/api/overview");
  EXPECT_EQ(overview["ready"], Json(true)) << "the node can do its work";
  EXPECT_EQ(overview["wifi"]["name"], Json("actuator-main.local"));
  EXPECT_EQ(overview["wifi"]["name_registered"], Json(false));
  EXPECT_TRUE(f.device.logged("could not be registered"));
  EXPECT_EQ(f.network.announcements, 1);
  f.run(25000);
  EXPECT_EQ(f.network.announcements, 1);
  f.run(since + 65000 - f.monotonic.now);
  EXPECT_EQ(f.network.announcements, 3) << "every 30 seconds";
  f.run(30000);
  EXPECT_EQ(f.network.announcements, 4);
  EXPECT_EQ(f.get("/api/overview")["wifi"]["name_registered"], Json(true));
  f.run(600000);
  EXPECT_EQ(f.network.announcements, 4) << "and not again after it worked";
  EXPECT_EQ(f.network.starts, 1) << "NTP is left alone";
  EXPECT_EQ(f.transport->connects.size(), 1u);

  // Without a network there is nothing to repeat.
  f.network.failing_announcements = 1000;
  f.radio.station_ip = "192.168.50.99";
  f.run(1000);
  EXPECT_EQ(f.network.announcements, 5);
  f.radio.remove(1);
  f.run(100000);
  EXPECT_EQ(f.network.announcements, 5);
}

TEST(Esp32Node, TheNameIsNotRegisteredAgainDuringATransmission) {
  Fixture f;
  f.boot_configured();
  f.network.failing_announcements = 1;
  while (f.network.announcements == 0) {
    f.step();
    ASSERT_LT(f.monotonic.now, 60000u);
  }
  f.run(29900);
  f.deliver_open("cmd-1");  // 330 ms, and the next registration is due in 100 ms
  f.run(200);
  EXPECT_TRUE(f.role->rf.playing());
  EXPECT_EQ(f.network.announcements, 1);
  f.run(200);
  EXPECT_FALSE(f.role->rf.playing());
  EXPECT_EQ(f.network.announcements, 2);
  EXPECT_EQ(f.role->rf.cut_short, 0);
}

TEST(Esp32Node, TheOverviewShowsWhatTheTransmitterDid) {
  Fixture f;
  f.boot_configured();
  EXPECT_EQ(f.role->rf.gpio, 1);
  f.run_until_ready();
  f.login();
  Json operation = f.get("/api/overview")["operation"];
  EXPECT_EQ(operation["configured_length_us"], Json(330000));
  EXPECT_TRUE(operation["last_measured_length_us"].is_null());
  f.deliver_open("cmd-1");
  f.run(1000);
  f.deliver_open("cmd-1");
  f.run(1000);
  operation = f.get("/api/overview")["operation"];
  EXPECT_EQ(operation["transmissions_started"], Json(1));
  EXPECT_EQ(operation["completed"], Json(1));
  EXPECT_EQ(operation["commands_refused"], Json(1));
  EXPECT_EQ(operation["last_measured_length_us"], Json(330000));
}

TEST(Esp32Node, ATransmitterFaultStopsTransmittingUntilARestart) {
  Fixture f;
  f.boot_configured();
  f.run_until_ready();
  f.role->rf.hang = true;
  f.deliver_open("cmd-1");
  f.run(1000);
  EXPECT_FALSE(f.role->rf.playing());
  f.role->rf.hang = false;
  f.deliver_open("cmd-2");
  f.run(1000);
  EXPECT_EQ(f.role->rf.schedules.size(), 1u);
  f.login();
  const Json overview = f.get("/api/overview");
  EXPECT_EQ(overview["ready"], Json(false));
  EXPECT_NE(to_compact_json(overview["problems"]).find("did not end in time"), std::string::npos);
  EXPECT_EQ(overview["operation"]["hardware_faults"], Json(1));
  EXPECT_EQ(parse_json(f.published("hoa/gate/main/actuator/state").back()).value["state"],
            Json("fault"));

  f.boot();
  f.run_until_ready();
  f.run(2000);
  f.deliver_open("cmd-3");
  f.run(1000);
  EXPECT_EQ(f.role->rf.schedules.size(), 1u);
  EXPECT_EQ(parse_json(f.published("hoa/gate/main/actuator/state").back()).value["state"],
            Json("idle"));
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
  EXPECT_EQ(f.transport->connects[0].host, "opengate-pi5.local");
  EXPECT_EQ(f.transport->connects[1].host, "192.168.50.11");
  EXPECT_EQ(f.node->wifi_mode(), WifiMode::Station) << "a missing broker is no Wi-Fi problem";
  EXPECT_EQ(f.radio.attempts.size(), 1u);
  f.login();
  EXPECT_EQ(f.get("/api/overview")["ready"], Json(false));
}

TEST(Esp32Node, SaysWhenTheBrokersNameIsNotFound) {
  Fixture f;
  Json config = actuator_config();
  config["mqtt_brokers"] = Json::array({Json{{"host", "opengate-pi5.local"}, {"port", 1883}}});
  f.flash.slots[0] = encode_config_record(1, to_compact_json(config));
  f.boot();
  f.run_until_ready();
  f.login();
  EXPECT_EQ(f.get("/api/overview")["broker"]["address"], Json("opengate-pi5.local:1883"));

  f.broker_up = false;
  f.transport->sink().on_transport_disconnected(f.transport->current_attempt,
                                                MqttFailure::Network);
  f.run(1000);
  ASSERT_EQ(f.transport->connects.back().host, "opengate-pi5.local") << "looked up again";
  f.transport->sink().on_transport_disconnected(f.transport->current_attempt,
                                                MqttFailure::NameNotFound);
  f.run(100);
  const Json overview = f.get("/api/overview");
  EXPECT_EQ(overview["broker"]["last_failure"], Json("name_not_found"));
  EXPECT_NE(to_compact_json(overview["problems"])
                .find("Nothing in the network answers to the name of the MQTT broker."),
            std::string::npos)
      << to_compact_json(overview["problems"]);

  // The Raspberry Pi is back, whatever its address is now.
  f.broker_up = true;
  f.run_until_ready();
  EXPECT_EQ(f.get("/api/overview")["ready"], Json(true));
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

TEST(Esp32Node, AnUpdateRequestThatExpiresWhileOperationEndsChangesNothing) {
  Fixture f;
  f.boot_configured();
  f.run_until_ready();
  f.updater.current = FirmwareUpdater::State::Requested;
  f.updater.expires_before_answer = true;
  f.step();
  EXPECT_EQ(f.updater.answers, std::vector<bool>{true});
  EXPECT_FALSE(f.node->installing());
  EXPECT_TRUE(f.node->operational());
  f.run(2000);
  ASSERT_TRUE(f.ready());
  EXPECT_EQ(f.device.restarts, 0);
  EXPECT_TRUE(f.diagnostics("update_failed").empty()) << "nothing was being installed";
  f.deliver_open("cmd-1");
  f.run(1000);
  EXPECT_EQ(f.results(), std::vector<std::string>{"completed/completed/cmd-1"});

  f.updater.current = FirmwareUpdater::State::Requested;  // the next one is on time
  f.step();
  EXPECT_TRUE(f.node->installing());
  EXPECT_EQ(f.updater.current, FirmwareUpdater::State::Installing);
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

TEST(Esp32Node, ANewFirmwareIsNotConfirmedDuringATransmission) {
  Fixture f;
  f.boot_configured();
  f.boot(kNow, /*new_firmware=*/true);
  f.run_until_ready();
  f.run(29900 - f.monotonic.now);
  f.deliver_open("cmd-1");
  while (f.device.confirmed == 0) {
    EXPECT_EQ(f.role->rf.schedules.empty(), f.monotonic.now == 29900);
    f.step();
    ASSERT_LT(f.monotonic.now, 40000u);
  }
  EXPECT_FALSE(f.role->rf.playing()) << "writing flash would hold up the end's measurement";
  EXPECT_GE(f.monotonic.now, 30200u);
  EXPECT_EQ(f.role->rf.cut_short, 0);
}

TEST(Esp32Node, ANewFirmwareThatCannotReadTheConfigurationIsRejected) {
  Fixture f;
  f.boot_configured();
  f.flash.failing_reads = {1000, 1000};
  f.boot(kNow, /*new_firmware=*/true);
  f.run(29000);
  EXPECT_EQ(f.device.rejected, 0) << "it may be a passing error";
  f.run(60000);
  EXPECT_EQ(f.device.rejected, 1);
  EXPECT_EQ(f.device.confirmed, 0);

  f.flash.failing_reads = {1, 1};
  f.boot(kNow, /*new_firmware=*/true);
  f.run_until_ready();
  f.run(60000);
  EXPECT_EQ(f.device.rejected, 0);
  EXPECT_EQ(f.device.confirmed, 1);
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
  EXPECT_FALSE(f.role->rf.playing());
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

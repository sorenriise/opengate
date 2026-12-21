// Build-only link check of the Arduino MQTT adapter (IMPLEMENTATION-PLAN M1).
//
// This is not a deployable firmware and must never be flashed: it joins no
// network and its settings are placeholders. It exists so that CI links the
// shared configuration model, the portable MQTT session logic and the
// espMqttClient transport into an ESP32-C3 image exactly as the keypad and
// actuator will (M4/M5), which lets scripts/check_firmware_link.py confirm
// what is and is not in that image (no AsyncTCP code). The adapter's behavior
// is tested on the host against a real broker (tests/integration).
#include <Arduino.h>
#include <espMqttClient.h>

#include <memory>
#include <optional>

#include "opengate/arduino/build_info.h"
#include "opengate/arduino/esp_mqtt_transport.h"
#include "opengate/clock.h"
#include "opengate/config.h"
#include "opengate/diagnostic.h"
#include "opengate/mqtt_client.h"
#include "opengate/topics.h"

namespace {

// Placeholders only (TEST-NET address, no real login).
const char kConfig[] = R"json({
  "schema_version": 1,
  "role": "keypad",
  "area": "main",
  "node_id": "keypad-main",
  "client_id": "main-keypad-main",
  "mqtt_brokers": [{"host": "192.0.2.1", "port": 1883}],
  "mqtt_username": "opengate",
  "mqtt_password": "REPLACE_MQTT_PASSWORD",
  "wifi_candidates": [{"ssid": "REPLACE_WIFI_SSID", "password": "REPLACE_WIFI_PASSWORD"}],
  "mdns_name": "keypad-main",
  "ntp_servers": ["pool.ntp.org"],
  "web_admin_password": "REPLACE_WEB_PASSWORD",
  "ota_password": "REPLACE_OTA_PASSWORD",
  "setup_ap_password": "12345678",
  "row_gpios": [0, 1, 3, 4],
  "column_gpios": [5, 6, 7],
  "backlight_gpio": 10,
  "backlight_active_high": true
})json";

class MillisClock final : public opengate::MonotonicClock {
 public:
  std::uint64_t now_ms() override { return millis(); }
};

class NoWallClock final : public opengate::WallClock {
 public:
  std::optional<std::int64_t> now_utc_ms() override { return std::nullopt; }
};

MillisClock monotonic_clock;
NoWallClock wall_clock;
espMqttClient mqtt_library;
std::unique_ptr<opengate::arduino::EspMqttTransport> transport;
std::unique_ptr<opengate::ManagedMqttClient> client;
std::unique_ptr<opengate::DiagnosticPublisher> diagnostics;

}  // namespace

void setup() {
  Serial.begin(115200);
  opengate::arduino::print_build_info(Serial, "mqtt-adapter link check");

  const opengate::ConfigParseResult parsed = opengate::parse_node_config_text(
      kConfig, opengate::Role::Keypad, opengate::Platform::Esp32);
  if (!parsed.config) {
    for (const opengate::ConfigIssue& issue : parsed.issues) {
      Serial.printf("config: %s: %s\n", issue.field.c_str(), issue.message.c_str());
    }
    return;
  }
  const opengate::NodeConfig& config = *parsed.config;
  const std::string feedback =
      opengate::area_topic_root(config.area) + "/keypad/feedback";

  // false: on the ESP32 the library runs its own task.
  transport = std::make_unique<opengate::arduino::EspMqttTransport>(
      mqtt_library, opengate::node_connect_options(config), false);
  client = std::make_unique<opengate::ManagedMqttClient>(
      *transport, monotonic_clock,
      opengate::node_mqtt_config(config, {opengate::MqttSubscription{feedback, 1}}));
  diagnostics = std::make_unique<opengate::DiagnosticPublisher>(
      *client, wall_clock, monotonic_clock, config.area, config.node_id);
  diagnostics->set_boot_record("link check");
}

void loop() {
  if (client) {
    client->poll();
    diagnostics->poll();
    opengate::MqttMessage message;
    while (client->receive(message)) {
      Serial.printf("message: %u bytes\n", static_cast<unsigned>(message.payload.size()));
    }
  }
  delay(10);
}

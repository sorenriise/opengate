#include "opengate/arduino/esp32_firmware.h"

#include <Arduino.h>
#include <espMqttClient.h>
#include <esp_task_wdt.h>

#include "opengate/arduino/build_info.h"
#include "opengate/arduino/esp_clock.h"
#include "opengate/arduino/esp_device.h"
#include "opengate/arduino/esp_mqtt_transport.h"
#include "opengate/arduino/esp_network_services.h"
#include "opengate/arduino/esp_wifi_radio.h"
#include "opengate/arduino/http_server.h"
#include "opengate/arduino/nvs_config_flash.h"
#include "opengate/arduino/ota_updater.h"

namespace {

constexpr std::uint32_t kWatchdogMs = 10000;
constexpr std::uint32_t kHttpRetryMs = 5000;

}  // namespace

// Reading a configuration as JSON needs more than the default 8 KB.
SET_LOOP_TASK_STACK_SIZE(16 * 1024);

// The Arduino core would confirm a new firmware before setup() runs. The node
// does it once the firmware has proved itself (Esp32Node). Replaces a weak C
// function of the core; scripts/check_firmware_link.py verifies that it does.
extern "C" bool verifyRollbackLater() {
  return true;
}

namespace opengate::arduino {

struct Esp32Firmware::Parts {
  explicit Parts(NodeRole& role)
      : node(Esp32Platform{monotonic_clock, wall_clock, config_flash, wifi, random, network,
                           updater, device,
                           [this](const MqttConnectOptions& options) {
                             // The library runs its own task.
                             return std::make_unique<EspMqttTransport>(mqtt_library, options,
                                                                       /*drive_loop=*/false);
                           }},
             NodeIdentity{device_id(), firmware_version(), build_date_utc_ms(), reset_reason()},
             role) {}

  EspMonotonicClock monotonic_clock;
  EspWallClock wall_clock;
  NvsConfigFlash config_flash;
  EspWifiRadio wifi;
  EspRandom random;
  EspNetworkServices network{monotonic_clock};
  OtaUpdater updater;
  EspDevice device;
  espMqttClient mqtt_library;
  Esp32Node node;
  HttpServer http;
  std::uint64_t next_http_start_ms = 0;
};

Esp32Firmware::Esp32Firmware(NodeRole& role) : role_(role) {}
Esp32Firmware::~Esp32Firmware() = default;

void Esp32Firmware::begin() {
  role_.force_safe();
  Serial.setTxBufferSize(2048);
#if ARDUINO_USB_CDC_ON_BOOT
  Serial.setTxTimeoutMs(1);  // USB: drop lines instead of waiting for a computer to read them
#endif
  Serial.begin(115200);

  esp_task_wdt_config_t watchdog{};
  watchdog.timeout_ms = kWatchdogMs;
  watchdog.trigger_panic = true;
  esp_task_wdt_reconfigure(&watchdog);
  enableLoopWDT();

  parts_ = std::make_unique<Parts>(role_);
  print_build_info(Serial, role_name(role_.role()));
  parts_->device.log("Device " + device_id() + ", last restart: " + reset_reason());
  parts_->wifi.begin("opengate-" + device_id());
  parts_->node.begin();
}

void Esp32Firmware::poll() {
  Parts& parts = *parts_;
  while (Serial.available() > 0) {
    parts.node.console_input(static_cast<char>(Serial.read()));
  }
  parts.node.poll();
  const std::uint64_t now = parts.monotonic_clock.now_ms();
  if (!parts.http.running() && now >= parts.next_http_start_ms) {
    if (!parts.http.start()) {
      parts.device.log("The web server did not start; trying again");
      parts.next_http_start_ms = now + kHttpRetryMs;
    }
  }
  parts.http.poll([&parts](const HttpRequest& request) { return parts.node.handle_web(request); });
  delay(1);  // lets the other tasks of the same priority and the idle task run
}

}  // namespace opengate::arduino

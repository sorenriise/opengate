#include "opengate/arduino/build_info.h"

#include <Arduino.h>
#include <esp_arduino_version.h>
#include <esp_idf_version.h>
#include <espMqttClient.h>

#include "opengate/crc32.h"
#include "opengate/version.h"
#include "opengate_build_date.h"  // written by projects/pio_build_date.py

// The firmware must be built as C++17 exactly. projects/pio_cxx17.py puts
// -std=gnu++17 last on every C++ compile command; a different value here means
// the framework's own -std flag is still the one in effect.
static_assert(__cplusplus == 201703L, "ESP32 firmware must be compiled with -std=gnu++17");

// IMPLEMENTATION-PLAN §2: espMqttClient must refuse to queue a publish while
// disconnected. The library defaults this setting to 1.
#if !defined(EMC_ALLOW_NOT_CONNECTED_PUBLISH) || (EMC_ALLOW_NOT_CONNECTED_PUBLISH != 0)
#error "Build with -D EMC_ALLOW_NOT_CONNECTED_PUBLISH=0 (see projects/platformio-common.ini)"
#endif

// The synchronous client with its own FreeRTOS task is the class the MQTT
// adapter uses (esp_mqtt_transport.h).
static_assert(sizeof(espMqttClient) > 0, "espMqttClient must be available");

// 2026-01-01. A clock floor of 1970 would accept a clock that was never set.
static_assert(OPENGATE_BUILD_UTC_DAY >= 20454, "the build computer's clock is wrong");

namespace opengate::arduino {

std::string firmware_version() {
  std::string text(opengate::kVersion);
  if (sizeof(OPENGATE_BUILD_COMMIT) > 1) {
    text += " (" OPENGATE_BUILD_COMMIT ")";
  }
  return text;
}

std::int64_t build_date_utc_ms() noexcept {
  return static_cast<std::int64_t>(OPENGATE_BUILD_UTC_DAY) * 86400000;
}

bool core_self_check() noexcept {
  static const std::uint8_t kCheck[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
  return opengate::crc32(kCheck, sizeof(kCheck)) == 0xCBF43926u;
}

void print_build_info(Print& out, const char* role) {
  out.printf("OpenGate %s firmware %s\n", role, firmware_version().c_str());
  out.printf("C++ standard: %ld\n", opengate::kCxxStandard);
  out.printf("Arduino-ESP32: %d.%d.%d\n", ESP_ARDUINO_VERSION_MAJOR, ESP_ARDUINO_VERSION_MINOR,
             ESP_ARDUINO_VERSION_PATCH);
  out.printf("ESP-IDF: %d.%d.%d\n", ESP_IDF_VERSION_MAJOR, ESP_IDF_VERSION_MINOR,
             ESP_IDF_VERSION_PATCH);
  out.printf("Shared core self-check: %s\n", core_self_check() ? "ok" : "FAILED");
}

}  // namespace opengate::arduino

#include "opengate/arduino/esp_device.h"

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_mac.h>
#include <esp_ota_ops.h>
#include <esp_random.h>
#include <esp_system.h>

#include <array>
#include <cstdio>

namespace opengate::arduino {

std::string device_id() {
  std::array<std::uint8_t, 6> mac{};
  esp_read_mac(mac.data(), ESP_MAC_WIFI_STA);
  char text[13];
  std::snprintf(text, sizeof text, "%02X%02X%02X%02X%02X%02X", mac[0], mac[1], mac[2], mac[3],
                mac[4], mac[5]);
  return text;
}

const char* reset_reason() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON:
      return "power_on";
    case ESP_RST_EXT:
      return "reset_pin";
    case ESP_RST_SW:
      return "software";
    case ESP_RST_PANIC:
      return "crash";
    case ESP_RST_INT_WDT:
      return "interrupt_watchdog";
    case ESP_RST_TASK_WDT:
      return "task_watchdog";
    case ESP_RST_WDT:
      return "other_watchdog";
    case ESP_RST_DEEPSLEEP:
      return "deep_sleep";
    case ESP_RST_BROWNOUT:
      return "brownout";
    case ESP_RST_USB:
      return "usb";
    case ESP_RST_JTAG:
      return "jtag";
    default:
      return "unknown";
  }
}

void EspRandom::fill(std::uint8_t* out, std::size_t size) {
  esp_fill_random(out, size);
}

void EspDevice::restart() {
  Serial.flush();
  esp_restart();
}

void EspDevice::log(std::string_view line) {
  const unsigned long now = millis();
  Serial.printf("[%lu.%03lu] %.*s\r\n", now / 1000, now % 1000, static_cast<int>(line.size()),
                line.data());
}

Json EspDevice::health() {
  Json out = Json::object();
  out["free_heap_bytes"] = heap_caps_get_free_size(MALLOC_CAP_8BIT);
  out["lowest_free_heap_bytes"] = heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT);
  out["largest_free_block_bytes"] = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
  out["lowest_free_stack_bytes"] = uxTaskGetStackHighWaterMark(nullptr);
  return out;
}

bool EspDevice::firmware_on_trial() {
  esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
  return esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
         state == ESP_OTA_IMG_PENDING_VERIFY;
}

void EspDevice::confirm_firmware() {
  esp_ota_mark_app_valid_cancel_rollback();
}

void EspDevice::reject_firmware() {
  Serial.flush();
  esp_ota_mark_app_invalid_rollback_and_reboot();
  esp_restart();  // only without a previous firmware
}

}  // namespace opengate::arduino

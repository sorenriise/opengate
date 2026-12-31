#include "opengate/arduino/esp_network_services.h"

#include <Arduino.h>
#include <ESPmDNS.h>
#include <esp_sntp.h>
#include <esp_timer.h>
#include <mdns.h>

#include <atomic>

#include "opengate/arduino/ota_updater.h"

namespace opengate::arduino {
namespace {

constexpr std::uint32_t kNtpIntervalMs = 60 * 60 * 1000;

// Set by the network task, on the chip's own timer. 32 bits, because the
// ESP32-C3 has no larger lock-free type.
std::atomic<std::uint32_t> last_sync_s{0};
std::atomic<bool> synced{false};

std::uint32_t timer_s() {
  return static_cast<std::uint32_t>(esp_timer_get_time() / 1000000);
}

void on_time_sync(timeval*) {
  last_sync_s = timer_s();
  synced = true;
}

}  // namespace

bool EspNetworkServices::announce(const NodeConfig& config) {
  MDNS.end();
  if (!MDNS.begin(config.esp32->mdns_name.c_str())) {
    return false;
  }
  const bool http = MDNS.addService("http", "tcp", 80);
  MDNS.enableArduino(kOtaPort, /*auth=*/true);  // does not say whether it worked
  return http && mdns_service_exists("_arduino", "_tcp", nullptr);
}

void EspNetworkServices::start_time_sync(const NodeConfig& config) {
  // Also after a reconnection: asks for the time at once.
  if (ntp_servers_.empty()) {
    ntp_servers_ = config.esp32->ntp_servers;
    ntp_servers_.resize(3);
    sntp_set_time_sync_notification_cb(on_time_sync);
    sntp_set_sync_interval(kNtpIntervalMs);
  }
  const auto server = [this](std::size_t i) {
    return ntp_servers_[i].empty() ? nullptr : ntp_servers_[i].c_str();
  };
  configTime(0, 0, server(0), server(1), server(2));  // UTC
}

void EspNetworkServices::stop() {
  // NTP simply gets no answer without a network. mDNS would answer on the
  // recovery access point.
  MDNS.end();
}

std::optional<std::uint64_t> EspNetworkServices::last_time_sync_ms() {
  if (!synced) {
    return std::nullopt;
  }
  const std::uint64_t age_ms = static_cast<std::uint64_t>(timer_s() - last_sync_s) * 1000;
  const std::uint64_t now = clock_.now_ms();
  return now > age_ms ? now - age_ms : 0;
}

}  // namespace opengate::arduino

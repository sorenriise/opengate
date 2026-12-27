#include "opengate/arduino/esp_wifi_radio.h"

#include <WiFi.h>
#include <esp_netif.h>
#include <esp_wifi.h>

#include <algorithm>
#include <iterator>

namespace opengate::arduino {
namespace {

// Per channel; the driver leaves a silent channel after 100 ms.
constexpr std::uint32_t kScanMsPerChannel = 200;
constexpr int kApChannel = 1;
constexpr int kApClients = 4;

WifiSecurity security_of(wifi_auth_mode_t mode) {
  switch (mode) {
    case WIFI_AUTH_OPEN:
      return WifiSecurity::Open;
    case WIFI_AUTH_WEP:
      return WifiSecurity::Wep;
    case WIFI_AUTH_WPA_PSK:
      return WifiSecurity::Wpa;
    case WIFI_AUTH_WPA2_PSK:
    case WIFI_AUTH_WPA_WPA2_PSK:
      return WifiSecurity::Wpa2;
    case WIFI_AUTH_WPA3_PSK:
    case WIFI_AUTH_WPA2_WPA3_PSK:
      return WifiSecurity::Wpa3;
    case WIFI_AUTH_WPA2_ENTERPRISE:
    case WIFI_AUTH_WPA3_ENTERPRISE:
    case WIFI_AUTH_WPA2_WPA3_ENTERPRISE:
    case WIFI_AUTH_WPA3_ENT_192:
      return WifiSecurity::Enterprise;
    default:
      return WifiSecurity::Unknown;
  }
}

}  // namespace

void EspWifiRadio::begin(const std::string& hostname) {
  WiFi.persistent(false);  // the driver must not keep credentials in flash
  WiFi.setAutoReconnect(false);
  WiFi.setHostname(hostname.c_str());
  WiFi.setSleep(false);  // a sleeping station receives open commands late
  WiFi.onEvent(
      [this](arduino_event_id_t, arduino_event_info_t info) {
        // Leaving on request is not a failure.
        if (info.wifi_sta_disconnected.reason == WIFI_REASON_ASSOC_LEAVE) {
          return;
        }
        // After the very first failure since boot the Arduino core connects
        // again by itself, whatever setAutoReconnect() says. That attempt is
        // still running.
        static bool core_retries = true;
        if (core_retries) {
          core_retries = false;
          return;
        }
        failed_ = true;
      },
      ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
}

// --- scan --------------------------------------------------------------------

bool EspWifiRadio::start_scan() {
  scanning_ = WiFi.STA.begin(false) &&
              WiFi.scanNetworks(/*async=*/true, /*show_hidden=*/true, /*passive=*/false,
                                kScanMsPerChannel) == WIFI_SCAN_RUNNING;
  return scanning_;
}

ScanState EspWifiRadio::scan_state() {
  if (!scanning_) {
    return ScanState::None;
  }
  const int state = WiFi.scanComplete();
  if (state >= 0) {
    return ScanState::Done;
  }
  return state == WIFI_SCAN_RUNNING ? ScanState::Running : ScanState::Failed;
}

std::vector<ScannedAp> EspWifiRadio::take_scan_results() {
  scanning_ = false;
  std::vector<ScannedAp> out;
  const int count = std::clamp<int>(WiFi.scanComplete(), 0, 255);
  out.reserve(static_cast<std::size_t>(count));
  for (int i = 0; i < count; ++i) {
    String ssid;
    std::uint8_t auth = 0;
    std::int32_t rssi = 0;
    std::uint8_t* bssid = nullptr;
    std::int32_t channel = 0;
    if (!WiFi.getNetworkInfo(static_cast<std::uint8_t>(i), ssid, auth, rssi, bssid, channel)) {
      continue;
    }
    ScannedAp ap;
    ap.ssid.assign(ssid.c_str(), ssid.length());
    std::copy_n(bssid, ap.bssid.size(), ap.bssid.begin());
    ap.rssi_dbm = static_cast<int>(rssi);
    ap.channel = static_cast<int>(channel);
    ap.security = security_of(static_cast<wifi_auth_mode_t>(auth));
    out.push_back(std::move(ap));
  }
  WiFi.scanDelete();
  return out;
}

void EspWifiRadio::cancel_scan() {
  scanning_ = false;
  esp_wifi_scan_stop();
  WiFi.scanDelete();
}

// --- station -----------------------------------------------------------------

bool EspWifiRadio::connect(const WifiTarget& target) {
  failed_ = false;
  // The core refuses networks weaker than WPA2 whenever there is a password.
  return WiFi.STA.begin(false) &&
         WiFi.STA.connect(target.ssid.c_str(), target.password.c_str(), target.channel,
                          target.bssid ? target.bssid->data() : nullptr);
}

void EspWifiRadio::disconnect() {
  if (WiFi.STA.started()) {
    WiFi.STA.disconnect();
  }
}

StationLink EspWifiRadio::link() {
  StationLink out;
  out.failed = failed_;
  out.associated = WiFi.STA.connected();
  if (!out.associated) {
    return out;
  }
  // Between two DHCP leases the address can be 0.0.0.0 before the driver
  // reports it as lost.
  const IPAddress address = WiFi.STA.localIP();
  if (WiFi.STA.hasIP() && address != IPAddress()) {
    out.ip = address.toString().c_str();
    out.has_ip = true;
  }
  wifi_ap_record_t ap{};
  if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
    const char* name = reinterpret_cast<const char*>(ap.ssid);
    out.ssid.assign(name, strnlen(name, sizeof ap.ssid));
    std::copy(std::begin(ap.bssid), std::end(ap.bssid), out.bssid.begin());
    out.rssi_dbm = ap.rssi;
    out.channel = ap.primary;
  }
  return out;
}

// --- access point ------------------------------------------------------------

bool EspWifiRadio::start_ap(const std::string& ssid, const std::string& password) {
  const IPAddress address(192, 168, 1, 1);
  return WiFi.softAPConfig(address, address, IPAddress(255, 255, 255, 0)) &&
         WiFi.softAP(ssid.c_str(), password.c_str(), kApChannel, /*ssid_hidden=*/0, kApClients);
}

void EspWifiRadio::stop_ap() {
  // Not softAPdisconnect(): it first gives the access point an empty, open
  // configuration, which would be on the air if switching it off then failed.
  WiFi.enableAP(false);
}

bool EspWifiRadio::ap_active() {
  wifi_mode_t mode = WIFI_MODE_NULL;
  const esp_err_t error = esp_wifi_get_mode(&mode);
  if (error == ESP_ERR_WIFI_NOT_INIT) {
    return false;
  }
  if (error != ESP_OK || (mode & WIFI_MODE_AP) != 0) {
    return true;
  }
  // The driver's event task takes the interface with 192.168.1.1 down a moment
  // after the radio has stopped.
  esp_netif_t* interface = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
  return interface != nullptr && esp_netif_is_netif_up(interface);
}

void EspWifiRadio::restart() {
  scanning_ = false;
  WiFi.scanDelete();
  WiFi.mode(WIFI_OFF);  // the next call that needs the radio turns it on
}

}  // namespace opengate::arduino

// The ESP32's Wi-Fi driver behind WifiRadio. Which network to join, and when,
// is decided by the portable StationManager; the Arduino core's own reconnect
// logic is off.
#ifndef OPENGATE_ARDUINO_ESP_WIFI_RADIO_H
#define OPENGATE_ARDUINO_ESP_WIFI_RADIO_H

#include <atomic>
#include <string>
#include <vector>

#include "opengate/station_manager.h"

namespace opengate::arduino {

class EspWifiRadio final : public WifiRadio {
 public:
  // Call once from setup(), before the node starts. `hostname`: the name the
  // station gives the router's DHCP server.
  void begin(const std::string& hostname);

  bool start_scan() override;
  ScanState scan_state() override;
  std::vector<ScannedAp> take_scan_results() override;
  void cancel_scan() override;
  bool connect(const WifiTarget& target) override;
  void disconnect() override;
  StationLink link() override;
  bool start_ap(const std::string& ssid, const std::string& password) override;
  void stop_ap() override;
  bool ap_active() override;
  void restart() override;

 private:
  bool scanning_ = false;
  std::atomic<bool> failed_{false};  // set by the Wi-Fi event task
};

}  // namespace opengate::arduino

#endif  // OPENGATE_ARDUINO_ESP_WIFI_RADIO_H

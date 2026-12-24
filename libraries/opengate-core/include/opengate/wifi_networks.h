// Choosing a Wi-Fi access point from a scan (REQ-ESP32-COMMON §2).
#ifndef OPENGATE_WIFI_NETWORKS_H
#define OPENGATE_WIFI_NETWORKS_H

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "opengate/config.h"

namespace opengate {

using Bssid = std::array<std::uint8_t, 6>;

// "A1:B2:C3:D4:E5:F6"
std::string bssid_text(const Bssid& bssid);

enum class WifiSecurity {
  Open,
  Wep,
  Wpa,
  Wpa2,        // also WPA/WPA2 mixed
  Wpa3,        // also WPA2/WPA3 mixed
  Enterprise,  // needs more than a passphrase
  Unknown,
};

const char* wifi_security_name(WifiSecurity security);

// V1 connects only to WPA2 and WPA3 personal networks (REQ-NODE-CONFIGURATION
// §2.2).
bool wifi_security_supported(WifiSecurity security);

struct ScannedAp {
  std::string ssid;  // empty: hidden
  Bssid bssid{};
  int rssi_dbm = -127;
  int channel = 0;
  WifiSecurity security = WifiSecurity::Unknown;
};

// Strongest first; equal strength in BSSID order, so that a list does not
// jump around between two scans.
void sort_strongest_first(std::vector<ScannedAp>& aps);

// One access point to try.
struct WifiTarget {
  std::string ssid;
  std::string password;        // secret
  std::optional<Bssid> bssid;  // nullopt: any access point of that SSID
  int channel = 0;             // 0: not known
};

// The order in which to try the configured networks: every visible access point
// of a configured SSID, strongest first and the candidate order for equal
// strength, then the candidates the scan did not show (hidden or out of range),
// in candidate order. An access point without WPA2 or WPA3 is not a match, even
// when it carries a configured name.
std::vector<WifiTarget> rank_wifi_targets(const std::vector<WifiCandidate>& candidates,
                                          const std::vector<ScannedAp>& scan);

inline constexpr int kRoamingThresholdDb = 10;

// The access point to move to, or nullopt to stay: the strongest one of a
// configured SSID if it is at least kRoamingThresholdDb stronger than the
// current one. `current_rssi_dbm` is used when the scan does not show the
// current access point.
std::optional<WifiTarget> choose_roaming_target(const std::vector<WifiCandidate>& candidates,
                                                const std::vector<ScannedAp>& scan,
                                                const Bssid& current, int current_rssi_dbm);

}  // namespace opengate

#endif  // OPENGATE_WIFI_NETWORKS_H

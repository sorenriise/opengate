#include "opengate/wifi_networks.h"

#include <algorithm>
#include <cstddef>

namespace opengate {
namespace {

struct Match {
  std::size_t candidate = 0;
  const ScannedAp* ap = nullptr;
};

// Visible, usable access points of the candidates, best first.
std::vector<Match> ranked_matches(const std::vector<WifiCandidate>& candidates,
                                  const std::vector<ScannedAp>& scan) {
  std::vector<Match> matches;
  for (std::size_t i = 0; i < candidates.size(); ++i) {
    for (const ScannedAp& ap : scan) {
      if (ap.ssid == candidates[i].ssid && wifi_security_supported(ap.security)) {
        matches.push_back(Match{i, &ap});
      }
    }
  }
  std::stable_sort(matches.begin(), matches.end(), [](const Match& a, const Match& b) {
    return a.ap->rssi_dbm > b.ap->rssi_dbm;  // stable: candidate order breaks ties
  });
  return matches;
}

WifiTarget target_of(const WifiCandidate& candidate, const ScannedAp& ap) {
  return WifiTarget{candidate.ssid, candidate.password, ap.bssid, ap.channel};
}

}  // namespace

std::string bssid_text(const Bssid& bssid) {
  static const char kDigits[] = "0123456789ABCDEF";
  std::string out;
  out.reserve(17);
  for (const std::uint8_t byte : bssid) {
    if (!out.empty()) {
      out.push_back(':');
    }
    out.push_back(kDigits[byte >> 4]);
    out.push_back(kDigits[byte & 0x0F]);
  }
  return out;
}

const char* wifi_security_name(WifiSecurity security) {
  switch (security) {
    case WifiSecurity::Open:
      return "open";
    case WifiSecurity::Wep:
      return "WEP";
    case WifiSecurity::Wpa:
      return "WPA";
    case WifiSecurity::Wpa2:
      return "WPA2";
    case WifiSecurity::Wpa3:
      return "WPA3";
    case WifiSecurity::Enterprise:
      return "enterprise";
    case WifiSecurity::Unknown:
      break;
  }
  return "unknown";
}

bool wifi_security_supported(WifiSecurity security) {
  return security == WifiSecurity::Wpa2 || security == WifiSecurity::Wpa3;
}

void sort_strongest_first(std::vector<ScannedAp>& aps) {
  std::sort(aps.begin(), aps.end(), [](const ScannedAp& a, const ScannedAp& b) {
    return a.rssi_dbm != b.rssi_dbm ? a.rssi_dbm > b.rssi_dbm : a.bssid < b.bssid;
  });
}

std::vector<WifiTarget> rank_wifi_targets(const std::vector<WifiCandidate>& candidates,
                                          const std::vector<ScannedAp>& scan) {
  std::vector<WifiTarget> targets;
  std::vector<bool> seen(candidates.size(), false);
  for (const Match& match : ranked_matches(candidates, scan)) {
    targets.push_back(target_of(candidates[match.candidate], *match.ap));
    seen[match.candidate] = true;
  }
  for (std::size_t i = 0; i < candidates.size(); ++i) {
    if (!seen[i]) {
      targets.push_back(WifiTarget{candidates[i].ssid, candidates[i].password, std::nullopt, 0});
    }
  }
  return targets;
}

std::optional<WifiTarget> choose_roaming_target(const std::vector<WifiCandidate>& candidates,
                                                const std::vector<ScannedAp>& scan,
                                                const Bssid& current, int current_rssi_dbm) {
  // Compare values of the same scan when possible.
  for (const ScannedAp& ap : scan) {
    if (ap.bssid == current) {
      current_rssi_dbm = ap.rssi_dbm;
      break;
    }
  }
  for (const Match& match : ranked_matches(candidates, scan)) {
    if (match.ap->bssid == current) {
      return std::nullopt;  // already on the strongest
    }
    if (match.ap->rssi_dbm >= current_rssi_dbm + kRoamingThresholdDb) {
      return target_of(candidates[match.candidate], *match.ap);
    }
    return std::nullopt;
  }
  return std::nullopt;
}

}  // namespace opengate

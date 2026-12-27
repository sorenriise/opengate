// The Wi-Fi life of an ESP32 node (REQ-ESP32-COMMON §2 and §4.1): setup access
// point, station connection over the configured networks, roaming, and the
// recovery access point.
//
// Portable and non-blocking. The Wi-Fi driver is behind WifiRadio; the node's
// main loop calls poll().
#ifndef OPENGATE_STATION_MANAGER_H
#define OPENGATE_STATION_MANAGER_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "opengate/config.h"
#include "opengate/wifi_networks.h"

namespace opengate {

// What the station interface is doing.
struct StationLink {
  bool associated = false;
  bool has_ip = false;
  // The attempt started by the last connect() has failed, or its connection
  // ended.
  bool failed = false;
  std::string ip;  // dotted quad while has_ip
  std::string ssid;
  Bssid bssid{};
  int rssi_dbm = -127;
  int channel = 0;
};

enum class ScanState { None, Running, Done, Failed };

// The Wi-Fi driver, reduced to what the node needs. No call waits for a
// connection or a scan.
class WifiRadio {
 public:
  virtual ~WifiRadio() = default;

  // Scans all channels. Works with the access point on; does not disconnect the
  // station. False when a scan cannot start now.
  virtual bool start_scan() = 0;
  virtual ScanState scan_state() = 0;
  // The access points of a finished scan; the state is None afterwards.
  virtual std::vector<ScannedAp> take_scan_results() = 0;
  // Stops a running scan and drops its results.
  virtual void cancel_scan() = 0;

  // Starts associating. The previous connection has ended before this call.
  virtual bool connect(const WifiTarget& target) = 0;
  virtual void disconnect() = 0;
  virtual StationLink link() = 0;

  // The protected access point at 192.168.1.1 with DHCP. It never forwards
  // traffic to the station interface.
  virtual bool start_ap(const std::string& ssid, const std::string& password) = 0;
  // Asks for the access point to be switched off. That can fail or take a
  // moment: only ap_active() tells.
  virtual void stop_ap() = 0;
  // False only when the access point and its network interface are known to be
  // off.
  virtual bool ap_active() = 0;

  // Switches the radio off and on again: a clean start of the driver. The
  // access point and the station connection are gone afterwards.
  virtual void restart() = 0;
};

enum class WifiMode {
  Off,       // nothing started yet
  Setup,     // access point only, until a restart
  Station,   // connected or trying to connect
  Recovery,  // access point on, station still trying
};

const char* wifi_mode_name(WifiMode mode);

// Not specified by the requirements except where noted (REQ-NODE-CONFIGURATION
// §7).
struct StationTiming {
  std::uint32_t attempt_timeout_ms = 15000;  // association and DHCP
  std::uint32_t scan_timeout_ms = 15000;
  std::uint32_t release_timeout_ms = 2000;   // for the old connection to end
  std::uint32_t backoff_min_ms = 1000;
  std::uint32_t backoff_max_ms = 30000;
  std::uint32_t recovery_backoff_ms = 30000;
  std::uint32_t recovery_backoff_max_ms = 60000;
  // In recovery, how many failed rounds until the radio is restarted, which
  // also drops whoever is connected to the access point.
  std::uint32_t recovery_rounds_per_restart = 5;
  std::uint32_t ap_retry_ms = 5000;  // when the access point did not start
  // When it did not stop: 1, 2, 4 and 8 s until the next attempt, then the
  // radio is restarted.
  std::uint32_t ap_stop_retry_ms = 1000;
  std::uint32_t ap_stops_per_restart = 4;
  std::uint32_t recovery_after_ms = 120000;  // §6.2: without a station IP
  std::uint32_t roaming_interval_ms = 120000;  // §6.2
};

enum class ScanRequest { Started, AlreadyRunning, Busy };

struct ScanReport {
  enum class State { Never, Running, Done, Failed, Interrupted };
  State state = State::Never;
  std::uint64_t finished_ms = 0;  // Done: when, on the monotonic clock
  std::vector<ScannedAp> aps;     // strongest first; of the last finished scan
};

const char* scan_report_state_name(ScanReport::State state);

struct StationCounters {
  std::uint32_t connections = 0;
  std::uint32_t losses = 0;
  std::uint32_t failed_attempts = 0;
  std::uint32_t failed_rounds = 0;
  std::uint32_t radio_restarts = 0;
  std::uint32_t roams = 0;       // switches started
  std::uint32_t recoveries = 0;  // times the recovery access point was started
};

class StationManager {
 public:
  explicit StationManager(WifiRadio& radio, StationTiming timing = StationTiming{});

  // Access point only; no station attempt. Also ends a running station
  // connection. Stays until the device restarts.
  void begin_setup(std::string ap_ssid, std::string ap_password, std::uint64_t now_ms);

  // Connects to the candidates; after 120 s without a station IP the access
  // point is offered as well.
  void begin_station(std::vector<WifiCandidate> candidates, std::string ap_ssid,
                     std::string ap_password, std::uint64_t now_ms);

  // `idle`: the role is doing nothing that a scan or a switch could disturb.
  // `admin_active`: someone is using the web interface; in recovery this
  // postpones the next connection attempt, which can move the access point to
  // another channel.
  void poll(std::uint64_t now_ms, bool idle, bool admin_active);

  WifiMode mode() const { return mode_; }
  // Station mode with an IP address. Never true while the access point is on or
  // may be on. A loss shows here one turn before the radio is used again, so
  // that the node can end first what depends on the connection.
  bool online() const { return mode_ == WifiMode::Station && phase_ == Phase::Connected; }
  // In recovery: the station has an address again, but the access point is not
  // confirmed off yet.
  bool closing_ap() const { return phase_ == Phase::ClosingAp; }
  // The same after a failed attempt; the first one can take a moment.
  bool ap_stuck() const { return closing_ap() && ap_stops_ > 1; }
  const StationLink& link() const { return link_; }

  // A scan for the web interface. It never applies anything. Refused as Busy
  // when `idle` is false.
  ScanRequest request_scan(std::uint64_t now_ms, bool idle);
  const ScanReport& scan_report() const { return report_; }

  // False while a setup or recovery access point has not started yet.
  bool ap_running() const { return ap_running_; }

  const StationCounters& counters() const { return counters_; }

 private:
  enum class Phase {
    Idle,       // setup, or nothing to do
    Waiting,    // backoff before the next round
    Scanning,   // the scan that starts a round
    Releasing,  // waiting for the old connection to end
    Attempting,
    ClosingAp,  // has an address, waits for the recovery access point to be off
    Connected,
    Lost,       // the connection or address has just gone; the next turn acts
  };
  enum class ScanPurpose { None, Round, Roaming, Request };

  bool start_scan(ScanPurpose purpose, std::uint64_t now_ms);
  void poll_scan(std::uint64_t now_ms, bool idle);
  void finish_scan(bool ok, std::uint64_t now_ms, bool idle);
  void interrupt_scan();
  void begin_round(std::uint64_t now_ms);
  void start_targets(std::vector<WifiTarget> targets, std::uint64_t now_ms);
  void next_target(std::uint64_t now_ms);
  void round_failed(std::uint64_t now_ms);
  void close_ap(std::uint64_t now_ms);
  void connected(std::uint64_t now_ms);
  void enter_recovery(std::uint64_t now_ms);
  void restart_radio(std::uint64_t now_ms);
  void keep_ap_running(std::uint64_t now_ms);

  WifiRadio& radio_;
  const StationTiming timing_;
  std::vector<WifiCandidate> candidates_;
  std::string ap_ssid_;
  std::string ap_password_;

  WifiMode mode_ = WifiMode::Off;
  bool ap_running_ = false;
  std::uint64_t next_ap_attempt_ms_ = 0;
  Phase phase_ = Phase::Idle;
  StationLink link_;
  std::uint64_t deadline_ms_ = 0;      // of the phase
  std::uint64_t offline_since_ms_ = 0;
  std::uint64_t next_roaming_ms_ = 0;
  std::uint32_t backoff_ms_ = 0;
  std::uint32_t recovery_failures_ = 0;
  std::uint32_t ap_stops_ = 0;  // attempts to switch the access point off
  std::vector<WifiTarget> targets_;    // of the current round
  std::size_t next_target_ = 0;

  ScanPurpose scan_purpose_ = ScanPurpose::None;
  std::uint64_t scan_deadline_ms_ = 0;
  bool scan_requested_ = false;  // to start as soon as the station allows it
  ScanReport report_;
  StationCounters counters_;
};

}  // namespace opengate

#endif  // OPENGATE_STATION_MANAGER_H

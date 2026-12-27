#include "opengate/station_manager.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace opengate {
namespace {

// A crowded site shows dozens of access points; keep the strongest.
constexpr std::size_t kMaxReportedAps = 40;

}  // namespace

const char* wifi_mode_name(WifiMode mode) {
  switch (mode) {
    case WifiMode::Off:
      return "off";
    case WifiMode::Setup:
      return "setup";
    case WifiMode::Station:
      return "station";
    case WifiMode::Recovery:
      return "recovery";
  }
  return "off";
}

const char* scan_report_state_name(ScanReport::State state) {
  switch (state) {
    case ScanReport::State::Never:
      return "never";
    case ScanReport::State::Running:
      return "running";
    case ScanReport::State::Done:
      return "done";
    case ScanReport::State::Failed:
      return "failed";
    case ScanReport::State::Interrupted:
      return "interrupted";
  }
  return "never";
}

StationManager::StationManager(WifiRadio& radio, StationTiming timing)
    : radio_(radio), timing_(timing), backoff_ms_(timing.backoff_min_ms) {}

void StationManager::begin_setup(std::string ap_ssid, std::string ap_password,
                                 std::uint64_t now_ms) {
  if (scan_purpose_ != ScanPurpose::None) {
    radio_.cancel_scan();
    scan_purpose_ = ScanPurpose::None;
    if (report_.state == ScanReport::State::Running) {
      report_.state = ScanReport::State::Interrupted;
    }
  }
  const bool was_running = mode_ != WifiMode::Off;
  ap_ssid_ = std::move(ap_ssid);
  ap_password_ = std::move(ap_password);
  candidates_.clear();
  targets_.clear();
  scan_requested_ = false;
  mode_ = WifiMode::Setup;
  phase_ = Phase::Idle;
  if (was_running) {
    restart_radio(now_ms);
  }
  next_ap_attempt_ms_ = now_ms;
  keep_ap_running(now_ms);
}

void StationManager::begin_station(std::vector<WifiCandidate> candidates, std::string ap_ssid,
                                   std::string ap_password, std::uint64_t now_ms) {
  candidates_ = std::move(candidates);
  ap_ssid_ = std::move(ap_ssid);
  ap_password_ = std::move(ap_password);
  mode_ = WifiMode::Station;
  offline_since_ms_ = now_ms;
  backoff_ms_ = timing_.backoff_min_ms;
  begin_round(now_ms);
}

void StationManager::poll(std::uint64_t now_ms, bool idle, bool admin_active) {
  if (mode_ == WifiMode::Off) {
    return;
  }
  link_ = radio_.link();
  if (phase_ == Phase::Connected && !(link_.associated && link_.has_ip)) {
    ++counters_.losses;
    offline_since_ms_ = now_ms;
    phase_ = Phase::Lost;
    return;  // the radio is left alone until the node has seen it
  }
  poll_scan(now_ms, idle);
  if (mode_ != WifiMode::Station && phase_ != Phase::ClosingAp) {
    keep_ap_running(now_ms);
  }
  if (mode_ == WifiMode::Setup) {
    return;
  }

  switch (phase_) {
    case Phase::Idle:
    case Phase::Scanning:
      break;  // poll_scan() continues the round

    case Phase::Waiting:
      if (now_ms >= deadline_ms_ && scan_purpose_ == ScanPurpose::None &&
          !(mode_ == WifiMode::Recovery && admin_active)) {
        begin_round(now_ms);
      }
      break;

    case Phase::Releasing:
      if (!link_.associated || now_ms >= deadline_ms_) {
        if (radio_.connect(targets_[next_target_])) {
          phase_ = Phase::Attempting;
          deadline_ms_ = now_ms + timing_.attempt_timeout_ms;
        } else {
          ++counters_.failed_attempts;
          ++next_target_;
          next_target(now_ms);
        }
      }
      break;

    case Phase::Attempting:
      if (link_.has_ip) {
        if (mode_ == WifiMode::Recovery) {
          ap_stops_ = 0;
          close_ap(now_ms);
        } else {
          connected(now_ms);
        }
      } else if (link_.failed || now_ms >= deadline_ms_) {
        ++counters_.failed_attempts;
        ++next_target_;
        next_target(now_ms);
      }
      break;

    case Phase::ClosingAp:
      if (!link_.associated || !link_.has_ip) {
        begin_round(now_ms);  // still in recovery; the access point comes back
      } else if (!radio_.ap_active()) {
        connected(now_ms);
      } else if (now_ms >= deadline_ms_) {
        close_ap(now_ms);
      }
      break;

    case Phase::Lost:
      if (scan_purpose_ != ScanPurpose::None) {
        interrupt_scan();
      }
      if (link_.associated) {
        // Only the address is gone, as when a DHCP server assigns another one.
        // No other access point is needed unless that takes too long.
        phase_ = Phase::Attempting;
        deadline_ms_ = now_ms + timing_.attempt_timeout_ms;
      } else {
        begin_round(now_ms);
      }
      break;

    case Phase::Connected:
      if (idle && now_ms >= next_roaming_ms_ && scan_purpose_ == ScanPurpose::None) {
        if (!start_scan(ScanPurpose::Roaming, now_ms)) {
          next_roaming_ms_ = now_ms + timing_.roaming_interval_ms;
        }
      }
      break;
  }

  if (mode_ == WifiMode::Station && phase_ != Phase::Connected &&
      now_ms - offline_since_ms_ >= timing_.recovery_after_ms) {
    enter_recovery(now_ms);
  }
}

// --- scans -------------------------------------------------------------------

ScanRequest StationManager::request_scan(std::uint64_t now_ms, bool idle) {
  if (!idle) {
    return ScanRequest::Busy;
  }
  if (scan_requested_ || scan_purpose_ != ScanPurpose::None) {
    report_.state = ScanReport::State::Running;  // its results will do
    return ScanRequest::AlreadyRunning;
  }
  report_.state = ScanReport::State::Running;
  scan_requested_ = true;
  poll_scan(now_ms, idle);
  return ScanRequest::Started;
}

bool StationManager::start_scan(ScanPurpose purpose, std::uint64_t now_ms) {
  if (!radio_.start_scan()) {
    return false;
  }
  scan_purpose_ = purpose;
  scan_deadline_ms_ = now_ms + timing_.scan_timeout_ms;
  return true;
}

void StationManager::poll_scan(std::uint64_t now_ms, bool idle) {
  if (scan_purpose_ != ScanPurpose::None) {
    switch (radio_.scan_state()) {
      case ScanState::Running:
        if (!idle && scan_purpose_ != ScanPurpose::Round) {
          // The role needs the connection now: a scan leaves the channel for
          // most of two seconds.
          interrupt_scan();
        } else if (now_ms >= scan_deadline_ms_) {
          radio_.cancel_scan();
          finish_scan(false, now_ms, idle);
        }
        return;
      case ScanState::Done:
        finish_scan(true, now_ms, idle);
        return;
      case ScanState::None:
      case ScanState::Failed:
        finish_scan(false, now_ms, idle);
        return;
    }
  }
  // The driver refuses a scan while the station is associating.
  const bool possible =
      phase_ == Phase::Idle || phase_ == Phase::Waiting || phase_ == Phase::Connected;
  if (scan_requested_ && possible) {
    scan_requested_ = false;
    if (!idle) {
      report_.state = ScanReport::State::Interrupted;
    } else if (!start_scan(ScanPurpose::Request, now_ms)) {
      report_.state = ScanReport::State::Failed;
    }
  }
}

void StationManager::interrupt_scan() {
  radio_.cancel_scan();
  scan_purpose_ = ScanPurpose::None;  // a roaming scan is still due: next idle moment
  if (report_.state == ScanReport::State::Running) {
    report_.state = ScanReport::State::Interrupted;
  }
}

void StationManager::finish_scan(bool ok, std::uint64_t now_ms, bool idle) {
  const ScanPurpose purpose = std::exchange(scan_purpose_, ScanPurpose::None);
  if (ok) {
    report_.aps = radio_.take_scan_results();
    sort_strongest_first(report_.aps);
    report_.state = ScanReport::State::Done;
    report_.finished_ms = now_ms;
  } else if (report_.state == ScanReport::State::Running) {
    report_.state = ScanReport::State::Failed;
  }
  const std::vector<ScannedAp> none;
  const std::vector<ScannedAp>& aps = ok ? report_.aps : none;

  if (purpose == ScanPurpose::Round && phase_ == Phase::Scanning) {
    // Without a scan the candidates are still tried, in their order.
    start_targets(rank_wifi_targets(candidates_, aps), now_ms);
  } else if (purpose == ScanPurpose::Roaming && phase_ == Phase::Connected) {
    next_roaming_ms_ = now_ms + timing_.roaming_interval_ms;
    if (ok) {
      std::optional<WifiTarget> better =
          choose_roaming_target(candidates_, aps, link_.bssid, link_.rssi_dbm);
      if (better && !idle) {
        next_roaming_ms_ = now_ms;  // look again at the next idle moment
      } else if (better) {
        ++counters_.roams;
        offline_since_ms_ = now_ms;
        // If the better access point refuses, any other one will do.
        std::vector<WifiTarget> targets{std::move(*better)};
        std::vector<WifiTarget> others = rank_wifi_targets(candidates_, aps);
        std::move(others.begin(), others.end(), std::back_inserter(targets));
        start_targets(std::move(targets), now_ms);
      }
    }
  }
  if (report_.aps.size() > kMaxReportedAps) {
    report_.aps.resize(kMaxReportedAps);
  }
}

// --- connecting --------------------------------------------------------------

void StationManager::begin_round(std::uint64_t now_ms) {
  phase_ = Phase::Scanning;
  if (!start_scan(ScanPurpose::Round, now_ms)) {
    start_targets(rank_wifi_targets(candidates_, {}), now_ms);  // in their order
  }
}

void StationManager::start_targets(std::vector<WifiTarget> targets, std::uint64_t now_ms) {
  targets_ = std::move(targets);
  next_target_ = 0;
  next_target(now_ms);
}

void StationManager::next_target(std::uint64_t now_ms) {
  if (next_target_ >= targets_.size()) {
    round_failed(now_ms);
    return;
  }
  radio_.disconnect();
  phase_ = Phase::Releasing;
  deadline_ms_ = now_ms + timing_.release_timeout_ms;
}

void StationManager::round_failed(std::uint64_t now_ms) {
  ++counters_.failed_rounds;
  targets_.clear();
  phase_ = Phase::Waiting;
  deadline_ms_ = now_ms + backoff_ms_;
  if (mode_ == WifiMode::Recovery) {
    backoff_ms_ = std::min(backoff_ms_ * 2, timing_.recovery_backoff_max_ms);
    ++recovery_failures_;
    if (recovery_failures_ % timing_.recovery_rounds_per_restart == 0) {
      restart_radio(now_ms);
      keep_ap_running(now_ms);
    } else {
      radio_.disconnect();
    }
  } else {
    backoff_ms_ = std::min(backoff_ms_ * 2, timing_.backoff_max_ms);
    restart_radio(now_ms);
  }
}

// First the access point goes, then online() lets the node's services start:
// they never run with both networks present, which can use the same subnet.
void StationManager::close_ap(std::uint64_t now_ms) {
  ap_running_ = false;
  if (ap_stops_ >= timing_.ap_stops_per_restart) {
    // The driver does not let go of it. A clean start ends both networks;
    // recovery then goes on as after a failed round.
    targets_.clear();
    restart_radio(now_ms);
    phase_ = Phase::Waiting;
    deadline_ms_ = now_ms + timing_.recovery_backoff_ms;
    return;
  }
  radio_.stop_ap();
  phase_ = Phase::ClosingAp;
  deadline_ms_ = now_ms + (std::uint64_t{timing_.ap_stop_retry_ms} << ap_stops_);
  ++ap_stops_;
  if (!radio_.ap_active()) {
    connected(now_ms);
  }
}

void StationManager::connected(std::uint64_t now_ms) {
  mode_ = WifiMode::Station;
  ++counters_.connections;
  phase_ = Phase::Connected;
  targets_.clear();
  backoff_ms_ = timing_.backoff_min_ms;
  next_roaming_ms_ = now_ms + timing_.roaming_interval_ms;
}

void StationManager::enter_recovery(std::uint64_t now_ms) {
  if (scan_purpose_ != ScanPurpose::None) {
    interrupt_scan();
  }
  ++counters_.recoveries;
  mode_ = WifiMode::Recovery;
  recovery_failures_ = 0;
  targets_.clear();
  phase_ = Phase::Waiting;
  backoff_ms_ = timing_.recovery_backoff_ms;
  deadline_ms_ = now_ms + backoff_ms_;
  restart_radio(now_ms);
  keep_ap_running(now_ms);
}

void StationManager::restart_radio(std::uint64_t now_ms) {
  radio_.restart();
  ++counters_.radio_restarts;
  ap_running_ = false;
  next_ap_attempt_ms_ = now_ms;
}

void StationManager::keep_ap_running(std::uint64_t now_ms) {
  if (ap_running_ || now_ms < next_ap_attempt_ms_) {
    return;
  }
  ap_running_ = radio_.start_ap(ap_ssid_, ap_password_);
  next_ap_attempt_ms_ = now_ms + timing_.ap_retry_ms;
}

}  // namespace opengate

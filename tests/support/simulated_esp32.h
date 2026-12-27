// The chip side of an ESP32 node, simulated: a radio among access points,
// configuration flash that can lose power, a firmware updater and the serial
// console. Behind it runs the portable node code the firmware uses.
#ifndef OPENGATE_TESTS_SIMULATED_ESP32_H
#define OPENGATE_TESTS_SIMULATED_ESP32_H

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "fakes.h"
#include "opengate/esp32_node.h"

namespace opengate::testing {

inline Bssid bssid(std::uint8_t last) {
  return Bssid{0xA0, 0xB1, 0xC2, 0xD3, 0xE4, last};
}

// Access points around the node, and a driver that takes time to scan and to
// connect.
class SimulatedRadio final : public WifiRadio {
 public:
  struct Ap {
    ScannedAp scan;
    std::string password;
    bool hands_out_address = true;
  };
  explicit SimulatedRadio(FakeMonotonicClock& clock) : clock_(clock) {}

  Ap& add(const std::string& ssid, std::uint8_t id, int rssi, const std::string& password,
          WifiSecurity security = WifiSecurity::Wpa2) {
    air.push_back(Ap{ScannedAp{ssid, bssid(id), rssi, 1 + id % 11, security}, password, true});
    return air.back();
  }
  Ap* find(std::uint8_t id) {
    for (Ap& ap : air) {
      if (ap.scan.bssid == bssid(id)) {
        return &ap;
      }
    }
    return nullptr;
  }
  void remove(std::uint8_t id) {
    for (auto it = air.begin(); it != air.end(); ++it) {
      if (it->scan.bssid == bssid(id)) {
        air.erase(it);
        return;
      }
    }
  }

  bool start_scan() override {
    used();
    ++scans_started;
    if (refuse_scans || (target_ && !joined())) {
      return false;  // as the driver does while associating
    }
    scan_done_ms_ = clock_.now + scan_ms;
    scan_ = ScanState::Running;
    return true;
  }
  ScanState scan_state() override {
    if (scan_ == ScanState::Running && clock_.now >= scan_done_ms_ && !hang_scans) {
      scan_ = ScanState::Done;
    }
    return scan_;
  }
  std::vector<ScannedAp> take_scan_results() override {
    scan_ = ScanState::None;
    std::vector<ScannedAp> out;
    for (const Ap& ap : air) {
      out.push_back(ap.scan);
    }
    return out;
  }
  void cancel_scan() override {
    used();
    ++scans_cancelled;
    scan_ = ScanState::None;
  }

  bool connect(const WifiTarget& target) override {
    used();
    attempts.push_back(target);
    target_ = target;
    connect_ms_ = clock_.now;
    ap_ = nullptr;
    int best = -200;
    for (Ap& ap : air) {
      if (ap.scan.ssid == target.ssid && (!target.bssid || *target.bssid == ap.scan.bssid) &&
          ap.scan.rssi_dbm > best) {
        best = ap.scan.rssi_dbm;
        ap_ = &ap;
      }
    }
    current_ = ap_ != nullptr ? std::optional<Bssid>(ap_->scan.bssid) : std::nullopt;
    return true;
  }
  void disconnect() override {
    used();
    target_.reset();
    current_.reset();
  }
  StationLink link() override {
    StationLink link;
    if (!target_) {
      return link;
    }
    const std::uint64_t since = clock_.now - connect_ms_;
    Ap* ap = nullptr;
    for (Ap& candidate : air) {
      if (current_ && candidate.scan.bssid == *current_) {
        ap = &candidate;
      }
    }
    if (ap == nullptr || ap->password != target_->password) {
      link.failed = since >= connect_ms;
      return link;
    }
    link.associated = since >= connect_ms;
    link.has_ip = link.associated && ap->hands_out_address && since >= connect_ms + 500;
    link.ip = link.has_ip ? station_ip : "";
    link.ssid = ap->scan.ssid;
    link.bssid = ap->scan.bssid;
    link.rssi_dbm = ap->scan.rssi_dbm;
    link.channel = ap->scan.channel;
    // The rule that the setup network and the site network never coexist in a
    // running node is checked where the node goes online.
    return link;
  }

  bool start_ap(const std::string& ssid, const std::string& password) override {
    if (refuse_ap) {
      return false;
    }
    ap_ssid = ssid;
    ap_password = password;
    ap_on = true;
    ++ap_starts;
    return true;
  }
  void stop_ap() override {
    ++ap_stops;
    if (!refuse_ap_stop) {
      ap_on = false;
    }
  }
  bool ap_active() override { return ap_on; }
  void restart() override {
    ++restarts;
    ap_on = false;
    scan_ = ScanState::None;
    disconnect();
  }

  std::vector<Ap> air;
  std::vector<WifiTarget> attempts;
  std::uint64_t scan_ms = 2000;
  std::uint64_t connect_ms = 1000;
  std::string station_ip = "192.168.50.21";
  bool refuse_scans = false;
  bool hang_scans = false;
  bool refuse_ap = false;
  bool refuse_ap_stop = false;  // only restart() switches it off then
  bool ap_on = false;
  std::string ap_ssid;
  std::string ap_password;
  int ap_starts = 0;
  int ap_stops = 0;
  int restarts = 0;
  int scans_started = 0;
  int scans_cancelled = 0;
  std::function<void()> on_use;  // before the driver is told to do something

 private:
  void used() {
    if (on_use) {
      on_use();
    }
  }
  bool joined() { return link().has_ip; }

  FakeMonotonicClock& clock_;
  ScanState scan_ = ScanState::None;
  std::uint64_t scan_done_ms_ = 0;
  std::optional<WifiTarget> target_;
  std::optional<Bssid> current_;
  Ap* ap_ = nullptr;
  std::uint64_t connect_ms_ = 0;
};

// Survives the node objects, like flash survives a restart.
class MemoryConfigFlash final : public ConfigFlash {
 public:
  ReadResult read(std::size_t slot) override {
    ++reads;
    if (failing_reads.at(slot) > 0) {
      --failing_reads[slot];
      return {ReadStatus::Failed, {}};
    }
    const auto it = slots.find(slot);
    if (it == slots.end()) {
      return {ReadStatus::Empty, {}};
    }
    return {ReadStatus::Stored, it->second};
  }
  bool write(std::size_t slot, std::string_view record) override {
    ++writes;
    if (power_fails_after) {
      slots[slot] = std::string(record.substr(0, *power_fails_after));
      powered = false;
      return false;
    }
    if (fail_writes) {
      return false;
    }
    slots[slot] = std::string(record);
    return true;
  }
  bool erase(std::size_t slot) override {
    if (!powered) {
      return false;  // nothing more happens after the power cut
    }
    ++erases;
    slots.erase(slot);
    return true;
  }

  std::map<std::size_t, std::string> slots;
  std::optional<std::size_t> power_fails_after;  // bytes of the next write
  bool powered = true;
  bool fail_writes = false;
  std::array<int, kConfigSlots> failing_reads{};  // how many more, per slot
  int reads = 0;
  int writes = 0;
  int erases = 0;
};

// Different bytes on every call, not random.
class CountingRandom final : public RandomSource {
 public:
  void fill(std::uint8_t* out, std::size_t size) override {
    ++calls;
    for (std::size_t i = 0; i < size; ++i) {
      out[i] = static_cast<std::uint8_t>(calls * 31 + i * 7);
    }
  }
  std::size_t calls = 0;
};

class FakeNetworkServices final : public NetworkServices {
 public:
  void start_time_sync(const NodeConfig& config) override {
    ++starts;
    running = true;
    ntp_servers = config.esp32->ntp_servers;
  }
  bool announce(const NodeConfig& config) override {
    ++announcements;
    if (failing_announcements > 0) {
      --failing_announcements;
      return false;
    }
    mdns_name = config.esp32->mdns_name;
    return true;
  }
  void stop() override {
    if (on_stop) {
      on_stop();
    }
    ++stops;
    running = false;
    mdns_name.clear();
  }
  std::optional<std::uint64_t> last_time_sync_ms() override { return synced_ms; }

  int starts = 0;
  int stops = 0;
  int announcements = 0;
  int failing_announcements = 0;  // how many more
  bool running = false;
  std::string mdns_name;  // as registered; empty when it is not
  std::function<void()> on_stop;
  std::vector<std::string> ntp_servers;
  std::optional<std::uint64_t> synced_ms;
};

class FakeUpdater final : public FirmwareUpdater {
 public:
  void enable(const std::string& given) override {
    password = given;
    enabled = true;
    if (current == State::Off) {
      current = State::Ready;
    }
  }
  void disable() override {
    enabled = false;
    if (current == State::Ready) {
      current = State::Off;
    }
  }
  State state() override { return current; }
  bool answer(bool allow) override {
    answers.push_back(allow);
    if (expires_before_answer) {
      expires_before_answer = false;
      current = State::Ready;  // as the update task does when it waited too long
    }
    if (current != State::Requested) {
      return false;
    }
    current = allow ? State::Installing : State::Ready;
    return true;
  }
  void acknowledge_failure() override { current = enabled ? State::Ready : State::Off; }

  State current = State::Off;
  bool enabled = false;
  std::string password;
  std::vector<bool> answers;
  bool expires_before_answer = false;
};

class FakeDevice final : public NodeDevice {
 public:
  void restart() override { ++restarts; }
  void log(std::string_view line) override { lines.emplace_back(line); }
  Json health() override {
    Json out = Json::object();
    out["free_heap_bytes"] = 123456;
    return out;
  }
  bool firmware_on_trial() override { return on_trial; }
  void confirm_firmware() override { ++confirmed; }
  void reject_firmware() override { ++rejected; }
  bool logged(std::string_view text) const {
    for (const std::string& line : lines) {
      if (line.find(text) != std::string::npos) {
        return true;
      }
    }
    return false;
  }

  bool on_trial = false;
  int confirmed = 0;
  int rejected = 0;
  int restarts = 0;
  std::vector<std::string> lines;
};

}  // namespace opengate::testing

#endif  // OPENGATE_TESTS_SIMULATED_ESP32_H

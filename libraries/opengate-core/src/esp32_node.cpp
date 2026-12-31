#include "opengate/esp32_node.h"

#include <algorithm>
#include <utility>

#include "opengate/text.h"

namespace opengate {
namespace {

// Time for the answer to reach the browser and for MQTT to close.
constexpr std::uint32_t kRestartAfterReplyMs = 1500;
constexpr std::uint32_t kRestartAfterUpdateMs = 1000;
// How long an update may wait for the role to become idle. The longest
// ordinary reasons are a two-second feedback window and a 2.5-second pattern.
constexpr std::uint64_t kUpdateWaitMs = 8000;
// A transfer takes well under a minute. The restart leaves the installed
// firmware in place: only a complete transfer changes what starts next.
constexpr std::uint64_t kUpdateLimitMs = 10 * 60 * 1000;
// How long a firmware that came over the network has to keep the main loop
// running before it stays for good.
constexpr std::uint64_t kTrialMs = 30 * 1000;
// Between two attempts to read the stored configuration.
constexpr std::uint32_t kLoadRetryMinMs = 1000;
constexpr std::uint32_t kLoadRetryMaxMs = 30 * 1000;
// Between two attempts to register the mDNS name.
constexpr std::uint64_t kAnnounceRetryMs = 30 * 1000;
constexpr std::size_t kMaxConsoleLine = 64;

constexpr char kConfigUnreadable[] =
    "The stored configuration cannot be read. The device stays out of service and tries again.";

// ESP32 roles receive only feedback and open commands (IMPLEMENTATION-PLAN §2).
constexpr std::size_t kInboundPayloadLimit = 1024;
constexpr std::size_t kInboundQueue = 8;

std::string setup_reason(StoredConfig::State state) {
  switch (state) {
    case StoredConfig::State::Valid:
      return "";
    case StoredConfig::State::Empty:
      return "This device has not been configured yet.";
    case StoredConfig::State::NeedsAdminPassword:
      return "The administrator password was reset. Set a new one to continue.";
    case StoredConfig::State::Invalid:
      return "The stored configuration is not valid for this firmware.";
    case StoredConfig::State::Damaged:
      return "The stored configuration is damaged.";
    case StoredConfig::State::Unreadable:
      return kConfigUnreadable;  // never leads to setup
  }
  return "";
}

const char* broker_problem(MqttFailure failure) {
  switch (failure) {
    case MqttFailure::NotAuthorized:
      return "The MQTT broker refused the user name or password.";
    case MqttFailure::NameNotFound:
      return "Nothing in the network answers to the name of the MQTT broker.";
    default:
      return "Not connected to the MQTT broker.";
  }
}

}  // namespace

Esp32Node::Esp32Node(Esp32Platform platform, NodeIdentity identity, NodeRole& role,
                     ConfigLimits limits)
    : platform_(std::move(platform)),
      identity_(std::move(identity)),
      role_(role),
      clock_(platform_.wall_clock, identity_.build_date_utc_ms),
      store_(platform_.config_flash, role.role(), limits),
      wifi_(platform_.wifi),
      web_(*this, platform_.random, limits) {
  role_.force_safe();
}

Esp32Node::~Esp32Node() {
  mqtt_.reset();  // before the transport it uses
}

void Esp32Node::begin() {
  role_.force_safe();
  on_trial_ = platform_.device.firmware_on_trial();
  load_configuration(platform_.monotonic_clock.now_ms());
}

void Esp32Node::load_configuration(std::uint64_t now) {
  const StoredConfig& stored = store_.load();
  if (stored.state == StoredConfig::State::Unreadable) {
    // This may be a configured device, so it must not offer its first setup
    // with the password that all devices share. The radio stays off.
    if (on_trial_ && now >= kTrialMs) {
      platform_.device.log("The new firmware cannot read the stored configuration; "
                           "going back to the previous firmware");
      restarted_ = true;
      platform_.device.reject_firmware();
      return;
    }
    if (!next_load_ms_) {
      platform_.device.log(kConfigUnreadable);
      load_backoff_ms_ = kLoadRetryMinMs;
    }
    next_load_ms_ = now + load_backoff_ms_;
    load_backoff_ms_ = std::min(load_backoff_ms_ * 2, kLoadRetryMaxMs);
    return;
  }
  next_load_ms_.reset();
  platform_.device.log(std::string("Configuration: ") + stored_config_state_name(stored.state));
  for (const ConfigIssue& issue : stored.issues) {
    platform_.device.log("  " + issue.field + " " + issue.message);
  }
  if (on_trial_ && !stored.config) {
    // Updates are only accepted while operating, so the configuration was
    // valid for the previous firmware. This one is for another role or cannot
    // read it, and in setup it could not be replaced over the network.
    platform_.device.log("The new firmware cannot use the stored configuration; "
                         "going back to the previous firmware");
    restarted_ = true;
    platform_.device.reject_firmware();
    return;
  }
  if (stored.config) {
    start_configured(*stored.config);
  } else {
    enter_setup(setup_reason(stored.state));
  }
}

void Esp32Node::start_configured(const NodeConfig& config) {
  transport_ = platform_.make_mqtt_transport(node_connect_options(config));
  ManagedMqttConfig mqtt = node_mqtt_config(config, role_.subscriptions(config));
  mqtt.inbound_queue_capacity = kInboundQueue;
  mqtt.max_inbound_payload = kInboundPayloadLimit;
  mqtt_ = std::make_unique<ManagedMqttClient>(*transport_, platform_.monotonic_clock,
                                              std::move(mqtt));
  mqtt_->suspend();  // until there is a network
  diagnostics_ = std::make_unique<DiagnosticPublisher>(
      *mqtt_, clock_, platform_.monotonic_clock, config.area, config.node_id);
  Json details = Json::object();
  details["reset_reason"] = identity_.reset_reason;
  details["firmware"] = identity_.firmware_version;
  details["device_id"] = identity_.device_id;
  diagnostics_->set_boot_record("Node started", std::move(details));
  role_.start(config, NodeServices{*mqtt_, clock_, platform_.monotonic_clock, *diagnostics_,
                                   platform_.random});
  started_ = true;
  wifi_.begin_station(config.esp32->wifi_candidates, ap_ssid(), ap_password(),
                      platform_.monotonic_clock.now_ms());
}

void Esp32Node::enter_setup(std::string reason) {
  setup_reason_ = std::move(reason);
  quiesce();
  if (network_up_) {
    network_down("Setup starts");
  }
  wifi_.begin_setup(ap_ssid(), ap_password(), platform_.monotonic_clock.now_ms());
  platform_.device.log("Setup: " + setup_reason_);
}

std::string Esp32Node::ap_ssid() const {
  return "OpenGate-" + identity_.device_id;
}

// The configured password also protects the access point of a node whose
// configuration has other faults.
std::string Esp32Node::ap_password() const {
  if (const Json* member = json_member(store_.current().document, "setup_ap_password")) {
    const std::optional<std::string> text = json_string(*member);
    if (text && text->size() >= 8 && text->size() <= 63 && is_printable_ascii(*text)) {
      return *text;
    }
  }
  return kDefaultSetupApPassword;
}

// --- main loop ---------------------------------------------------------------

void Esp32Node::poll() {
  const std::uint64_t now = platform_.monotonic_clock.now_ms();
  if (restarted_) {
    return;
  }
  if (restart_at_ms_ && now >= *restart_at_ms_) {
    restarted_ = true;
    role_.force_safe();
    if (on_trial_ && !next_load_ms_) {
      platform_.device.confirm_firmware();  // it works well enough to be told to restart
    }
    platform_.device.restart();
    return;
  }
  if (next_load_ms_) {
    if (now >= *next_load_ms_) {
      load_configuration(now);
    }
    if (next_load_ms_ || restarted_) {
      return;
    }
  }
  watch_clock();
  poll_trial(now);
  poll_update(now);
  wifi_.poll(now, role_idle(), web_.admin_active(now));
  if (wifi_.mode() != logged_mode_) {
    if (logged_mode_ == WifiMode::Recovery && wifi_.mode() == WifiMode::Station) {
      report_recovered_ = true;
    }
    logged_mode_ = wifi_.mode();
    platform_.device.log(std::string("Wi-Fi mode: ") + wifi_mode_name(logged_mode_));
    if (logged_mode_ == WifiMode::Recovery) {
      platform_.device.log("No network for 2 minutes. Recovery access point " + ap_ssid() +
                           ", http://192.168.1.1/");
    }
  }
  if (wifi_.ap_stuck() != logged_ap_stuck_) {
    logged_ap_stuck_ = wifi_.ap_stuck();
    if (logged_ap_stuck_) {
      platform_.device.log("Connected again, but the recovery access point is still on");
    }
  }
  if (network_up_ && !wifi_.online()) {
    network_down("Wi-Fi connection ended");
  } else if (network_up_ && wifi_.link().ip != network_ip_) {
    // Connections of the old address are dead, also if nobody has noticed yet.
    network_down("The address has changed");
  }
  if (wifi_.online() && !network_up_) {
    network_up(now);
  } else if (network_up_ && !announced_ && now >= next_announcement_ms_ && role_idle()) {
    announce(now);
  }
  update_operation();
  if (operational_) {
    if (!mqtt_->status().connected) {
      role_.interrupt();  // before the client cleans up after a loss
    }
    mqtt_->poll();
    watch_mqtt();
    diagnostics_->poll();
    send_reports();
    role_.poll();
  }
}

bool Esp32Node::role_idle() {
  return !installing_ && (!operational_ || role_.idle());
}

// Starts and stops the role and its MQTT session.
void Esp32Node::update_operation() {
  const bool allowed = started_ && setup_reason_.empty() && !installing_ && !restart_at_ms_ &&
                       wifi_.mode() == WifiMode::Station;
  if (!allowed && operational_) {
    quiesce();
  }
  operational_ = allowed;
  if (allowed && network_up_) {
    mqtt_->resume();
  }
}

// Ends what the role is doing, a transmission first, and closes its session.
// Its own disconnect rule ends a wait for feedback; force_safe() then makes
// sure.
void Esp32Node::quiesce() {
  role_.interrupt();
  if (mqtt_) {
    mqtt_->suspend();
    watch_mqtt();
  }
  if (operational_) {
    role_.poll();
    operational_ = false;
  }
  role_.force_safe();
}

void Esp32Node::network_up(std::uint64_t now) {
  network_up_ = true;
  const NodeConfig& config = *store_.current().config;
  const StationLink& link = wifi_.link();
  network_ip_ = link.ip;
  platform_.device.log("Connected to " + link.ssid + " (" + bssid_text(link.bssid) + ", " +
                       std::to_string(link.rssi_dbm) + " dBm), http://" + link.ip + "/");
  platform_.network.start_time_sync(config);
  platform_.updater.enable(config.esp32->ota_password);
  announce(now);
}

// Without its name the node works, but people do not find it.
void Esp32Node::announce(std::uint64_t now) {
  const NodeConfig& config = *store_.current().config;
  announced_ = platform_.network.announce(config);
  next_announcement_ms_ = now + kAnnounceRetryMs;
  platform_.device.log(announced_ ? "Registered as http://" + config.esp32->mdns_name + ".local/"
                                  : "The name " + config.esp32->mdns_name +
                                        ".local could not be registered; trying again in "
                                        "30 seconds");
}

void Esp32Node::network_down(std::string_view why) {
  role_.interrupt();  // everything below can take time
  network_up_ = false;
  announced_ = false;
  platform_.network.stop();
  platform_.updater.disable();
  if (mqtt_) {
    // The session is over now, not when TCP notices. The role sees the loss on
    // its next turn.
    mqtt_->suspend();
    watch_mqtt();
  }
  platform_.device.log(why);
}

void Esp32Node::poll_trial(std::uint64_t now) {
  // Confirming writes flash, which holds up interrupts: not during a
  // transmission, whose end is measured in one.
  if (on_trial_ && now >= kTrialMs && role_idle()) {
    on_trial_ = false;
    platform_.device.confirm_firmware();
    platform_.device.log("The new firmware works and stays installed");
  }
}

void Esp32Node::poll_update(std::uint64_t now) {
  switch (platform_.updater.state()) {
    case FirmwareUpdater::State::Off:
    case FirmwareUpdater::State::Ready:
      update_requested_ms_.reset();
      return;

    case FirmwareUpdater::State::Requested:
      if (!update_requested_ms_) {
        update_requested_ms_ = now;
      }
      if (!operational_ || now - *update_requested_ms_ >= kUpdateWaitMs) {
        platform_.updater.answer(false);
        update_requested_ms_.reset();
      } else if (role_.idle()) {
        installing_ = true;
        installing_since_ms_ = now;
        quiesce();
        if (platform_.updater.answer(true)) {
          platform_.device.log("Installing new firmware");
        } else {
          installing_ = false;  // update_operation() starts operating again
          platform_.device.log("The request to update expired before it was granted");
        }
        update_requested_ms_.reset();
      }
      return;

    case FirmwareUpdater::State::Installing:
      if (now - installing_since_ms_ >= kUpdateLimitMs && !restart_at_ms_) {
        schedule_restart(0, "the firmware update did not finish");
      }
      return;

    case FirmwareUpdater::State::Finished:
      if (!restart_at_ms_) {
        schedule_restart(kRestartAfterUpdateMs, "new firmware installed");
      }
      return;

    case FirmwareUpdater::State::Failed:
      platform_.updater.acknowledge_failure();
      platform_.device.log("The firmware update failed; the installed firmware continues");
      installing_ = false;
      update_requested_ms_.reset();
      report_update_failed_ = true;
      return;
  }
}

void Esp32Node::schedule_restart(std::uint32_t delay_ms, std::string_view why) {
  quiesce();
  restart_at_ms_ = platform_.monotonic_clock.now_ms() + delay_ms;
  platform_.device.log("Restarting: " + std::string(why));
}

// --- observations ------------------------------------------------------------

void Esp32Node::watch_mqtt() {
  const MqttStatus status = mqtt_->status();
  if (status.connected != logged_mqtt_connected_) {
    logged_mqtt_connected_ = status.connected;
    platform_.device.log(status.connected ? "MQTT: connected" : "MQTT: disconnected");
    logged_mqtt_failure_ = MqttFailure::None;
  }
  if (!status.connected && status.last_failure != logged_mqtt_failure_) {
    logged_mqtt_failure_ = status.last_failure;  // once per kind, not per attempt
    if (status.last_failure != MqttFailure::None) {
      platform_.device.log(std::string("MQTT: ") + mqtt_failure_name(status.last_failure));
    }
  }
}

void Esp32Node::watch_clock() {
  const bool ready = clock_.now_utc_ms().has_value();
  if (clock_checked_ && ready == clock_was_ready_) {
    return;
  }
  platform_.device.log(ready ? "Clock: ready"
                             : "Clock: not ready, earlier than the firmware's build date");
  // Ready from the start is the normal restart and needs no record.
  report_clock_ready_ = ready && clock_checked_;
  clock_checked_ = true;
  clock_was_ready_ = ready;
}

void Esp32Node::send_reports() {
  if (!mqtt_->status().connected || !diagnostics_->boot_reported()) {
    return;
  }
  if (std::exchange(report_clock_ready_, false)) {
    diagnostics_->report(DiagnosticLevel::Info, "clock_ready",
                         "The clock was not set after the start and is now synchronized");
  }
  if (std::exchange(report_recovered_, false)) {
    Json details = Json::object();
    details["recoveries"] = wifi_.counters().recoveries;
    diagnostics_->report(DiagnosticLevel::Warning, "wifi_recovered",
                         "Wi-Fi is back after more than two minutes without it",
                         std::move(details));
  }
  if (std::exchange(report_update_failed_, false)) {
    diagnostics_->report(DiagnosticLevel::Warning, "update_failed",
                         "A firmware update did not complete; the installed firmware continues");
  }
}

std::vector<std::string> Esp32Node::problems() {
  std::vector<std::string> out;
  if (!setup_reason_.empty()) {
    out.push_back(setup_reason_);
  }
  if (restart_at_ms_) {
    out.emplace_back("The device is about to restart.");
  }
  if (installing_) {
    out.emplace_back("A firmware update is being installed.");
  }
  if (next_load_ms_) {
    out.emplace_back(kConfigUnreadable);
  } else if (wifi_.closing_ap()) {
    out.emplace_back("The recovery access point is still on. Trying to switch it off.");
  } else if (setup_reason_.empty() && !wifi_.online()) {
    out.emplace_back("Not connected to Wi-Fi.");
  }
  if (operational_ && network_up_) {
    const MqttStatus status = mqtt_->status();
    if (!status.connected) {
      out.emplace_back(broker_problem(status.last_failure));
    } else if (status.subscriptions_refused > 0) {
      out.emplace_back("The MQTT broker refused a subscription.");
    } else if (!status.subscriptions_active) {
      out.emplace_back("Waiting for the MQTT broker to confirm the subscriptions.");
    }
  }
  if (setup_reason_.empty() && !clock_.now_utc_ms()) {
    out.emplace_back("The clock is not synchronized yet.");
  }
  for (std::string& problem : role_.problems()) {
    out.push_back(std::move(problem));
  }
  return out;
}

// --- web interface -----------------------------------------------------------

HttpResponse Esp32Node::handle_web(const HttpRequest& request) {
  return web_.handle(request, platform_.monotonic_clock.now_ms());
}

std::optional<std::string> Esp32Node::web_admin_password() {
  const Json* member = json_member(store_.current().document, "web_admin_password");
  std::optional<std::string> password =
      member != nullptr ? json_string(*member) : std::nullopt;
  return password && !password->empty() ? password : std::nullopt;
}

Json Esp32Node::web_overview() {
  const std::uint64_t now = platform_.monotonic_clock.now_ms();
  const StoredConfig& stored = store_.current();
  Json out = Json::object();
  out["role"] = role_name(role_.role());
  out["firmware_version"] = identity_.firmware_version;
  out["build_date_utc_ms"] = identity_.build_date_utc_ms;
  out["device_id"] = identity_.device_id;
  for (const char* name : {"area", "node_id"}) {
    const Json* value = json_member(stored.document, name);
    out[name] = value != nullptr && value->is_string() ? *value : Json(nullptr);
  }
  out["configuration"] = stored_config_state_name(stored.state);
  out["uptime_ms"] = now;
  out["reset_reason"] = identity_.reset_reason;

  Json reasons = Json::array();
  for (std::string& problem : problems()) {
    reasons.push_back(std::move(problem));
  }
  out["ready"] = reasons.empty();
  out["problems"] = std::move(reasons);

  Json wifi = Json::object();
  wifi["mode"] = wifi_mode_name(wifi_.mode());
  const StationLink& link = wifi_.link();
  if (wifi_.online()) {
    wifi["ip"] = link.ip;
    wifi["ssid"] = link.ssid;
    wifi["bssid"] = bssid_text(link.bssid);
    wifi["rssi_dbm"] = link.rssi_dbm;
    wifi["channel"] = link.channel;
    wifi["name"] = stored.config->esp32->mdns_name + ".local";
    wifi["name_registered"] = announced_;
  } else if (wifi_.mode() != WifiMode::Station) {
    wifi["ip"] = "192.168.1.1";
    wifi["access_point"] = ap_ssid();
  }
  const StationCounters& radio = wifi_.counters();
  wifi["connections"] = radio.connections;
  wifi["losses"] = radio.losses;
  wifi["roams"] = radio.roams;
  wifi["recoveries"] = radio.recoveries;
  out["wifi"] = std::move(wifi);

  Json broker = Json::object();
  broker["connected"] = false;
  if (mqtt_ && stored.config) {
    const MqttStatus status = mqtt_->status();
    const MqttCounters counters = mqtt_->counters();
    const BrokerEndpoint& endpoint = stored.config->mqtt_brokers[mqtt_->broker_index()];
    broker["address"] = endpoint.host + ":" + std::to_string(endpoint.port);
    broker["connected"] = status.connected;
    broker["subscribed"] = status.subscriptions_active;
    broker["last_failure"] = mqtt_failure_name(status.last_failure);
    broker["connections"] = counters.connections;
    broker["losses"] = status.losses;
  }
  out["broker"] = std::move(broker);

  Json clock = Json::object();
  const std::optional<std::int64_t> utc = clock_.now_utc_ms();
  clock["ready"] = utc.has_value();
  clock["utc_ms"] = utc ? Json(*utc) : Json(nullptr);
  const std::optional<std::uint64_t> synced = platform_.network.last_time_sync_ms();
  clock["synchronized_ms_ago"] = synced ? Json(now - *synced) : Json(nullptr);
  out["clock"] = std::move(clock);

  out["operation"] = role_.overview();
  out["health"] = platform_.device.health();
  return out;
}

ScanRequest Esp32Node::web_request_scan() {
  return wifi_.request_scan(platform_.monotonic_clock.now_ms(), role_idle());
}

SaveOutcome Esp32Node::web_save(const NodeConfig& config) {
  // Operation ends first: writing flash can stall the processor. If the write
  // fails, the next poll() starts operating again with the old configuration.
  quiesce();
  switch (store_.commit(config)) {
    case ConfigStore::CommitResult::Saved:
    case ConfigStore::CommitResult::Unchanged:
      schedule_restart(kRestartAfterReplyMs, "configuration saved");
      return SaveOutcome{true, ""};
    case ConfigStore::CommitResult::TooLarge:
      return SaveOutcome{false,
                         "The configuration is too large to store. Shorten or remove entries. "
                         "The previous one is still in force."};
    case ConfigStore::CommitResult::WriteFailed:
      break;
  }
  platform_.device.log("The configuration could not be written to flash");
  return SaveOutcome{false,
                     "The configuration could not be written to flash. The previous one is "
                     "still in force."};
}

void Esp32Node::web_restart() {
  schedule_restart(kRestartAfterReplyMs, "requested in the web interface");
}

std::optional<std::string> Esp32Node::web_locked() {
  if (installing_) {
    return "A firmware update is being installed.";
  }
  if (restart_at_ms_) {
    return "The device is about to restart.";
  }
  if (next_load_ms_) {
    return kConfigUnreadable;
  }
  return std::nullopt;
}

// --- serial console ----------------------------------------------------------

void Esp32Node::console_input(char c) {
  if (c == '\r' || c == '\n') {
    const std::string line = std::exchange(console_line_, std::string{});
    const bool overflow = std::exchange(console_overflow_, false);
    if (overflow) {
      platform_.device.log("Unknown command. Type help.");
    } else if (!line.empty()) {
      run_command(line);
    }
    return;
  }
  if (c == '\b' || c == '\x7f') {
    if (!console_line_.empty()) {
      console_line_.pop_back();
    }
    return;
  }
  if (console_line_.size() >= kMaxConsoleLine) {
    console_overflow_ = true;
    return;
  }
  console_line_.push_back(c);
}

void Esp32Node::run_command(std::string_view line) {
  while (!line.empty() && line.back() == ' ') {
    line.remove_suffix(1);
  }
  while (!line.empty() && line.front() == ' ') {
    line.remove_prefix(1);
  }
  NodeDevice& device = platform_.device;
  if (line == "help") {
    device.log("status             show what the node is doing");
    device.log("setup              start the setup access point until the next restart");
    device.log("reset-credentials  forget the administrator password and set the setup access");
    device.log("                   point password back to the default; keeps everything else");
    device.log("restart            restart; also leaves setup");
  } else if (line == "status") {
    print_status();
  } else if (installing_ || restart_at_ms_ || (next_load_ms_ && line != "restart")) {
    device.log(*web_locked());
  } else if (line == "setup") {
    if (setup_reason_.empty()) {
      enter_setup("Started from the serial console. Restart to leave.");
    } else {
      device.log("Already in setup. Access point " + ap_ssid());
    }
  } else if (line == "reset-credentials") {
    device.log("This removes the administrator password. To go ahead, type:");
    device.log("reset-credentials confirm");
  } else if (line == "reset-credentials confirm") {
    quiesce();
    switch (store_.reset_credentials()) {
      case ConfigStore::CommitResult::Saved:
        schedule_restart(kRestartAfterUpdateMs, "administrator password reset");
        break;
      case ConfigStore::CommitResult::Unchanged:
        device.log("Nothing to reset: the defaults are already in use");
        break;
      case ConfigStore::CommitResult::TooLarge:
      case ConfigStore::CommitResult::WriteFailed:
        device.log("The reset could not be written to flash; nothing was changed");
        break;
    }
  } else if (line == "restart") {
    schedule_restart(0, "requested on the serial console");
  } else {
    device.log("Unknown command. Type help.");  // not echoed: it could be a password
  }
}

void Esp32Node::print_status() {
  NodeDevice& device = platform_.device;
  device.log(std::string("OpenGate ") + role_name(role_.role()) + " " +
             identity_.firmware_version + ", device " + identity_.device_id);
  device.log(std::string("Configuration: ") + stored_config_state_name(store_.current().state));
  device.log(std::string("Wi-Fi mode: ") + wifi_mode_name(wifi_.mode()) +
             (wifi_.online() ? ", address " + wifi_.link().ip : std::string{}));
  const std::vector<std::string> reasons = problems();
  device.log(reasons.empty() ? "Ready" : "Not ready:");
  for (const std::string& reason : reasons) {
    device.log("  " + reason);
  }
}

}  // namespace opengate

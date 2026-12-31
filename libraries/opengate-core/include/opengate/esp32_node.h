// An ESP32 node as a whole (REQ-ESP32-COMMON): configuration, setup and
// recovery, network, MQTT session, clock, web interface, firmware update,
// serial commands and restarts, around one role (keypad or actuator).
//
// Portable: hardware and SDK services are behind the small interfaces below,
// which opengate-arduino implements for the ESP32 and the tests simulate. The
// firmware's loop() calls poll(); nothing here waits.
//
// The role operates only with a valid configuration in station mode. In setup
// and recovery, during a firmware update and before a restart it is not
// polled, its MQTT session is closed and its outputs are forced safe.
#ifndef OPENGATE_ESP32_NODE_H
#define OPENGATE_ESP32_NODE_H

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "opengate/build_date_clock.h"
#include "opengate/clock.h"
#include "opengate/config.h"
#include "opengate/config_store.h"
#include "opengate/diagnostic.h"
#include "opengate/json.h"
#include "opengate/mqtt_client.h"
#include "opengate/random.h"
#include "opengate/station_manager.h"
#include "opengate/web_app.h"

namespace opengate {

// What the role gets from the node. Valid until the program ends.
struct NodeServices {
  MqttClient& mqtt;
  WallClock& wall_clock;  // not ready while earlier than the firmware's build date
  MonotonicClock& monotonic_clock;
  DiagnosticPublisher& diagnostics;
  RandomSource& random;
};

// The keypad's or actuator's part of the firmware.
class NodeRole {
 public:
  virtual ~NodeRole() = default;
  virtual Role role() const = 0;
  virtual std::vector<MqttSubscription> subscriptions(const NodeConfig& config) = 0;
  // Once per boot, with a valid configuration.
  virtual void start(const NodeConfig& config, NodeServices services) = 0;
  // One turn of the main loop, also while the network is down. Called once more
  // right after the session was closed for one of the reasons above, so that
  // the role ends what it was doing.
  virtual void poll() = 0;
  // The connection is over or about to be closed: end at once what must not
  // outlive it, and remember that it was cut short. Called before the network
  // and MQTT cleanup, which can take time, and in every turn without a
  // connection.
  virtual void interrupt() {}
  // Nothing in progress that a Wi-Fi scan or an update could disturb.
  virtual bool idle() = 0;
  // Outputs to their safe level (RF LOW). At any time, also before start().
  virtual void force_safe() = 0;
  // Counters and health for the Overview tab; no codes, no secrets.
  virtual Json overview() = 0;
  // Why the role cannot operate, for people; empty when it can.
  virtual std::vector<std::string> problems() = 0;
};

// mDNS, NTP: whatever needs the station's network.
class NetworkServices {
 public:
  virtual ~NetworkServices() = default;
  // Each time the station gets an address: asks for the time now, then
  // regularly.
  virtual void start_time_sync(const NodeConfig& config) = 0;
  // Registers the node's name and its web and update services in mDNS, again
  // if they were registered before. False when not all of it is registered.
  virtual bool announce(const NodeConfig& config) = 0;
  // The network is gone: nothing is announced any more.
  virtual void stop() = 0;
  // Uptime of the last time synchronization, if there was one.
  virtual std::optional<std::uint64_t> last_time_sync_ms() = 0;
};

// Password-protected firmware update over the network. The transfer runs
// beside the main loop, but only after the node has agreed.
class FirmwareUpdater {
 public:
  enum class State {
    Off,         // not accepting updates
    Ready,
    Requested,   // an authenticated client waits for answer()
    Installing,
    Finished,    // the new firmware starts with the next restart
    Failed,      // until acknowledge_failure(); the running firmware stays
  };
  virtual ~FirmwareUpdater() = default;
  virtual void enable(const std::string& password) = 0;
  virtual void disable() = 0;
  virtual State state() = 0;
  // False when the request had already expired: nothing will be installed.
  virtual bool answer(bool allow) = 0;
  virtual void acknowledge_failure() = 0;
};

class NodeDevice {
 public:
  virtual ~NodeDevice() = default;
  virtual void restart() = 0;
  // One line on the USB serial console. Never contains a secret.
  virtual void log(std::string_view line) = 0;
  // Free memory and the like, for the Overview tab.
  virtual Json health() = 0;

  // The first start of a firmware that came over the network, until it is
  // confirmed. A restart before that brings the previous firmware back.
  virtual bool firmware_on_trial() = 0;
  virtual void confirm_firmware() = 0;
  // Restarts with the previous firmware.
  virtual void reject_firmware() = 0;
};

struct NodeIdentity {
  std::string device_id;  // station MAC address, 12 uppercase hex digits
  std::string firmware_version;
  std::int64_t build_date_utc_ms = 0;  // 00:00 UTC of the build day
  std::string reset_reason;
};

// All of it must outlive the node.
struct Esp32Platform {
  MonotonicClock& monotonic_clock;  // since boot
  WallClock& wall_clock;            // as the chip has it, set or not
  ConfigFlash& config_flash;
  WifiRadio& wifi;
  RandomSource& random;
  NetworkServices& network;
  FirmwareUpdater& updater;
  NodeDevice& device;
  std::function<std::unique_ptr<MqttTransport>(const MqttConnectOptions&)> make_mqtt_transport;
};

class Esp32Node final : private WebBackend {
 public:
  Esp32Node(Esp32Platform platform, NodeIdentity identity, NodeRole& role,
            ConfigLimits limits = ConfigLimits{});
  ~Esp32Node() override;

  Esp32Node(const Esp32Node&) = delete;
  Esp32Node& operator=(const Esp32Node&) = delete;

  // Reads the configuration and starts in station or setup mode.
  void begin();
  void poll();

  // One request of the web interface; call from the main loop.
  HttpResponse handle_web(const HttpRequest& request);
  // One character typed on the serial console.
  void console_input(char c);

  WifiMode wifi_mode() const { return wifi_.mode(); }
  bool operational() const { return operational_; }
  bool installing() const { return installing_; }
  bool restarting() const { return restart_at_ms_.has_value(); }
  const StationManager& wifi() const { return wifi_; }
  const ConfigStore& store() const { return store_; }
  MqttClient* mqtt() { return mqtt_.get(); }
  // Everything that currently keeps the node from operating.
  std::vector<std::string> problems();

 private:
  // WebBackend
  Role web_role() override { return role_.role(); }
  std::optional<std::string> web_admin_password() override;
  Json web_overview() override;
  Json web_stored_document() override { return store_.current().document; }
  const ScanReport& web_scan_report() override { return wifi_.scan_report(); }
  ScanRequest web_request_scan() override;
  SaveOutcome web_save(const NodeConfig& config) override;
  void web_restart() override;
  std::optional<std::string> web_locked() override;

  void load_configuration(std::uint64_t now);
  void start_configured(const NodeConfig& config);
  void enter_setup(std::string reason);
  std::string ap_ssid() const;
  std::string ap_password() const;
  bool role_idle();
  void poll_update(std::uint64_t now);
  void poll_trial(std::uint64_t now);
  void update_operation();
  void quiesce();
  void network_up(std::uint64_t now);
  void network_down(std::string_view why);
  void announce(std::uint64_t now);
  void watch_mqtt();
  void watch_clock();
  void send_reports();
  void schedule_restart(std::uint32_t delay_ms, std::string_view why);
  void run_command(std::string_view line);
  void print_status();

  Esp32Platform platform_;
  const NodeIdentity identity_;
  NodeRole& role_;
  BuildDateClock clock_;
  ConfigStore store_;
  StationManager wifi_;
  WebApp web_;

  std::unique_ptr<MqttTransport> transport_;
  std::unique_ptr<ManagedMqttClient> mqtt_;
  std::unique_ptr<DiagnosticPublisher> diagnostics_;

  // Set while the stored configuration cannot be read: when to try again.
  std::optional<std::uint64_t> next_load_ms_;
  std::uint32_t load_backoff_ms_ = 0;
  bool started_ = false;       // the role runs with a valid configuration
  std::string setup_reason_;   // empty: not in setup
  bool operational_ = false;
  bool network_up_ = false;
  std::string network_ip_;     // the address the services were started with
  bool announced_ = false;     // mDNS
  std::uint64_t next_announcement_ms_ = 0;
  bool installing_ = false;
  std::uint64_t installing_since_ms_ = 0;
  bool on_trial_ = false;
  std::optional<std::uint64_t> update_requested_ms_;
  std::optional<std::uint64_t> restart_at_ms_;
  bool restarted_ = false;

  // For log lines and one-time diagnostics on changes.
  WifiMode logged_mode_ = WifiMode::Off;
  bool logged_ap_stuck_ = false;
  bool logged_mqtt_connected_ = false;
  MqttFailure logged_mqtt_failure_ = MqttFailure::None;
  bool clock_was_ready_ = false;
  bool clock_checked_ = false;
  bool report_recovered_ = false;
  bool report_clock_ready_ = false;
  bool report_update_failed_ = false;

  std::string console_line_;
  bool console_overflow_ = false;
};

}  // namespace opengate

#endif  // OPENGATE_ESP32_NODE_H

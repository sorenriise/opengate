// Node configuration model and validation (REQ-NODE-CONFIGURATION §2-§3).
//
// One model for every node: the Pi services read it from a JSON file, the
// ESP32 firmware will fill it from its web form and NVS (M4). Both paths end
// in validate_node_config(), so a rule exists once.
//
// Issue texts name the field and the rule, never the value, so they are safe
// to print even for secret fields.
#ifndef OPENGATE_CONFIG_H
#define OPENGATE_CONFIG_H

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "opengate/json.h"

namespace opengate {

inline constexpr int kConfigSchemaVersion = 1;
inline constexpr std::uint16_t kDefaultMqttPort = 1883;
// Eight of them must fit into the stored configuration (config_store.h).
inline constexpr std::size_t kMaxBrokerHostLength = 80;
inline constexpr char kDefaultSetupApPassword[] = "12345678";

enum class Role { Keypad, Actuator, Validator, CodeManager, Logger };

// "keypad", "actuator", "validator", "code_manager", "logger".
const char* role_name(Role role);
std::optional<Role> role_from_name(std::string_view name);

// Which platform subset of the schema applies (§2.2 or §2.3).
enum class Platform { Esp32, Pi };

struct BrokerEndpoint {
  std::string host;  // host name, such as opengate-pi5.local, or IPv4 address
  std::uint16_t port = kDefaultMqttPort;
};

struct WifiCandidate {
  std::string ssid;
  std::string password;  // secret
};

// §2.2, ESP32 nodes only.
struct Esp32Config {
  std::vector<WifiCandidate> wifi_candidates;
  std::string mdns_name;
  std::vector<std::string> ntp_servers;
  std::string web_admin_password;  // secret
  std::string ota_password;        // secret
  std::string setup_ap_password = kDefaultSetupApPassword;  // secret
};

// §3.1
struct KeypadConfig {
  std::array<int, 4> row_gpios{{-1, -1, -1, -1}};
  std::array<int, 3> column_gpios{{-1, -1, -1}};
  int backlight_gpio = -1;
  bool backlight_active_high = true;
};

enum class BitOrder { MsbFirst, LsbFirst };

// §3.2. Durations in microseconds.
struct ActuatorConfig {
  int tx_gpio = -1;
  std::uint8_t rf_key = 0;  // secret
  BitOrder bit_order = BitOrder::MsbFirst;
  std::uint32_t repeat_count = 5;
  std::uint32_t inter_frame_gap_us = 40000;
  std::uint32_t preamble_high_us = 5000;
  std::uint32_t preamble_low_us = 5000;
  std::uint32_t zero_high_us = 600;
  std::uint32_t zero_low_us = 3400;
  std::uint32_t one_high_us = 2200;
  std::uint32_t one_low_us = 1800;
  std::uint32_t consumed_id_capacity = 256;
};

// §3.3
struct ValidatorConfig {
  std::string data_dir;
};

// §3.6
struct LoggerConfig {
  std::string site;
  std::vector<std::string> log_topics;
  std::string log_file;
};

struct NodeConfig {
  int schema_version = kConfigSchemaVersion;
  Role role = Role::Logger;
  std::string area;
  std::string node_id;
  std::string client_id;
  std::vector<BrokerEndpoint> mqtt_brokers;
  std::string mqtt_username;
  std::string mqtt_password;  // secret

  std::optional<Esp32Config> esp32;        // ESP32 platform
  std::optional<KeypadConfig> keypad;      // role keypad
  std::optional<ActuatorConfig> actuator;  // role actuator
  std::optional<ValidatorConfig> validator;
  std::optional<LoggerConfig> logger;
};

// Bounds that depend on the board: the ESP32-C3 Super Mini (REQ-NODE-CONFIGURATION
// §7). The electrical limits of a given transmitter are not among them: those
// are measured on the bench.
struct ConfigLimits {
  // The header pins that are not USB. 2, 8 and 9 also select how the chip
  // starts, and 20 and 21 are its serial port.
  std::vector<int> usable_gpios{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 20, 21};
  // For the transmitter only pins that nothing pulls or drives HIGH while the
  // chip starts: not the pins above, and not 6, which has a pull-up at reset.
  std::vector<int> tx_gpios{0, 1, 3, 4, 5, 7, 10};
  std::uint32_t max_repeat_count = 20;
  // Every sequence within these two bounds fits into the chip's pulse memory
  // (kMaxRfSymbols).
  std::uint64_t max_schedule_us = 1500000;
  std::uint32_t max_consumed_id_capacity = 1024;
};

struct ConfigIssue {
  std::string field;    // e.g. "mqtt_brokers[0].port"; empty for the document
  std::string message;  // the rule that was broken; never a value
};

struct ConfigParseResult {
  std::optional<NodeConfig> config;  // set only when there are no issues
  std::vector<ConfigIssue> issues;
  bool ok() const { return config.has_value(); }
};

// Reads a configuration document for the program with role `program_role`.
// Rejects wrong types, unknown keys, missing installer-supplied fields and
// every value rule; missing defaultable fields take their default.
ConfigParseResult parse_node_config(const Json& document, Role program_role, Platform platform,
                                    const ConfigLimits& limits = ConfigLimits{});

// As above from UTF-8 JSON text (at most `max_bytes`).
ConfigParseResult parse_node_config_text(std::string_view text, Role program_role,
                                         Platform platform,
                                         const ConfigLimits& limits = ConfigLimits{},
                                         std::size_t max_bytes = 65536);

// Value rules for an already typed configuration. An empty result means valid.
std::vector<ConfigIssue> validate_node_config(const NodeConfig& config, Platform platform,
                                              const ConfigLimits& limits = ConfigLimits{});

enum class SecretMode {
  Include,  // for persisting; never log the result
  Redact,   // every secret replaced by the string "<redacted>"
};

// The configuration as a JSON object with the schema's field names.
Json node_config_to_json(const NodeConfig& config, SecretMode secrets);

// Every secret string in the configuration, for a log redactor.
std::vector<std::string> config_secret_values(const NodeConfig& config);

// Duration of one bit slot and of the complete RF schedule (preamble once,
// `repeat_count` frames of 8 bits, a gap between frames). nullopt when the
// zero and one slots differ or the arithmetic overflows.
std::optional<std::uint64_t> actuator_bit_slot_us(const ActuatorConfig& config);
std::optional<std::uint64_t> actuator_schedule_us(const ActuatorConfig& config);

// Stub Logger subscription rules (REQ-ARCHIVE-NODE §3). The first returns why
// `filter` may not be subscribed in `area`, or nullopt when it is allowed.
std::optional<std::string> logger_filter_problem(std::string_view area, std::string_view filter);
// True when `topic` must never be logged: credential management, raw keypad,
// QR or ALPR input.
bool logger_topic_is_excluded(std::string_view area, std::string_view topic);

}  // namespace opengate

#endif  // OPENGATE_CONFIG_H

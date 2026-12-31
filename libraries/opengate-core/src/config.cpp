#include "opengate/config.h"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <utility>

#include "opengate/text.h"
#include "opengate/topics.h"

namespace opengate {
namespace {

constexpr char kRedacted[] = "<redacted>";
constexpr std::size_t kMaxPathBytes = 4096;
constexpr std::size_t kMaxLogTopics = 64;

std::string indexed(std::string_view name, std::size_t index) {
  std::string out(name);
  out.append("[").append(std::to_string(index)).append("]");
  return out;
}

std::string range_message(std::int64_t minimum, std::int64_t maximum) {
  return "must be an integer from " + std::to_string(minimum) + " to " + std::to_string(maximum);
}

// ---------------------------------------------------------------------------
// Decoding: JSON document -> typed fields. Reports types, missing fields and
// unknown keys. Value rules live in validate_node_config().
// ---------------------------------------------------------------------------

class ObjectReader {
 public:
  ObjectReader(const Json& object, std::string prefix, std::vector<ConfigIssue>& issues)
      : object_(object), prefix_(std::move(prefix)), issues_(issues) {}

  std::string path(std::string_view key) const { return prefix_ + std::string(key); }

  void issue(std::string_view key, std::string message) {
    issues_.push_back(ConfigIssue{path(key), std::move(message)});
  }

  // The member, remembered as a known key. nullptr when absent.
  const Json* take(std::string_view key) {
    known_.emplace_back(key);
    return json_member(object_, key);
  }

  const Json* require(std::string_view key) {
    const Json* value = take(key);
    if (value == nullptr) {
      issue(key, "is required");
    }
    return value;
  }

  // `required` false: a missing member leaves `out` at its default.
  void read_string(std::string_view key, bool required, std::string& out) {
    const Json* value = required ? require(key) : take(key);
    if (value == nullptr) {
      return;
    }
    if (std::optional<std::string> text = json_string(*value)) {
      out = std::move(*text);
    } else {
      issue(key, "must be a string");
    }
  }

  void read_bool(std::string_view key, bool required, bool& out) {
    const Json* value = required ? require(key) : take(key);
    if (value == nullptr) {
      return;
    }
    if (const std::optional<bool> flag = json_bool(*value)) {
      out = *flag;
    } else {
      issue(key, "must be true or false");
    }
  }

  template <typename Int>
  void read_int(std::string_view key, bool required, std::int64_t minimum, std::int64_t maximum,
                Int& out) {
    const Json* value = required ? require(key) : take(key);
    if (value == nullptr) {
      return;
    }
    read_int_value(*value, path(key), minimum, maximum, out);
  }

  template <typename Int>
  void read_int_value(const Json& value, const std::string& field, std::int64_t minimum,
                      std::int64_t maximum, Int& out) {
    const std::optional<std::int64_t> number = json_int(value);
    if (!number || *number < minimum || *number > maximum) {
      issues_.push_back(ConfigIssue{field, range_message(minimum, maximum)});
      return;
    }
    out = static_cast<Int>(*number);
  }

  // The member as an array, or nullptr (with an issue when present but not an
  // array, or missing and required).
  const Json* read_array(std::string_view key, bool required) {
    const Json* value = required ? require(key) : take(key);
    if (value != nullptr && !value->is_array()) {
      issue(key, "must be an array");
      return nullptr;
    }
    return value;
  }

  // Reports every member that no reader asked for.
  void finish() {
    if (!object_.is_object()) {
      return;
    }
    for (auto it = object_.begin(); it != object_.end(); ++it) {
      if (std::find(known_.begin(), known_.end(), it.key()) == known_.end()) {
        // Only the name is reported, never the value.
        const std::string& name = it.key();
        if (is_printable_ascii(name) && name.size() <= 64) {
          issue(name, "is not a known field for this node");
        } else {
          issue("", "contains an unknown field with an unprintable or overlong name");
        }
      }
    }
  }

 private:
  const Json& object_;
  std::string prefix_;
  std::vector<ConfigIssue>& issues_;
  std::vector<std::string> known_;
};

void read_string_array(ObjectReader& reader, std::string_view key, std::vector<std::string>& out) {
  const Json* array = reader.read_array(key, /*required=*/true);
  if (array == nullptr) {
    return;
  }
  std::size_t index = 0;
  for (const Json& item : *array) {
    if (std::optional<std::string> text = json_string(item)) {
      out.push_back(std::move(*text));
    } else {
      reader.issue(indexed(key, index), "must be a string");
      out.emplace_back();
    }
    ++index;
  }
}

template <std::size_t N>
void read_gpio_array(ObjectReader& reader, std::string_view key, std::array<int, N>& out) {
  const Json* array = reader.read_array(key, /*required=*/true);
  if (array == nullptr) {
    return;
  }
  if (array->size() != N) {
    reader.issue(key, "must have exactly " + std::to_string(N) + " GPIO numbers");
    return;
  }
  std::size_t index = 0;
  for (const Json& item : *array) {
    reader.read_int_value(item, reader.path(indexed(key, index)), 0, 255, out[index]);
    ++index;
  }
}

void decode_brokers(ObjectReader& reader, std::vector<ConfigIssue>& issues,
                    std::vector<BrokerEndpoint>& out) {
  const Json* array = reader.read_array("mqtt_brokers", /*required=*/true);
  if (array == nullptr) {
    return;
  }
  std::size_t index = 0;
  for (const Json& item : *array) {
    const std::string field = indexed("mqtt_brokers", index);
    BrokerEndpoint endpoint;
    if (!item.is_object()) {
      issues.push_back(ConfigIssue{field, "must be an object with host and port"});
    } else {
      ObjectReader entry(item, field + ".", issues);
      entry.read_string("host", /*required=*/true, endpoint.host);
      entry.read_int("port", /*required=*/false, 1, 65535, endpoint.port);
      entry.finish();
    }
    out.push_back(std::move(endpoint));
    ++index;
  }
}

void decode_esp32(ObjectReader& reader, std::vector<ConfigIssue>& issues, Esp32Config& out) {
  if (const Json* array = reader.read_array("wifi_candidates", /*required=*/true)) {
    std::size_t index = 0;
    for (const Json& item : *array) {
      const std::string field = indexed("wifi_candidates", index);
      WifiCandidate candidate;
      if (!item.is_object()) {
        issues.push_back(ConfigIssue{field, "must be an object with ssid and password"});
      } else {
        ObjectReader entry(item, field + ".", issues);
        entry.read_string("ssid", /*required=*/true, candidate.ssid);
        entry.read_string("password", /*required=*/true, candidate.password);
        entry.finish();
      }
      out.wifi_candidates.push_back(std::move(candidate));
      ++index;
    }
  }
  reader.read_string("mdns_name", /*required=*/true, out.mdns_name);
  read_string_array(reader, "ntp_servers", out.ntp_servers);
  reader.read_string("web_admin_password", /*required=*/true, out.web_admin_password);
  reader.read_string("ota_password", /*required=*/true, out.ota_password);
  reader.read_string("setup_ap_password", /*required=*/false, out.setup_ap_password);
}

void decode_keypad(ObjectReader& reader, KeypadConfig& out) {
  read_gpio_array(reader, "row_gpios", out.row_gpios);
  read_gpio_array(reader, "column_gpios", out.column_gpios);
  reader.read_int("backlight_gpio", /*required=*/true, 0, 255, out.backlight_gpio);
  reader.read_bool("backlight_active_high", /*required=*/true, out.backlight_active_high);
}

void decode_actuator(ObjectReader& reader, ActuatorConfig& out) {
  constexpr std::int64_t kMaxU32 = std::numeric_limits<std::uint32_t>::max();
  reader.read_int("tx_gpio", /*required=*/true, 0, 255, out.tx_gpio);
  reader.read_int("rf_key", /*required=*/true, 0, 255, out.rf_key);
  if (const Json* value = reader.take("bit_order")) {
    const std::optional<std::string> text = json_string(*value);
    if (text && *text == "msb_first") {
      out.bit_order = BitOrder::MsbFirst;
    } else if (text && *text == "lsb_first") {
      out.bit_order = BitOrder::LsbFirst;
    } else {
      reader.issue("bit_order", "must be \"msb_first\" or \"lsb_first\"");
    }
  }
  reader.read_int("repeat_count", false, 1, kMaxU32, out.repeat_count);
  reader.read_int("inter_frame_gap_us", false, 0, kMaxU32, out.inter_frame_gap_us);
  reader.read_int("preamble_high_us", false, 1, kMaxU32, out.preamble_high_us);
  reader.read_int("preamble_low_us", false, 1, kMaxU32, out.preamble_low_us);
  reader.read_int("zero_high_us", false, 1, kMaxU32, out.zero_high_us);
  reader.read_int("zero_low_us", false, 1, kMaxU32, out.zero_low_us);
  reader.read_int("one_high_us", false, 1, kMaxU32, out.one_high_us);
  reader.read_int("one_low_us", false, 1, kMaxU32, out.one_low_us);
  reader.read_int("consumed_id_capacity", false, 1, kMaxU32, out.consumed_id_capacity);
}

// ---------------------------------------------------------------------------
// Validation of typed values.
// ---------------------------------------------------------------------------

class Checker {
 public:
  explicit Checker(std::vector<ConfigIssue>& issues) : issues_(issues) {}

  void fail(std::string field, std::string message) {
    issues_.push_back(ConfigIssue{std::move(field), std::move(message)});
  }

  void identifier(const std::string& field, const std::string& value) {
    if (!is_valid_identifier(value)) {
      fail(field, "must be 1-64 ASCII letters, digits, underscores or hyphens");
    }
  }

  void printable_utf8(const std::string& field, const std::string& value, std::size_t minimum,
                      std::size_t maximum) {
    if (value.size() < minimum || value.size() > maximum || !is_printable_utf8(value)) {
      fail(field, "must be " + std::to_string(minimum) + "-" + std::to_string(maximum) +
                      " bytes of printable UTF-8 without control characters");
    }
  }

  void printable_ascii(const std::string& field, const std::string& value, std::size_t minimum,
                       std::size_t maximum) {
    if (value.size() < minimum || value.size() > maximum || !is_printable_ascii(value)) {
      fail(field, "must be " + std::to_string(minimum) + "-" + std::to_string(maximum) +
                      " printable ASCII characters");
    }
  }

  void absolute_path(const std::string& field, const std::string& value) {
    if (value.size() < 2 || value.size() > kMaxPathBytes || value.front() != '/' ||
        value.find('\0') != std::string::npos || !is_printable_utf8(value)) {
      fail(field, "must be an absolute filesystem path");
    }
  }

  void gpio(const std::string& field, int value, const ConfigLimits& limits) {
    if (std::find(limits.usable_gpios.begin(), limits.usable_gpios.end(), value) ==
        limits.usable_gpios.end()) {
      fail(field, "is not a usable GPIO on this board");
    }
  }

  void tx_gpio(const std::string& field, int value, const ConfigLimits& limits) {
    if (std::find(limits.tx_gpios.begin(), limits.tx_gpios.end(), value) !=
        limits.tx_gpios.end()) {
      return;
    }
    std::string allowed;
    for (const int gpio : limits.tx_gpios) {
      allowed += (allowed.empty() ? "" : ", ") + std::to_string(gpio);
    }
    fail(field, "must be a GPIO that stays LOW while the chip starts: one of " + allowed);
  }

 private:
  std::vector<ConfigIssue>& issues_;
};

bool is_mdns_label(const std::string& name) {
  if (name.empty() || name.size() > 63 || name.front() == '-' || name.back() == '-') {
    return false;
  }
  for (const char c : name) {
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) {
      return false;
    }
  }
  return true;
}

// What is wrong with a broker's host, or nullptr.
const char* broker_host_problem(std::string_view host, Platform platform) {
  const bool local = equal_ignoring_case(host, "localhost");
  if (platform == Platform::Pi) {
    // The services run on the broker's own machine. Looking up another name
    // could hold up their main loop.
    return local || is_ipv4_address(host) ? nullptr : "must be localhost or an IPv4 address";
  }
  if (local || (is_ipv4_address(host) && host.substr(0, 4) == "127.")) {
    return "means this device itself; enter the name or the address of the Raspberry Pi";
  }
  return is_host(host) && host.size() <= kMaxBrokerHostLength
             ? nullptr
             : "must be a host name of 1-80 characters or an IPv4 address";
}

void validate_esp32(const NodeConfig& config, const Esp32Config& esp, Checker& check) {
  if (esp.wifi_candidates.empty() || esp.wifi_candidates.size() > 8) {
    check.fail("wifi_candidates", "must list 1-8 networks");
  }
  for (std::size_t i = 0; i < esp.wifi_candidates.size(); ++i) {
    const WifiCandidate& candidate = esp.wifi_candidates[i];
    const std::string field = indexed("wifi_candidates", i);
    if (candidate.ssid.empty() || candidate.ssid.size() > 32 || !is_valid_utf8(candidate.ssid)) {
      check.fail(field + ".ssid", "must be 1-32 bytes of UTF-8");
    }
    check.printable_ascii(field + ".password", candidate.password, 8, 63);
    for (std::size_t k = 0; k < i; ++k) {
      if (esp.wifi_candidates[k].ssid == candidate.ssid) {
        check.fail(field + ".ssid", "repeats an earlier network; SSIDs must be unique");
        break;
      }
    }
  }
  if (!is_mdns_label(esp.mdns_name)) {
    check.fail("mdns_name",
               "must be one DNS label: 1-63 lower-case letters, digits or hyphens, not starting "
               "or ending with a hyphen, without .local");
  }
  if (esp.ntp_servers.empty() || esp.ntp_servers.size() > 3) {
    check.fail("ntp_servers", "must list 1-3 servers");
  }
  for (std::size_t i = 0; i < esp.ntp_servers.size(); ++i) {
    const std::string& server = esp.ntp_servers[i];
    if (!is_host(server)) {
      check.fail(indexed("ntp_servers", i), "must be a host name or an IPv4 address");
    }
    for (std::size_t k = 0; k < i; ++k) {
      if (esp.ntp_servers[k] == server) {
        check.fail(indexed("ntp_servers", i), "repeats an earlier server");
        break;
      }
    }
  }
  check.printable_ascii("web_admin_password", esp.web_admin_password, 12, 64);
  check.printable_ascii("ota_password", esp.ota_password, 12, 64);
  check.printable_ascii("setup_ap_password", esp.setup_ap_password, 8, 63);
  if (!esp.web_admin_password.empty()) {
    if (esp.web_admin_password == esp.ota_password) {
      check.fail("ota_password", "must differ from web_admin_password");
    }
    if (esp.web_admin_password == config.mqtt_password) {
      check.fail("web_admin_password", "must differ from mqtt_password");
    }
  }
  if (!esp.ota_password.empty() && esp.ota_password == config.mqtt_password) {
    check.fail("ota_password", "must differ from mqtt_password");
  }
}

void validate_keypad(const KeypadConfig& keypad, const ConfigLimits& limits, Checker& check) {
  std::vector<std::pair<std::string, int>> pins;
  for (std::size_t i = 0; i < keypad.row_gpios.size(); ++i) {
    pins.emplace_back(indexed("row_gpios", i), keypad.row_gpios[i]);
  }
  for (std::size_t i = 0; i < keypad.column_gpios.size(); ++i) {
    pins.emplace_back(indexed("column_gpios", i), keypad.column_gpios[i]);
  }
  pins.emplace_back("backlight_gpio", keypad.backlight_gpio);
  for (std::size_t i = 0; i < pins.size(); ++i) {
    check.gpio(pins[i].first, pins[i].second, limits);
    for (std::size_t k = 0; k < i; ++k) {
      if (pins[k].second == pins[i].second) {
        check.fail(pins[i].first, "uses the same GPIO as " + pins[k].first);
        break;
      }
    }
  }
}

bool checked_add(std::uint64_t a, std::uint64_t b, std::uint64_t& out) {
  if (a > std::numeric_limits<std::uint64_t>::max() - b) {
    return false;
  }
  out = a + b;
  return true;
}

bool checked_mul(std::uint64_t a, std::uint64_t b, std::uint64_t& out) {
  if (a != 0 && b > std::numeric_limits<std::uint64_t>::max() / a) {
    return false;
  }
  out = a * b;
  return true;
}

void validate_actuator(const ActuatorConfig& actuator, const ConfigLimits& limits, Checker& check) {
  check.tx_gpio("tx_gpio", actuator.tx_gpio, limits);
  const auto positive = [&](const char* field, std::uint32_t value) {
    if (value == 0) {
      check.fail(field, "must be a positive integer");
    }
  };
  positive("repeat_count", actuator.repeat_count);
  positive("preamble_high_us", actuator.preamble_high_us);
  positive("preamble_low_us", actuator.preamble_low_us);
  positive("zero_high_us", actuator.zero_high_us);
  positive("zero_low_us", actuator.zero_low_us);
  positive("one_high_us", actuator.one_high_us);
  positive("one_low_us", actuator.one_low_us);
  positive("consumed_id_capacity", actuator.consumed_id_capacity);

  if (actuator.repeat_count > limits.max_repeat_count) {
    check.fail("repeat_count", "exceeds the supported maximum of " +
                                   std::to_string(limits.max_repeat_count) + " frames");
  }
  if (actuator.consumed_id_capacity > limits.max_consumed_id_capacity) {
    check.fail("consumed_id_capacity", "exceeds the supported maximum of " +
                                           std::to_string(limits.max_consumed_id_capacity));
  }
  if (!actuator_bit_slot_us(actuator)) {
    check.fail("one_high_us",
               "zero and one must have the same total duration "
               "(zero_high_us + zero_low_us = one_high_us + one_low_us)");
  } else {
    const std::optional<std::uint64_t> total = actuator_schedule_us(actuator);
    if (!total || *total > limits.max_schedule_us) {
      check.fail("repeat_count", "the complete RF schedule exceeds the supported maximum of " +
                                     std::to_string(limits.max_schedule_us) + " microseconds");
    }
  }
}

void validate_logger(const NodeConfig& config, const LoggerConfig& logger, Checker& check) {
  check.printable_utf8("site", logger.site, 1, 128);
  if (logger.log_topics.empty() || logger.log_topics.size() > kMaxLogTopics) {
    check.fail("log_topics", "must list 1-" + std::to_string(kMaxLogTopics) + " topic filters");
  }
  for (std::size_t i = 0; i < logger.log_topics.size(); ++i) {
    const std::string field = indexed("log_topics", i);
    if (std::optional<std::string> problem =
            logger_filter_problem(config.area, logger.log_topics[i])) {
      check.fail(field, std::move(*problem));
      continue;
    }
    for (std::size_t k = 0; k < i; ++k) {
      if (logger.log_topics[k] == logger.log_topics[i]) {
        check.fail(field, "repeats an earlier filter");
        break;
      }
    }
  }
  check.absolute_path("log_file", logger.log_file);
}

Json redactable(const std::string& secret, SecretMode mode) {
  return mode == SecretMode::Include ? Json(secret) : Json(kRedacted);
}

}  // namespace

const char* role_name(Role role) {
  switch (role) {
    case Role::Keypad:
      return "keypad";
    case Role::Actuator:
      return "actuator";
    case Role::Validator:
      return "validator";
    case Role::CodeManager:
      return "code_manager";
    case Role::Logger:
      return "logger";
  }
  return "unknown";
}

std::optional<Role> role_from_name(std::string_view name) {
  for (const Role role :
       {Role::Keypad, Role::Actuator, Role::Validator, Role::CodeManager, Role::Logger}) {
    if (name == role_name(role)) {
      return role;
    }
  }
  return std::nullopt;
}

std::optional<std::uint64_t> actuator_bit_slot_us(const ActuatorConfig& config) {
  const std::uint64_t zero =
      static_cast<std::uint64_t>(config.zero_high_us) + config.zero_low_us;
  const std::uint64_t one = static_cast<std::uint64_t>(config.one_high_us) + config.one_low_us;
  if (zero != one) {
    return std::nullopt;
  }
  return zero;
}

std::optional<std::uint64_t> actuator_schedule_us(const ActuatorConfig& config) {
  const std::optional<std::uint64_t> bit = actuator_bit_slot_us(config);
  if (!bit || config.repeat_count == 0) {
    return std::nullopt;
  }
  std::uint64_t frame = 0;
  std::uint64_t frames = 0;
  std::uint64_t gaps = 0;
  std::uint64_t total =
      static_cast<std::uint64_t>(config.preamble_high_us) + config.preamble_low_us;
  if (!checked_mul(*bit, 8, frame) || !checked_mul(frame, config.repeat_count, frames) ||
      !checked_mul(config.inter_frame_gap_us, config.repeat_count - 1, gaps) ||
      !checked_add(total, frames, total) || !checked_add(total, gaps, total)) {
    return std::nullopt;
  }
  return total;
}

std::optional<std::string> logger_filter_problem(std::string_view area, std::string_view filter) {
  if (!is_valid_topic_filter(filter)) {
    return "is not a valid MQTT topic filter";
  }
  const std::string root = area_topic_root(area) + "/";
  if (filter.size() <= root.size() || filter.substr(0, root.size()) != root) {
    return "must start with hoa/gate/<area>/ for the configured area";
  }
  const std::string excluded[] = {root + "auth/#", root + "keypad/event", root + "qr/event",
                                  root + "alpr/event"};
  for (const std::string& topic : excluded) {
    if (topic_filters_overlap(filter, topic)) {
      return "would match credential management or raw input topics, which are never logged";
    }
  }
  return std::nullopt;
}

bool logger_topic_is_excluded(std::string_view area, std::string_view topic) {
  const std::string root = area_topic_root(area) + "/";
  return topic_matches_filter(root + "auth/#", topic) || topic == root + "keypad/event" ||
         topic == root + "qr/event" || topic == root + "alpr/event";
}

std::vector<ConfigIssue> validate_node_config(const NodeConfig& config, Platform platform,
                                              const ConfigLimits& limits) {
  std::vector<ConfigIssue> issues;
  Checker check(issues);

  if (config.schema_version != kConfigSchemaVersion) {
    check.fail("schema_version", "is not a supported revision; this build supports 1");
  }
  check.identifier("area", config.area);
  check.identifier("node_id", config.node_id);
  if (is_reserved_node_id(config.node_id)) {
    check.fail("node_id", "is a reserved topic-level name");
  }
  check.identifier("client_id", config.client_id);

  if (config.mqtt_brokers.empty() || config.mqtt_brokers.size() > 8) {
    check.fail("mqtt_brokers", "must list 1-8 broker candidates");
  }
  for (std::size_t i = 0; i < config.mqtt_brokers.size(); ++i) {
    const BrokerEndpoint& endpoint = config.mqtt_brokers[i];
    const std::string field = indexed("mqtt_brokers", i);
    if (const char* problem = broker_host_problem(endpoint.host, platform)) {
      check.fail(field + ".host", problem);
    }
    if (endpoint.port == 0) {
      check.fail(field + ".port", range_message(1, 65535));
    }
    for (std::size_t k = 0; k < i; ++k) {
      if (equal_ignoring_case(config.mqtt_brokers[k].host, endpoint.host) &&
          config.mqtt_brokers[k].port == endpoint.port) {
        check.fail(field, "repeats an earlier broker candidate");
        break;
      }
    }
  }
  check.printable_utf8("mqtt_username", config.mqtt_username, 1, 128);
  check.printable_utf8("mqtt_password", config.mqtt_password, 1, 128);

  const bool wants_esp32 = platform == Platform::Esp32;
  if (wants_esp32 != config.esp32.has_value()) {
    check.fail("", wants_esp32 ? "the ESP32 settings are missing"
                               : "ESP32 settings do not apply to a Raspberry Pi service");
  } else if (config.esp32) {
    validate_esp32(config, *config.esp32, check);
  }

  const auto section = [&](bool present, Role owner, const char* name) {
    if (present != (config.role == owner)) {
      check.fail("", std::string(name) + (present ? " settings do not apply to this role"
                                                  : " settings are missing"));
      return false;
    }
    return present;
  };
  if (section(config.keypad.has_value(), Role::Keypad, "keypad")) {
    validate_keypad(*config.keypad, limits, check);
  }
  if (section(config.actuator.has_value(), Role::Actuator, "actuator")) {
    validate_actuator(*config.actuator, limits, check);
  }
  if (section(config.validator.has_value(), Role::Validator, "validator")) {
    check.absolute_path("data_dir", config.validator->data_dir);
  }
  if (section(config.logger.has_value(), Role::Logger, "logger")) {
    validate_logger(config, *config.logger, check);
  }
  if ((config.role == Role::Keypad || config.role == Role::Actuator) && !wants_esp32) {
    check.fail("role", "is an ESP32 role, not a Raspberry Pi service");
  }
  return issues;
}

ConfigParseResult parse_node_config(const Json& document, Role program_role, Platform platform,
                                    const ConfigLimits& limits) {
  ConfigParseResult result;
  if (!document.is_object()) {
    result.issues.push_back(ConfigIssue{"", "the configuration must be a JSON object"});
    return result;
  }

  NodeConfig config;
  config.role = program_role;
  ObjectReader reader(document, "", result.issues);

  // schema_version and role are fixed by the program; when present they must
  // agree with it, when absent the program's values apply (§2.1).
  if (const Json* version = reader.take("schema_version")) {
    const std::optional<std::int64_t> number = json_int(*version);
    if (!number) {
      reader.issue("schema_version", "must be an integer");
    } else if (*number != kConfigSchemaVersion) {
      reader.issue("schema_version", "is not a supported revision; this build supports 1");
    }
  }
  if (const Json* role = reader.take("role")) {
    const std::optional<std::string> name = json_string(*role);
    if (!name) {
      reader.issue("role", "must be a string");
    } else if (!role_from_name(*name)) {
      reader.issue("role", "is not a known role");
    } else if (*name != role_name(program_role)) {
      reader.issue("role", std::string("does not match this program, whose role is ") +
                               role_name(program_role));
    }
  }

  reader.read_string("area", true, config.area);
  reader.read_string("node_id", true, config.node_id);
  reader.read_string("client_id", true, config.client_id);
  decode_brokers(reader, result.issues, config.mqtt_brokers);
  reader.read_string("mqtt_username", true, config.mqtt_username);
  reader.read_string("mqtt_password", true, config.mqtt_password);

  if (platform == Platform::Esp32) {
    config.esp32.emplace();
    decode_esp32(reader, result.issues, *config.esp32);
  }
  switch (program_role) {
    case Role::Keypad:
      config.keypad.emplace();
      decode_keypad(reader, *config.keypad);
      break;
    case Role::Actuator:
      config.actuator.emplace();
      decode_actuator(reader, *config.actuator);
      break;
    case Role::Validator:
      config.validator.emplace();
      reader.read_string("data_dir", true, config.validator->data_dir);
      break;
    case Role::CodeManager:
      break;
    case Role::Logger:
      config.logger.emplace();
      reader.read_string("site", true, config.logger->site);
      read_string_array(reader, "log_topics", config.logger->log_topics);
      reader.read_string("log_file", true, config.logger->log_file);
      break;
  }
  reader.finish();

  // Value rules, skipping fields that already failed to decode (a missing
  // string would otherwise also be reported as too short).
  const std::size_t decode_issue_count = result.issues.size();
  for (ConfigIssue& issue : validate_node_config(config, platform, limits)) {
    bool already_reported = false;
    for (std::size_t i = 0; i < decode_issue_count; ++i) {
      const std::string& field = result.issues[i].field;
      // "mqtt_brokers[0]" covers "mqtt_brokers[0].host"; "row_gpios" covers
      // "row_gpios[2]".
      if (issue.field == field ||
          (issue.field.size() > field.size() && !field.empty() &&
           issue.field.compare(0, field.size(), field) == 0 &&
           (issue.field[field.size()] == '.' || issue.field[field.size()] == '['))) {
        already_reported = true;
        break;
      }
    }
    if (!already_reported) {
      result.issues.push_back(std::move(issue));
    }
  }

  if (result.issues.empty()) {
    result.config = std::move(config);
  }
  return result;
}

ConfigParseResult parse_node_config_text(std::string_view text, Role program_role,
                                         Platform platform, const ConfigLimits& limits,
                                         std::size_t max_bytes) {
  JsonLimits json_limits;
  json_limits.max_bytes = max_bytes;
  const JsonParseResult parsed = parse_json(text, json_limits);
  if (!parsed.ok()) {
    ConfigParseResult result;
    const char* reason = "is not valid JSON";
    if (parsed.error == JsonError::TooLarge) {
      reason = "is too large";
    } else if (parsed.error == JsonError::DuplicateMember) {
      reason = "contains a repeated field name";
    } else if (parsed.error == JsonError::TooDeep) {
      reason = "is nested too deeply";
    }
    result.issues.push_back(ConfigIssue{"", std::string("the configuration ") + reason});
    return result;
  }
  return parse_node_config(parsed.value, program_role, platform, limits);
}

Json node_config_to_json(const NodeConfig& config, SecretMode secrets) {
  Json out = Json::object();
  out["schema_version"] = config.schema_version;
  out["role"] = role_name(config.role);
  out["area"] = config.area;
  out["node_id"] = config.node_id;
  out["client_id"] = config.client_id;
  Json brokers = Json::array();
  for (const BrokerEndpoint& endpoint : config.mqtt_brokers) {
    Json entry = Json::object();
    entry["host"] = endpoint.host;
    entry["port"] = endpoint.port;
    brokers.push_back(std::move(entry));
  }
  out["mqtt_brokers"] = std::move(brokers);
  out["mqtt_username"] = config.mqtt_username;
  out["mqtt_password"] = redactable(config.mqtt_password, secrets);

  if (config.esp32) {
    const Esp32Config& esp = *config.esp32;
    Json wifi = Json::array();
    for (const WifiCandidate& candidate : esp.wifi_candidates) {
      Json entry = Json::object();
      entry["ssid"] = candidate.ssid;
      entry["password"] = redactable(candidate.password, secrets);
      wifi.push_back(std::move(entry));
    }
    out["wifi_candidates"] = std::move(wifi);
    out["mdns_name"] = esp.mdns_name;
    out["ntp_servers"] = esp.ntp_servers;
    out["web_admin_password"] = redactable(esp.web_admin_password, secrets);
    out["ota_password"] = redactable(esp.ota_password, secrets);
    out["setup_ap_password"] = redactable(esp.setup_ap_password, secrets);
  }
  if (config.keypad) {
    out["row_gpios"] = config.keypad->row_gpios;
    out["column_gpios"] = config.keypad->column_gpios;
    out["backlight_gpio"] = config.keypad->backlight_gpio;
    out["backlight_active_high"] = config.keypad->backlight_active_high;
  }
  if (config.actuator) {
    const ActuatorConfig& actuator = *config.actuator;
    out["tx_gpio"] = actuator.tx_gpio;
    if (secrets == SecretMode::Include) {
      out["rf_key"] = actuator.rf_key;
    } else {
      out["rf_key"] = kRedacted;
    }
    out["bit_order"] = actuator.bit_order == BitOrder::MsbFirst ? "msb_first" : "lsb_first";
    out["repeat_count"] = actuator.repeat_count;
    out["inter_frame_gap_us"] = actuator.inter_frame_gap_us;
    out["preamble_high_us"] = actuator.preamble_high_us;
    out["preamble_low_us"] = actuator.preamble_low_us;
    out["zero_high_us"] = actuator.zero_high_us;
    out["zero_low_us"] = actuator.zero_low_us;
    out["one_high_us"] = actuator.one_high_us;
    out["one_low_us"] = actuator.one_low_us;
    out["consumed_id_capacity"] = actuator.consumed_id_capacity;
  }
  if (config.validator) {
    out["data_dir"] = config.validator->data_dir;
  }
  if (config.logger) {
    out["site"] = config.logger->site;
    out["log_topics"] = config.logger->log_topics;
    out["log_file"] = config.logger->log_file;
  }
  return out;
}

std::vector<std::string> config_secret_values(const NodeConfig& config) {
  std::vector<std::string> secrets;
  secrets.push_back(config.mqtt_password);
  if (config.esp32) {
    for (const WifiCandidate& candidate : config.esp32->wifi_candidates) {
      secrets.push_back(candidate.password);
    }
    secrets.push_back(config.esp32->web_admin_password);
    secrets.push_back(config.esp32->ota_password);
    secrets.push_back(config.esp32->setup_ap_password);
  }
  return secrets;
}

}  // namespace opengate

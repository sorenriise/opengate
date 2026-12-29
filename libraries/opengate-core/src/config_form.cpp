#include "opengate/config_form.h"

#include <iterator>
#include <string>
#include <utility>

namespace opengate {
namespace {

constexpr char kWifi[] = "wifi_candidates";

// REQ-NODE-CONFIGURATION §2.1 and §2.2. Samples are the documented ones.
const ConfigField kCommonFields[] = {
    {"schema_version", "Node", "Schema version", FieldKind::ReadOnly, false, "1", "1", ""},
    {"role", "Node", "Role", FieldKind::ReadOnly, false, nullptr, "", ""},
    {"area", "Node", "Area", FieldKind::Text, false, nullptr, "main",
     "The gate area. 1-64 letters, digits, underscores or hyphens; the same on every node of "
     "this gate."},
    {"node_id", "Node", "Node ID", FieldKind::Text, false, nullptr, "keypad-main",
     "Unique in the area. 1-64 letters, digits, underscores or hyphens."},
    {"client_id", "Node", "MQTT client ID", FieldKind::Text, false, nullptr, "main-keypad-main",
     "Unique on the broker, for example the area and the node ID together."},
    {"mdns_name", "Node", "Network name (mDNS)", FieldKind::Text, false, nullptr, "keypad-main",
     "Lower-case letters, digits and hyphens. This page is then at http://<name>.local/."},

    {"wifi_candidates", "Wi-Fi", "Networks", FieldKind::WifiList, false, nullptr,
     "OpenGate-LAN",
     "1-8 WPA2 or WPA3 networks. The strongest visible one is used; the order decides between "
     "equals."},

    {"mqtt_brokers", "MQTT broker", "Broker addresses", FieldKind::Brokers, false, nullptr,
     "opengate-pi5.local",
     "1-8 names or IPv4 addresses of the site's broker, tried in this order. The name of the "
     "Raspberry Pi with .local at the end keeps working when its address changes. The default "
     "port is 1883."},
    {"mqtt_username", "MQTT broker", "User name", FieldKind::Text, false, nullptr, "opengate",
     "The shared site login."},
    {"mqtt_password", "MQTT broker", "Password", FieldKind::Password, true, nullptr, "",
     "1-128 bytes."},

    {"ntp_servers", "Time", "NTP servers", FieldKind::TextList, false, nullptr, "pool.ntp.org",
     "1-3 host names or IPv4 addresses, one per line."},

    {"web_admin_password", "Passwords", "Web administrator password", FieldKind::Password, true,
     nullptr, "", "12-64 characters. Protects this page."},
    {"ota_password", "Passwords", "Firmware update password", FieldKind::Password, true, nullptr,
     "", "12-64 characters. Different from the other passwords."},
    {"setup_ap_password", "Passwords", "Setup access point password", FieldKind::Password, true,
     "\"12345678\"", "",
     "8-63 characters. Protects the setup and recovery Wi-Fi of this device. Everyone knows the "
     "default, 12345678."},
};

// §3.1. The pins that are filled in are the site's wiring, not a rule.
const ConfigField kKeypadFields[] = {
    {"row_gpios", "Keypad wiring", "Row GPIOs", FieldKind::GpioList, false, nullptr, "5, 6, 7, 9",
     "Four numbers, top row first. They must match the wiring.", "[5, 6, 7, 9]"},
    {"column_gpios", "Keypad wiring", "Column GPIOs", FieldKind::GpioList, false, nullptr,
     "21, 20, 10", "Three numbers, left column first.", "[21, 20, 10]"},
    {"backlight_gpio", "Keypad wiring", "Backlight GPIO", FieldKind::Gpio, false, nullptr, "8",
     "On GPIO 8 the circuit must not pull the pin LOW, or loading firmware over USB can fail.",
     "8"},
    {"backlight_active_high", "Keypad wiring", "Backlight is on when the pin is",
     FieldKind::Boolean, false, nullptr, "HIGH", "Must match the wiring."},
};

// §3.2
const ConfigField kActuatorFields[] = {
    {"tx_gpio", "Transmitter", "Transmit GPIO", FieldKind::Gpio, false, nullptr, "1",
     "The data pin of the 310 MHz transmitter: 0, 1, 3, 4, 5, 7 or 10. The others can be HIGH "
     "while the device starts.", "1"},
    {"rf_key", "Transmitter", "RF key", FieldKind::Byte, true, nullptr, "",
     "0-255, decimal or hexadecimal such as 0x1F."},
    {"bit_order", "Transmitter", "Bit order", FieldKind::BitOrder, false, "\"msb_first\"",
     "msb_first", ""},
    {"repeat_count", "Transmitter", "Frames per sequence", FieldKind::Integer, false, "5", "5",
     "Total number of frames."},
    {"inter_frame_gap_us", "RF timing (microseconds)", "Gap between frames", FieldKind::Integer,
     false, "40000", "40000", ""},
    {"preamble_high_us", "RF timing (microseconds)", "Preamble high", FieldKind::Integer, false,
     "5000", "5000", ""},
    {"preamble_low_us", "RF timing (microseconds)", "Preamble low", FieldKind::Integer, false,
     "5000", "5000", ""},
    {"zero_high_us", "RF timing (microseconds)", "Zero high", FieldKind::Integer, false, "600",
     "600", ""},
    {"zero_low_us", "RF timing (microseconds)", "Zero low", FieldKind::Integer, false, "3400",
     "3400", "Zero and one must last equally long."},
    {"one_high_us", "RF timing (microseconds)", "One high", FieldKind::Integer, false, "2200",
     "2200", ""},
    {"one_low_us", "RF timing (microseconds)", "One low", FieldKind::Integer, false, "1800",
     "1800", ""},
    {"consumed_id_capacity", "Commands", "Remembered command IDs", FieldKind::Integer, false,
     "256", "256", "Kept in memory to refuse repeated commands."},
};

const Json* saved_member(const Json& document, const char* name) {
  const Json* value = json_member(document, name);
  return value != nullptr && !value->is_null() ? value : nullptr;
}

// The stored password of the network called `ssid`, or nullptr.
const Json* saved_wifi_password(const Json& stored, const Json* ssid) {
  const Json* rows = json_member(stored, kWifi);
  if (rows == nullptr || !rows->is_array() || ssid == nullptr || !ssid->is_string()) {
    return nullptr;
  }
  for (const Json& row : *rows) {
    const Json* name = json_member(row, "ssid");
    if (name != nullptr && *name == *ssid) {
      return saved_member(row, "password");
    }
  }
  return nullptr;
}

Json merge_wifi(const Json& submitted, const Json& stored) {
  if (!submitted.is_array()) {
    return submitted;  // validation reports the type
  }
  Json rows = Json::array();
  for (const Json& row : submitted) {
    if (!row.is_object()) {
      rows.push_back(row);
      continue;
    }
    Json merged = Json::object();
    for (auto it = row.begin(); it != row.end(); ++it) {
      if (it.key() != "password" || !it.value().is_null()) {
        merged[it.key()] = it.value();
      }
    }
    if (json_member(merged, "password") == nullptr) {
      if (const Json* saved = saved_wifi_password(stored, json_member(row, "ssid"))) {
        merged["password"] = *saved;
      }
    }
    rows.push_back(std::move(merged));
  }
  return rows;
}

}  // namespace

const char* field_kind_name(FieldKind kind) {
  switch (kind) {
    case FieldKind::ReadOnly:
      return "read_only";
    case FieldKind::Text:
      return "text";
    case FieldKind::Password:
      return "password";
    case FieldKind::Integer:
      return "integer";
    case FieldKind::Byte:
      return "byte";
    case FieldKind::Boolean:
      return "boolean";
    case FieldKind::BitOrder:
      return "bit_order";
    case FieldKind::Gpio:
      return "gpio";
    case FieldKind::GpioList:
      return "gpio_list";
    case FieldKind::TextList:
      return "text_list";
    case FieldKind::Brokers:
      return "brokers";
    case FieldKind::WifiList:
      return "wifi_list";
  }
  return "text";
}

std::vector<ConfigField> esp32_config_fields(Role role) {
  std::vector<ConfigField> fields(std::begin(kCommonFields), std::end(kCommonFields));
  if (role == Role::Keypad) {
    fields.insert(fields.end(), std::begin(kKeypadFields), std::end(kKeypadFields));
  } else if (role == Role::Actuator) {
    fields.insert(fields.end(), std::begin(kActuatorFields), std::end(kActuatorFields));
    for (ConfigField& field : fields) {
      const std::string_view name = field.name;
      if (name == "node_id" || name == "mdns_name") {
        field.sample = "actuator-main";
      } else if (name == "client_id") {
        field.sample = "main-actuator-main";
      }
    }
  }
  return fields;
}

Json config_fields_to_json(Role role) {
  Json out = Json::array();
  for (const ConfigField& field : esp32_config_fields(role)) {
    Json entry = Json::object();
    entry["name"] = field.name;
    entry["group"] = field.group;
    entry["label"] = field.label;
    entry["kind"] = field_kind_name(field.kind);
    entry["secret"] = field.secret;
    if (field.default_json != nullptr && !field.secret) {
      entry["default"] = parse_json(field.default_json).value;
    }
    if (field.prefill_json != nullptr && !field.secret) {
      entry["prefill"] = parse_json(field.prefill_json).value;
    }
    entry["required"] = field.default_json == nullptr && field.kind != FieldKind::ReadOnly;
    entry["sample"] = field.sample;
    entry["help"] = field.help;
    out.push_back(std::move(entry));
  }
  return out;
}

Json config_public_view(const Json& stored, Role role) {
  Json values = Json::object();
  Json secrets = Json::array();
  // Only known fields are copied, so an unexpected member of a stored document
  // cannot reach the browser either.
  for (const ConfigField& field : esp32_config_fields(role)) {
    const Json* value = saved_member(stored, field.name);
    if (value == nullptr) {
      continue;
    }
    if (field.secret) {
      secrets.push_back(field.name);
    } else if (field.kind == FieldKind::WifiList) {
      Json rows = Json::array();
      if (value->is_array()) {
        for (const Json& row : *value) {
          const Json* ssid = json_member(row, "ssid");
          if (ssid == nullptr || !ssid->is_string()) {
            continue;
          }
          Json entry = Json::object();
          entry["ssid"] = *ssid;
          entry["password_saved"] = saved_member(row, "password") != nullptr;
          rows.push_back(std::move(entry));
        }
      }
      values[field.name] = std::move(rows);
    } else {
      values[field.name] = *value;
    }
  }
  values["schema_version"] = kConfigSchemaVersion;
  values["role"] = role_name(role);
  Json out = Json::object();
  out["values"] = std::move(values);
  out["secrets_saved"] = std::move(secrets);
  return out;
}

Json merge_submitted_config(const Json& submitted, const Json& stored, Role role) {
  Json out = Json::object();
  for (auto it = submitted.begin(); it != submitted.end(); ++it) {
    if (it.key() == kWifi) {
      out[it.key()] = merge_wifi(it.value(), stored);
    } else if (!it.value().is_null()) {
      out[it.key()] = it.value();
    }
  }
  for (const ConfigField& field : esp32_config_fields(role)) {
    if (field.secret && json_member(out, field.name) == nullptr) {
      if (const Json* saved = saved_member(stored, field.name)) {
        out[field.name] = *saved;
      }
    }
  }
  return out;
}

}  // namespace opengate

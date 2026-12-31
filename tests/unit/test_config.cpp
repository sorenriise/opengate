// The shared configuration model (REQ-NODE-CONFIGURATION §2-§5).
#include <algorithm>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "opengate/config.h"

namespace {

using namespace opengate;

std::string example_text(const std::string& name) {
  std::ifstream in(std::string(OPENGATE_CONFIG_EXAMPLES_DIR) + "/" + name + ".json",
                   std::ios::binary);
  std::ostringstream out;
  out << in.rdbuf();
  return out.str();
}

Json example(const std::string& name) {
  const JsonParseResult parsed = parse_json(example_text(name), JsonLimits{65536, 16});
  EXPECT_TRUE(parsed.ok()) << name;
  return parsed.value;
}

Platform platform_of(Role role) {
  return role == Role::Keypad || role == Role::Actuator ? Platform::Esp32 : Platform::Pi;
}

ConfigParseResult parse(const Json& document, Role role) {
  return parse_node_config(document, role, platform_of(role));
}

std::string describe(const ConfigParseResult& result) {
  std::string out;
  for (const ConfigIssue& issue : result.issues) {
    out += "[" + issue.field + ": " + issue.message + "] ";
  }
  return out;
}

bool has_issue(const ConfigParseResult& result, const std::string& field) {
  return std::any_of(result.issues.begin(), result.issues.end(),
                     [&](const ConfigIssue& issue) { return issue.field == field; });
}

// Applies `change` to the role's example and expects exactly one issue, on
// `field`.
void expect_rejected(Role role, const std::string& example_name, const std::string& field,
                     const std::function<void(Json&)>& change) {
  Json document = example(example_name);
  change(document);
  const ConfigParseResult result = parse(document, role);
  EXPECT_FALSE(result.ok()) << field;
  EXPECT_TRUE(has_issue(result, field)) << "expected an issue on " << field << ", got "
                                         << describe(result);
  EXPECT_EQ(result.issues.size(), 1u) << describe(result);
}

void expect_accepted(Role role, const std::string& example_name,
                     const std::function<void(Json&)>& change) {
  Json document = example(example_name);
  change(document);
  const ConfigParseResult result = parse(document, role);
  EXPECT_TRUE(result.ok()) << describe(result);
}

struct RoleExample {
  Role role;
  const char* name;
};
const RoleExample kExamples[] = {{Role::Validator, "validator"},
                                 {Role::CodeManager, "code-manager"},
                                 {Role::Logger, "logger"},
                                 {Role::Keypad, "keypad"},
                                 {Role::Actuator, "actuator"}};

TEST(Config, RoleNames) {
  for (const RoleExample& item : kExamples) {
    EXPECT_EQ(role_from_name(role_name(item.role)), item.role);
  }
  EXPECT_STREQ(role_name(Role::CodeManager), "code_manager");
  EXPECT_FALSE(role_from_name("Keypad"));
  EXPECT_FALSE(role_from_name(""));
}

TEST(Config, EveryExampleFileIsValid) {
  for (const RoleExample& item : kExamples) {
    const ConfigParseResult result = parse(example(item.name), item.role);
    EXPECT_TRUE(result.ok()) << item.name << ": " << describe(result);
  }
}

TEST(Config, ExampleFilesHoldOnlyPlaceholderSecrets) {
  for (const RoleExample& item : kExamples) {
    const ConfigParseResult result = parse(example(item.name), item.role);
    ASSERT_TRUE(result.ok());
    for (const std::string& secret : config_secret_values(*result.config)) {
      EXPECT_TRUE(secret.rfind("REPLACE_", 0) == 0 || secret == kDefaultSetupApPassword)
          << item.name;
    }
  }
}

TEST(Config, ValidatorExampleValues) {
  const ConfigParseResult result = parse(example("validator"), Role::Validator);
  ASSERT_TRUE(result.ok());
  const NodeConfig& config = *result.config;
  EXPECT_EQ(config.schema_version, 1);
  EXPECT_EQ(config.role, Role::Validator);
  EXPECT_EQ(config.area, "main");
  EXPECT_EQ(config.node_id, "validator-main");
  EXPECT_EQ(config.client_id, "main-validator-main");
  ASSERT_EQ(config.mqtt_brokers.size(), 1u);
  EXPECT_EQ(config.mqtt_brokers[0].host, "127.0.0.1");
  EXPECT_EQ(config.mqtt_brokers[0].port, 1883);
  EXPECT_EQ(config.mqtt_username, "opengate");
  EXPECT_EQ(config.validator->data_dir, "/var/lib/opengate/validator-main");
  EXPECT_FALSE(config.esp32 || config.keypad || config.actuator || config.logger);
}

TEST(Config, RoundTripsThroughJson) {
  for (const RoleExample& item : kExamples) {
    const ConfigParseResult first = parse(example(item.name), item.role);
    ASSERT_TRUE(first.ok()) << item.name;
    const Json written = node_config_to_json(*first.config, SecretMode::Include);
    // Every applicable field is written, in the documented names.
    EXPECT_EQ(written, example(item.name)) << item.name;
    const ConfigParseResult second = parse(written, item.role);
    ASSERT_TRUE(second.ok()) << item.name << ": " << describe(second);
    EXPECT_EQ(node_config_to_json(*second.config, SecretMode::Include), written) << item.name;
  }
}

TEST(Config, DefaultsApplyToMissingDefaultableFields) {
  Json document = example("actuator");
  for (const char* key :
       {"schema_version", "role", "setup_ap_password", "bit_order", "repeat_count",
        "inter_frame_gap_us", "preamble_high_us", "preamble_low_us", "zero_high_us",
        "zero_low_us", "one_high_us", "one_low_us", "consumed_id_capacity"}) {
    document.erase(key);
  }
  document["mqtt_brokers"][0].erase("port");
  const ConfigParseResult result = parse(document, Role::Actuator);
  ASSERT_TRUE(result.ok()) << describe(result);
  const NodeConfig& config = *result.config;
  EXPECT_EQ(config.schema_version, 1);
  EXPECT_EQ(config.role, Role::Actuator);
  EXPECT_EQ(config.mqtt_brokers[0].port, 1883);
  EXPECT_EQ(config.esp32->setup_ap_password, "12345678");
  const ActuatorConfig& rf = *config.actuator;
  EXPECT_EQ(rf.bit_order, BitOrder::MsbFirst);
  EXPECT_EQ(rf.repeat_count, 5u);
  EXPECT_EQ(rf.inter_frame_gap_us, 40000u);
  EXPECT_EQ(rf.preamble_high_us, 5000u);
  EXPECT_EQ(rf.preamble_low_us, 5000u);
  EXPECT_EQ(rf.zero_high_us, 600u);
  EXPECT_EQ(rf.zero_low_us, 3400u);
  EXPECT_EQ(rf.one_high_us, 2200u);
  EXPECT_EQ(rf.one_low_us, 1800u);
  EXPECT_EQ(rf.consumed_id_capacity, 256u);
  // Derived values of the default waveform (§3.2).
  EXPECT_EQ(actuator_bit_slot_us(rf), 4000u);
  EXPECT_EQ(actuator_schedule_us(rf), 330000u);
}

TEST(Config, InstallerSuppliedFieldsHaveNoDefault) {
  const struct {
    Role role;
    const char* name;
    std::vector<const char*> fields;
  } cases[] = {
      {Role::Validator, "validator",
       {"area", "node_id", "client_id", "mqtt_brokers", "mqtt_username", "mqtt_password",
        "data_dir"}},
      {Role::Logger, "logger", {"site", "log_topics", "log_file"}},
      {Role::Keypad, "keypad",
       {"wifi_candidates", "mdns_name", "ntp_servers", "web_admin_password", "ota_password",
        "row_gpios", "column_gpios", "backlight_gpio", "backlight_active_high"}},
      {Role::Actuator, "actuator", {"tx_gpio", "rf_key"}},
  };
  for (const auto& item : cases) {
    for (const char* field : item.fields) {
      expect_rejected(item.role, item.name, field, [&](Json& doc) { doc.erase(field); });
    }
  }
  expect_rejected(Role::Validator, "validator", "mqtt_brokers[0].host",
                  [](Json& doc) { doc["mqtt_brokers"][0].erase("host"); });
  expect_rejected(Role::Keypad, "keypad", "wifi_candidates[0].password",
                  [](Json& doc) { doc["wifi_candidates"][0].erase("password"); });
}

TEST(Config, RejectsWrongTypes) {
  expect_rejected(Role::Validator, "validator", "area", [](Json& d) { d["area"] = 5; });
  expect_rejected(Role::Validator, "validator", "schema_version",
                  [](Json& d) { d["schema_version"] = "1"; });
  expect_rejected(Role::Validator, "validator", "schema_version",
                  [](Json& d) { d["schema_version"] = 1.0; });
  expect_rejected(Role::Validator, "validator", "role", [](Json& d) { d["role"] = 3; });
  expect_rejected(Role::Validator, "validator", "mqtt_brokers",
                  [](Json& d) { d["mqtt_brokers"] = "127.0.0.1"; });
  expect_rejected(Role::Validator, "validator", "mqtt_brokers[0]",
                  [](Json& d) { d["mqtt_brokers"][0] = "127.0.0.1:1883"; });
  expect_rejected(Role::Validator, "validator", "mqtt_brokers[0].port",
                  [](Json& d) { d["mqtt_brokers"][0]["port"] = "1883"; });
  expect_rejected(Role::Validator, "validator", "mqtt_password",
                  [](Json& d) { d["mqtt_password"] = nullptr; });
  expect_rejected(Role::Logger, "logger", "log_topics[1]",
                  [](Json& d) { d["log_topics"][1] = 7; });
  expect_rejected(Role::Keypad, "keypad", "backlight_active_high",
                  [](Json& d) { d["backlight_active_high"] = 1; });
  expect_rejected(Role::Keypad, "keypad", "row_gpios[2]",
                  [](Json& d) { d["row_gpios"][2] = "3"; });
  expect_rejected(Role::Actuator, "actuator", "rf_key", [](Json& d) { d["rf_key"] = "0xA5"; });
  expect_rejected(Role::Actuator, "actuator", "repeat_count",
                  [](Json& d) { d["repeat_count"] = 5.5; });
}

TEST(Config, RejectsUnknownKeys) {
  expect_rejected(Role::Validator, "validator", "comment",
                  [](Json& d) { d["comment"] = "hello"; });
  expect_rejected(Role::Validator, "validator", "mqtt_brokers[0].tls",
                  [](Json& d) { d["mqtt_brokers"][0]["tls"] = true; });
  // Fields of another role or platform are unknown here.
  expect_rejected(Role::Validator, "validator", "log_file",
                  [](Json& d) { d["log_file"] = "/var/log/x.jsonl"; });
  expect_rejected(Role::CodeManager, "code-manager", "data_dir",
                  [](Json& d) { d["data_dir"] = "/var/lib/x"; });
  expect_rejected(Role::Logger, "logger", "web_admin_password",
                  [](Json& d) { d["web_admin_password"] = "REPLACE_WEB_PASSWORD"; });
  expect_rejected(Role::Keypad, "keypad", "tx_gpio", [](Json& d) { d["tx_gpio"] = 3; });
  expect_rejected(Role::Keypad, "keypad", "wifi_candidates[0].bssid",
                  [](Json& d) { d["wifi_candidates"][0]["bssid"] = "aa:bb"; });
}

TEST(Config, RejectsUnsupportedRevisionAndWrongRole) {
  expect_rejected(Role::Validator, "validator", "schema_version",
                  [](Json& d) { d["schema_version"] = 2; });
  expect_rejected(Role::Validator, "validator", "schema_version",
                  [](Json& d) { d["schema_version"] = 0; });
  expect_rejected(Role::Validator, "validator", "role", [](Json& d) { d["role"] = "gatekeeper"; });
  // A valid file for another program is refused by this one.
  const ConfigParseResult result = parse(example("code-manager"), Role::Validator);
  EXPECT_FALSE(result.ok());
  EXPECT_TRUE(has_issue(result, "role"));
}

TEST(Config, IdentifierRules) {
  for (const char* field : {"area", "node_id", "client_id"}) {
    for (const char* bad : {"", "has space", "a/b", "a+b", "caf\xc3\xa9"}) {
      expect_rejected(Role::Validator, "validator", field, [&](Json& d) { d[field] = bad; });
    }
    expect_rejected(Role::Validator, "validator", field,
                    [&](Json& d) { d[field] = std::string(65, 'a'); });
    expect_accepted(Role::Validator, "validator",
                    [&](Json& d) { d[field] = std::string(64, 'a'); });
  }
  for (const char* reserved : {"keypad", "actuator", "auth", "audit", "log", "gate", "system",
                               "qr", "alpr", "status"}) {
    expect_rejected(Role::Validator, "validator", "node_id",
                    [&](Json& d) { d["node_id"] = reserved; });
  }
  // The reserved names are fine as an area or client id.
  expect_accepted(Role::Validator, "validator", [](Json& d) { d["client_id"] = "status"; });
}

TEST(Config, BrokerRules) {
  expect_rejected(Role::Validator, "validator", "mqtt_brokers",
                  [](Json& d) { d["mqtt_brokers"] = Json::array(); });
  expect_rejected(Role::Validator, "validator", "mqtt_brokers", [](Json& d) {
    d["mqtt_brokers"] = Json::array();
    for (int i = 1; i <= 9; ++i) {
      d["mqtt_brokers"].push_back({{"host", "10.0.0." + std::to_string(i)}});
    }
  });
  expect_accepted(Role::Validator, "validator", [](Json& d) {
    d["mqtt_brokers"] = Json::array();
    for (int i = 1; i <= 8; ++i) {
      d["mqtt_brokers"].push_back({{"host", "10.0.0." + std::to_string(i)}});
    }
  });
  // The Pi services run on the broker's machine and look up no names.
  for (const char* bad : {"broker.local", "256.0.0.1", "10.0.0", "", "::1", "10.0.0.01"}) {
    expect_rejected(Role::Validator, "validator", "mqtt_brokers[0].host",
                    [&](Json& d) { d["mqtt_brokers"][0]["host"] = bad; });
  }
  expect_accepted(Role::Validator, "validator",
                  [](Json& d) { d["mqtt_brokers"][0]["host"] = "localhost"; });
  // The boards reach the broker over the network, by its name or its address.
  const std::string longest = std::string(24, 'a') + "." + std::string(55, 'b');
  ASSERT_EQ(longest.size(), kMaxBrokerHostLength);
  for (const std::string& good :
       std::vector<std::string>{"opengate-pi5.local", "OpenGate-Pi5.local", "broker",
                                "192.168.50.10", longest}) {
    expect_accepted(Role::Keypad, "keypad",
                    [&](Json& d) { d["mqtt_brokers"][0]["host"] = good; });
  }
  for (const std::string& bad : std::vector<std::string>{
           "", "256.0.0.1", "::1", "open gate.local", "opengate_pi5.local", "opengate-pi5.local.",
           "mqtt://opengate-pi5.local", "opengate-pi5.local:1883", "localhost", "LocalHost",
           "127.0.0.1", "a" + longest}) {
    expect_rejected(Role::Keypad, "keypad", "mqtt_brokers[0].host",
                    [&](Json& d) { d["mqtt_brokers"][0]["host"] = bad; });
  }
  expect_rejected(Role::Keypad, "keypad", "mqtt_brokers[1]", [](Json& d) {
    d["mqtt_brokers"] = {{{"host", "opengate-pi5.local"}}, {{"host", "OpenGate-PI5.local"}}};
  });
  for (const int bad : {0, -1, 65536}) {
    expect_rejected(Role::Validator, "validator", "mqtt_brokers[0].port",
                    [&](Json& d) { d["mqtt_brokers"][0]["port"] = bad; });
  }
  expect_accepted(Role::Validator, "validator",
                  [](Json& d) { d["mqtt_brokers"][0]["port"] = 65535; });
  // Duplicate candidates are rejected; the same host on another port is not.
  expect_rejected(Role::Validator, "validator", "mqtt_brokers[1]", [](Json& d) {
    d["mqtt_brokers"].push_back({{"host", "127.0.0.1"}, {"port", 1883}});
  });
  expect_rejected(Role::Validator, "validator", "mqtt_brokers[1]",
                  [](Json& d) { d["mqtt_brokers"].push_back({{"host", "127.0.0.1"}}); });
  expect_accepted(Role::Validator, "validator", [](Json& d) {
    d["mqtt_brokers"].push_back({{"host", "127.0.0.1"}, {"port", 1884}});
  });
}

TEST(Config, BrokerLoginRules) {
  for (const char* field : {"mqtt_username", "mqtt_password"}) {
    expect_rejected(Role::Validator, "validator", field, [&](Json& d) { d[field] = ""; });
    expect_rejected(Role::Validator, "validator", field, [&](Json& d) { d[field] = "tab\there"; });
    expect_rejected(Role::Validator, "validator", field,
                    [&](Json& d) { d[field] = std::string(129, 'p'); });
    expect_accepted(Role::Validator, "validator",
                    [&](Json& d) { d[field] = std::string(128, 'p'); });
    expect_accepted(Role::Validator, "validator",
                    [&](Json& d) { d[field] = "p\xc3\xa4ss w\xc3\xb6rd"; });
  }
}

TEST(Config, IssuesNeverContainSecretValues) {
  Json document = example("keypad");
  document["mqtt_password"] = "S3cret\tValue-MQTT";               // control character
  document["wifi_candidates"][0]["password"] = "short1";          // too short
  document["web_admin_password"] = "tiny-web";                    // too short
  document["ota_password"] = "tiny-ota";
  document["setup_ap_password"] = "1234";
  const ConfigParseResult result = parse(document, Role::Keypad);
  ASSERT_FALSE(result.ok());
  EXPECT_EQ(result.issues.size(), 5u) << describe(result);
  const std::string text = describe(result);
  for (const char* secret : {"S3cret", "short1", "tiny-web", "tiny-ota", "1234"}) {
    EXPECT_EQ(text.find(secret), std::string::npos) << secret;
  }
}

TEST(Config, RedactedOutputHidesEverySecret) {
  for (const RoleExample& item : kExamples) {
    Json document = example(item.name);
    document["mqtt_password"] = "Mqtt-Secret-Value";
    if (document.contains("wifi_candidates")) {
      document["wifi_candidates"][0]["password"] = "Wifi-Secret-Value";
      document["web_admin_password"] = "Web-Secret-Value";
      document["ota_password"] = "Ota-Secret-Value";
      document["setup_ap_password"] = "Ap-Secret-Value";
    }
    const ConfigParseResult result = parse(document, item.role);
    ASSERT_TRUE(result.ok()) << describe(result);
    const std::string text = to_compact_json(node_config_to_json(*result.config,
                                                                 SecretMode::Redact));
    EXPECT_EQ(text.find("Secret"), std::string::npos) << text;
    EXPECT_NE(text.find("<redacted>"), std::string::npos);
    if (item.role == Role::Actuator) {
      EXPECT_EQ(text.find("165"), std::string::npos) << "rf_key must be redacted";
      EXPECT_NE(text.find("\"rf_key\":\"<redacted>\""), std::string::npos);
    }
    const std::vector<std::string> secrets = config_secret_values(*result.config);
    EXPECT_NE(std::find(secrets.begin(), secrets.end(), "Mqtt-Secret-Value"), secrets.end());
    EXPECT_EQ(secrets.size(), document.contains("wifi_candidates") ? 5u : 1u);
  }
}

TEST(Config, Esp32CommonRules) {
  const auto reject = [](const std::string& field, const std::function<void(Json&)>& change) {
    expect_rejected(Role::Keypad, "keypad", field, change);
  };
  const auto accept = [](const std::function<void(Json&)>& change) {
    expect_accepted(Role::Keypad, "keypad", change);
  };
  // Wi-Fi candidates.
  reject("wifi_candidates", [](Json& d) { d["wifi_candidates"] = Json::array(); });
  reject("wifi_candidates", [](Json& d) {
    d["wifi_candidates"] = Json::array();
    for (int i = 0; i < 9; ++i) {
      d["wifi_candidates"].push_back(
          {{"ssid", "net" + std::to_string(i)}, {"password", "REPLACE_WIFI_PASSWORD"}});
    }
  });
  reject("wifi_candidates[1].ssid", [](Json& d) {
    d["wifi_candidates"].push_back({{"ssid", "OpenGate-LAN"}, {"password", "another-pass"}});
  });
  reject("wifi_candidates[0].ssid", [](Json& d) { d["wifi_candidates"][0]["ssid"] = ""; });
  reject("wifi_candidates[0].ssid",
         [](Json& d) { d["wifi_candidates"][0]["ssid"] = std::string(33, 's'); });
  accept([](Json& d) { d["wifi_candidates"][0]["ssid"] = std::string(32, 's'); });
  reject("wifi_candidates[0].password",
         [](Json& d) { d["wifi_candidates"][0]["password"] = "1234567"; });
  reject("wifi_candidates[0].password",
         [](Json& d) { d["wifi_candidates"][0]["password"] = std::string(64, 'p'); });
  reject("wifi_candidates[0].password",
         [](Json& d) { d["wifi_candidates"][0]["password"] = "p\xc3\xa4ssword1"; });
  accept([](Json& d) { d["wifi_candidates"][0]["password"] = std::string(63, 'p'); });
  // mDNS name: one lower-case label without .local.
  for (const char* bad : {"", "Keypad", "keypad.local", "-keypad", "keypad-", "key_pad"}) {
    reject("mdns_name", [&](Json& d) { d["mdns_name"] = bad; });
  }
  reject("mdns_name", [](Json& d) { d["mdns_name"] = std::string(64, 'a'); });
  // NTP servers.
  reject("ntp_servers", [](Json& d) { d["ntp_servers"] = Json::array(); });
  reject("ntp_servers", [](Json& d) { d["ntp_servers"] = {"a.org", "b.org", "c.org", "d.org"}; });
  reject("ntp_servers[0]", [](Json& d) { d["ntp_servers"] = {"not a host"}; });
  reject("ntp_servers[0]", [](Json& d) { d["ntp_servers"] = {"300.1.1.1"}; });
  reject("ntp_servers[1]", [](Json& d) { d["ntp_servers"] = {"pool.ntp.org", "pool.ntp.org"}; });
  accept([](Json& d) { d["ntp_servers"] = {"192.168.50.10", "pool.ntp.org", "time.example"}; });
  // Administration passwords: 12-64 printable ASCII, distinct from each other
  // and from the broker password.
  for (const char* field : {"web_admin_password", "ota_password"}) {
    reject(field, [&](Json& d) { d[field] = "elevenchars"; });
    reject(field, [&](Json& d) { d[field] = std::string(65, 'p'); });
    reject(field, [&](Json& d) { d[field] = "twelve chars\x01"; });
  }
  reject("ota_password", [](Json& d) { d["ota_password"] = d["web_admin_password"]; });
  reject("web_admin_password", [](Json& d) {
    d["mqtt_password"] = "same-password-123";
    d["web_admin_password"] = "same-password-123";
  });
  reject("ota_password", [](Json& d) {
    d["mqtt_password"] = "same-password-123";
    d["ota_password"] = "same-password-123";
  });
  reject("setup_ap_password", [](Json& d) { d["setup_ap_password"] = "1234567"; });
  reject("setup_ap_password", [](Json& d) { d["setup_ap_password"] = std::string(64, 'p'); });
  accept([](Json& d) { d["setup_ap_password"] = "a-changed-ap-password"; });
}

TEST(Config, KeypadPins) {
  const auto reject = [](const std::string& field, const std::function<void(Json&)>& change) {
    expect_rejected(Role::Keypad, "keypad", field, change);
  };
  reject("row_gpios", [](Json& d) { d["row_gpios"] = {5, 6, 7}; });
  reject("column_gpios", [](Json& d) { d["column_gpios"] = {21, 20, 10, 0}; });
  reject("row_gpios[1]", [](Json& d) { d["row_gpios"][1] = -1; });
  reject("row_gpios[1]", [](Json& d) { d["row_gpios"][1] = 12; });   // flash pin
  reject("backlight_gpio", [](Json& d) { d["backlight_gpio"] = 18; });  // USB pin
  reject("backlight_gpio", [](Json& d) { d["backlight_gpio"] = 99; });
  // All eight pins must differ.
  reject("row_gpios[3]", [](Json& d) { d["row_gpios"][3] = 5; });
  reject("column_gpios[0]", [](Json& d) { d["column_gpios"][0] = 9; });
  reject("backlight_gpio", [](Json& d) { d["backlight_gpio"] = 10; });

  // The board's pin list is an input, not a constant.
  ConfigLimits limits;
  limits.usable_gpios = {5, 6, 7, 9, 10, 20, 21};
  const ConfigParseResult result =
      parse_node_config(example("keypad"), Role::Keypad, Platform::Esp32, limits);
  EXPECT_FALSE(result.ok());
  EXPECT_TRUE(has_issue(result, "backlight_gpio"));
}

TEST(Config, ActuatorRules) {
  const auto reject = [](const std::string& field, const std::function<void(Json&)>& change) {
    expect_rejected(Role::Actuator, "actuator", field, change);
  };
  const auto accept = [](const std::function<void(Json&)>& change) {
    expect_accepted(Role::Actuator, "actuator", change);
  };
  // Only pins that nothing pulls HIGH while the chip starts.
  for (const int gpio : {2, 6, 8, 9, 11, 18, 19, 20, 21}) {
    reject("tx_gpio", [&](Json& d) { d["tx_gpio"] = gpio; });
  }
  for (const int gpio : {0, 1, 3, 4, 5, 7, 10}) {
    accept([&](Json& d) { d["tx_gpio"] = gpio; });
  }
  reject("rf_key", [](Json& d) { d["rf_key"] = 256; });
  reject("rf_key", [](Json& d) { d["rf_key"] = -1; });
  accept([](Json& d) { d["rf_key"] = 0; });
  accept([](Json& d) { d["rf_key"] = 255; });
  reject("bit_order", [](Json& d) { d["bit_order"] = "MSB"; });
  reject("bit_order", [](Json& d) { d["bit_order"] = 1; });
  accept([](Json& d) { d["bit_order"] = "lsb_first"; });
  for (const char* field : {"repeat_count", "preamble_high_us", "preamble_low_us", "zero_high_us",
                            "zero_low_us", "one_high_us", "one_low_us", "consumed_id_capacity"}) {
    reject(field, [&](Json& d) { d[field] = 0; });
    reject(field, [&](Json& d) { d[field] = -3; });
  }
  accept([](Json& d) { d["inter_frame_gap_us"] = 0; });
  reject("inter_frame_gap_us", [](Json& d) { d["inter_frame_gap_us"] = -1; });
  reject("inter_frame_gap_us", [](Json& d) { d["inter_frame_gap_us"] = 4294967296LL; });
  // Zero and one must take the same time.
  reject("one_high_us", [](Json& d) { d["one_high_us"] = 2201; });
  accept([](Json& d) {
    d["zero_high_us"] = 500;
    d["zero_low_us"] = 1500;
    d["one_high_us"] = 1500;
    d["one_low_us"] = 500;
  });
  // Bounded repeats, capacity and total schedule.
  reject("repeat_count", [](Json& d) { d["repeat_count"] = 21; });
  reject("consumed_id_capacity", [](Json& d) { d["consumed_id_capacity"] = 1025; });
  reject("repeat_count", [](Json& d) { d["inter_frame_gap_us"] = 500000; });
  // Arithmetic that would overflow 32 bits is computed, not wrapped.
  reject("repeat_count", [](Json& d) {
    d["preamble_high_us"] = 4294967295LL;
    d["preamble_low_us"] = 4294967295LL;
  });
}

TEST(Config, ActuatorScheduleArithmetic) {
  ActuatorConfig rf;
  EXPECT_EQ(actuator_schedule_us(rf), 330000u);
  rf.repeat_count = 1;
  EXPECT_EQ(actuator_schedule_us(rf), 10000u + 32000u);  // no gap after the last frame
  rf.one_low_us = 1;
  EXPECT_FALSE(actuator_bit_slot_us(rf));
  EXPECT_FALSE(actuator_schedule_us(rf));
  rf = ActuatorConfig{};
  rf.repeat_count = 4294967295u;
  rf.zero_high_us = rf.one_high_us = 4294967295u;
  rf.zero_low_us = rf.one_low_us = 4294967295u;
  rf.inter_frame_gap_us = 4294967295u;
  EXPECT_FALSE(actuator_schedule_us(rf));  // overflows 64 bits: reported, not wrapped
}

TEST(Config, ValidatorAndLoggerPaths) {
  for (const char* bad : {"", "relative/path", "/", "./x"}) {
    expect_rejected(Role::Validator, "validator", "data_dir",
                    [&](Json& d) { d["data_dir"] = bad; });
    expect_rejected(Role::Logger, "logger", "log_file", [&](Json& d) { d["log_file"] = bad; });
  }
}

TEST(Config, LoggerRules) {
  const auto reject = [](const std::string& field, const std::function<void(Json&)>& change) {
    expect_rejected(Role::Logger, "logger", field, change);
  };
  reject("site", [](Json& d) { d["site"] = ""; });
  reject("site", [](Json& d) { d["site"] = std::string(129, 's'); });
  reject("site", [](Json& d) { d["site"] = "two\nlines"; });
  expect_accepted(Role::Logger, "logger", [](Json& d) { d["site"] = "H\xc3\xb6""fe 12"; });

  reject("log_topics", [](Json& d) { d["log_topics"] = Json::array(); });
  reject("log_topics[4]",
         [](Json& d) { d["log_topics"].push_back("hoa/gate/main/audit/keycode"); });
  // The examples from REQ-ARCHIVE-NODE §3: credential and raw input topics.
  for (const char* bad :
       {"hoa/gate/main/#", "hoa/gate/main/auth/#", "hoa/gate/main/auth/codes/block",
        "hoa/gate/main/auth/codes/inventory/validator-main", "hoa/gate/main/auth/codes/+",
        "hoa/gate/main/+/codes/block", "hoa/gate/main/keypad/event", "hoa/gate/main/keypad/+",
        "hoa/gate/main/+/event", "hoa/gate/main/keypad/#", "hoa/gate/main/qr/event",
        "hoa/gate/main/alpr/event", "hoa/gate/main/+/+", "hoa/gate/main/+/#",
        // Would also match hoa/gate/main/auth/status, inside the auth subtree.
        "hoa/gate/main/+/status",
        // Outside the configured area, or not anchored in it.
        "hoa/gate/other/log/+", "hoa/gate/+/log/+", "#", "+/gate/main/log/+", "hoa/gate/main",
        "hoa/gate/mainx/log/+", "log/+",
        // Not a filter at all.
        "", "hoa/gate/main/log/#/x", "hoa/gate/main/lo+"}) {
    reject("log_topics[0]", [&](Json& d) { d["log_topics"][0] = bad; });
  }
  for (const char* good :
       {"hoa/gate/main/keypad/feedback", "hoa/gate/main/actuator/#", "hoa/gate/main/log/#",
        "hoa/gate/main/keypad-main/status", "hoa/gate/main/actuator/state",
        "hoa/gate/main/audit/+"}) {
    expect_accepted(Role::Logger, "logger", [&](Json& d) { d["log_topics"][0] = good; });
  }
}

TEST(Config, LoggerTopicGuard) {
  EXPECT_TRUE(logger_topic_is_excluded("main", "hoa/gate/main/auth/codes/block"));
  EXPECT_TRUE(logger_topic_is_excluded("main", "hoa/gate/main/auth/codes/inventory/v1"));
  EXPECT_TRUE(logger_topic_is_excluded("main", "hoa/gate/main/auth"));
  EXPECT_TRUE(logger_topic_is_excluded("main", "hoa/gate/main/keypad/event"));
  EXPECT_TRUE(logger_topic_is_excluded("main", "hoa/gate/main/qr/event"));
  EXPECT_TRUE(logger_topic_is_excluded("main", "hoa/gate/main/alpr/event"));
  EXPECT_FALSE(logger_topic_is_excluded("main", "hoa/gate/main/keypad/feedback"));
  EXPECT_FALSE(logger_topic_is_excluded("main", "hoa/gate/main/audit/keycode"));
  EXPECT_FALSE(logger_topic_is_excluded("main", "hoa/gate/main/log/keypad-main"));
}

TEST(Config, TextParsingRejectsMalformedDocuments) {
  const auto issues_for = [](const std::string& text) {
    const ConfigParseResult result =
        parse_node_config_text(text, Role::Validator, Platform::Pi);
    EXPECT_FALSE(result.ok());
    EXPECT_EQ(result.issues.size(), 1u);
    return result.issues.empty() ? std::string() : result.issues[0].message;
  };
  EXPECT_NE(issues_for("").find("not valid JSON"), std::string::npos);
  EXPECT_NE(issues_for("{\"area\": ").find("not valid JSON"), std::string::npos);
  EXPECT_NE(issues_for("[1,2]").find("JSON object"), std::string::npos);
  EXPECT_NE(issues_for("\"text\"").find("JSON object"), std::string::npos);
  // A repeated key is ambiguous, so the whole file is refused.
  std::string doubled = example_text("validator");
  doubled.insert(doubled.find("\"area\""), "\"area\": \"other\", ");
  EXPECT_NE(issues_for(doubled).find("repeated field name"), std::string::npos);
  EXPECT_NE(issues_for(std::string(70000, ' ')).find("too large"), std::string::npos);

  const ConfigParseResult good =
      parse_node_config_text(example_text("validator"), Role::Validator, Platform::Pi);
  EXPECT_TRUE(good.ok()) << describe(good);
}

TEST(Config, PlatformSubsets) {
  // A Pi service has no ESP32 settings, and an ESP32 role cannot be a Pi service.
  const ConfigParseResult keypad_on_pi =
      parse_node_config(example("keypad"), Role::Keypad, Platform::Pi);
  EXPECT_FALSE(keypad_on_pi.ok());
  EXPECT_TRUE(has_issue(keypad_on_pi, "wifi_candidates"));
  EXPECT_TRUE(has_issue(keypad_on_pi, "role"));
  // The future Heltec Code Manager: the same role with the ESP32 subset.
  Json heltec = example("code-manager");
  const Json keypad = example("keypad");
  for (const char* key : {"mqtt_brokers", "wifi_candidates", "mdns_name", "ntp_servers",
                          "web_admin_password", "ota_password", "setup_ap_password"}) {
    heltec[key] = keypad[key];
  }
  const ConfigParseResult result =
      parse_node_config(heltec, Role::CodeManager, Platform::Esp32);
  EXPECT_TRUE(result.ok()) << describe(result);
}

TEST(Config, ValidationOfTypedConfigMatchesParsing) {
  // The path the ESP32 web form will use: build the struct, then validate.
  const ConfigParseResult parsed = parse(example("actuator"), Role::Actuator);
  ASSERT_TRUE(parsed.ok());
  NodeConfig config = *parsed.config;
  EXPECT_TRUE(validate_node_config(config, Platform::Esp32).empty());
  config.actuator->one_high_us += 1;
  config.node_id = "status";
  config.mqtt_brokers[0].port = 0;
  const std::vector<ConfigIssue> issues = validate_node_config(config, Platform::Esp32);
  ASSERT_EQ(issues.size(), 3u);
  EXPECT_EQ(issues[0].field, "node_id");
  EXPECT_EQ(issues[1].field, "mqtt_brokers[0].port");
  EXPECT_EQ(issues[2].field, "one_high_us");
  // An invalid update never produces a configuration.
  Json document = node_config_to_json(config, SecretMode::Include);
  EXPECT_FALSE(parse(document, Role::Actuator).config.has_value());
}

}  // namespace

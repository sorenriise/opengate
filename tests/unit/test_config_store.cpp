// The two-slot configuration store (REQ-ESP32-COMMON §4.3 and §7) and the
// form model of the Configuration tab.
#include <algorithm>
#include <array>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <tuple>

#include <gtest/gtest.h>

#include "opengate/config_form.h"
#include "opengate/config_store.h"
#include "simulated_esp32.h"

namespace {

using namespace opengate;
using namespace opengate::testing;

Json example(const std::string& name) {
  std::ifstream in(std::string(OPENGATE_CONFIG_EXAMPLES_DIR) + "/" + name + ".json",
                   std::ios::binary);
  std::ostringstream out;
  out << in.rdbuf();
  return parse_json(out.str(), JsonLimits{65536, 16}).value;
}

NodeConfig config_of(const Json& document, Role role) {
  const ConfigParseResult result = parse_node_config(document, role, Platform::Esp32);
  EXPECT_TRUE(result.ok());
  return result.config.value_or(NodeConfig{});
}

NodeConfig keypad(const std::string& area = "main") {
  Json document = example("keypad");
  document["area"] = area;
  return config_of(document, Role::Keypad);
}

std::string stored_area(MemoryConfigFlash& flash) {
  ConfigStore store(flash, Role::Keypad);
  const StoredConfig& stored = store.load();
  return stored.config ? stored.config->area : stored_config_state_name(stored.state);
}

// --- store -------------------------------------------------------------------

TEST(ConfigStore, StartsEmptyAndKeepsEverySettingOfBothRoles) {
  for (const auto& [role, name] : {std::pair(Role::Keypad, "keypad"),
                                   std::pair(Role::Actuator, "actuator")}) {
    MemoryConfigFlash flash;
    ConfigStore store(flash, role);
    EXPECT_EQ(store.load().state, StoredConfig::State::Empty);
    EXPECT_EQ(flash.writes, 0) << "reading an empty device writes nothing";
    const NodeConfig config = config_of(example(name), role);
    ASSERT_EQ(store.commit(config), ConfigStore::CommitResult::Saved);
    EXPECT_FALSE(store.current().config) << "takes effect at the next start";

    ConfigStore after(flash, role);
    ASSERT_EQ(after.load().state, StoredConfig::State::Valid);
    EXPECT_EQ(node_config_to_json(*after.current().config, SecretMode::Include),
              node_config_to_json(config, SecretMode::Include));
    EXPECT_EQ(after.current().document, example(name));
  }
}

TEST(ConfigStore, TheNewestIntactRecordCounts) {
  MemoryConfigFlash flash;
  ConfigStore store(flash, Role::Keypad);
  store.load();
  for (const char* area : {"one", "two", "three", "four"}) {
    ASSERT_EQ(store.commit(keypad(area)), ConfigStore::CommitResult::Saved);
    EXPECT_EQ(stored_area(flash), area);
  }
  EXPECT_EQ(flash.slots.size(), 2u);
}

TEST(ConfigStore, SavingTheSameConfigurationDoesNotWrite) {
  MemoryConfigFlash flash;
  ConfigStore store(flash, Role::Keypad);
  store.load();
  store.commit(keypad());
  const int writes = flash.writes;
  EXPECT_EQ(store.commit(keypad()), ConfigStore::CommitResult::Unchanged);
  ConfigStore after(flash, Role::Keypad);
  after.load();
  EXPECT_EQ(after.commit(keypad()), ConfigStore::CommitResult::Unchanged);
  EXPECT_EQ(flash.writes, writes);
}

TEST(ConfigStore, APowerCutAtAnyByteLeavesTheOldConfiguration) {
  MemoryConfigFlash original;
  ConfigStore first(original, Role::Keypad);
  first.load();
  first.commit(keypad("old"));
  const std::size_t size =
      encode_config_record(2, to_compact_json(node_config_to_json(keypad("new"),
                                                                  SecretMode::Include)))
          .size();
  for (std::size_t written = 0; written < size; ++written) {
    MemoryConfigFlash flash = original;
    ConfigStore store(flash, Role::Keypad);
    store.load();
    flash.power_fails_after = written;
    ASSERT_EQ(store.commit(keypad("new")), ConfigStore::CommitResult::WriteFailed);
    ASSERT_EQ(stored_area(flash), "old") << written << " bytes written";
  }
}

TEST(ConfigStore, AFailedWriteKeepsTheOldConfigurationAndCanBeRepeated) {
  MemoryConfigFlash flash;
  ConfigStore store(flash, Role::Keypad);
  store.load();
  store.commit(keypad("old"));
  flash.fail_writes = true;
  EXPECT_EQ(store.commit(keypad("new")), ConfigStore::CommitResult::WriteFailed);
  EXPECT_EQ(stored_area(flash), "old");
  flash.fail_writes = false;
  EXPECT_EQ(store.commit(keypad("new")), ConfigStore::CommitResult::Saved);
  EXPECT_EQ(stored_area(flash), "new");
}

TEST(ConfigStore, EveryDamagedBitIsNoticed) {
  const std::string record = encode_config_record(7, "{\"a\":1}");
  ASSERT_TRUE(decode_config_record(record));
  EXPECT_EQ(decode_config_record(record)->generation, 7u);
  EXPECT_EQ(decode_config_record(record)->text, "{\"a\":1}");
  for (std::size_t bit = 0; bit < record.size() * 8; ++bit) {
    std::string damaged = record;
    damaged[bit / 8] = static_cast<char>(damaged[bit / 8] ^ (1 << (bit % 8)));
    EXPECT_FALSE(decode_config_record(damaged)) << bit;
  }
  EXPECT_FALSE(decode_config_record(record + "x"));
  EXPECT_FALSE(decode_config_record(""));
}

TEST(ConfigStore, DamagedAndForeignRecordsAreNotUsed) {
  MemoryConfigFlash flash;
  flash.slots[0] = "garbage";
  EXPECT_EQ(stored_area(flash), "damaged");
  flash.slots[1] = encode_config_record(1, "not json");
  EXPECT_EQ(stored_area(flash), "damaged");

  // Another role's settings, or settings a later firmware refuses.
  MemoryConfigFlash other;
  ConfigStore actuator(other, Role::Actuator);
  actuator.load();
  actuator.commit(config_of(example("actuator"), Role::Actuator));
  ConfigStore keypad_store(other, Role::Keypad);
  EXPECT_EQ(keypad_store.load().state, StoredConfig::State::Invalid);
  EXPECT_FALSE(keypad_store.current().config);
  EXPECT_FALSE(keypad_store.current().issues.empty());
}

TEST(ConfigStore, ASlotThatCannotBeReadIsNotAnEmptyOne) {
  MemoryConfigFlash flash;
  ConfigStore first(flash, Role::Keypad);
  first.load();
  first.commit(keypad("old"));  // slot 0
  first.commit(keypad("new"));  // slot 1
  const auto before = flash.slots;
  flash.writes = flash.erases = 0;
  for (const std::array<int, 2> failing : {std::array{1, 1}, std::array{1, 0}, std::array{0, 1}}) {
    flash.failing_reads = failing;
    ConfigStore store(flash, Role::Keypad);
    EXPECT_EQ(store.load().state, StoredConfig::State::Unreadable)
        << "also with one good slot: the other may be newer";
    EXPECT_FALSE(store.current().config);
    EXPECT_TRUE(store.current().document.empty());
    EXPECT_EQ(store.commit(keypad("other")), ConfigStore::CommitResult::WriteFailed);
    EXPECT_NE(store.reset_credentials(), ConfigStore::CommitResult::Saved);
    EXPECT_EQ(flash.writes + flash.erases, 0);
    flash.failing_reads = {};
    ASSERT_EQ(store.load().state, StoredConfig::State::Valid);
    EXPECT_EQ(store.current().config->area, "new");
    EXPECT_EQ(flash.slots, before);
  }
}

TEST(ConfigStore, ASaveThatCannotBeReadBackKeepsTheOldConfiguration) {
  MemoryConfigFlash flash;
  ConfigStore store(flash, Role::Keypad);
  store.load();
  store.commit(keypad("old"));
  flash.failing_reads = {0, 1};
  EXPECT_EQ(store.commit(keypad("new")), ConfigStore::CommitResult::WriteFailed);
  EXPECT_EQ(stored_area(flash), "old");
}

TEST(ConfigStore, TheLargestPossibleConfigurationFits) {
  NodeConfig config = config_of(example("actuator"), Role::Actuator);
  config.area = config.node_id = config.client_id = std::string(64, 'a');
  config.mqtt_username = std::string(128, '"');  // two bytes each in JSON
  config.mqtt_password = std::string(128, '\\');
  config.mqtt_brokers.clear();
  config.esp32->wifi_candidates.clear();
  for (int i = 0; i < 8; ++i) {
    config.mqtt_brokers.push_back(BrokerEndpoint{
        std::string(50, 'b') + "." + std::string(kMaxBrokerHostLength - 52, 'b') +
            std::to_string(i),
        65535});
    config.esp32->wifi_candidates.push_back(
        WifiCandidate{std::string(31, '"') + std::to_string(i), std::string(63, '\\')});
  }
  config.esp32->mdns_name = std::string(63, 'm');
  config.esp32->web_admin_password = std::string(64, '"');
  config.esp32->ota_password = std::string(64, '\\');
  config.esp32->setup_ap_password = std::string(63, '"');
  config.esp32->ntp_servers.clear();
  const std::string label = std::string(62, 'n') + ".";
  for (int i = 0; i < 3; ++i) {
    config.esp32->ntp_servers.push_back(label + label + label + std::string(60, 'n') +
                                        std::to_string(i));
  }
  ASSERT_TRUE(validate_node_config(config, Platform::Esp32).empty());
  MemoryConfigFlash flash;
  ConfigStore store(flash, Role::Actuator);
  store.load();
  EXPECT_EQ(store.commit(config), ConfigStore::CommitResult::Saved);
  EXPECT_EQ(ConfigStore(flash, Role::Actuator).load().state, StoredConfig::State::Valid);

  // Control characters in network names take six bytes each. That is too much
  // together with eight of the longest broker names: the stored configuration
  // stays. With names of ordinary length even that fits.
  for (WifiCandidate& candidate : config.esp32->wifi_candidates) {
    candidate.ssid = std::string(31, '\x01') + candidate.ssid.back();
  }
  ASSERT_TRUE(validate_node_config(config, Platform::Esp32).empty());
  EXPECT_EQ(store.commit(config), ConfigStore::CommitResult::TooLarge);
  EXPECT_NE(ConfigStore(flash, Role::Actuator).load().config->esp32->wifi_candidates[0].ssid,
            config.esp32->wifi_candidates[0].ssid);
  for (std::size_t i = 0; i < config.mqtt_brokers.size(); ++i) {
    config.mqtt_brokers[i].host = "opengate-pi" + std::to_string(i) + ".local";
  }
  EXPECT_EQ(store.commit(config), ConfigStore::CommitResult::Saved);
  EXPECT_EQ(ConfigStore(flash, Role::Actuator).load().state, StoredConfig::State::Valid);
}

TEST(ConfigStore, ResettingCredentialsKeepsEverythingElse) {
  MemoryConfigFlash flash;
  ConfigStore empty(flash, Role::Keypad);
  empty.load();
  EXPECT_EQ(empty.reset_credentials(), ConfigStore::CommitResult::Unchanged);
  EXPECT_EQ(flash.writes, 0);

  Json document = example("keypad");
  document["setup_ap_password"] = "my-own-ap-password";
  empty.commit(config_of(document, Role::Keypad));
  ConfigStore store(flash, Role::Keypad);
  store.load();
  ASSERT_EQ(store.reset_credentials(), ConfigStore::CommitResult::Saved);

  ConfigStore after(flash, Role::Keypad);
  EXPECT_EQ(after.load().state, StoredConfig::State::NeedsAdminPassword);
  EXPECT_FALSE(after.current().config) << "no operation without an administrator password";
  Json expected = example("keypad");
  expected.erase("web_admin_password");
  expected.erase("setup_ap_password");
  EXPECT_EQ(after.current().document, expected);
  EXPECT_EQ(after.reset_credentials(), ConfigStore::CommitResult::Unchanged);
}

// --- form --------------------------------------------------------------------

TEST(ConfigForm, HasEverySettingOfTheSchemaAndNoOther) {
  for (const auto& [role, name] : {std::pair(Role::Keypad, "keypad"),
                                   std::pair(Role::Actuator, "actuator")}) {
    std::set<std::string> fields;
    for (const ConfigField& field : esp32_config_fields(role)) {
      EXPECT_TRUE(fields.insert(field.name).second) << field.name;
    }
    std::set<std::string> schema;
    const Json document = node_config_to_json(config_of(example(name), role), SecretMode::Include);
    for (auto it = document.begin(); it != document.end(); ++it) {
      schema.insert(it.key());
    }
    EXPECT_EQ(fields, schema);
  }
}

TEST(ConfigForm, DefaultsAndSecretsAgreeWithTheConfigurationModel) {
  for (const auto& [role, name] : {std::pair(Role::Keypad, "keypad"),
                                   std::pair(Role::Actuator, "actuator")}) {
    const Json redacted = node_config_to_json(config_of(example(name), role), SecretMode::Redact);
    for (const ConfigField& field : esp32_config_fields(role)) {
      EXPECT_EQ(field.secret, *json_member(redacted, field.name) == Json("<redacted>"))
          << field.name;
      if (field.kind == FieldKind::ReadOnly) {
        continue;
      }
      // Left out, a field with a default takes it; any other one is required.
      Json document = example(name);
      document.erase(field.name);
      const ConfigParseResult result = parse_node_config(document, role, Platform::Esp32);
      EXPECT_EQ(result.ok(), field.default_json != nullptr) << field.name;
      if (result.ok()) {
        EXPECT_EQ(*json_member(node_config_to_json(*result.config, SecretMode::Include),
                               field.name),
                  parse_json(field.default_json).value)
            << field.name;
      }
    }
  }
}

TEST(ConfigForm, ANewDeviceStartsWithThePinsOfTheSite) {
  for (const auto& [role, name, pins] :
       {std::tuple(Role::Keypad, "keypad",
                   Json{{"row_gpios", {5, 6, 7, 9}},
                        {"column_gpios", {21, 20, 10}},
                        {"backlight_gpio", 8}}),
        std::tuple(Role::Actuator, "actuator", Json{{"tx_gpio", 1}})}) {
    Json filled_in = Json::object();
    for (const Json& field : config_fields_to_json(role)) {
      if (const Json* value = json_member(field, "prefill")) {
        filled_in[field["name"].get<std::string>()] = *value;
        EXPECT_EQ(field["required"], Json(true)) << "it counts only once it is saved";
        EXPECT_EQ(json_member(field, "default"), nullptr);
      }
    }
    EXPECT_EQ(filled_in, pins);
    // Saved as they are, they are accepted.
    Json document = example(name);
    document.update(filled_in);
    EXPECT_TRUE(parse_node_config(document, role, Platform::Esp32).ok()) << name;
    // Pins that somebody has saved are shown instead.
    EXPECT_EQ(config_public_view(Json::object(), role)["values"].size(), 2u);
    Json own = example(name);
    own[role == Role::Keypad ? "backlight_gpio" : "tx_gpio"] = 4;
    EXPECT_EQ(config_public_view(own, role)["values"]
                                [role == Role::Keypad ? "backlight_gpio" : "tx_gpio"],
              Json(4));
  }
}

TEST(ConfigForm, TheViewContainsNoSecret) {
  Json stored = example("actuator");
  stored["mqtt_password"] = "SECRET-mqtt";
  stored["web_admin_password"] = "SECRET-admin-1";
  stored["ota_password"] = "SECRET-ota-12";
  stored["setup_ap_password"] = "SECRET-ap";
  stored["wifi_candidates"][0]["password"] = "SECRET-wifi";
  stored["rf_key"] = 211;
  stored["unexpected"] = "SECRET-unknown";
  const Json view = config_public_view(stored, Role::Actuator);
  const std::string text = to_compact_json(view) + to_compact_json(config_fields_to_json(Role::Actuator));
  EXPECT_EQ(text.find("SECRET"), std::string::npos) << text;
  EXPECT_EQ(text.find("211"), std::string::npos);
  EXPECT_EQ(view["secrets_saved"],
            Json::array({"mqtt_password", "web_admin_password", "ota_password",
                         "setup_ap_password", "rf_key"}));
  EXPECT_EQ(view["values"]["wifi_candidates"],
            Json::array({Json{{"ssid", "OpenGate-LAN"}, {"password_saved", true}}}));
  EXPECT_EQ(view["values"]["node_id"], "actuator-main");
}

TEST(ConfigForm, SamplesAreNeverValues) {
  const Json view = config_public_view(Json::object(), Role::Keypad);
  EXPECT_EQ(view["values"], (Json{{"schema_version", 1}, {"role", "keypad"}}));
  EXPECT_TRUE(view["secrets_saved"].empty());
}

TEST(ConfigForm, UnchangedSecretsComeFromTheStoredConfiguration) {
  const Json stored = example("actuator");
  Json submitted = stored;
  submitted["mqtt_password"] = nullptr;
  submitted.erase("ota_password");
  submitted["rf_key"] = nullptr;
  submitted["wifi_candidates"][0]["password"] = nullptr;
  submitted["area"] = "north";
  Json expected = stored;
  expected["area"] = "north";
  const Json merged = merge_submitted_config(submitted, stored, Role::Actuator);
  EXPECT_EQ(node_config_to_json(config_of(merged, Role::Actuator), SecretMode::Include), expected);
  // A secret that was never stored stays missing and is reported.
  const Json fresh = merge_submitted_config(submitted, Json::object(), Role::Actuator);
  std::set<std::string> missing;
  for (const ConfigIssue& issue :
       parse_node_config(fresh, Role::Actuator, Platform::Esp32).issues) {
    missing.insert(issue.field);
  }
  EXPECT_EQ(missing, (std::set<std::string>{"mqtt_password", "ota_password", "rf_key",
                                            "wifi_candidates[0].password"}));
}

TEST(ConfigForm, AWifiPasswordStaysWithItsNetworkName) {
  Json stored = example("keypad");
  stored["wifi_candidates"] = Json::array({Json{{"ssid", "A"}, {"password", "password-a"}},
                                           Json{{"ssid", "B"}, {"password", "password-b"}}});
  Json submitted = stored;
  // Reordered, one renamed, one with a new password.
  submitted["wifi_candidates"] = Json::array({Json{{"ssid", "B"}, {"password", nullptr}},
                                              Json{{"ssid", "C"}, {"password", nullptr}},
                                              Json{{"ssid", "A"}, {"password", "new-password"}}});
  const Json merged = merge_submitted_config(submitted, stored, Role::Keypad);
  EXPECT_EQ(merged["wifi_candidates"],
            Json::array({Json{{"ssid", "B"}, {"password", "password-b"}}, Json{{"ssid", "C"}},
                         Json{{"ssid", "A"}, {"password", "new-password"}}}));
}

}  // namespace

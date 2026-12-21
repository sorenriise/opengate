// Pi service configuration files and command line (REQ-NODE-CONFIGURATION §4).
#include <cstdio>
#include <string>

#include <gtest/gtest.h>

#include "opengate/posix/clocks.h"
#include "opengate/posix/config_file.h"
#include "opengate/posix/service.h"
#include "temp_dir.h"

namespace {

using namespace opengate;
using opengate::testing::read_text_file;
using opengate::testing::TempDir;
using opengate::testing::write_text_file;

const std::string kExamples = OPENGATE_CONFIG_EXAMPLES_DIR;

TEST(ConfigFile, LoadsTheInstalledExamples) {
  EXPECT_TRUE(posix::load_config_file(kExamples + "/validator.json", Role::Validator).ok());
  EXPECT_TRUE(posix::load_config_file(kExamples + "/code-manager.json", Role::CodeManager).ok());
  EXPECT_TRUE(posix::load_config_file(kExamples + "/logger.json", Role::Logger).ok());
}

TEST(ConfigFile, MissingCorruptAndInvalidFiles) {
  TempDir dir;
  ConfigParseResult result = posix::load_config_file(dir.file("absent.json"), Role::Validator);
  ASSERT_EQ(result.issues.size(), 1u);
  EXPECT_NE(result.issues[0].message.find("cannot be read"), std::string::npos);

  write_text_file(dir.file("corrupt.json"), "{\"schema_version\": 1, \"role\": ");
  result = posix::load_config_file(dir.file("corrupt.json"), Role::Validator);
  ASSERT_EQ(result.issues.size(), 1u);
  EXPECT_NE(result.issues[0].message.find("not valid JSON"), std::string::npos);

  write_text_file(dir.file("empty.json"), "");
  EXPECT_FALSE(posix::load_config_file(dir.file("empty.json"), Role::Validator).ok());

  write_text_file(dir.file("huge.json"), std::string(70000, ' ') + "{}");
  EXPECT_FALSE(posix::load_config_file(dir.file("huge.json"), Role::Validator).ok());

  // A Pi service file must not carry ESP32 fields.
  EXPECT_FALSE(posix::load_config_file(kExamples + "/keypad.json", Role::Validator).ok());
}

TEST(Service, CommandLine) {
  const posix::ServiceInfo info{"opengate-test", Role::Logger, "/etc/opengate/logger.json"};
  posix::ServiceOptions options;
  {
    const char* argv[] = {"opengate-test"};
    EXPECT_FALSE(posix::parse_service_args(info, 1, argv, options));
    EXPECT_EQ(options.config_path, "/etc/opengate/logger.json");
    EXPECT_FALSE(options.check_config);
  }
  {
    const char* argv[] = {"opengate-test", "--config", "/tmp/other.json", "--check-config"};
    EXPECT_FALSE(posix::parse_service_args(info, 4, argv, options));
    EXPECT_EQ(options.config_path, "/tmp/other.json");
    EXPECT_TRUE(options.check_config);
  }
  {
    const char* argv[] = {"opengate-test", "--config"};
    EXPECT_EQ(posix::parse_service_args(info, 2, argv, options), posix::kExitUsage);
  }
  {
    const char* argv[] = {"opengate-test", "--frobnicate"};
    EXPECT_EQ(posix::parse_service_args(info, 2, argv, options), posix::kExitUsage);
  }
}

TEST(Service, StartupDiagnosticsNameFieldsButNotSecretValues) {
  TempDir dir;
  write_text_file(dir.file("bad.json"), R"({
    "schema_version": 1, "role": "logger", "area": "main", "node_id": "logger-main",
    "client_id": "main-logger-main",
    "mqtt_brokers": [{"host": "127.0.0.1", "port": 70000}],
    "mqtt_username": "opengate", "mqtt_password": "Sup3rSecret\tValue",
    "site": "hoa-demo", "log_topics": ["hoa/gate/main/#"], "log_file": "relative.jsonl",
    "extra_field": "Sup3rSecret"
  })");
  std::FILE* out = std::fopen(dir.file("console.txt").c_str(), "w");
  ASSERT_NE(out, nullptr);
  {
    posix::Console console("opengate-logger", out);
    const posix::ServiceInfo info{"opengate-logger", Role::Logger, "/etc/opengate/logger.json"};
    posix::ServiceOptions options;
    options.config_path = dir.file("bad.json");
    EXPECT_FALSE(posix::load_service_config(info, options, console));
  }
  std::fclose(out);
  const std::string text = read_text_file(dir.file("console.txt"));
  for (const char* field : {"mqtt_brokers[0].port", "mqtt_password", "log_topics[0]", "log_file",
                            "extra_field"}) {
    EXPECT_NE(text.find(field), std::string::npos) << field << "\n" << text;
  }
  EXPECT_EQ(text.find("Sup3rSecret"), std::string::npos) << text;
  EXPECT_EQ(text.find("70000"), std::string::npos) << text;
}

TEST(Service, ValidConfigurationRegistersItsSecretsForRedaction) {
  TempDir dir;
  std::string text = read_text_file(kExamples + "/logger.json");
  const std::string placeholder = "REPLACE_MQTT_PASSWORD";
  text.replace(text.find(placeholder), placeholder.size(), "real-broker-password");
  write_text_file(dir.file("logger.json"), text);
  std::FILE* out = std::fopen(dir.file("console.txt").c_str(), "w");
  ASSERT_NE(out, nullptr);
  {
    posix::Console console("opengate-logger", out);
    const posix::ServiceInfo info{"opengate-logger", Role::Logger, "/etc/opengate/logger.json"};
    posix::ServiceOptions options;
    options.config_path = dir.file("logger.json");
    const std::optional<NodeConfig> config = posix::load_service_config(info, options, console);
    ASSERT_TRUE(config);
    console.error("login failed for opengate / " + config->mqtt_password);
  }
  std::fclose(out);
  const std::string logged = read_text_file(dir.file("console.txt"));
  EXPECT_EQ(logged.find("real-broker-password"), std::string::npos) << logged;
  EXPECT_NE(logged.find("<redacted>"), std::string::npos);
}

TEST(Clocks, SystemClocksBehave) {
  posix::SystemWallClock wall;
  const std::optional<std::int64_t> now = wall.now_utc_ms();
  ASSERT_TRUE(now);
  EXPECT_GT(*now, 1700000000000);  // after 2023: a real UTC clock, not uptime
  posix::SteadyClock steady;
  const std::uint64_t first = steady.now_ms();
  EXPECT_LT(first, 1000u);
  EXPECT_GE(steady.now_ms(), first);
}

}  // namespace

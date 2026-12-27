// The stub Logger's behavior with a scripted MQTT client
// (REQ-ARCHIVE-NODE §3-§4). The same service runs against a real broker in
// tests/integration.
#include <cstdio>
#include <string>
#include <vector>

#include <gtest/gtest.h>
#include <sys/stat.h>

#include "fakes.h"
#include "logger_service.h"
#include "opengate/json.h"
#include "temp_dir.h"

namespace {

using namespace opengate;
using opengate::testing::FakeMqttClient;
using opengate::testing::read_lines;
using opengate::testing::read_text_file;
using opengate::testing::TempDir;

NodeConfig logger_config(const std::string& log_file) {
  NodeConfig config;
  config.role = Role::Logger;
  config.area = "main";
  config.node_id = "logger-main";
  config.client_id = "main-logger-main";
  config.mqtt_brokers = {BrokerEndpoint{"127.0.0.1", 1883}};
  config.mqtt_username = "opengate";
  config.mqtt_password = "broker-password";
  config.logger.emplace();
  config.logger->site = "hoa-demo";
  config.logger->log_topics = {"hoa/gate/main/audit/keycode", "hoa/gate/main/actuator/cmd/open",
                               "hoa/gate/main/actuator/result", "hoa/gate/main/log/+",
                               "hoa/gate/main/keypad-main/status"};
  config.logger->log_file = log_file;
  return config;
}

struct Fixture {
  Fixture() : Fixture(std::string()) {}
  explicit Fixture(const std::string& log_file)
      : path(log_file.empty() ? dir.file("main.jsonl") : log_file),
        config(logger_config(path)),
        console_file(std::fopen(dir.file("console.txt").c_str(), "w")),
        console("opengate-logger", console_file),
        writer(path),
        service(config, client, writer, console) {
    EXPECT_TRUE(validate_node_config(config, Platform::Pi).empty());
    console.redactor().add_secrets(config_secret_values(config));
  }
  ~Fixture() { std::fclose(console_file); }

  std::string console_text() {
    std::fflush(console_file);
    return read_text_file(dir.file("console.txt"));
  }

  TempDir dir;
  std::string path;
  NodeConfig config;
  std::FILE* console_file;
  posix::Console console;
  posix::JsonlWriter writer;
  FakeMqttClient client;
  logger::LoggerService service;
};

TEST(LoggerService, SubscribesToExactlyTheConfiguredFiltersAtQos1) {
  const NodeConfig config = logger_config("/tmp/unused.jsonl");
  const ManagedMqttConfig mqtt = logger::logger_mqtt_config(config);
  ASSERT_EQ(mqtt.subscriptions.size(), config.logger->log_topics.size());
  for (std::size_t i = 0; i < mqtt.subscriptions.size(); ++i) {
    EXPECT_EQ(mqtt.subscriptions[i].filter, config.logger->log_topics[i]);
    EXPECT_EQ(mqtt.subscriptions[i].qos, 1);
  }
  EXPECT_EQ(mqtt.status_topic, "hoa/gate/main/logger-main/status");
}

TEST(LoggerService, WritesObjectsFromSeveralTopicsAndNodes) {
  Fixture f;
  f.client.connect();
  f.client.push("hoa/gate/main/log/keypad-main",
                R"({"node_id":"keypad-main","level":"info","event":"boot","message":"Node started"})");
  f.client.push("hoa/gate/main/log/actuator-main",
                R"({"node_id":"actuator-main","level":"error","event":"hardware_fault","message":"TX stuck","site":"other-site"})");
  f.client.push("hoa/gate/main/audit/keycode", R"({"event_id":"e-1","decision":"accepted"})");
  f.client.push("hoa/gate/main/actuator/result",
                R"({"cmd_id":"c-1","source_event_id":"e-1","timestamp":1797638400000,"status":"completed","reason":"ok"})");
  f.service.poll();

  const std::vector<std::string> lines = read_lines(f.path);
  ASSERT_EQ(lines.size(), 4u);
  EXPECT_EQ(lines[0],
            R"({"node_id":"keypad-main","level":"info","event":"boot","message":"Node started","site":"hoa-demo"})");
  EXPECT_EQ(lines[1],
            R"({"node_id":"actuator-main","level":"error","event":"hardware_fault","message":"TX stuck","site":"other-site"})");
  EXPECT_EQ(lines[2], R"({"event_id":"e-1","decision":"accepted","site":"hoa-demo"})");
  for (const std::string& line : lines) {
    const JsonParseResult parsed = parse_json(line);
    EXPECT_TRUE(parsed.ok() && parsed.value.is_object()) << line;
  }
  EXPECT_EQ(f.service.counters().logged, 4u);
  EXPECT_TRUE(f.client.published.empty()) << "the logger publishes nothing itself";
}

TEST(LoggerService, SkipsWhatIsNotAJsonObjectWithoutCopyingIt) {
  Fixture f;
  f.client.connect();
  f.client.push("hoa/gate/main/keypad-main/status", "online");
  f.client.push("hoa/gate/main/keypad-main/status", "offline", /*retain=*/true);
  f.client.push("hoa/gate/main/log/a", "SECRET-LOOKING-RAW-TEXT 1882");
  f.client.push("hoa/gate/main/log/a", R"([{"in":"array"}])");
  f.client.push("hoa/gate/main/log/a", R"({"twice":1,"twice":2})");
  f.client.push("hoa/gate/main/log/a", "{\"bad\":\"\xff\"}");
  f.client.push("hoa/gate/main/log/a", R"({"p":")" + std::string(5000, 'x') + R"("})");
  f.client.push("hoa/gate/main/log/a", R"({"ok":true})");
  f.service.poll();

  EXPECT_EQ(read_lines(f.path), std::vector<std::string>{R"({"ok":true,"site":"hoa-demo"})"});
  const logger::LoggerCounters& counters = f.service.counters();
  EXPECT_EQ(counters.logged, 1u);
  EXPECT_EQ(counters.skipped_not_json, 4u);
  EXPECT_EQ(counters.skipped_not_object, 1u);
  EXPECT_EQ(counters.skipped_duplicate_member, 1u);
  EXPECT_EQ(counters.skipped_too_large, 1u);
  // Nothing of the rejected input reaches the service's own diagnostics.
  const std::string console = f.console_text() + f.service.summary();
  EXPECT_EQ(console.find("SECRET-LOOKING"), std::string::npos);
  EXPECT_EQ(console.find("1882"), std::string::npos);
  EXPECT_EQ(console.find("twice"), std::string::npos);
}

TEST(LoggerService, GuardsOnTheActualTopic) {
  Fixture f;
  f.client.connect();
  // Not matched by any configured filter, even though delivered.
  f.client.push("hoa/gate/main/keypad/feedback", R"({"status":"accepted"})");
  f.client.push("hoa/gate/other/log/x", R"({"area":"other"})");
  // Never logged, whatever the configuration or the broker did.
  f.client.push("hoa/gate/main/auth/codes/block", R"({"payload_200b":"AAAA"})");
  f.client.push("hoa/gate/main/keypad/event", R"({"code":"1882"})");
  f.service.poll();
  EXPECT_TRUE(read_text_file(f.path).empty());
  EXPECT_EQ(f.service.counters().skipped_topic, 4u);

  // Even a (wrongly) permissive filter list cannot log an excluded topic.
  Fixture permissive;
  permissive.config.logger->log_topics = {"hoa/gate/main/#"};
  permissive.client.connect();
  permissive.client.push("hoa/gate/main/keypad/event", R"({"code":"1882"})");
  permissive.client.push("hoa/gate/main/auth/codes/inventory/v", R"({"block_sha256":[]})");
  permissive.client.push("hoa/gate/main/audit/keycode", R"({"decision":"rejected"})");
  permissive.service.poll();
  EXPECT_EQ(read_lines(permissive.path),
            std::vector<std::string>{R"({"decision":"rejected","site":"hoa-demo"})"});
}

TEST(LoggerService, LogsDuplicatesAndRetainedDeliveriesAsReceived) {
  Fixture f;
  f.client.connect();
  f.client.push("hoa/gate/main/log/a", R"({"n":1})");
  f.client.push("hoa/gate/main/log/a", R"({"n":1})");                    // QoS 1 duplicate
  f.client.push("hoa/gate/main/log/a", R"({"n":2})", /*retain=*/true);   // retained snapshot
  f.service.poll();
  f.client.disconnect();
  f.service.poll();
  f.client.connect();
  f.client.push("hoa/gate/main/log/a", R"({"n":2})", /*retain=*/true);   // again on reconnect
  f.service.poll();
  EXPECT_EQ(read_lines(f.path).size(), 4u);
}

TEST(LoggerService, UnwritableFileDiscardsRecordsAndRecovers) {
  TempDir outer;
  const std::string log_dir = outer.file("log-directory");
  Fixture f(log_dir + "/main.jsonl");  // the directory does not exist yet
  f.client.connect();
  for (int i = 0; i < 50; ++i) {
    f.client.push("hoa/gate/main/log/a", R"({"lost":)" + std::to_string(i) + "}");
  }
  f.service.poll();
  EXPECT_EQ(f.service.counters().write_failures, 50u);
  EXPECT_EQ(f.service.counters().logged, 0u);
  EXPECT_TRUE(f.client.inbox.empty()) << "deliveries are dropped, not kept as a backlog";

  ASSERT_EQ(::mkdir(log_dir.c_str(), 0700), 0);
  f.client.push("hoa/gate/main/log/a", R"({"after":"recovery"})");
  f.service.poll();
  EXPECT_EQ(read_lines(f.path), std::vector<std::string>{R"({"after":"recovery","site":"hoa-demo"})"});

  // One report per outage, without payloads, and one for the recovery.
  const std::string console = f.console_text();
  std::size_t reports = 0;
  for (std::size_t at = console.find("cannot open the log file"); at != std::string::npos;
       at = console.find("cannot open the log file", at + 1)) {
    ++reports;
  }
  EXPECT_EQ(reports, 1u) << console;
  EXPECT_NE(console.find("writable again; 50 records were lost"), std::string::npos) << console;
  EXPECT_EQ(console.find("lost\":"), std::string::npos);
}

TEST(LoggerService, RepairsAnIncompleteTailBeforeAppending) {
  TempDir outer;
  const std::string path = outer.file("main.jsonl");
  opengate::testing::write_text_file(path, "{\"complete\":1}\n{\"cut off");
  Fixture f(path);
  f.client.connect();
  f.client.push("hoa/gate/main/log/a", R"({"next":2})");
  f.service.poll();
  EXPECT_EQ(read_text_file(path), "{\"complete\":1}\n{\"next\":2,\"site\":\"hoa-demo\"}\n");
  EXPECT_NE(f.console_text().find("removed 9 bytes of an incomplete final record"),
            std::string::npos);
}

TEST(LoggerService, ReportsConnectionChangesAndRefusedSubscriptions) {
  Fixture f;
  f.service.poll();
  f.client.connect();
  f.service.poll();
  f.client.disconnect();
  f.client.current.last_failure = MqttFailure::Network;
  f.service.poll();
  f.client.connect();
  f.client.current.subscriptions_active = false;
  f.client.current.subscriptions_refused = 2;
  f.service.poll();
  f.service.poll();
  const std::string console = f.console_text();
  EXPECT_NE(console.find("info: connected to the broker"), std::string::npos) << console;
  EXPECT_NE(console.find("info: subscribed to 5 topic filters"), std::string::npos) << console;
  EXPECT_NE(console.find("warning: broker connection lost (network)"), std::string::npos);
  EXPECT_NE(console.find("error: 2 of 5 subscriptions were refused"), std::string::npos);
  EXPECT_EQ(console.find("broker-password"), std::string::npos);
}

TEST(LoggerService, SaysWhyItIsNotConnectedOnceForEachReason) {
  Fixture f;
  f.service.poll();
  EXPECT_EQ(f.console_text().find("broker"), std::string::npos) << "nothing has been tried yet";
  for (int attempt = 0; attempt < 3; ++attempt) {
    f.client.current.last_failure = MqttFailure::Network;  // e.g. the first of two brokers
    f.service.poll();
    f.client.current.last_failure = MqttFailure::NotAuthorized;
    f.service.poll();
  }
  const std::string text = f.console_text();
  const auto count = [&text](const std::string& what) {
    std::size_t found = 0;
    for (std::size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + 1)) {
      ++found;
    }
    return found;
  };
  EXPECT_EQ(count("warning: not connected to the broker (network)"), 1u) << text;
  EXPECT_EQ(count("error: not connected to the broker (not_authorized): the broker refuses the "
                  "login; check mqtt_username and mqtt_password"),
            1u)
      << text;
  EXPECT_EQ(count("broker-password"), 0u);

  // After a connection it is said again, except for the reason of the loss.
  f.client.current.last_failure = MqttFailure::None;
  f.client.connect();
  f.service.poll();
  f.client.disconnect();
  f.client.current.last_failure = MqttFailure::Network;
  f.service.poll();
  f.service.poll();
  f.client.current.last_failure = MqttFailure::NotAuthorized;  // the password was changed
  f.service.poll();
  const std::string later = f.console_text().substr(text.size());
  EXPECT_NE(later.find("broker connection lost (network); reconnecting"), std::string::npos);
  EXPECT_EQ(later.find("not connected to the broker (network)"), std::string::npos) << later;
  EXPECT_NE(later.find("not connected to the broker (not_authorized)"), std::string::npos);
}

}  // namespace

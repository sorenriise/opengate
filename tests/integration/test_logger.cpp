// The stub Logger against a real broker (REQ-ARCHIVE-NODE §6, MQTT
// integration), in process and as the real opengate-logger program.
#include <csignal>
#include <cstdio>
#include <string>
#include <vector>

#include <gtest/gtest.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "fakes.h"
#include "integration.h"
#include "logger_service.h"
#include "opengate/diagnostic.h"
#include "opengate/json.h"
#include "opengate/posix/mosquitto_transport.h"
#include "opengate/topics.h"
#include "probe_client.h"
#include "tcp_proxy.h"
#include "temp_dir.h"

namespace {

using namespace opengate;
using namespace opengate::testing;

NodeConfig logger_config(const std::string& area, std::uint16_t port, const std::string& file) {
  NodeConfig config;
  config.role = Role::Logger;
  config.area = area;
  config.node_id = "logger-main";
  config.client_id = area + "-logger-main";
  config.mqtt_brokers = {BrokerEndpoint{"127.0.0.1", port}};
  config.mqtt_username = shared_broker().username();
  config.mqtt_password = shared_broker().password();
  config.logger.emplace();
  config.logger->site = "hoa-demo";
  const std::string root = area_topic_root(area);
  config.logger->log_topics = {root + "/audit/keycode", root + "/actuator/cmd/open",
                               root + "/actuator/result", root + "/log/+",
                               root + "/keypad-main/status"};
  config.logger->log_file = file;
  return config;
}

// The Logger service in this process, on the real libmosquitto adapter.
struct RunningLogger {
  RunningLogger(const NodeConfig& node_config, const std::string& console_path)
      : config(node_config),
        console_file(std::fopen(console_path.c_str(), "w")),
        console("opengate-logger", console_file),
        writer(config.logger->log_file),
        transport(node_connect_options(config)),
        client(transport, clock, fast(logger::logger_mqtt_config(config))),
        service(config, client, writer, console) {}
  ~RunningLogger() {
    client.stop();
    std::fclose(console_file);
  }

  static ManagedMqttConfig fast(ManagedMqttConfig mqtt) {
    mqtt.backoff_min_ms = 50;
    mqtt.backoff_max_ms = 200;
    return mqtt;
  }

  bool run_until(const std::function<bool()>& done, int timeout_ms = 8000) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (true) {
      service.poll();
      if (done()) {
        return true;
      }
      if (std::chrono::steady_clock::now() >= deadline) {
        return false;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  }
  bool run_until_logged(std::uint64_t count) {
    return run_until([&] { return service.counters().logged >= count; });
  }
  bool run_until_subscribed() {
    return run_until([&] { return client.status().subscriptions_active; });
  }

  NodeConfig config;
  std::FILE* console_file;
  posix::Console console;
  posix::JsonlWriter writer;
  posix::SteadyClock clock;
  posix::MosquittoTransport transport;
  ManagedMqttClient client;
  logger::LoggerService service;
};

class LoggerIntegration : public ::testing::Test {
 protected:
  void SetUp() override {
    area_ = unique_area();
    root_ = area_topic_root(area_);
    log_file_ = dir_.file("main.jsonl");
  }

  std::unique_ptr<ProbeClient> probe(const std::string& name) {
    TestBroker& broker = shared_broker();
    auto client = std::make_unique<ProbeClient>(area_ + "-" + name, broker.port(),
                                                broker.username(), broker.password());
    EXPECT_EQ(client->connect(), 0);
    return client;
  }

  std::vector<Json> logged() {
    std::vector<Json> records;
    for (const std::string& line : read_lines(log_file_)) {
      const JsonParseResult parsed = parse_json(line);
      EXPECT_TRUE(parsed.ok() && parsed.value.is_object()) << line;
      records.push_back(parsed.value);
    }
    return records;
  }

  TempDir dir_;
  std::string area_;
  std::string root_;
  std::string log_file_;
};

TEST_F(LoggerIntegration, LogsConfiguredTopicsOnlyAndPublishesNothingButItsStatus) {
  auto watcher = probe("watcher");
  ASSERT_TRUE(watcher->subscribe(root_ + "/#"));
  RunningLogger logger(logger_config(area_, shared_broker().port(), log_file_),
                       dir_.file("console.txt"));
  ASSERT_TRUE(logger.run_until_subscribed());

  auto producer = probe("producer");
  const std::vector<std::pair<std::string, std::string>> sent = {
      {"/audit/keycode", R"({"event_id":"e-1","decision":"accepted","timestamp":1797638400000})"},
      {"/actuator/cmd/open", R"({"cmd_id":"c-1","source_event_id":"e-1"})"},
      {"/actuator/result", R"({"cmd_id":"c-1","status":"completed","site":"other-site"})"},
      {"/log/keypad-main", R"({"node_id":"keypad-main","level":"info","event":"boot","message":"Node started"})"},
      {"/log/actuator-main", R"({"node_id":"actuator-main","level":"error","event":"hardware_fault","message":"TX stuck"})"},
      // Configured, but not JSON objects: skipped.
      {"/keypad-main/status", "online"},
      {"/log/keypad-main", R"(["not","an","object"])"},
      // Not configured: never subscribed, never logged.
      {"/keypad/feedback", R"({"status":"accepted"})"},
      {"/keypad/event", R"({"code":"1882"})"},
      {"/auth/codes/block", R"({"payload_200b":"AAAA"})"},
      {"/actuator/state", R"({"state":"idle"})"},
      // Last, so that everything before it has been handled when it is logged.
      {"/audit/keycode", R"({"event_id":"e-2","decision":"rejected"})"},
  };
  for (const auto& [topic, payload] : sent) {
    ASSERT_TRUE(producer->publish(root_ + topic, payload, 1, false));
  }
  ASSERT_TRUE(logger.run_until_logged(6));

  const std::vector<Json> records = logged();
  ASSERT_EQ(records.size(), 6u);
  EXPECT_EQ(to_compact_json(records[0]),
            R"({"event_id":"e-1","decision":"accepted","timestamp":1797638400000,"site":"hoa-demo"})");
  EXPECT_EQ(to_compact_json(records[2]),
            R"({"cmd_id":"c-1","status":"completed","site":"other-site"})")
      << "an existing site is kept";
  EXPECT_EQ(to_compact_json(records[5]),
            R"({"event_id":"e-2","decision":"rejected","site":"hoa-demo"})");
  const std::string file = read_text_file(log_file_);
  EXPECT_EQ(file.find("1882"), std::string::npos) << "no access code in the log";
  EXPECT_EQ(file.find("payload_200b"), std::string::npos);
  EXPECT_EQ(logger.service.counters().skipped_not_json, 1u);
  EXPECT_EQ(logger.service.counters().skipped_not_object, 1u);
  EXPECT_EQ(logger.service.counters().skipped_topic, 0u)
      << "unconfigured topics were not even delivered";

  // Everything on the area's topics is what the test sent, plus the Logger's
  // own retained status. The Logger publishes no command, decision or log.
  const std::string logger_status = status_topic(area_, "logger-main");
  ASSERT_TRUE(watcher->wait_for_messages(sent.size() + 1));
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  std::size_t from_logger = 0;
  for (const ProbeMessage& message : watcher->messages()) {
    if (message.topic == logger_status) {
      EXPECT_EQ(message.payload, "online");
      ++from_logger;
    }
  }
  EXPECT_EQ(from_logger, 1u);
  EXPECT_EQ(watcher->messages().size(), sent.size() + 1);
}

TEST_F(LoggerIntegration, ReconnectsResubscribesAndLogsRetainedReplay) {
  TcpProxy proxy(shared_broker().port());
  auto producer = probe("producer");
  // A retained JSON snapshot on a subscribed topic.
  ASSERT_TRUE(producer->publish(root_ + "/log/retained-node",
                                R"({"node_id":"retained-node","event":"snapshot"})", 1, true));

  RunningLogger logger(logger_config(area_, proxy.port(), log_file_), dir_.file("console.txt"));
  ASSERT_TRUE(logger.run_until_logged(1));
  ASSERT_TRUE(producer->publish(root_ + "/audit/keycode", R"({"n":1})", 1, false));
  ASSERT_TRUE(logger.run_until_logged(2));

  proxy.drop_connections();
  ASSERT_TRUE(logger.run_until([&] {
    const MqttStatus status = logger.client.status();
    return status.generation == 2 && status.subscriptions_active;
  }));
  // The retained snapshot is delivered again and logged as received.
  ASSERT_TRUE(logger.run_until_logged(3));
  ASSERT_TRUE(producer->publish(root_ + "/audit/keycode", R"({"n":2})", 1, false));
  ASSERT_TRUE(logger.run_until_logged(4));

  const std::vector<Json> records = logged();
  ASSERT_EQ(records.size(), 4u);
  EXPECT_EQ(to_compact_json(records[0]),
            R"({"node_id":"retained-node","event":"snapshot","site":"hoa-demo"})");
  EXPECT_EQ(records[2], records[0]);
  EXPECT_EQ(to_compact_json(records[3]), R"({"n":2,"site":"hoa-demo"})");
}

TEST_F(LoggerIntegration, BootDiagnosticOncePerBootFromEachNodeOnItsOwnTopic) {
  RunningLogger logger(logger_config(area_, shared_broker().port(), log_file_),
                       dir_.file("console.txt"));
  ASSERT_TRUE(logger.run_until_subscribed());

  // Two virtual nodes with the shared diagnostic publisher. The keypad goes
  // through a proxy so its connection can be cut; the actuator has no valid
  // wall clock.
  TcpProxy proxy(shared_broker().port());
  FakeWallClock keypad_wall;
  keypad_wall.now = 1797638400000;
  FakeWallClock actuator_wall;  // not valid
  MqttNode keypad(&make_mosquitto_harness, test_options(area_, "keypad-main"),
                  test_config(area_, "keypad-main", proxy.port(), {}));
  MqttNode actuator(&make_mosquitto_harness, test_options(area_, "actuator-main"),
                    test_config(area_, "actuator-main", shared_broker().port(), {}));
  DiagnosticPublisher keypad_log(*keypad.client, keypad_wall, keypad.clock, area_, "keypad-main");
  DiagnosticPublisher actuator_log(*actuator.client, actuator_wall, actuator.clock, area_,
                                   "actuator-main");
  keypad_log.set_boot_record("Keypad started", Json{{"reset_reason", "power_on"}});

  const auto run_nodes = [&](const std::function<bool()>& done) {
    return logger.run_until([&] {
      keypad.client->poll();
      keypad_log.poll();
      actuator.client->poll();
      actuator_log.poll();
      return done();
    });
  };
  ASSERT_TRUE(run_nodes([&] { return logger.service.counters().logged >= 2; }));
  EXPECT_TRUE(keypad_log.boot_reported());
  EXPECT_TRUE(actuator_log.boot_reported());

  // The keypad loses its connection three times and reconnects each time.
  for (std::uint32_t generation = 2; generation <= 4; ++generation) {
    proxy.drop_connections();
    ASSERT_TRUE(run_nodes([&] {
      const MqttStatus status = keypad.client->status();
      return status.generation == generation && status.subscriptions_active;
    }));
  }
  // A later diagnostic from the keypad marks the end; nothing else follows.
  ASSERT_TRUE(keypad_log.report(DiagnosticLevel::Warning, "mqtt_reconnected",
                                "Broker connection restored", Json{{"losses", 3}}));
  ASSERT_TRUE(run_nodes([&] { return logger.service.counters().logged >= 3; }));
  logger.run_until([] { return false; }, 300);

  const std::vector<Json> records = logged();
  ASSERT_EQ(records.size(), 3u) << "one boot record per node, not one per reconnect";
  std::size_t keypad_boots = 0;
  std::size_t actuator_boots = 0;
  for (const Json& record : records) {
    const std::string node = json_string(*json_member(record, "node_id")).value_or("");
    const std::string event = json_string(*json_member(record, "event")).value_or("");
    EXPECT_EQ(json_string(*json_member(record, "site")), "hoa-demo");
    if (event != "boot") {
      continue;
    }
    if (node == "keypad-main") {
      ++keypad_boots;
      EXPECT_EQ(json_safe_uint(*json_member(record, "timestamp")), 1797638400000u);
      EXPECT_EQ(json_string(*json_member(record, "message")), "Keypad started");
      EXPECT_EQ(to_compact_json(*json_member(record, "details")),
                R"({"reset_reason":"power_on"})");
    } else if (node == "actuator-main") {
      ++actuator_boots;
      // No valid wall clock: no timestamp, and uptime is not a substitute.
      EXPECT_EQ(json_member(record, "timestamp"), nullptr);
      EXPECT_NE(json_member(record, "uptime_ms"), nullptr);
    }
  }
  EXPECT_EQ(keypad_boots, 1u);
  EXPECT_EQ(actuator_boots, 1u);
  EXPECT_EQ(keypad_log.topic(), root_ + "/log/keypad-main");
  EXPECT_EQ(actuator_log.topic(), root_ + "/log/actuator-main");
}

TEST_F(LoggerIntegration, OtherTrafficIsUnaffectedWhileTheLogCannotBeWritten) {
  const std::string log_dir = dir_.file("not-yet-there");
  log_file_ = log_dir + "/main.jsonl";
  RunningLogger logger(logger_config(area_, shared_broker().port(), log_file_),
                       dir_.file("console.txt"));
  ASSERT_TRUE(logger.run_until_subscribed());

  auto producer = probe("producer");
  auto consumer = probe("consumer");
  ASSERT_TRUE(consumer->subscribe(root_ + "/actuator/cmd/open"));
  for (int i = 0; i < 20; ++i) {
    // Acknowledged by the broker and delivered to the consumer as usual.
    ASSERT_TRUE(producer->publish(root_ + "/actuator/cmd/open",
                                  R"({"cmd_id":"c-)" + std::to_string(i) + R"("})", 1, false));
  }
  ASSERT_TRUE(consumer->wait_for_messages(20));
  ASSERT_TRUE(logger.run_until([&] { return logger.service.counters().write_failures == 20; }));
  EXPECT_TRUE(logger.client.status().connected) << "the logger stays up";

  // The directory appears: logging resumes with new records only.
  ASSERT_EQ(::mkdir(log_dir.c_str(), 0700), 0);
  ASSERT_TRUE(producer->publish(root_ + "/actuator/cmd/open", R"({"cmd_id":"later"})", 1, false));
  ASSERT_TRUE(logger.run_until_logged(1));
  const std::vector<Json> records = logged();
  ASSERT_EQ(records.size(), 1u);
  EXPECT_EQ(to_compact_json(records[0]), R"({"cmd_id":"later","site":"hoa-demo"})");
}

// --- the real program ---------------------------------------------------------

class LoggerProgram {
 public:
  LoggerProgram(const std::string& config_path, const std::string& stderr_path) {
    pid_ = ::fork();
    if (pid_ == 0) {
      if (std::freopen(stderr_path.c_str(), "w", stderr) == nullptr) {
        ::_exit(126);
      }
      ::execl(OPENGATE_LOGGER_BINARY, OPENGATE_LOGGER_BINARY, "--config", config_path.c_str(),
              static_cast<char*>(nullptr));
      ::_exit(127);
    }
  }
  ~LoggerProgram() {
    if (pid_ > 0) {
      ::kill(pid_, SIGKILL);
      ::waitpid(pid_, nullptr, 0);
    }
  }
  // Sends SIGTERM and returns the exit status, or -1.
  int terminate() {
    ::kill(pid_, SIGTERM);
    return wait();
  }
  int wait() {
    int status = 0;
    const pid_t done = ::waitpid(pid_, &status, 0);
    pid_ = -1;
    return done > 0 && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
  }

 private:
  pid_t pid_ = -1;
};

TEST_F(LoggerIntegration, ProgramStartsBeforeTheBrokerLogsAndStopsCleanly) {
  TestBroker& broker = shared_broker();
  const NodeConfig config = logger_config(area_, broker.port(), log_file_);
  write_text_file(dir_.file("logger.json"),
                  to_compact_json(node_config_to_json(config, SecretMode::Include)));
  // An earlier run left a complete record and a cut-off one.
  write_text_file(log_file_, "{\"earlier\":true}\n{\"cut off");

  broker.stop();
  LoggerProgram program(dir_.file("logger.json"), dir_.file("stderr.txt"));
  std::this_thread::sleep_for(std::chrono::milliseconds(700));
  broker.start();

  auto watcher = probe("watcher");
  const std::string status = status_topic(area_, "logger-main");
  ASSERT_TRUE(watcher->subscribe(status));
  // Connected by itself once the broker is there (its backoff is up to 30 s
  // after repeated failures; here it has failed only a few times).
  ASSERT_TRUE(watcher->wait_for_messages(1, 20000));
  EXPECT_EQ(watcher->messages()[0].payload, "online");

  auto producer = probe("producer");
  ASSERT_TRUE(producer->publish(root_ + "/audit/keycode", R"({"decision":"accepted"})", 1, false));
  ASSERT_TRUE(wait_until([&] { return read_lines(log_file_).size() == 2; }));

  EXPECT_EQ(program.terminate(), 0);
  ASSERT_TRUE(watcher->wait_for_messages(2));
  EXPECT_EQ(watcher->messages()[1].payload, "offline") << "orderly stop: retained offline";

  EXPECT_EQ(read_text_file(log_file_),
            "{\"earlier\":true}\n{\"decision\":\"accepted\",\"site\":\"hoa-demo\"}\n");
  struct stat info {};
  ASSERT_EQ(::stat(log_file_.c_str(), &info), 0);
  const std::string service_log = read_text_file(dir_.file("stderr.txt"));
  EXPECT_NE(service_log.find("removed 9 bytes of an incomplete final record"), std::string::npos)
      << service_log;
  EXPECT_NE(service_log.find("connected to the broker"), std::string::npos) << service_log;
  EXPECT_NE(service_log.find("stopping: logged 1"), std::string::npos) << service_log;
  EXPECT_EQ(service_log.find(broker.password()), std::string::npos)
      << "the broker password never reaches the service log";
}

TEST_F(LoggerIntegration, ProgramRefusesAnInvalidConfiguration) {
  NodeConfig config = logger_config(area_, shared_broker().port(), log_file_);
  Json document = node_config_to_json(config, SecretMode::Include);
  document["log_topics"].push_back(root_ + "/#");  // would include credential topics
  write_text_file(dir_.file("logger.json"), to_compact_json(document));

  LoggerProgram program(dir_.file("logger.json"), dir_.file("stderr.txt"));
  EXPECT_EQ(program.wait(), 78);
  const std::string service_log = read_text_file(dir_.file("stderr.txt"));
  EXPECT_NE(service_log.find("log_topics[5]"), std::string::npos) << service_log;
  EXPECT_EQ(service_log.find(shared_broker().password()), std::string::npos);
  EXPECT_TRUE(read_text_file(log_file_).empty()) << "nothing was processed";

  LoggerProgram missing(dir_.file("no-such-file.json"), dir_.file("stderr2.txt"));
  EXPECT_EQ(missing.wait(), 78);
}

}  // namespace

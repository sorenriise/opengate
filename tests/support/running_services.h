// The Pi services running inside a test program, on the real libmosquitto
// adapter and with real files.
#ifndef OPENGATE_TESTS_RUNNING_SERVICES_H
#define OPENGATE_TESTS_RUNNING_SERVICES_H

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <thread>

#include <gtest/gtest.h>

#include "code_manager_service.h"
#include "integration.h"
#include "logger_service.h"
#include "opengate/posix/clocks.h"
#include "opengate/posix/file_block_store.h"
#include "opengate/posix/mosquitto_transport.h"
#include "opengate/posix/random_id.h"
#include "opengate/topics.h"
#include "validator_service.h"

namespace opengate::testing {

inline NodeConfig base_config(Role role, const std::string& area, const std::string& node_id,
                       std::uint16_t port) {
  NodeConfig config;
  config.role = role;
  config.area = area;
  config.node_id = node_id;
  config.client_id = area + "-" + node_id;
  config.mqtt_brokers = {BrokerEndpoint{"127.0.0.1", port}};
  config.mqtt_username = shared_broker().username();
  config.mqtt_password = shared_broker().password();
  return config;
}

inline NodeConfig validator_config(const std::string& area, const std::string& node_id,
                            std::uint16_t port, const std::string& data_dir) {
  NodeConfig config = base_config(Role::Validator, area, node_id, port);
  config.validator.emplace();
  config.validator->data_dir = data_dir;
  return config;
}

inline ManagedMqttConfig fast(ManagedMqttConfig mqtt) {
  mqtt.backoff_min_ms = 50;
  mqtt.backoff_max_ms = 200;
  return mqtt;
}

// Real elapsed time plus whatever a test adds, to pass 30 minutes at once.
class SkippableClock final : public MonotonicClock {
 public:
  std::uint64_t now_ms() override { return real_.now_ms() + skipped_.load(); }
  void skip(std::uint64_t ms) { skipped_.fetch_add(ms); }

 private:
  posix::SteadyClock real_;
  std::atomic<std::uint64_t> skipped_{0};
};

// The Validator service in this process: real block files, real libmosquitto.
struct RunningValidator {
  RunningValidator(const NodeConfig& node_config, const std::string& console_path)
      : config(node_config),
        console_file(std::fopen(console_path.c_str(), "a")),
        console("opengate-validator", console_file),
        store(config.validator->data_dir),
        table(store),
        transport(node_connect_options(config)),
        client(transport, mqtt_clock, fast(validator::validator_mqtt_config(config))) {
    opened = store.open(config.area, config.node_id);
    EXPECT_EQ(opened, posix::FileBlockStore::OpenResult::Ok);
    table.recover();
    service = std::make_unique<validator::ValidatorService>(config, client, wall, clock, table,
                                                            console);
  }
  ~RunningValidator() {
    client.stop();
    std::fclose(console_file);
  }
  void poll() { service->poll(); }

  NodeConfig config;
  std::FILE* console_file;
  posix::Console console;
  posix::FileBlockStore store;
  posix::FileBlockStore::OpenResult opened = posix::FileBlockStore::OpenResult::DirectoryFailed;
  CredentialTable table;
  posix::SystemWallClock wall;
  posix::SteadyClock mqtt_clock;
  SkippableClock clock;  // inventory schedule
  posix::MosquittoTransport transport;
  ManagedMqttClient client;
  std::unique_ptr<validator::ValidatorService> service;
};

struct RunningManager {
  RunningManager(const NodeConfig& node_config, const std::string& console_path)
      : config(node_config),
        console_file(std::fopen(console_path.c_str(), "a")),
        console("opengate-code-manager", console_file),
        transport(node_connect_options(config)),
        client(transport, clock, fast(code_manager::code_manager_mqtt_config(config))),
        service(config, client, wall, clock, ids, console) {}
  ~RunningManager() {
    client.stop();
    std::fclose(console_file);
  }
  void poll() { service.poll(); }

  NodeConfig config;
  std::FILE* console_file;
  posix::Console console;
  posix::SystemWallClock wall;
  posix::SteadyClock clock;
  posix::RandomIdGenerator ids;
  posix::MosquittoTransport transport;
  ManagedMqttClient client;
  code_manager::CodeManagerService service;
};

inline NodeConfig logger_config(const std::string& area, std::uint16_t port, const std::string& file) {
  NodeConfig config = base_config(Role::Logger, area, "logger-main", port);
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

}  // namespace opengate::testing

#endif  // OPENGATE_TESTS_RUNNING_SERVICES_H

// Stub Logger service (docs/REQ-ARCHIVE-NODE.md): subscribes to the configured
// MQTT topic filters and appends the JSON objects it receives to a local
// JSON Lines file. It publishes nothing but its own retained status.
#include <chrono>
#include <cstring>
#include <thread>

#include "logger_service.h"
#include "opengate/posix/clocks.h"
#include "opengate/posix/mosquitto_transport.h"
#include "opengate/posix/service.h"
#include "opengate/version.h"

int main(int argc, char** argv) {
  using namespace opengate;
  const posix::ServiceInfo info{"opengate-logger", Role::Logger, "/etc/opengate/logger.json"};

  posix::ServiceOptions options;
  if (const std::optional<int> code = posix::parse_service_args(info, argc, argv, options)) {
    return *code;
  }
  posix::Console console(info.program);
  const std::optional<NodeConfig> config = posix::load_service_config(info, options, console);
  if (!config) {
    return posix::kExitConfig;
  }
  if (options.check_config) {
    console.info("configuration in " + options.config_path + " is valid");
    return posix::kExitOk;
  }

  posix::install_stop_signals();
  console.info(std::string("version ") + kVersion + ", area " + config->area + ", node " +
               config->node_id + ", " + std::to_string(config->logger->log_topics.size()) +
               " topic filters, log file " + config->logger->log_file);

  posix::JsonlWriter writer(config->logger->log_file);
  if (writer.open() != posix::JsonlWriter::Result::Ok) {
    // Not fatal: other nodes must not depend on the logger, and the file is
    // opened again on every delivery.
    console.error(std::string("cannot open the log file (") + std::strerror(writer.last_errno()) +
                  "); will retry");
  } else if (writer.tail_bytes_removed() > 0) {
    console.warning("removed " + std::to_string(writer.tail_bytes_removed()) +
                    " bytes of an incomplete final record from the log file");
  }

  posix::SteadyClock clock;
  posix::MosquittoTransport transport(node_connect_options(*config));
  ManagedMqttClient client(transport, clock, logger::logger_mqtt_config(*config));
  logger::LoggerService service(*config, client, writer, console);

  while (!posix::stop_requested()) {
    service.poll();
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }

  client.stop();  // retained `offline`, then disconnect
  console.info("stopping: " + service.summary());
  return posix::kExitOk;
}

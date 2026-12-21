// Stub Code Manager service (docs/REQ-CODE-MANAGER.md): publishes the two
// synthetic test credentials as Block 0 and repairs whatever a Validator
// inventory reports differently from the fixed desired table. A development
// and bench fixture, not a production credential source.
#include <chrono>
#include <thread>

#include "code_manager_service.h"
#include "opengate/posix/clocks.h"
#include "opengate/posix/mosquitto_transport.h"
#include "opengate/posix/random_id.h"
#include "opengate/posix/service.h"
#include "opengate/version.h"

int main(int argc, char** argv) {
  using namespace opengate;
  const posix::ServiceInfo info{"opengate-code-manager", Role::CodeManager,
                                "/etc/opengate/code-manager.json"};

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
               config->node_id + ", credential source " + kStubVersion +
               " (synthetic test codes only)");

  posix::SystemWallClock wall_clock;
  posix::SteadyClock clock;
  posix::RandomIdGenerator ids;
  posix::MosquittoTransport transport(node_connect_options(*config));
  ManagedMqttClient client(transport, clock, code_manager::code_manager_mqtt_config(*config));
  code_manager::CodeManagerService service(*config, client, wall_clock, clock, ids, console);

  while (!posix::stop_requested()) {
    service.poll();
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }

  client.stop();  // retained `offline`, then disconnect
  console.info("stopping: " + service.summary());
  return posix::kExitOk;
}

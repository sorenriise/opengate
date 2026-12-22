// Keycode Validator service (docs/REQ-KEYCODE-VALIDATOR.md).
//
// M2: keeps the local credential blocks provisioned and durable, and reports
// their hashes. Keypad events, feedback, open commands and audit records
// arrive in M3; until then this program never opens a gate.
#include <chrono>
#include <cstring>
#include <thread>

#include "opengate/posix/clocks.h"
#include "opengate/posix/file_block_store.h"
#include "opengate/posix/mosquitto_transport.h"
#include "opengate/posix/service.h"
#include "opengate/version.h"
#include "validator_service.h"

int main(int argc, char** argv) {
  using namespace opengate;
  const posix::ServiceInfo info{"opengate-validator", Role::Validator,
                                "/etc/opengate/validator.json"};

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
               config->node_id + ", data directory " + config->validator->data_dir);
  console.info("credential data plane only: keypad events are not processed yet");

  // Local recovery comes first and needs no broker.
  posix::FileBlockStore store(config->validator->data_dir);
  switch (store.open(config->area, config->node_id)) {
    case posix::FileBlockStore::OpenResult::Ok:
      break;
    case posix::FileBlockStore::OpenResult::WrongOwner:
      console.error("the data directory holds credential blocks of another area or Validator; "
                    "configure a data_dir of its own for this identity");
      return posix::kExitConfig;
    case posix::FileBlockStore::OpenResult::Locked:
      console.error("the data directory is in use by another process");
      return posix::kExitFailure;
    case posix::FileBlockStore::OpenResult::DirectoryFailed:
      console.error(std::string("cannot use the data directory (") +
                    std::strerror(store.last_errno()) + ")");
      return posix::kExitFailure;
  }
  CredentialTable table(store);
  table.recover();

  posix::SystemWallClock wall_clock;
  posix::SteadyClock clock;
  posix::MosquittoTransport transport(node_connect_options(*config));
  ManagedMqttClient client(transport, clock, validator::validator_mqtt_config(*config));
  validator::ValidatorService service(*config, client, wall_clock, clock, table, console);

  while (!posix::stop_requested()) {
    service.poll();
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }

  client.stop();  // retained `offline`, then disconnect
  console.info("stopping: " + service.summary());
  return posix::kExitOk;
}

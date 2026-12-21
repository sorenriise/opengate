// Command line and process lifecycle shared by the Pi services.
#ifndef OPENGATE_POSIX_SERVICE_H
#define OPENGATE_POSIX_SERVICE_H

#include <optional>
#include <string>

#include "opengate/config.h"
#include "opengate/posix/console.h"

namespace opengate::posix {

inline constexpr int kExitOk = 0;
inline constexpr int kExitFailure = 1;          // runtime failure
inline constexpr int kExitUsage = 2;            // bad command line
inline constexpr int kExitNotImplemented = 3;   // service body arrives in a later milestone
inline constexpr int kExitConfig = 78;          // invalid or unreadable configuration (EX_CONFIG)

struct ServiceInfo {
  const char* program;              // executable name, e.g. "opengate-logger"
  Role role;
  const char* default_config_path;  // e.g. "/etc/opengate/logger.json"
};

struct ServiceOptions {
  std::string config_path;
  bool check_config = false;  // validate the configuration and exit
};

// Parses the command line. Returns an exit code when the program should end
// now (--version, --help, a usage error), nullopt to continue with `options`.
std::optional<int> parse_service_args(const ServiceInfo& info, int argc, const char* const* argv,
                                      ServiceOptions& options);

// Loads the configuration; on failure prints one line per issue (field names
// and rules only, never values) and returns nullopt. On success registers the
// configuration's secrets with the console's redactor.
std::optional<NodeConfig> load_service_config(const ServiceInfo& info,
                                              const ServiceOptions& options, Console& console);

// SIGINT and SIGTERM request an orderly stop; SIGPIPE is ignored.
void install_stop_signals();
bool stop_requested();

}  // namespace opengate::posix

#endif  // OPENGATE_POSIX_SERVICE_H

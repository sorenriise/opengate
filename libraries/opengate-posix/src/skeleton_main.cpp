#include "opengate/posix/skeleton_main.h"

#include <cstdio>

#include "opengate/version.h"

namespace opengate::posix {

int skeleton_main(const ServiceInfo& info, int argc, const char* const* argv) {
  ServiceOptions options;
  if (const std::optional<int> code = parse_service_args(info, argc, argv, options)) {
    return *code;
  }
  // The configuration is read and validated like a real service would.
  Console console(info.program);
  if (!load_service_config(info, options, console)) {
    return kExitConfig;
  }
  if (options.check_config) {
    console.info("configuration in " + options.config_path + " is valid");
    return kExitOk;
  }
  std::fprintf(stderr,
               "%s %s: the %s service is not implemented yet. It connects to nothing and "
               "processes no messages.\n",
               info.program, kVersion, role_name(info.role));
  return kExitNotImplemented;
}

}  // namespace opengate::posix

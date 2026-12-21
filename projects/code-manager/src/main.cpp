// Stub Code Manager service (docs/REQ-CODE-MANAGER.md).
//
// Build skeleton: `--check-config` validates the configuration file; the
// service itself arrives in M2.
#include "opengate/posix/skeleton_main.h"

int main(int argc, char** argv) {
  const opengate::posix::ServiceInfo info{"opengate-code-manager", opengate::Role::CodeManager,
                                          "/etc/opengate/code-manager.json"};
  return opengate::posix::skeleton_main(info, argc, argv);
}

// Keycode Validator service (docs/REQ-KEYCODE-VALIDATOR.md).
//
// Build skeleton: `--check-config` validates the configuration file; the
// service itself arrives in M2.
#include "opengate/posix/skeleton_main.h"

int main(int argc, char** argv) {
  const opengate::posix::ServiceInfo info{"opengate-validator", opengate::Role::Validator,
                                          "/etc/opengate/validator.json"};
  return opengate::posix::skeleton_main(info, argc, argv);
}

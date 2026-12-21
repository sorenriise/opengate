// Entry point shared by the native services whose service loop arrives in a
// later milestone (Validator and stub Code Manager: M2).
#ifndef OPENGATE_POSIX_SKELETON_MAIN_H
#define OPENGATE_POSIX_SKELETON_MAIN_H

#include "opengate/posix/service.h"

namespace opengate::posix {

// Handles the common command line. `--check-config` validates the
// configuration file (exit 0 or kExitConfig). Any other run prints that the
// service is not implemented yet and returns kExitNotImplemented, so a
// skeleton binary can never be mistaken for a running service.
int skeleton_main(const ServiceInfo& info, int argc, const char* const* argv);

}  // namespace opengate::posix

#endif  // OPENGATE_POSIX_SKELETON_MAIN_H

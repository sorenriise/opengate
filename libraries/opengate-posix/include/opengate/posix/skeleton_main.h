// Placeholder entry point shared by the native services until their real
// service loops arrive (M1 onward).
#ifndef OPENGATE_POSIX_SKELETON_MAIN_H
#define OPENGATE_POSIX_SKELETON_MAIN_H

namespace opengate::posix {

inline constexpr int kExitOk = 0;
inline constexpr int kExitUsage = 2;
inline constexpr int kExitNotImplemented = 3;

// Handles `--version` and `--help` (exit 0). Any other invocation prints that
// the service is not implemented yet and returns kExitNotImplemented, so a
// skeleton binary can never be mistaken for a running service. Unknown
// options return kExitUsage. `program` is the executable name, `role` the
// configuration role string (REQ-NODE-CONFIGURATION §2.1).
int skeleton_main(const char* program, const char* role, int argc, const char* const* argv);

}  // namespace opengate::posix

#endif  // OPENGATE_POSIX_SKELETON_MAIN_H

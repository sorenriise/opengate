#include "opengate/posix/skeleton_main.h"

#include <cstdio>
#include <string_view>

#include "opengate/version.h"

namespace opengate::posix {
namespace {

void print_usage(std::FILE* out, const char* program) {
  std::fprintf(out,
               "Usage: %s [--config <path>] [--version] [--help]\n"
               "\n"
               "  --config <path>  JSON configuration file (not read yet)\n"
               "  --version        print the version and exit\n"
               "  --help           print this help and exit\n",
               program);
}

}  // namespace

int skeleton_main(const char* program, const char* role, int argc, const char* const* argv) {
  for (int i = 1; i < argc; ++i) {
    const std::string_view arg = argv[i];
    if (arg == "--version") {
      std::printf("%s %s (role %s, C++ %ld)\n", program, kVersion, role, kCxxStandard);
      return kExitOk;
    }
    if (arg == "--help" || arg == "-h") {
      print_usage(stdout, program);
      return kExitOk;
    }
    if (arg == "--config") {
      if (i + 1 >= argc) {
        std::fprintf(stderr, "%s: --config needs a path\n", program);
        print_usage(stderr, program);
        return kExitUsage;
      }
      ++i;  // accepted so service units can be written now; not read yet
      continue;
    }
    std::fprintf(stderr, "%s: unknown option '%s'\n", program, argv[i]);
    print_usage(stderr, program);
    return kExitUsage;
  }

  std::fprintf(stderr,
               "%s %s: the %s service is not implemented yet (milestone M0 build "
               "skeleton). It connects to nothing and processes no messages.\n",
               program, kVersion, role);
  return kExitNotImplemented;
}

}  // namespace opengate::posix

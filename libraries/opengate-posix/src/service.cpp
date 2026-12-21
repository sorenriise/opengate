#include "opengate/posix/service.h"

#include <csignal>
#include <cstdio>
#include <string_view>

#include "opengate/posix/config_file.h"
#include "opengate/version.h"

namespace opengate::posix {
namespace {

volatile std::sig_atomic_t g_stop_requested = 0;

extern "C" void on_stop_signal(int) {
  g_stop_requested = 1;
}

void print_usage(std::FILE* out, const ServiceInfo& info) {
  std::fprintf(out,
               "Usage: %s [--config <path>] [--check-config] [--version] [--help]\n"
               "\n"
               "  --config <path>  JSON configuration file (default: %s)\n"
               "  --check-config   validate the configuration file and exit\n"
               "  --version        print the version and exit\n"
               "  --help           print this help and exit\n",
               info.program, info.default_config_path);
}

}  // namespace

std::optional<int> parse_service_args(const ServiceInfo& info, int argc, const char* const* argv,
                                      ServiceOptions& options) {
  options.config_path = info.default_config_path;
  for (int i = 1; i < argc; ++i) {
    const std::string_view arg = argv[i];
    if (arg == "--version") {
      std::printf("%s %s (role %s, C++ %ld)\n", info.program, kVersion, role_name(info.role),
                  kCxxStandard);
      return kExitOk;
    }
    if (arg == "--help" || arg == "-h") {
      print_usage(stdout, info);
      return kExitOk;
    }
    if (arg == "--check-config") {
      options.check_config = true;
      continue;
    }
    if (arg == "--config") {
      if (i + 1 >= argc) {
        std::fprintf(stderr, "%s: --config needs a path\n", info.program);
        print_usage(stderr, info);
        return kExitUsage;
      }
      options.config_path = argv[++i];
      continue;
    }
    std::fprintf(stderr, "%s: unknown option '%s'\n", info.program, argv[i]);
    print_usage(stderr, info);
    return kExitUsage;
  }
  return std::nullopt;
}

std::optional<NodeConfig> load_service_config(const ServiceInfo& info,
                                              const ServiceOptions& options, Console& console) {
  ConfigParseResult result = load_config_file(options.config_path, info.role);
  if (!result.ok()) {
    console.error("invalid configuration in " + options.config_path + ":");
    for (const ConfigIssue& issue : result.issues) {
      console.error(issue.field.empty() ? "  " + issue.message
                                        : "  " + issue.field + ": " + issue.message);
    }
    return std::nullopt;
  }
  console.redactor().add_secrets(config_secret_values(*result.config));
  return std::move(result.config);
}

void install_stop_signals() {
  struct sigaction action {};
  action.sa_handler = on_stop_signal;
  sigemptyset(&action.sa_mask);
  sigaction(SIGINT, &action, nullptr);
  sigaction(SIGTERM, &action, nullptr);
  std::signal(SIGPIPE, SIG_IGN);
}

bool stop_requested() {
  return g_stop_requested != 0;
}

}  // namespace opengate::posix

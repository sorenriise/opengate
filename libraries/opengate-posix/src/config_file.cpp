#include "opengate/posix/config_file.h"

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

#include "opengate/posix/file_io.h"

namespace opengate::posix {
namespace {

constexpr std::size_t kMaxConfigBytes = 65536;

}  // namespace

ConfigParseResult load_config_file(const std::string& path, Role program_role) {
  const std::optional<std::vector<std::uint8_t>> bytes = read_file(path, kMaxConfigBytes);
  if (!bytes) {
    ConfigParseResult result;
    result.issues.push_back(
        ConfigIssue{"", "the configuration file cannot be read (missing, unreadable or larger "
                        "than 64 KB)"});
    return result;
  }
  const std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
  return parse_node_config_text(text, program_role, Platform::Pi, ConfigLimits{}, kMaxConfigBytes);
}

}  // namespace opengate::posix

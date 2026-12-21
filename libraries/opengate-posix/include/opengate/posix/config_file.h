// Reads a Pi service's JSON configuration file (REQ-NODE-CONFIGURATION §4).
#ifndef OPENGATE_POSIX_CONFIG_FILE_H
#define OPENGATE_POSIX_CONFIG_FILE_H

#include <string>

#include "opengate/config.h"

namespace opengate::posix {

// Reads and validates the file for the program with role `program_role`. A
// file that cannot be read gives one issue with an empty field name. Issues
// never contain values from the file.
ConfigParseResult load_config_file(const std::string& path, Role program_role);

}  // namespace opengate::posix

#endif  // OPENGATE_POSIX_CONFIG_FILE_H

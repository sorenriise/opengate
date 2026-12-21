// Build identification for the ESP32 firmware projects.
#ifndef OPENGATE_ARDUINO_BUILD_INFO_H
#define OPENGATE_ARDUINO_BUILD_INFO_H

#include <Print.h>

namespace opengate::arduino {

// Runs the portable core's CRC-32 check vector on the device. True when the
// shared core sources linked into this firmware give the specified result.
bool core_self_check() noexcept;

// Prints the firmware role, OpenGate version, language standard and framework
// versions, one item per line. `role` is the configuration role string.
void print_build_info(Print& out, const char* role);

}  // namespace opengate::arduino

#endif  // OPENGATE_ARDUINO_BUILD_INFO_H

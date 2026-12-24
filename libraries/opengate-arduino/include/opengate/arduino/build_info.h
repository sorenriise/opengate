// Build identification for the ESP32 firmware projects.
#ifndef OPENGATE_ARDUINO_BUILD_INFO_H
#define OPENGATE_ARDUINO_BUILD_INFO_H

#include <Print.h>

#include <cstdint>
#include <string>

namespace opengate::arduino {

// E.g. "0.1.0 (43fe8a5c21)": the OpenGate version and the Git commit it was
// built from, with a "+" after a commit with local changes.
std::string firmware_version();

// 00:00 UTC of the day this firmware was built (projects/pio_build_date.py).
std::int64_t build_date_utc_ms() noexcept;

// Runs the portable core's CRC-32 check vector on the device. True when the
// shared core sources linked into this firmware give the specified result.
bool core_self_check() noexcept;

// Prints the firmware role, OpenGate version, language standard and framework
// versions, one item per line. `role` is the configuration role string.
void print_build_info(Print& out, const char* role);

}  // namespace opengate::arduino

#endif  // OPENGATE_ARDUINO_BUILD_INFO_H

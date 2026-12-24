// The chip itself: identity, restarts, memory, random numbers, the serial
// console's output, and which of the two installed firmwares starts next.
#ifndef OPENGATE_ARDUINO_ESP_DEVICE_H
#define OPENGATE_ARDUINO_ESP_DEVICE_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "opengate/esp32_node.h"
#include "opengate/random.h"

namespace opengate::arduino {

// Station MAC address, 12 uppercase hexadecimal digits.
std::string device_id();
// Why the chip last started, e.g. "power_on", "software", "task_watchdog".
const char* reset_reason();

class EspRandom final : public RandomSource {
 public:
  // The hardware generator; truly random while the radio is on.
  void fill(std::uint8_t* out, std::size_t size) override;
};

class EspDevice final : public NodeDevice {
 public:
  void restart() override;
  void log(std::string_view line) override;
  Json health() override;
  bool firmware_on_trial() override;
  void confirm_firmware() override;
  void reject_firmware() override;
};

}  // namespace opengate::arduino

#endif  // OPENGATE_ARDUINO_ESP_DEVICE_H

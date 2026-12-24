// The two configuration slots in the ESP32's NVS partition (REQ-ESP32-COMMON
// §7). Nothing else of OpenGate is in flash.
#ifndef OPENGATE_ARDUINO_NVS_CONFIG_FLASH_H
#define OPENGATE_ARDUINO_NVS_CONFIG_FLASH_H

#include <optional>
#include <string>
#include <string_view>

#include "opengate/config_store.h"

namespace opengate::arduino {

class NvsConfigFlash final : public ConfigFlash {
 public:
  std::optional<std::string> read(std::size_t slot) override;
  bool write(std::size_t slot, std::string_view record) override;
  bool erase(std::size_t slot) override;
};

}  // namespace opengate::arduino

#endif  // OPENGATE_ARDUINO_NVS_CONFIG_FLASH_H

// The common ESP32 firmware (REQ-ESP32-COMMON) around one role. A project's
// main.cpp is:
//
//   MyRole role;
//   opengate::arduino::Esp32Firmware firmware(role);
//   void setup() { firmware.begin(); }
//   void loop() { firmware.poll(); }
//
// Everything of the node runs in Arduino's loop task. A watchdog restarts the
// chip when loop() stops for 10 seconds.
#ifndef OPENGATE_ARDUINO_ESP32_FIRMWARE_H
#define OPENGATE_ARDUINO_ESP32_FIRMWARE_H

#include <memory>

#include "opengate/esp32_node.h"

namespace opengate::arduino {

class Esp32Firmware {
 public:
  // `role` must outlive the firmware. Nothing happens before begin().
  explicit Esp32Firmware(NodeRole& role);
  ~Esp32Firmware();

  void begin();
  void poll();

 private:
  struct Parts;

  NodeRole& role_;
  std::unique_ptr<Parts> parts_;
};

}  // namespace opengate::arduino

#endif  // OPENGATE_ARDUINO_ESP32_FIRMWARE_H

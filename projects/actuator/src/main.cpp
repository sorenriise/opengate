// OpenGate actuator firmware (docs/REQ-GATE-ACTUATOR.md): the actuator role on
// the transmit pin, around the common ESP32 platform (docs/REQ-ESP32-COMMON.md).
#include "opengate/actuator_role.h"
#include "opengate/arduino/esp32_firmware.h"
#include "rmt_pulses.h"

namespace {

RmtPulses hardware;
opengate::ActuatorRole role(hardware);
opengate::arduino::Esp32Firmware firmware(role);

}  // namespace

void setup() {
  firmware.begin();
}

void loop() {
  firmware.poll();
}

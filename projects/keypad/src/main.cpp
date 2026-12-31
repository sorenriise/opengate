// OpenGate keypad firmware (docs/REQ-KEYPAD-ESP32.md): the keypad role on its
// pins, around the common ESP32 platform (docs/REQ-ESP32-COMMON.md).
#include "gpio_keypad.h"
#include "opengate/arduino/esp32_firmware.h"
#include "opengate/keypad_role.h"

namespace {

GpioKeypad hardware;
opengate::KeypadRole role(hardware);
opengate::arduino::Esp32Firmware firmware(role);

}  // namespace

void setup() {
  firmware.begin();
}

void loop() {
  firmware.poll();
}

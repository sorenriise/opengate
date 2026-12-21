// OpenGate RF gate actuator firmware (docs/REQ-GATE-ACTUATOR.md).
//
// M0 build skeleton: proves that this PlatformIO project compiles as C++17
// against the shared opengate-core and opengate-arduino libraries. It joins no
// network and accepts no commands. No GPIO is configured, so the RF transmit
// pin is never driven and nothing can be transmitted.
#include <Arduino.h>

#include "opengate/arduino/build_info.h"

void setup() {
  Serial.begin(115200);
  opengate::arduino::print_build_info(Serial, "actuator");
}

void loop() {
  delay(1000);
}

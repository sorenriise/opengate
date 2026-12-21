// OpenGate keypad firmware (docs/REQ-KEYPAD-ESP32.md).
//
// M0 build skeleton: proves that this PlatformIO project compiles as C++17
// against the shared opengate-core and opengate-arduino libraries. It scans no
// keys, joins no network and publishes nothing. No GPIO is configured.
#include <Arduino.h>

#include "opengate/arduino/build_info.h"

void setup() {
  Serial.begin(115200);
  opengate::arduino::print_build_info(Serial, "keypad");
}

void loop() {
  delay(1000);
}

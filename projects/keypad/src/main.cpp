// OpenGate keypad firmware (docs/REQ-KEYPAD-ESP32.md).
//
// M4: the common ESP32 platform (docs/REQ-ESP32-COMMON.md). The node can be
// configured, joins Wi-Fi and MQTT, shows its web interface and takes updates.
// It configures no GPIO and scans no keys and drives no backlight; that comes with M5.
#include "opengate/arduino/esp32_firmware.h"
#include "opengate/arduino/platform_only_role.h"
#include "opengate/keypad_node.h"

namespace {

opengate::arduino::PlatformOnlyRole role(
    opengate::Role::Keypad,
    [](const opengate::NodeConfig& config) { return opengate::KeypadNode::subscriptions(config.area); });
opengate::arduino::Esp32Firmware firmware(role);

}  // namespace

void setup() {
  firmware.begin();
}

void loop() {
  firmware.poll();
}

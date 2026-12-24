// OpenGate actuator firmware (docs/REQ-GATE-ACTUATOR.md).
//
// M4: the common ESP32 platform (docs/REQ-ESP32-COMMON.md). The node can be
// configured, joins Wi-Fi and MQTT, shows its web interface and takes updates.
// It configures no GPIO and transmits nothing; that comes with M5.
#include "opengate/arduino/esp32_firmware.h"
#include "opengate/arduino/platform_only_role.h"
#include "opengate/actuator_node.h"

namespace {

opengate::arduino::PlatformOnlyRole role(
    opengate::Role::Actuator,
    [](const opengate::NodeConfig& config) { return opengate::ActuatorNode::subscriptions(config.area); });
opengate::arduino::Esp32Firmware firmware(role);

}  // namespace

void setup() {
  firmware.begin();
}

void loop() {
  firmware.poll();
}

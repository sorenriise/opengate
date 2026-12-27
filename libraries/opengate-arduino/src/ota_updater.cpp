#include "opengate/arduino/ota_updater.h"

#include <Arduino.h>
#include <ArduinoOTA.h>
#include <Update.h>

namespace opengate::arduino {
namespace {

constexpr std::uint32_t kStackBytes = 8192;
// espota.py waits 10 seconds for the device to begin.
constexpr std::uint32_t kPermissionTimeoutMs = 9000;
constexpr int kReceiveTimeoutMs = 5000;

}  // namespace

void OtaUpdater::enable(const std::string& password) {
  enabled_ = true;
  if (task_started_) {
    return;  // the configuration, and with it the password, is fixed until a restart
  }
  password_ = password;
  task_started_ = xTaskCreate([](void* self) { static_cast<OtaUpdater*>(self)->run(); }, "ota",
                              kStackBytes, this, /*priority=*/1, nullptr) == pdPASS;
}

void OtaUpdater::disable() {
  enabled_ = false;  // a running transfer ends by itself without a network
}

bool OtaUpdater::answer(bool allow) {
  return change(State::Requested, allow ? State::Installing : State::Ready);
}

void OtaUpdater::acknowledge_failure() {
  change(State::Failed, State::Ready);
}

// --- the task ----------------------------------------------------------------

void OtaUpdater::run() {
  ArduinoOTA.setPort(kOtaPort);
  ArduinoOTA.setMdnsEnabled(false);  // EspNetworkServices announces it
  ArduinoOTA.setRebootOnSuccess(false);
  ArduinoOTA.setTimeout(kReceiveTimeoutMs);
  ArduinoOTA.setPassword(password_.c_str());
  ArduinoOTA.onStart([this] { on_start(); });
  ArduinoOTA.onEnd([this] { change(State::Installing, State::Finished); });
  // Also called for a wrong password, when nothing was being installed.
  ArduinoOTA.onError([this](ota_error_t) { change(State::Installing, State::Failed); });
  for (;;) {
    if (enabled_ && change(State::Off, State::Ready)) {
      ArduinoOTA.begin();
    } else if (!enabled_ && change(State::Ready, State::Off)) {
      ArduinoOTA.end();
    }
    if (state_ != State::Off) {
      ArduinoOTA.handle();
    }
    delay(20);
  }
}

void OtaUpdater::on_start() {
  // Only firmware. The library would also overwrite the unused file system.
  if (ArduinoOTA.getCommand() == U_FLASH && change(State::Ready, State::Requested)) {
    for (std::uint32_t waited = 0; state_ == State::Requested; waited += 10) {
      if (waited >= kPermissionTimeoutMs) {
        change(State::Requested, State::Ready);
      } else {
        delay(10);
      }
    }
  }
  if (state_ != State::Installing) {
    Update.abort();  // the library then tells the client that it failed
  }
}

}  // namespace opengate::arduino

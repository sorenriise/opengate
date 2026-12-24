// Firmware updates over the network with the protocol of Arduino's espota.py
// (ArduinoOTA), protected by the configured password.
//
// ArduinoOTA blocks while it checks a password and for the whole transfer, so
// it runs in its own task. A transfer starts only after the node's main loop
// has agreed through answer(). The new firmware starts with the next restart,
// which the node decides about.
#ifndef OPENGATE_ARDUINO_OTA_UPDATER_H
#define OPENGATE_ARDUINO_OTA_UPDATER_H

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

#include "opengate/esp32_node.h"

namespace opengate::arduino {

inline constexpr std::uint16_t kOtaPort = 3232;  // espota.py's default

class OtaUpdater final : public FirmwareUpdater {
 public:
  void enable(const std::string& password) override;
  void disable() override;
  State state() override { return state_; }
  void answer(bool allow) override;
  void acknowledge_failure() override;

 private:
  [[noreturn]] void run();
  bool change(State from, State to) { return state_.compare_exchange_strong(from, to); }
  void on_start();

  std::atomic<State> state_{State::Off};
  std::atomic<bool> enabled_{false};
  bool task_started_ = false;
  std::string password_;  // set before the task starts, then constant
};

}  // namespace opengate::arduino

#endif  // OPENGATE_ARDUINO_OTA_UPDATER_H

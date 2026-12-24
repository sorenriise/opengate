// The keypad as the role of an ESP32 node: the matrix, the backlight and the
// entry logic (REQ-KEYPAD-ESP32) between the hardware and the common platform.
#ifndef OPENGATE_KEYPAD_ROLE_H
#define OPENGATE_KEYPAD_ROLE_H

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "opengate/esp32_node.h"
#include "opengate/key_reader.h"
#include "opengate/keypad_node.h"
#include "opengate/random_id.h"

namespace opengate {

// The key matrix, the backlight and a periodic timer.
class KeypadHardware : public KeypadPins {
 public:
  // Sets the pins up with every row released and the backlight off, then calls
  // `tick` with the time in microseconds every kKeyScanStepUs, beside the main
  // loop and until the program ends. Called once. False when that failed.
  virtual bool begin(const KeypadConfig& config, std::function<void(std::uint64_t)> tick) = 0;
  // Light on or off; the pin's polarity is the hardware's concern.
  virtual void set_backlight(bool on) = 0;
};

class KeypadRole : public NodeRole {
 public:
  // `hardware` must outlive the role. It is not used before start().
  explicit KeypadRole(KeypadHardware& hardware) : hardware_(hardware), reader_(hardware) {}

  Role role() const override { return Role::Keypad; }
  std::vector<MqttSubscription> subscriptions(const NodeConfig& config) override;
  void start(const NodeConfig& config, NodeServices services) override;
  void poll() override;
  bool idle() override;
  // Keys off and backlight dark until the next poll(): the keypad is visibly
  // out of service during setup, recovery and an update.
  void force_safe() override;
  Json overview() override;
  std::vector<std::string> problems() override;

  const KeypadNode* node() const { return node_ ? &*node_ : nullptr; }

 private:
  void set_backlight(bool on);

  KeypadHardware& hardware_;
  KeyReader reader_;
  bool hardware_ready_ = false;
  MonotonicClock* clock_ = nullptr;
  std::optional<RandomIds> ids_;
  std::optional<KeypadNode> node_;
  bool light_on_ = false;
  // The backlight changes in poll(), so this is how late a change can be.
  std::optional<std::uint64_t> last_poll_ms_;
  std::uint64_t longest_pause_ms_ = 0;
};

}  // namespace opengate

#endif  // OPENGATE_KEYPAD_ROLE_H

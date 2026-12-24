// The keypad's pins on the ESP32: a 3x4 matrix, the backlight switch and the
// timer that scans (REQ-KEYPAD-ESP32 §2). Wiring: docs/M5-BENCH-GUIDE.md.
#ifndef OPENGATE_KEYPAD_GPIO_KEYPAD_H
#define OPENGATE_KEYPAD_GPIO_KEYPAD_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>

#include "opengate/keypad_role.h"

class GpioKeypad final : public opengate::KeypadHardware {
 public:
  bool begin(const opengate::KeypadConfig& config,
             std::function<void(std::uint64_t)> tick) override;
  void set_backlight(bool on) override;

  void drive_row_low(std::size_t row) override;
  void release_row(std::size_t row) override;
  bool column_is_low(std::size_t column) override;

 private:
  static void on_timer(void* self);

  opengate::KeypadConfig config_;
  std::function<void(std::uint64_t)> tick_;
};

#endif  // OPENGATE_KEYPAD_GPIO_KEYPAD_H

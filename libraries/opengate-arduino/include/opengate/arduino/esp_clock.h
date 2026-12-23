// The ESP32's clocks behind the portable interfaces.
#ifndef OPENGATE_ARDUINO_ESP_CLOCK_H
#define OPENGATE_ARDUINO_ESP_CLOCK_H

#include <esp_timer.h>
#include <sys/time.h>

#include <cstdint>
#include <optional>

#include "opengate/clock.h"

namespace opengate::arduino {

// Since this object was made, early in setup(); 64 bits, so it does not wrap
// like millis(). It counts from a start of its own because the actuator takes
// the boot time from it, and only a restart that also resets the chip's timer
// would begin at zero.
class EspMonotonicClock final : public MonotonicClock {
 public:
  std::uint64_t now_ms() override {
    return static_cast<std::uint64_t>(esp_timer_get_time() - start_us_) / 1000;
  }

 private:
  const std::int64_t start_us_ = esp_timer_get_time();
};

// The system time, which NTP sets. It keeps running through a restart, but
// starts at 1970 after a power cut: use it through BuildDateClock.
class EspWallClock final : public WallClock {
 public:
  std::optional<std::int64_t> now_utc_ms() override {
    timeval now{};
    if (gettimeofday(&now, nullptr) != 0) {
      return std::nullopt;
    }
    return static_cast<std::int64_t>(now.tv_sec) * 1000 + now.tv_usec / 1000;
  }
};

}  // namespace opengate::arduino

#endif  // OPENGATE_ARDUINO_ESP_CLOCK_H

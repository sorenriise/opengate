// The clock rule of the ESP32 nodes (REQ-ESP32-COMMON §6): the wall clock is
// not ready while it is earlier than the firmware's build date.
//
// The ESP32's clock survives a restart but not a power cut, after which it
// starts at 1970. No synchronized clock can be earlier than the day the
// running firmware was built, so such a time has not been set yet.
#ifndef OPENGATE_BUILD_DATE_CLOCK_H
#define OPENGATE_BUILD_DATE_CLOCK_H

#include <cstdint>
#include <optional>

#include "opengate/clock.h"

namespace opengate {

class BuildDateClock final : public WallClock {
 public:
  // `source` must outlive this clock. `build_date_utc_ms`: 00:00 UTC of the
  // build day.
  BuildDateClock(WallClock& source, std::int64_t build_date_utc_ms)
      : source_(source), build_date_utc_ms_(build_date_utc_ms) {}

  std::optional<std::int64_t> now_utc_ms() override {
    const std::optional<std::int64_t> now = source_.now_utc_ms();
    return now && *now >= build_date_utc_ms_ ? now : std::nullopt;
  }

  std::int64_t build_date_utc_ms() const { return build_date_utc_ms_; }

 private:
  WallClock& source_;
  const std::int64_t build_date_utc_ms_;
};

}  // namespace opengate

#endif  // OPENGATE_BUILD_DATE_CLOCK_H

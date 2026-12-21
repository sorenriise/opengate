// Injected clocks. Portable code never reads a clock directly, so tests can
// supply their own.
#ifndef OPENGATE_CLOCK_H
#define OPENGATE_CLOCK_H

#include <cstdint>
#include <optional>

namespace opengate {

// UTC wall clock in Unix epoch milliseconds.
class WallClock {
 public:
  virtual ~WallClock() = default;
  // nullopt while the clock is not valid. V1 assumes synchronized clocks; the
  // unavailable case is defensive and exercised with injected clocks.
  virtual std::optional<std::int64_t> now_utc_ms() = 0;
};

// Milliseconds since an arbitrary start (boot or process start); never jumps.
class MonotonicClock {
 public:
  virtual ~MonotonicClock() = default;
  virtual std::uint64_t now_ms() = 0;
};

}  // namespace opengate

#endif  // OPENGATE_CLOCK_H

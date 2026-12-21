// The operating system's clocks.
#ifndef OPENGATE_POSIX_CLOCKS_H
#define OPENGATE_POSIX_CLOCKS_H

#include <chrono>

#include "opengate/clock.h"

namespace opengate::posix {

// UTC from the OS. Time synchronization is OS-managed on the Pi and v1 treats
// this clock as always valid (IMPLEMENTATION-PLAN §2.2).
class SystemWallClock final : public WallClock {
 public:
  std::optional<std::int64_t> now_utc_ms() override;
};

// Milliseconds since this object was created.
class SteadyClock final : public MonotonicClock {
 public:
  SteadyClock();
  std::uint64_t now_ms() override;

 private:
  std::chrono::steady_clock::time_point start_;
};

}  // namespace opengate::posix

#endif  // OPENGATE_POSIX_CLOCKS_H

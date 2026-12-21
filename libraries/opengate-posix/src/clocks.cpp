#include "opengate/posix/clocks.h"

namespace opengate::posix {

std::optional<std::int64_t> SystemWallClock::now_utc_ms() {
  const auto since_epoch = std::chrono::system_clock::now().time_since_epoch();
  return std::chrono::duration_cast<std::chrono::milliseconds>(since_epoch).count();
}

SteadyClock::SteadyClock() : start_(std::chrono::steady_clock::now()) {}

std::uint64_t SteadyClock::now_ms() {
  const auto elapsed = std::chrono::steady_clock::now() - start_;
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count());
}

}  // namespace opengate::posix

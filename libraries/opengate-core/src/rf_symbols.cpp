#include "opengate/rf_symbols.h"

#include <algorithm>

namespace opengate {

std::optional<std::vector<std::uint32_t>> rf_symbols(const RfSchedule& schedule) {
  if (schedule.segments.empty() || schedule.segments.back().high) {
    return std::nullopt;
  }
  std::vector<std::uint32_t> symbols;
  bool half = false;  // the last symbol has only its first level
  const auto add = [&](bool high, std::uint32_t duration_us) {
    const std::uint32_t bits = duration_us | (high ? 0x8000u : 0u);
    if (half) {
      symbols.back() |= bits << 16;
    } else {
      symbols.push_back(bits);
    }
    half = !half;
  };

  for (std::size_t i = 0; i < schedule.segments.size();) {
    // Neighbours of the same level (a frame's last LOW and the gap) are one.
    const bool high = schedule.segments[i].high;
    std::uint64_t remaining = 0;
    for (; i < schedule.segments.size() && schedule.segments[i].high == high; ++i) {
      if (schedule.segments[i].duration_us == 0) {
        return std::nullopt;
      }
      remaining += schedule.segments[i].duration_us;
    }
    while (remaining > 0) {
      const std::uint32_t part =
          static_cast<std::uint32_t>(std::min<std::uint64_t>(remaining, kMaxRfSymbolUs));
      add(high, part);
      remaining -= part;
      if (symbols.size() > kMaxRfSymbols) {
        return std::nullopt;
      }
    }
  }
  return symbols;
}

}  // namespace opengate

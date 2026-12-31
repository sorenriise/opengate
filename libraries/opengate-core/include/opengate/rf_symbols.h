// An RF schedule in the form the ESP32's pulse peripheral (RMT) plays from its
// own memory.
#ifndef OPENGATE_RF_SYMBOLS_H
#define OPENGATE_RF_SYMBOLS_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "opengate/rf_schedule.h"

namespace opengate {

// One symbol is two levels with their durations in microseconds: bits 0-14
// duration and bit 15 level of the first, bits 16-30 and 31 of the second.
inline constexpr std::uint32_t kMaxRfSymbolUs = 32767;
// The ESP32-C3 has 192 words of pulse memory; the driver needs one of them for
// the end mark. A sequence that fits is loaded completely before it starts, so
// its timing does not depend on software. ConfigLimits keeps every valid
// configuration below this.
inline constexpr std::size_t kMaxRfSymbols = 191;

// Longer levels are split. A second duration of 0 ends the sequence (only in
// the last symbol). nullopt when the schedule is empty, has a part of length 0,
// does not end LOW or does not fit.
std::optional<std::vector<std::uint32_t>> rf_symbols(const RfSchedule& schedule);

}  // namespace opengate

#endif  // OPENGATE_RF_SYMBOLS_H

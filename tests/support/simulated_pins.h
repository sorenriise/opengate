// The hardware behind the keypad and actuator roles of an ESP32 node,
// simulated at the level of pins and pulse memory.
#ifndef OPENGATE_TESTS_SIMULATED_PINS_H
#define OPENGATE_TESTS_SIMULATED_PINS_H

#include <algorithm>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "opengate/actuator_role.h"
#include "opengate/clock.h"
#include "opengate/keypad_role.h"
#include "opengate/rf_player.h"
#include "simulated_matrix.h"

namespace opengate::testing {

// What the pulse peripheral puts out for `symbols`: the levels in order, equal
// neighbours joined.
inline RfSchedule decode_rf_symbols(const std::vector<std::uint32_t>& symbols) {
  RfSchedule out;
  for (const std::uint32_t symbol : symbols) {
    for (const std::uint32_t half : {symbol & 0xFFFFu, symbol >> 16}) {
      const bool high = (half & 0x8000u) != 0;
      const std::uint32_t duration_us = half & 0x7FFFu;
      if (duration_us == 0) {
        return out;  // the peripheral ends here
      }
      if (!out.segments.empty() && out.segments.back().high == high) {
        out.segments.back().duration_us += duration_us;
      } else {
        out.segments.push_back(RfSegment{high, duration_us});
      }
      out.total_us += duration_us;
    }
  }
  return out;
}

// A transmit pin and a pulse peripheral that plays against an injected clock.
class SimulatedPulses final : public RfPulseHardware {
 public:
  explicit SimulatedPulses(MonotonicClock& clock) : clock_(clock) {}

  bool begin(int tx_gpio) override {
    gpio = tx_gpio;
    return !fail_begin;
  }
  bool play(const std::vector<std::uint32_t>& symbols) override {
    if (gpio < 0 || fail_play || playing()) {
      overlapped = overlapped || playing();
      return false;
    }
    schedules.push_back(decode_rf_symbols(symbols));
    started_ms_ = clock_.now_ms();
    connected_ = true;
    return true;
  }
  std::optional<std::uint64_t> finished_us() override {
    if (!connected_ || playing() || hang) {
      return std::nullopt;
    }
    return length_us();
  }
  void cut() override {
    if (playing()) {
      ++cut_short;
    }
    connected_ = false;
    ++cuts;
  }
  bool pin_is_high() override { return shorted_high || output_high(); }

  bool playing() const {
    return connected_ && (hang || (clock_.now_ms() - started_ms_) * 1000 < length_us());
  }
  // The level the chip drives now.
  bool output_high() const {
    if (!playing()) {
      return false;
    }
    std::uint64_t at_us = (clock_.now_ms() - started_ms_) * 1000;
    for (const RfSegment& segment : schedules.back().segments) {
      if (at_us < segment.duration_us) {
        return segment.high;
      }
      at_us -= segment.duration_us;
    }
    return false;
  }

  std::vector<RfSchedule> schedules;  // every sequence started
  int gpio = -1;
  int cuts = 0;
  int cut_short = 0;        // sequences ended by cut()
  bool overlapped = false;  // play() during a sequence: must never happen
  bool fail_begin = false;
  bool fail_play = false;
  bool hang = false;          // never reports the end
  bool shorted_high = false;  // the pin is held HIGH from outside
  std::optional<std::uint64_t> ends_after_us;  // instead of the whole sequence

 private:
  std::uint64_t length_us() const { return ends_after_us.value_or(schedules.back().total_us); }

  MonotonicClock& clock_;
  bool connected_ = false;
  std::uint64_t started_ms_ = 0;
};

// Switches, a light and the scan timer, which the test drives with run_to().
class SimulatedKeypad final : public KeypadHardware {
 public:
  bool begin(const KeypadConfig& config, std::function<void(std::uint64_t)> tick) override {
    configured = config;
    if (fail_begin) {
      return false;
    }
    for (std::size_t row = 0; row < kKeypadRows; ++row) {
      matrix.release_row(row);
    }
    tick_ = std::move(tick);
    return true;
  }
  void drive_row_low(std::size_t row) override {
    matrix.drive_row_low(row);
    ++rows_driven;
  }
  void release_row(std::size_t row) override { matrix.release_row(row); }
  bool column_is_low(std::size_t column) override { return matrix.column_is_low(column); }
  void set_backlight(bool on) override { light = on; }

  // The timer's calls up to this time.
  void run_to(std::uint64_t now_ms) {
    for (; next_tick_us_ <= now_ms * 1000; next_tick_us_ += kKeyScanStepUs) {
      if (tick_) {
        tick_(next_tick_us_);
      }
    }
  }
  // Driven by the firmware; before begin() the pins are inputs.
  bool any_row_low() const { return configured && matrix.rows_low() > 0; }

  SimulatedMatrix matrix;
  std::optional<KeypadConfig> configured;
  int rows_driven = 0;
  bool light = false;
  bool fail_begin = false;

 private:
  std::function<void(std::uint64_t)> tick_;
  std::uint64_t next_tick_us_ = 0;
};

}  // namespace opengate::testing

#endif  // OPENGATE_TESTS_SIMULATED_PINS_H

// A transmitter that plays schedules against an injected clock and drives no
// hardware.
#ifndef OPENGATE_TESTS_SIMULATED_RF_H
#define OPENGATE_TESTS_SIMULATED_RF_H

#include <cstdint>
#include <vector>

#include "opengate/clock.h"
#include "opengate/rf_schedule.h"

namespace opengate::testing {

class SimulatedRf final : public RfTransmitter {
 public:
  explicit SimulatedRf(MonotonicClock& clock) : clock_(clock) {}

  bool start(const RfSchedule& schedule) override {
    if (fail_start || playing()) {
      overlapped = overlapped || playing();
      return false;
    }
    schedules.push_back(schedule);
    started_ms_ = clock_.now_ms();
    active_ = true;
    return true;
  }
  void force_low() override {
    if (playing()) {
      ++cut_short;
    }
    active_ = false;
    ++forced_low;
  }
  RfStatus status() override {
    if (fault) {
      return RfStatus::Fault;
    }
    return playing() ? RfStatus::Transmitting : RfStatus::Idle;
  }

  // The level of the output pin now.
  bool output_high() {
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
  int forced_low = 0;
  int cut_short = 0;       // sequences ended by force_low()
  bool overlapped = false;  // start() during a sequence: must never happen
  bool fail_start = false;
  bool fault = false;

 private:
  bool playing() {
    return active_ && (clock_.now_ms() - started_ms_) * 1000 < schedules.back().total_us;
  }

  MonotonicClock& clock_;
  bool active_ = false;
  std::uint64_t started_ms_ = 0;
};

}  // namespace opengate::testing

#endif  // OPENGATE_TESTS_SIMULATED_RF_H

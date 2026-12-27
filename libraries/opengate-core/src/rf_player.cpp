#include "opengate/rf_player.h"

#include <utility>

#include "opengate/rf_symbols.h"

namespace opengate {

RfPlayer::RfPlayer(RfPulseHardware& hardware, MonotonicClock& clock, int tx_gpio)
    : hardware_(hardware), clock_(clock) {
  if (!hardware_.begin(tx_gpio)) {
    fail("The transmit pin or its pulse hardware could not be set up.");
  }
}

bool RfPlayer::fail(const char* problem) {
  hardware_.cut();
  playing_ = false;
  problem_ = problem;
  return false;
}

bool RfPlayer::start(const RfSchedule& schedule) {
  if (!problem_.empty() || playing_) {
    return false;
  }
  std::optional<std::vector<std::uint32_t>> symbols = rf_symbols(schedule);
  if (!symbols) {
    return fail("The RF sequence does not fit into the pulse hardware.");
  }
  if (hardware_.pin_is_high()) {
    return fail("The transmit pin is HIGH before a transmission. Check the wiring.");
  }
  symbols_ = std::move(*symbols);
  scheduled_us_ = schedule.total_us;
  started_ms_ = clock_.now_ms();
  playing_ = true;
  return hardware_.play(symbols_) || fail("The pulse hardware did not start.");
}

void RfPlayer::force_low() {
  hardware_.cut();
  playing_ = false;
}

RfStatus RfPlayer::status() {
  if (playing_) {
    const std::optional<std::uint64_t> finished_us = hardware_.finished_us();
    if (finished_us) {
      force_low();
      last_sequence_us_ = finished_us;
      if (*finished_us + kRfTooShortUs < scheduled_us_) {
        fail("A transmission ended too early.");
      } else if (*finished_us >= scheduled_us_ + kRfOverrunMs * 1000) {
        fail("A transmission took too long.");  // seen only now: the main loop was busy
      } else if (hardware_.pin_is_high()) {
        fail("The transmit pin is HIGH after a transmission. Check the wiring.");
      }
    } else if (clock_.now_ms() - started_ms_ >= scheduled_us_ / 1000 + kRfOverrunMs) {
      fail("A transmission did not end in time.");
    }
  }
  if (!problem_.empty()) {
    return RfStatus::Fault;
  }
  return playing_ ? RfStatus::Transmitting : RfStatus::Idle;
}

}  // namespace opengate

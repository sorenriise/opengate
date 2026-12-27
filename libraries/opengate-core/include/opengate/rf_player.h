// Plays RF schedules on a pulse peripheral and supervises it: anything that is
// not a complete sequence of the expected length ends as a fault with the pin
// LOW (REQ-GATE-ACTUATOR §4.3 step 6).
#ifndef OPENGATE_RF_PLAYER_H
#define OPENGATE_RF_PLAYER_H

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "opengate/clock.h"
#include "opengate/rf_schedule.h"

namespace opengate {

// The transmit pin and the peripheral that can drive it.
class RfPulseHardware {
 public:
  virtual ~RfPulseHardware() = default;
  // Takes the pin over: LOW from now on. Called once. False when that failed.
  virtual bool begin(int tx_gpio) = 0;
  // Connects the pin to the peripheral and plays `symbols` (rf_symbols.h) once.
  // They stay valid until the sequence is finished or cut.
  virtual bool play(const std::vector<std::uint32_t>& symbols) = 0;
  // How long the sequence took, once it has been played to its end.
  virtual std::optional<std::uint64_t> finished_us() = 0;
  // Pin LOW and disconnected from the peripheral at once, then the peripheral
  // stopped. Safe at any time, also before begin().
  virtual void cut() = 0;
  // The level measured at the pin.
  virtual bool pin_is_high() = 0;
};

// A sequence that is not over this long after its scheduled end is a fault,
// also when it has ended by the time someone looks.
inline constexpr std::uint64_t kRfOverrunMs = 100;
// So is one that ends earlier than scheduled by more than this.
inline constexpr std::uint64_t kRfTooShortUs = 1000;

class RfPlayer final : public RfTransmitter {
 public:
  // Takes the pin over. The references must outlive the player.
  RfPlayer(RfPulseHardware& hardware, MonotonicClock& clock, int tx_gpio);

  bool start(const RfSchedule& schedule) override;
  void force_low() override;
  RfStatus status() override;

  // Why the hardware is not usable, for people; empty while it is. Stays until
  // the next restart.
  const std::string& problem() const { return problem_; }
  // As measured, of the last sequence played to its end.
  std::optional<std::uint64_t> last_sequence_us() const { return last_sequence_us_; }

 private:
  bool fail(const char* problem);  // always false

  RfPulseHardware& hardware_;
  MonotonicClock& clock_;
  std::string problem_;
  bool playing_ = false;
  std::vector<std::uint32_t> symbols_;
  std::uint64_t scheduled_us_ = 0;
  std::uint64_t started_ms_ = 0;
  std::optional<std::uint64_t> last_sequence_us_;
};

}  // namespace opengate

#endif  // OPENGATE_RF_PLAYER_H

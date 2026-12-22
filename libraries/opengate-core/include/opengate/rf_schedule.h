// The 310 MHz OOK transmission as a list of output levels (REQ-GATE-ACTUATOR
// §3), and the transmitter that plays it.
#ifndef OPENGATE_RF_SCHEDULE_H
#define OPENGATE_RF_SCHEDULE_H

#include <cstdint>
#include <optional>
#include <vector>

#include "opengate/config.h"

namespace opengate {

struct RfSegment {
  bool high = false;
  std::uint32_t duration_us = 0;
};

struct RfSchedule {
  std::vector<RfSegment> segments;
  std::uint64_t total_us = 0;
};

// Preamble once, then `repeat_count` frames of 8 bits with a LOW gap between
// two frames; the last segment is LOW. nullopt when the settings break the
// rules or the bounds that also apply to the configuration.
//
// The schedule reveals the RF key: never log it.
std::optional<RfSchedule> build_rf_schedule(const ActuatorConfig& config,
                                            const ConfigLimits& limits = ConfigLimits{});

enum class RfStatus {
  Idle,          // output LOW, ready
  Transmitting,
  Fault,         // the hardware reported a failure
};

// The transmit pin and its timing peripheral. No call waits for the sequence.
class RfTransmitter {
 public:
  virtual ~RfTransmitter() = default;
  // Starts one sequence. The schedule stays valid until it ends. False when the
  // hardware could not start it.
  virtual bool start(const RfSchedule& schedule) = 0;
  // Ends any sequence at once with the output LOW. Safe at any time.
  virtual void force_low() = 0;
  // Idle again as soon as a sequence has been played to its end.
  virtual RfStatus status() = 0;
};

}  // namespace opengate

#endif  // OPENGATE_RF_SCHEDULE_H

#include "opengate/rf_schedule.h"

namespace opengate {

std::optional<RfSchedule> build_rf_schedule(const ActuatorConfig& config,
                                            const ConfigLimits& limits) {
  // Equal bit slots and no overflow are checked by the shared arithmetic.
  const std::optional<std::uint64_t> total = actuator_schedule_us(config);
  if (!total || *total > limits.max_schedule_us || config.repeat_count == 0 ||
      config.repeat_count > limits.max_repeat_count || config.preamble_high_us == 0 ||
      config.preamble_low_us == 0 || config.zero_high_us == 0 || config.zero_low_us == 0 ||
      config.one_high_us == 0 || config.one_low_us == 0) {
    return std::nullopt;
  }

  RfSchedule schedule;
  schedule.segments.reserve(2 + std::size_t{config.repeat_count} * 17);
  const auto add = [&schedule](bool high, std::uint32_t duration_us) {
    schedule.segments.push_back(RfSegment{high, duration_us});
    schedule.total_us += duration_us;
  };

  add(true, config.preamble_high_us);
  add(false, config.preamble_low_us);
  for (std::uint32_t frame = 0; frame < config.repeat_count; ++frame) {
    if (frame > 0 && config.inter_frame_gap_us > 0) {
      add(false, config.inter_frame_gap_us);
    }
    for (unsigned position = 0; position < 8; ++position) {
      const unsigned bit = config.bit_order == BitOrder::MsbFirst ? 7 - position : position;
      const bool one = ((config.rf_key >> bit) & 1u) != 0;
      add(true, one ? config.one_high_us : config.zero_high_us);
      add(false, one ? config.one_low_us : config.zero_low_us);
    }
  }
  return schedule;
}

}  // namespace opengate

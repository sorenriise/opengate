// The transmit pin and the ESP32-C3's pulse peripheral, RMT (REQ-GATE-ACTUATOR
// §2 and §3). Wiring: docs/M5-BENCH-GUIDE.md.
//
// The pin is an ordinary output at LOW except during a sequence, when it is
// connected to the peripheral. The whole sequence is in the peripheral's memory
// before it starts, so no software, interrupt or radio activity can stretch or
// repeat a pulse, and it ends LOW even if the program stops.
#ifndef OPENGATE_ACTUATOR_RMT_PULSES_H
#define OPENGATE_ACTUATOR_RMT_PULSES_H

#include <driver/rmt_tx.h>

#include <atomic>
#include <cstdint>
#include <optional>
#include <vector>

#include "opengate/rf_player.h"

class RmtPulses final : public opengate::RfPulseHardware {
 public:
  bool begin(int tx_gpio) override;
  bool play(const std::vector<std::uint32_t>& symbols) override;
  std::optional<std::uint64_t> finished_us() override;
  void cut() override;
  bool pin_is_high() override;

 private:
  static bool on_done(rmt_channel_handle_t channel, const rmt_tx_done_event_data_t* event,
                      void* self);
  // Only registers: also used while the program is crashing.
  void drive_low();

  int gpio_ = -1;
  rmt_channel_handle_t channel_ = nullptr;
  rmt_encoder_handle_t encoder_ = nullptr;
  bool enabled_ = false;
  std::int64_t started_us_ = 0;
  std::uint64_t length_us_ = 0;        // written before finished_
  std::atomic<bool> finished_{false};  // set by the interrupt
};

#endif  // OPENGATE_ACTUATOR_RMT_PULSES_H

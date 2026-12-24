#include "rmt_pulses.h"

#include <Arduino.h>
#include <driver/gpio.h>
#include <esp_rom_gpio.h>
#include <esp_timer.h>
#include <soc/gpio_sig_map.h>

#include "opengate/rf_symbols.h"

namespace {

constexpr std::uint32_t kTicksPerSecond = 1000000;  // symbols count microseconds
constexpr std::size_t kPulseMemory = 192;           // all of the chip's
static_assert(opengate::kMaxRfSymbols + 1 == kPulseMemory, "one word is the end mark");
static_assert(sizeof(rmt_symbol_word_t) == sizeof(std::uint32_t));
// With all of the memory it can only be channel 0.
constexpr int kPulseSignal = RMT_SIG_OUT0_IDX;

}  // namespace

bool RmtPulses::begin(int tx_gpio) {
  gpio_ = tx_gpio;
  const gpio_num_t pin = static_cast<gpio_num_t>(gpio_);
  // A crash can leave the pin connected to the peripheral, so this comes first.
  drive_low();
  gpio_config_t config{};
  config.pin_bit_mask = std::uint64_t{1} << gpio_;
  config.mode = GPIO_MODE_INPUT_OUTPUT;  // input: for pin_is_high()
  config.pull_up_en = GPIO_PULLUP_DISABLE;
  config.pull_down_en = GPIO_PULLDOWN_ENABLE;
  config.intr_type = GPIO_INTR_DISABLE;
  if (gpio_config(&config) != ESP_OK) {
    return false;
  }

  // The chip would otherwise go on playing for as long as it prints the reason
  // of a crash. Needs --wrap=esp_panic_handler (platformio.ini).
  set_arduino_panic_handler(
      [](arduino_panic_info_t*, void* self) { static_cast<RmtPulses*>(self)->drive_low(); }, this);

  rmt_tx_channel_config_t channel{};
  channel.gpio_num = pin;
  channel.clk_src = RMT_CLK_SRC_DEFAULT;
  channel.resolution_hz = kTicksPerSecond;
  channel.mem_block_symbols = kPulseMemory;
  channel.trans_queue_depth = 1;
  bool ok = rmt_new_tx_channel(&channel, &channel_) == ESP_OK;
  drive_low();  // the driver has connected the pin; it stays disconnected until play()

  const rmt_copy_encoder_config_t encoder{};
  ok = ok && rmt_new_copy_encoder(&encoder, &encoder_) == ESP_OK;
  rmt_tx_event_callbacks_t callbacks{};
  callbacks.on_trans_done = &RmtPulses::on_done;
  return ok && rmt_tx_register_event_callbacks(channel_, &callbacks, this) == ESP_OK;
}

bool RmtPulses::play(const std::vector<std::uint32_t>& symbols) {
  if (channel_ == nullptr || encoder_ == nullptr || enabled_ || symbols.empty() ||
      symbols.size() > opengate::kMaxRfSymbols) {
    return false;
  }
  finished_.store(false);
  if (rmt_enable(channel_) != ESP_OK) {
    return false;
  }
  enabled_ = true;
  esp_rom_gpio_connect_out_signal(static_cast<std::uint32_t>(gpio_), kPulseSignal,
                                  /*out_inv=*/false, /*oen_inv=*/false);
  rmt_transmit_config_t transmit{};
  transmit.loop_count = 0;  // once
  transmit.flags.eot_level = 0;
  transmit.flags.queue_nonblocking = 1;
  started_us_ = esp_timer_get_time();
  const bool started = rmt_transmit(channel_, encoder_, symbols.data(),
                                    symbols.size() * sizeof(symbols[0]), &transmit) == ESP_OK;
  return started;
}

bool RmtPulses::on_done(rmt_channel_handle_t, const rmt_tx_done_event_data_t*, void* self) {
  RmtPulses& pulses = *static_cast<RmtPulses*>(self);
  pulses.length_us_ = static_cast<std::uint64_t>(esp_timer_get_time() - pulses.started_us_);
  pulses.finished_.store(true);
  return false;  // no task to wake
}

std::optional<std::uint64_t> RmtPulses::finished_us() {
  if (!finished_.load()) {
    return std::nullopt;
  }
  return length_us_;
}

void RmtPulses::drive_low() {
  const gpio_num_t pin = static_cast<gpio_num_t>(gpio_);
  gpio_set_level(pin, 0);
  esp_rom_gpio_connect_out_signal(static_cast<std::uint32_t>(gpio_), SIG_GPIO_OUT_IDX,
                                  /*out_inv=*/false, /*oen_inv=*/false);
}

void RmtPulses::cut() {
  if (gpio_ < 0) {
    return;  // no pin yet
  }
  drive_low();
  if (enabled_) {
    rmt_disable(channel_);
    enabled_ = false;
  }
}

bool RmtPulses::pin_is_high() {
  return gpio_get_level(static_cast<gpio_num_t>(gpio_)) != 0;
}

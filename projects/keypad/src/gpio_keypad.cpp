#include "gpio_keypad.h"

#include <driver/gpio.h>
#include <esp_timer.h>

#include <utility>

namespace {

gpio_num_t pin(int number) {
  return static_cast<gpio_num_t>(number);
}

// The level is set first: the pin never shows another one after the switch.
bool set_up(int number, gpio_mode_t mode, bool pull_up, bool level) {
  gpio_config_t config{};
  config.pin_bit_mask = std::uint64_t{1} << number;
  config.mode = mode;
  config.pull_up_en = pull_up ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE;
  config.pull_down_en = GPIO_PULLDOWN_DISABLE;
  config.intr_type = GPIO_INTR_DISABLE;
  return (mode == GPIO_MODE_INPUT || gpio_set_level(pin(number), level ? 1 : 0) == ESP_OK) &&
         gpio_config(&config) == ESP_OK;
}

}  // namespace

bool GpioKeypad::begin(const opengate::KeypadConfig& config,
                       std::function<void(std::uint64_t)> tick) {
  config_ = config;
  tick_ = std::move(tick);

  // Rows are open drain: LOW or not connected, never HIGH.
  bool ok = true;
  for (const int row : config_.row_gpios) {
    ok = set_up(row, GPIO_MODE_OUTPUT_OD, /*pull_up=*/false, /*level=*/true) && ok;
  }
  for (const int column : config_.column_gpios) {
    ok = set_up(column, GPIO_MODE_INPUT, /*pull_up=*/true, false) && ok;
  }
  ok = set_up(config_.backlight_gpio, GPIO_MODE_OUTPUT, false, !config_.backlight_active_high) &&
       ok;
  if (!ok) {
    return false;
  }

  // The timer's task has a higher priority than the main loop, so scanning goes
  // on while the main loop works.
  esp_timer_create_args_t args{};
  args.callback = &GpioKeypad::on_timer;
  args.arg = this;
  args.dispatch_method = ESP_TIMER_TASK;
  args.name = "keypad";
  args.skip_unhandled_events = true;  // a late step is not repeated in a burst
  esp_timer_handle_t timer = nullptr;
  return esp_timer_create(&args, &timer) == ESP_OK &&
         esp_timer_start_periodic(timer, opengate::kKeyScanStepUs) == ESP_OK;
}

void GpioKeypad::on_timer(void* self) {
  static_cast<GpioKeypad*>(self)->tick_(static_cast<std::uint64_t>(esp_timer_get_time()));
}

void GpioKeypad::set_backlight(bool on) {
  gpio_set_level(pin(config_.backlight_gpio), on == config_.backlight_active_high ? 1 : 0);
}

void GpioKeypad::drive_row_low(std::size_t row) {
  gpio_set_level(pin(config_.row_gpios[row]), 0);
}

void GpioKeypad::release_row(std::size_t row) {
  gpio_set_level(pin(config_.row_gpios[row]), 1);
}

bool GpioKeypad::column_is_low(std::size_t column) {
  return gpio_get_level(pin(config_.column_gpios[column])) == 0;
}

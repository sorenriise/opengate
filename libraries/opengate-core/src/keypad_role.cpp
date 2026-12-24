#include "opengate/keypad_role.h"

#include <algorithm>

namespace opengate {

std::vector<MqttSubscription> KeypadRole::subscriptions(const NodeConfig& config) {
  return KeypadNode::subscriptions(config.area);
}

void KeypadRole::start(const NodeConfig& config, NodeServices services) {
  clock_ = &services.monotonic_clock;
  ids_.emplace(services.random);
  node_.emplace(services.mqtt, services.wall_clock, services.monotonic_clock, *ids_,
                services.diagnostics, config.area, config.node_id);
  hardware_ready_ = hardware_.begin(*config.keypad,
                                    [this](std::uint64_t now_us) { reader_.tick(now_us); });
}

void KeypadRole::poll() {
  const std::uint64_t now = clock_->now_ms();
  if (last_poll_ms_) {
    longest_pause_ms_ = std::max(longest_pause_ms_, now - *last_poll_ms_);
  }
  last_poll_ms_ = now;
  if (hardware_ready_) {
    reader_.start();
  }
  node_->poll(reader_.next());
  set_backlight(node_->backlight_on());
}

bool KeypadRole::idle() {
  return !node_ || node_->state() == KeypadState::Idle;
}

void KeypadRole::force_safe() {
  reader_.stop();
  set_backlight(false);
  last_poll_ms_.reset();
}

void KeypadRole::set_backlight(bool on) {
  if (hardware_ready_ && on != light_on_) {
    hardware_.set_backlight(on);
    light_on_ = on;
  }
}

Json KeypadRole::overview() {
  const KeypadCounters entries = node_ ? node_->counters() : KeypadCounters{};
  const KeyReaderStats keys = reader_.stats();
  Json out = Json::object();
  out["entries_sent"] = entries.submitted;
  out["accepted"] = entries.accepted;
  out["rejected"] = entries.rejected;
  out["no_answer_in_time"] = entries.feedback_missed;
  out["entries_not_sent"] = entries.submissions_refused;
  out["key_presses"] = keys.inputs;
  out["several_keys_at_once"] = keys.several;
  out["key_presses_lost"] = keys.lost;
  out["longest_time_between_key_scans_ms"] =
      static_cast<double>(keys.longest_scan_gap_us / 100) / 10.0;
  out["longest_main_loop_pause_ms"] = longest_pause_ms_;
  return out;
}

std::vector<std::string> KeypadRole::problems() {
  std::vector<std::string> out;
  if (node_ && !hardware_ready_) {
    out.emplace_back("The keypad's pins or its scan timer could not be set up.");
  }
  if (reader_.stats().stuck) {
    out.emplace_back("A key has been closed for more than a minute. Check the keypad and its "
                     "wiring.");
  }
  return out;
}

}  // namespace opengate

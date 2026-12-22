#include "opengate/backlight.h"

namespace opengate {
namespace {

struct Timing {
  std::uint64_t off_ms;
  std::uint64_t on_ms;
  std::uint64_t cycles;
};

constexpr Timing timing(BacklightPattern pattern) {
  switch (pattern) {
    case BacklightPattern::KeyPulse:
      return {50, 0, 1};
    case BacklightPattern::Accepted:
      return {250, 250, 5};
    case BacklightPattern::Rejected:
      return {100, 100, 3};
    case BacklightPattern::Steady:
      break;
  }
  return {0, 0, 0};
}

}  // namespace

std::uint64_t backlight_pattern_ms(BacklightPattern pattern) {
  const Timing t = timing(pattern);
  return (t.off_ms + t.on_ms) * t.cycles;
}

void Backlight::start(BacklightPattern pattern, std::uint64_t now_ms) {
  pattern_ = pattern;
  started_ms_ = now_ms;
}

void Backlight::pulse(std::uint64_t now_ms) {
  update(now_ms);
  if (!showing_result()) {
    start(BacklightPattern::KeyPulse, now_ms);
  }
}

void Backlight::show_accepted(std::uint64_t now_ms) {
  start(BacklightPattern::Accepted, now_ms);
}

void Backlight::show_rejected(std::uint64_t now_ms) {
  update(now_ms);
  if (pattern_ != BacklightPattern::Rejected) {
    start(BacklightPattern::Rejected, now_ms);
  }
}

void Backlight::update(std::uint64_t now_ms) {
  if (now_ms - started_ms_ >= backlight_pattern_ms(pattern_)) {
    pattern_ = BacklightPattern::Steady;
  }
}

bool Backlight::on(std::uint64_t now_ms) const {
  const std::uint64_t elapsed = now_ms - started_ms_;
  if (elapsed >= backlight_pattern_ms(pattern_)) {
    return true;  // also Steady
  }
  const Timing t = timing(pattern_);
  return elapsed % (t.off_ms + t.on_ms) >= t.off_ms;
}

}  // namespace opengate

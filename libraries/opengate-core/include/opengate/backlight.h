// The keypad's backlight patterns (REQ-KEYPAD-ESP32 §4) as a function of
// injected monotonic time. Logical ON/OFF; the pin's polarity is applied by the
// hardware adapter.
#ifndef OPENGATE_BACKLIGHT_H
#define OPENGATE_BACKLIGHT_H

#include <cstdint>

namespace opengate {

enum class BacklightPattern {
  Steady,    // ON
  KeyPulse,  // 50 ms OFF
  Accepted,  // 5 x (250 ms OFF, 250 ms ON)
  Rejected,  // 3 x (100 ms OFF, 100 ms ON)
};

// Total duration; 0 for Steady.
std::uint64_t backlight_pattern_ms(BacklightPattern pattern);

class Backlight {
 public:
  // Each starts with OFF at `now_ms`. A key pulse restarts a running pulse but
  // never touches a result pattern. A rejection replaces anything except a
  // rejection already running, which continues undisturbed.
  void pulse(std::uint64_t now_ms);
  void show_accepted(std::uint64_t now_ms);
  void show_rejected(std::uint64_t now_ms);

  // Returns to Steady when the running pattern is over.
  void update(std::uint64_t now_ms);

  BacklightPattern pattern() const { return pattern_; }
  bool showing_result() const {
    return pattern_ == BacklightPattern::Accepted || pattern_ == BacklightPattern::Rejected;
  }
  bool on(std::uint64_t now_ms) const;

 private:
  void start(BacklightPattern pattern, std::uint64_t now_ms);

  BacklightPattern pattern_ = BacklightPattern::Steady;
  std::uint64_t started_ms_ = 0;
};

}  // namespace opengate

#endif  // OPENGATE_BACKLIGHT_H

// The Keypad's role logic (REQ-KEYPAD-ESP32 §3-§5): digit entry, submission,
// the two-second feedback window and the backlight.
//
// Portable. The firmware (or a test) owns the main loop: it scans the matrix,
// then calls poll() with the debounced input, if any, and copies
// backlight_on() to the pin. poll() drives the MQTT client, never waits, and
// applies the specified order for things that happen at the same instant:
// timeouts, then the key, then feedback.
#ifndef OPENGATE_KEYPAD_NODE_H
#define OPENGATE_KEYPAD_NODE_H

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "opengate/backlight.h"
#include "opengate/clock.h"
#include "opengate/diagnostic.h"
#include "opengate/id_generator.h"
#include "opengate/keypad_matrix.h"
#include "opengate/mqtt.h"

namespace opengate {

inline constexpr std::uint64_t kEntryInactivityMs = 15000;
// Limit for both the monotonic wait and the UTC age of feedback; reaching it
// is too late.
inline constexpr std::int64_t kFeedbackWindowMs = 2000;

enum class KeypadState { Idle, Collecting, AwaitingFeedback, ShowResult };

struct KeypadCounters {
  std::uint64_t submitted = 0;
  std::uint64_t submissions_refused = 0;  // not ready; nothing was published
  std::uint64_t accepted = 0;             // correlated feedback shown
  std::uint64_t rejected = 0;
  std::uint64_t feedback_ignored = 0;     // malformed, retained, stale or for someone else
  std::uint64_t feedback_missed = 0;      // timeout, disconnect or clock loss while waiting
  std::uint64_t unexpected_messages = 0;
};

class KeypadNode {
 public:
  // All references must outlive the node.
  KeypadNode(MqttClient& client, WallClock& wall_clock, MonotonicClock& monotonic_clock,
             IdGenerator& ids, DiagnosticPublisher& diagnostics, std::string_view area,
             std::string_view node_id);

  // The area's feedback topic at QoS 1.
  static std::vector<MqttSubscription> subscriptions(std::string_view area);

  void poll(const std::optional<KeyInput>& input = std::nullopt);

  KeypadState state() const { return state_; }
  bool backlight_on() const { return backlight_.on(now_ms_); }  // as of the last poll()
  BacklightPattern backlight_pattern() const { return backlight_.pattern(); }
  const KeypadCounters& counters() const { return counters_; }

 private:
  // The outstanding submission. The code itself is not kept.
  struct Pending {
    std::string event_id;
    std::uint64_t submitted_ms = 0;
    std::uint32_t generation = 0;  // the connection it was published on
  };

  void apply_timers();
  void check_pending();
  void handle_input(char key);
  void handle_entry_key(char key);
  void submit(bool automatic);
  bool publish_event(Pending& pending);
  void handle_feedback(const MqttMessage& message);
  void clear_digits();
  void show_rejected();

  MqttClient& client_;
  WallClock& wall_clock_;
  MonotonicClock& monotonic_clock_;
  IdGenerator& ids_;
  std::string node_id_;
  std::string event_topic_;
  std::string feedback_topic_;
  DiagnosticPublisher& diagnostics_;
  Backlight backlight_;
  KeypadCounters counters_;

  KeypadState state_ = KeypadState::Idle;
  std::uint64_t now_ms_ = 0;
  std::string digits_;
  std::uint64_t last_key_ms_ = 0;
  std::optional<Pending> pending_;
  // The sixth digit submitted the entry, so a trailing `#` is ignored until
  // the result has been shown.
  bool auto_submitted_ = false;
};

}  // namespace opengate

#endif  // OPENGATE_KEYPAD_NODE_H

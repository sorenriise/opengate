#include "opengate/keypad_node.h"

#include <algorithm>
#include <utility>

#include "opengate/credential.h"
#include "opengate/gate_messages.h"
#include "opengate/topics.h"

namespace opengate {

KeypadNode::KeypadNode(MqttClient& client, WallClock& wall_clock, MonotonicClock& monotonic_clock,
                       IdGenerator& ids, DiagnosticPublisher& diagnostics, std::string_view area,
                       std::string_view node_id)
    : client_(client),
      wall_clock_(wall_clock),
      monotonic_clock_(monotonic_clock),
      ids_(ids),
      node_id_(node_id),
      event_topic_(keypad_event_topic(area)),
      feedback_topic_(keypad_feedback_topic(area)),
      diagnostics_(diagnostics) {
  digits_.reserve(kCodeMaxDigits);
}

std::vector<MqttSubscription> KeypadNode::subscriptions(std::string_view area) {
  return {MqttSubscription{keypad_feedback_topic(area), 1}};
}

void KeypadNode::poll(const std::optional<KeyInput>& input) {
  client_.poll();
  diagnostics_.poll();
  now_ms_ = monotonic_clock_.now_ms();
  apply_timers();
  check_pending();
  if (input) {
    handle_input(input->key);
  }
  MqttMessage message;
  while (client_.receive(message)) {
    if (message.topic == feedback_topic_) {
      handle_feedback(message);
    } else {
      ++counters_.unexpected_messages;
    }
  }
}

void KeypadNode::apply_timers() {
  backlight_.update(now_ms_);
  if (state_ == KeypadState::ShowResult && !backlight_.showing_result()) {
    state_ = KeypadState::Idle;
    auto_submitted_ = false;
  }
  if (state_ == KeypadState::Collecting && now_ms_ - last_key_ms_ >= kEntryInactivityMs) {
    clear_digits();
    state_ = KeypadState::Idle;
  }
}

// Ends the wait for feedback that can no longer be accepted.
void KeypadNode::check_pending() {
  if (!pending_) {
    return;
  }
  const MqttStatus status = client_.status();
  const bool same_connection =
      status.connected && status.generation == pending_->generation && status.subscriptions_active;
  if (now_ms_ - pending_->submitted_ms >= static_cast<std::uint64_t>(kFeedbackWindowMs) ||
      !same_connection || !wall_clock_.now_utc_ms()) {
    ++counters_.feedback_missed;
    show_rejected();
  }
}

void KeypadNode::handle_input(char key) {
  switch (state_) {
    case KeypadState::Idle:
    case KeypadState::Collecting:
      handle_entry_key(key);
      return;
    case KeypadState::AwaitingFeedback:
    case KeypadState::ShowResult:
      if (key == '#' && auto_submitted_) {
        return;  // the habitual `#` after a six-digit code
      }
      show_rejected();
      return;
  }
}

void KeypadNode::handle_entry_key(char key) {
  if (key == '*') {
    clear_digits();
    state_ = KeypadState::Idle;
    backlight_.pulse(now_ms_);
    return;
  }
  if (key == '#') {
    if (digits_.size() < kCodeMinDigits) {
      show_rejected();
    } else {
      submit(/*automatic=*/false);
    }
    return;
  }
  if (key < '0' || key > '9') {
    show_rejected();  // several keys at once
    return;
  }
  digits_.push_back(key);
  last_key_ms_ = now_ms_;
  state_ = KeypadState::Collecting;
  if (digits_.size() == kCodeMaxDigits) {
    submit(/*automatic=*/true);
  } else {
    backlight_.pulse(now_ms_);
  }
}

void KeypadNode::submit(bool automatic) {
  auto_submitted_ = automatic;
  Pending pending;
  const bool published = publish_event(pending);
  clear_digits();
  if (!published) {
    ++counters_.submissions_refused;
    show_rejected();
    return;
  }
  ++counters_.submitted;
  pending_ = std::move(pending);
  state_ = KeypadState::AwaitingFeedback;
  backlight_.pulse(now_ms_);
}

// One logical event, or nothing: it is never queued or submitted again.
bool KeypadNode::publish_event(Pending& pending) {
  const MqttStatus status = client_.status();
  const std::optional<std::int64_t> now = wall_clock_.now_utc_ms();
  if (!status.connected || !status.subscriptions_active || !now) {
    return false;
  }
  KeypadEvent event;
  event.event_id = ids_.next_id();
  event.timestamp = *now;
  event.node_id = node_id_;
  event.code = digits_;
  const std::optional<std::string> payload = serialize_keypad_event(event);
  if (!payload ||
      client_.publish(event_topic_, *payload, 1, /*retain=*/false) != PublishResult::Accepted) {
    return false;
  }
  pending.event_id = std::move(event.event_id);
  pending.submitted_ms = now_ms_;
  pending.generation = status.generation;
  return true;
}

void KeypadNode::handle_feedback(const MqttMessage& message) {
  const auto matches = [&]() -> std::optional<KeypadFeedback> {
    if (!pending_ || message.retain || message.generation != pending_->generation ||
        !client_.is_current(message)) {
      return std::nullopt;
    }
    std::optional<KeypadFeedback> feedback = parse_keypad_feedback(message.payload);
    if (!feedback || feedback->node_id != node_id_ || feedback->event_id != pending_->event_id) {
      return std::nullopt;
    }
    const std::optional<std::int64_t> now = wall_clock_.now_utc_ms();
    if (!now) {
      return std::nullopt;
    }
    const std::int64_t age = *now - feedback->timestamp;
    const std::uint64_t waited = monotonic_clock_.now_ms() - pending_->submitted_ms;
    if (age < -kMaxFutureSkewMs || age >= kFeedbackWindowMs ||
        waited >= static_cast<std::uint64_t>(kFeedbackWindowMs)) {
      return std::nullopt;
    }
    return feedback;
  };

  const std::optional<KeypadFeedback> feedback = matches();
  if (!feedback) {
    ++counters_.feedback_ignored;  // no blink, and the deadline stays
    return;
  }
  if (feedback->accepted) {
    ++counters_.accepted;
    pending_.reset();
    state_ = KeypadState::ShowResult;
    backlight_.show_accepted(now_ms_);
  } else {
    ++counters_.rejected;
    show_rejected();
  }
}

void KeypadNode::clear_digits() {
  std::fill(digits_.begin(), digits_.end(), '\0');
  digits_.clear();
}

// Every kind of rejection, local or remote: ends the entry and any wait.
void KeypadNode::show_rejected() {
  clear_digits();
  pending_.reset();
  state_ = KeypadState::ShowResult;
  backlight_.show_rejected(now_ms_);
}

}  // namespace opengate

#include "opengate/key_reader.h"

#include <algorithm>

namespace opengate {

void KeyReader::tick(std::uint64_t now_us) {
  const std::lock_guard<std::mutex> lock(mutex_);
  if (!scanner_) {
    return;
  }
  const std::optional<KeyMask> keys = scanner_->step();
  if (!keys) {
    return;
  }
  if (last_scan_us_) {
    stats_.longest_scan_gap_us = std::max(stats_.longest_scan_gap_us, now_us - *last_scan_us_);
  }
  if (*keys == 0 || !last_scan_us_) {
    last_open_us_ = now_us;
  }
  last_scan_us_ = now_us;
  stats_.stuck = now_us - last_open_us_ >= kKeyStuckMs * 1000;

  const std::optional<KeyInput> input = debouncer_.sample(*keys, now_us / 1000);
  if (!input) {
    return;
  }
  ++stats_.inputs;
  if (input->key == kMultipleKeys) {
    ++stats_.several;
  }
  if (waiting_.size() < kMaxWaiting) {
    waiting_.push_back(*input);
  } else {
    ++stats_.lost;
  }
}

void KeyReader::start() {
  const std::lock_guard<std::mutex> lock(mutex_);
  if (!scanner_) {
    scanner_.emplace(pins_);
    debouncer_ = KeyDebouncer{};
    last_scan_us_.reset();
  }
}

void KeyReader::stop() {
  const std::lock_guard<std::mutex> lock(mutex_);
  if (scanner_) {
    scanner_.emplace(pins_);  // releases the rows
    scanner_.reset();
    waiting_.clear();
    stats_.stuck = false;
  }
}

bool KeyReader::running() {
  const std::lock_guard<std::mutex> lock(mutex_);
  return scanner_.has_value();
}

std::optional<KeyInput> KeyReader::next() {
  const std::lock_guard<std::mutex> lock(mutex_);
  if (waiting_.empty()) {
    return std::nullopt;
  }
  const KeyInput input = waiting_.front();
  waiting_.pop_front();
  return input;
}

KeyReaderStats KeyReader::stats() {
  const std::lock_guard<std::mutex> lock(mutex_);
  return stats_;
}

}  // namespace opengate

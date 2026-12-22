#include "opengate/keypad_matrix.h"

namespace opengate {

MatrixScanner::MatrixScanner(KeypadPins& pins) : pins_(pins) {
  for (std::size_t row = 0; row < kKeypadRows; ++row) {
    pins_.release_row(row);
  }
}

std::optional<KeyMask> MatrixScanner::step() {
  std::optional<KeyMask> complete;
  if (driving_) {
    for (std::size_t column = 0; column < kKeypadColumns; ++column) {
      if (pins_.column_is_low(column)) {
        keys_ = static_cast<KeyMask>(keys_ | key_bit(row_, column));
      }
    }
    pins_.release_row(row_);  // before the next row is driven
    if (++row_ == kKeypadRows) {
      row_ = 0;
      complete = keys_;
      keys_ = 0;
    }
  }
  pins_.drive_row_low(row_);
  driving_ = true;
  return complete;
}

std::optional<KeyInput> KeyDebouncer::sample(KeyMask keys, std::uint64_t now_ms) {
  // A change restarts the stable time, and so does a gap in the samples:
  // nobody saw what the contacts did in between.
  if (keys != candidate_ || now_ms - last_sample_ms_ > kKeyDebounceMs) {
    candidate_ = keys;
    candidate_since_ms_ = now_ms;
  }
  last_sample_ms_ = now_ms;
  if (candidate_ == stable_ || now_ms - candidate_since_ms_ < kKeyDebounceMs) {
    return std::nullopt;
  }
  stable_ = candidate_;

  if (stable_ == 0) {
    locked_ = false;
    return std::nullopt;
  }
  if (locked_) {
    return std::nullopt;
  }
  if ((stable_ & (stable_ - 1)) != 0) {
    locked_ = true;
    return KeyInput{kMultipleKeys};
  }
  for (std::size_t row = 0; row < kKeypadRows; ++row) {
    for (std::size_t column = 0; column < kKeypadColumns; ++column) {
      if (stable_ == key_bit(row, column)) {
        return KeyInput{kKeypadLayout[row][column]};
      }
    }
  }
  return std::nullopt;
}

}  // namespace opengate

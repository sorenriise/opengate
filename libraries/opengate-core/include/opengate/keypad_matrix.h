// The 3x4 key matrix (REQ-KEYPAD-ESP32 §2): row scanning through injected
// pins, and debouncing of complete scans into key presses.
#ifndef OPENGATE_KEYPAD_MATRIX_H
#define OPENGATE_KEYPAD_MATRIX_H

#include <cstddef>
#include <cstdint>
#include <optional>

namespace opengate {

inline constexpr std::size_t kKeypadRows = 4;
inline constexpr std::size_t kKeypadColumns = 3;
inline constexpr char kKeypadLayout[kKeypadRows][kKeypadColumns + 1] = {"123", "456", "789",
                                                                        "*0#"};

// Every key is scanned at least this often: call MatrixScanner::step() at
// least kKeypadRows times in this period.
inline constexpr std::uint64_t kKeyScanPeriodMs = 10;
inline constexpr std::uint64_t kKeyDebounceMs = 30;

// Pressed keys of one complete scan: bit (row * 3 + column).
using KeyMask = std::uint16_t;

constexpr KeyMask key_bit(std::size_t row, std::size_t column) {
  return static_cast<KeyMask>(1u << (row * kKeypadColumns + column));
}

// The electrical side. A row is either driven LOW or high-impedance; it is
// never driven HIGH, so closed switches cannot connect opposing outputs.
class KeypadPins {
 public:
  virtual ~KeypadPins() = default;
  virtual void drive_row_low(std::size_t row) = 0;
  virtual void release_row(std::size_t row) = 0;  // high-impedance
  virtual bool column_is_low(std::size_t column) = 0;  // pulled up when open
};

// Drives one row at a time. Each step reads the row driven by the previous
// step, so the lines settle between two steps and nothing waits.
class MatrixScanner {
 public:
  // Releases every row. `pins` must outlive the scanner.
  explicit MatrixScanner(KeypadPins& pins);

  // The pressed keys whenever a complete scan has been read.
  std::optional<KeyMask> step();

 private:
  KeypadPins& pins_;
  bool driving_ = false;
  std::size_t row_ = 0;
  KeyMask keys_ = 0;
};

struct KeyInput {
  // '0'-'9', '*' or '#'; kMultipleKeys for the one error of a multi-key press.
  char key = 0;
};
inline constexpr char kMultipleKeys = 0;

// Turns scans into inputs: one per press after 30 ms of stable samples, none
// while a key is held. Several keys together give one error and lock the keypad
// until all keys are released and debounced.
class KeyDebouncer {
 public:
  std::optional<KeyInput> sample(KeyMask keys, std::uint64_t now_ms);

 private:
  KeyMask stable_ = 0;
  KeyMask candidate_ = 0;
  std::uint64_t candidate_since_ms_ = 0;
  std::uint64_t last_sample_ms_ = 0;
  bool locked_ = false;
};

}  // namespace opengate

#endif  // OPENGATE_KEYPAD_MATRIX_H

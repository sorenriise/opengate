// The keypad's switches, simulated at the level of rows and columns.
#ifndef OPENGATE_TESTS_SIMULATED_MATRIX_H
#define OPENGATE_TESTS_SIMULATED_MATRIX_H

#include <algorithm>
#include <array>
#include <cstddef>

#include "opengate/keypad_matrix.h"

namespace opengate::testing {

// Switches between rows and columns. A column reads LOW when a closed switch
// connects it, possibly through other closed switches, to a row driven LOW.
class SimulatedMatrix final : public KeypadPins {
 public:
  void drive_row_low(std::size_t row) override {
    low_[row] = true;
    most_rows_driven = std::max(most_rows_driven, rows_low());
  }
  void release_row(std::size_t row) override { low_[row] = false; }
  bool column_is_low(std::size_t column) override {
    std::array<bool, kKeypadRows> rows = low_;
    std::array<bool, kKeypadColumns> columns{};
    for (std::size_t pass = 0; pass < kKeypadRows + kKeypadColumns; ++pass) {
      for (std::size_t r = 0; r < kKeypadRows; ++r) {
        for (std::size_t c = 0; c < kKeypadColumns; ++c) {
          if ((closed & key_bit(r, c)) != 0 && (rows[r] || columns[c])) {
            rows[r] = columns[c] = true;
          }
        }
      }
    }
    return columns[column];
  }

  int rows_low() const { return static_cast<int>(std::count(low_.begin(), low_.end(), true)); }

  KeyMask closed = 0;
  int most_rows_driven = 0;

 private:
  std::array<bool, kKeypadRows> low_{{true, true, true, true}};  // unknown at reset
};

inline KeyMask mask_of(char key) {
  for (std::size_t r = 0; r < kKeypadRows; ++r) {
    for (std::size_t c = 0; c < kKeypadColumns; ++c) {
      if (kKeypadLayout[r][c] == key) {
        return key_bit(r, c);
      }
    }
  }
  return 0;
}

}  // namespace opengate::testing

#endif  // OPENGATE_TESTS_SIMULATED_MATRIX_H

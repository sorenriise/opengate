// Reads the keys beside the main loop: a periodic timer scans and debounces the
// matrix, and the main loop fetches the inputs. Scanning therefore goes on at
// its own pace while the main loop answers a browser or reconnects.
#ifndef OPENGATE_KEY_READER_H
#define OPENGATE_KEY_READER_H

#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>

#include "opengate/keypad_matrix.h"

namespace opengate {

// Time between two calls of tick(). Four of them are one complete scan, so
// every key is read every 8 ms (kKeyScanPeriodMs allows 10).
inline constexpr std::uint64_t kKeyScanStepUs = 2000;
// A key closed for this long without a break is reported as a defect.
inline constexpr std::uint64_t kKeyStuckMs = 60000;

struct KeyReaderStats {
  std::uint32_t inputs = 0;   // presses, one for several keys together
  std::uint32_t several = 0;  // of these: several keys together
  std::uint32_t lost = 0;     // the main loop did not fetch them in time
  std::uint64_t longest_scan_gap_us = 0;  // between two complete scans
  bool stuck = false;
};

class KeyReader {
 public:
  // `pins` must outlive the reader. They are not touched before start().
  explicit KeyReader(KeypadPins& pins) : pins_(pins) {}

  // One step of the scan. Called by the timer all the time; does nothing while
  // the reader is stopped. Never waits for anything slower than next().
  void tick(std::uint64_t now_us);

  // The rest is for the main loop. The pins must have been set up.
  void start();
  // Releases every row and forgets keys that were not fetched, so that keys
  // pressed while the node does not operate have no effect later.
  void stop();
  bool running();
  std::optional<KeyInput> next();
  KeyReaderStats stats();

 private:
  static constexpr std::size_t kMaxWaiting = 16;

  std::mutex mutex_;
  KeypadPins& pins_;
  std::optional<MatrixScanner> scanner_;  // while running
  KeyDebouncer debouncer_;
  std::deque<KeyInput> waiting_;
  KeyReaderStats stats_;
  std::optional<std::uint64_t> last_scan_us_;
  std::uint64_t last_open_us_ = 0;  // the last scan without any key
};

}  // namespace opengate

#endif  // OPENGATE_KEY_READER_H

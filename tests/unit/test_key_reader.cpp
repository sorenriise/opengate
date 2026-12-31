// Scanning beside the main loop (REQ-KEYPAD-ESP32 §2): pace, hand-over,
// starting and stopping, and the numbers the Overview shows.
#include <atomic>
#include <string>
#include <thread>

#include <gtest/gtest.h>

#include "opengate/key_reader.h"
#include "simulated_matrix.h"

namespace {

using namespace opengate;
using namespace opengate::testing;

struct Fixture {
  void run(std::uint64_t ms) {
    for (const std::uint64_t end = now_us + ms * 1000; now_us < end;) {
      now_us += kKeyScanStepUs;
      reader.tick(now_us);
    }
  }
  void press(KeyMask keys) {
    matrix.closed = keys;
    run(50);
    matrix.closed = 0;
    run(50);
  }
  std::string fetched() {
    std::string out;
    while (const std::optional<KeyInput> input = reader.next()) {
      out += input->key == kMultipleKeys ? '!' : input->key;
    }
    return out;
  }

  SimulatedMatrix matrix;
  KeyReader reader{matrix};
  std::uint64_t now_us = 7000000;
};

TEST(KeyReader, ScansOftenEnoughAndHandsOverInOrder) {
  static_assert(kKeyScanStepUs * kKeypadRows <= kKeyScanPeriodMs * 1000);
  Fixture f;
  f.reader.start();
  for (const char key : std::string("1590*#")) {
    f.press(mask_of(key));  // the main loop is busy all the time
  }
  f.press(static_cast<KeyMask>(mask_of('1') | mask_of('2')));
  EXPECT_EQ(f.fetched(), "1590*#!");
  EXPECT_EQ(f.matrix.most_rows_driven, 1);
  const KeyReaderStats stats = f.reader.stats();
  EXPECT_EQ(stats.inputs, 7u);
  EXPECT_EQ(stats.several, 1u);
  EXPECT_EQ(stats.lost, 0u);
  EXPECT_EQ(stats.longest_scan_gap_us, 8000u);
}

TEST(KeyReader, TouchesNoPinWhileStopped) {
  Fixture f;
  f.matrix.closed = mask_of('5');
  f.run(1000);
  EXPECT_FALSE(f.reader.running());
  EXPECT_EQ(f.matrix.rows_low(), 4) << "the levels it had at reset";
  EXPECT_EQ(f.fetched(), "");

  f.reader.start();
  f.matrix.most_rows_driven = 0;
  f.run(200);
  EXPECT_EQ(f.fetched(), "5");
  EXPECT_EQ(f.matrix.most_rows_driven, 1);
  f.reader.stop();
  EXPECT_FALSE(f.reader.running());
  EXPECT_EQ(f.matrix.rows_low(), 0);
  f.run(1000);
  EXPECT_EQ(f.matrix.rows_low(), 0);
}

TEST(KeyReader, KeysFromBeforeAStopHaveNoEffectAfterwards) {
  Fixture f;
  f.reader.start();
  f.press(mask_of('1'));
  f.reader.stop();
  f.press(mask_of('2'));
  f.reader.start();
  f.press(mask_of('3'));
  EXPECT_EQ(f.fetched(), "3");
  // The pause does not count as a slow scan.
  EXPECT_EQ(f.reader.stats().longest_scan_gap_us, 8000u);
  f.reader.start();  // while running: changes nothing
  f.press(mask_of('4'));
  EXPECT_EQ(f.fetched(), "4");
}

TEST(KeyReader, KeepsABoundedNumberOfInputs) {
  Fixture f;
  f.reader.start();
  for (int i = 0; i < 20; ++i) {
    f.press(mask_of(static_cast<char>('0' + i % 10)));
  }
  EXPECT_EQ(f.fetched(), "0123456789012345");
  EXPECT_EQ(f.reader.stats().lost, 4u);
}

TEST(KeyReader, MeasuresTheLongestGapBetweenScans) {
  Fixture f;
  f.reader.start();
  f.run(100);
  f.now_us += 25000;  // the timer was late once
  f.run(100);
  EXPECT_EQ(f.reader.stats().longest_scan_gap_us, 33000u);
}

TEST(KeyReader, ReportsAKeyThatNeverOpens) {
  Fixture f;
  f.reader.start();
  f.matrix.closed = mask_of('7');
  f.run(59900);
  EXPECT_FALSE(f.reader.stats().stuck);
  f.run(200);
  EXPECT_TRUE(f.reader.stats().stuck);
  EXPECT_EQ(f.fetched(), "7") << "one press, however long";
  f.matrix.closed = 0;
  f.run(100);
  EXPECT_FALSE(f.reader.stats().stuck);
}

// The timer and the main loop are two tasks on the chip.
TEST(KeyReader, WorksFromTwoThreads) {
  SimulatedMatrix matrix;
  matrix.closed = mask_of('8');
  KeyReader reader(matrix);
  std::atomic<bool> stop{false};
  std::thread timer([&] {
    for (std::uint64_t now_us = 0; !stop; now_us += kKeyScanStepUs) {
      reader.tick(now_us);
    }
  });
  int fetched = 0;
  for (int i = 0; i < 200; ++i) {
    reader.start();
    while (!reader.next()) {
      std::this_thread::yield();
    }
    ++fetched;
    reader.stats();
    reader.stop();
    EXPECT_FALSE(reader.next());
  }
  stop = true;
  timer.join();
  EXPECT_EQ(fetched, 200);
  EXPECT_EQ(matrix.rows_low(), 0);
}

}  // namespace

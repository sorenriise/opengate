// Matrix scanning, debouncing and the backlight patterns with simulated pins
// and time (REQ-KEYPAD-ESP32 §2 and §4).
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "opengate/backlight.h"
#include "opengate/keypad_matrix.h"
#include "simulated_matrix.h"

namespace {

using namespace opengate;
using opengate::testing::mask_of;
using opengate::testing::SimulatedMatrix;

TEST(MatrixScanner, ReportsEveryKeyAndDrivesOneRowAtATime) {
  for (const char key : std::string("1234567890*#")) {
    SimulatedMatrix matrix;
    MatrixScanner scanner(matrix);
    matrix.closed = mask_of(key);
    std::vector<KeyMask> scans;
    for (int step = 0; step < 13; ++step) {
      if (const std::optional<KeyMask> scan = scanner.step()) {
        scans.push_back(*scan);
      }
    }
    EXPECT_EQ(scans, std::vector<KeyMask>(3, mask_of(key))) << key;
    EXPECT_EQ(matrix.most_rows_driven, 1);
  }
}

TEST(MatrixScanner, SeveralHeldKeysAreSeenAsSeveralWithoutContention) {
  SimulatedMatrix matrix;
  MatrixScanner scanner(matrix);
  // Three corners of a rectangle: the fourth appears as well, which is why a
  // multi-key scan never yields a digit.
  matrix.closed = static_cast<KeyMask>(mask_of('1') | mask_of('3') | mask_of('7'));
  std::optional<KeyMask> scan;
  for (int step = 0; step < 5; ++step) {
    scan = scanner.step();
  }
  ASSERT_TRUE(scan);
  EXPECT_EQ(*scan, matrix.closed | mask_of('9'));
  EXPECT_EQ(matrix.most_rows_driven, 1);
}

// Feeds a held mask every 10 ms from `from` up to and including `to`.
struct Debounce {
  std::string hold(KeyMask keys, std::uint64_t from, std::uint64_t to) {
    std::string out;
    for (std::uint64_t t = from; t <= to; t += 10) {
      if (const std::optional<KeyInput> input = debouncer.sample(keys, t)) {
        out.push_back(input->key == kMultipleKeys ? '!' : input->key);
      }
    }
    return out;
  }
  KeyDebouncer debouncer;
};

TEST(KeyDebouncer, OnePressPerHeldKeyAfterThirtyStableMilliseconds) {
  Debounce d;
  EXPECT_EQ(d.hold(0, 1000, 1000), "");
  EXPECT_EQ(d.hold(mask_of('5'), 1010, 1030), "");
  EXPECT_EQ(d.hold(mask_of('5'), 1040, 1040), "5");
  EXPECT_EQ(d.hold(mask_of('5'), 1050, 9000), "") << "held";
  // The release is debounced too: a short gap is not a second press.
  EXPECT_EQ(d.hold(0, 9010, 9030), "");
  EXPECT_EQ(d.hold(mask_of('5'), 9040, 9200), "");
  EXPECT_EQ(d.hold(0, 9210, 9240), "");
  EXPECT_EQ(d.hold(mask_of('5'), 9250, 9280), "5");
}

TEST(KeyDebouncer, BouncingContactsGiveOnePress) {
  Debounce d;
  std::string out;
  for (std::uint64_t t = 0; t < 100; t += 10) {
    out += d.hold(t % 20 == 0 ? mask_of('8') : KeyMask{0}, t, t);
  }
  EXPECT_EQ(out, "");
  EXPECT_EQ(d.hold(mask_of('8'), 100, 300), "8");
}

TEST(KeyDebouncer, SeveralKeysGiveOneErrorAndLockUntilAllAreReleased) {
  Debounce d;
  const KeyMask both = static_cast<KeyMask>(mask_of('1') | mask_of('2'));
  EXPECT_EQ(d.hold(both, 0, 200), "!");
  EXPECT_EQ(d.hold(mask_of('2'), 210, 400), "") << "one key still held";
  EXPECT_EQ(d.hold(both, 410, 600), "") << "no second error";
  EXPECT_EQ(d.hold(0, 610, 620), "") << "released for less than 30 ms";
  EXPECT_EQ(d.hold(mask_of('3'), 630, 700), "");
  EXPECT_EQ(d.hold(0, 710, 740), "");
  EXPECT_EQ(d.hold(mask_of('3'), 750, 800), "3");
}

TEST(KeyDebouncer, AGapInTheSamplesProvesNothingAboutTheContacts) {
  Debounce d;
  EXPECT_EQ(d.hold(mask_of('4'), 0, 10), "");
  EXPECT_EQ(d.hold(mask_of('4'), 500, 520), "") << "two samples far apart are not stable time";
  EXPECT_EQ(d.hold(mask_of('4'), 530, 530), "4");
}

// The level at every millisecond as (level, duration) runs.
std::vector<std::pair<bool, int>> trace(Backlight& light, std::uint64_t from, std::uint64_t to) {
  std::vector<std::pair<bool, int>> runs;
  for (std::uint64_t t = from; t < to; ++t) {
    light.update(t);
    const bool on = light.on(t);
    if (runs.empty() || runs.back().first != on) {
      runs.emplace_back(on, 0);
    }
    ++runs.back().second;
  }
  return runs;
}

TEST(Backlight, PatternTracesAreExactAndEndSteadyOn) {
  using Runs = std::vector<std::pair<bool, int>>;
  Backlight light;
  EXPECT_EQ(trace(light, 0, 100), (Runs{{true, 100}}));
  light.pulse(100);
  EXPECT_EQ(trace(light, 100, 300), (Runs{{false, 50}, {true, 150}}));
  light.show_accepted(300);
  Runs accepted;
  for (int i = 0; i < 5; ++i) {
    accepted.emplace_back(false, 250);
    accepted.emplace_back(true, 250);
  }
  EXPECT_EQ(trace(light, 300, 2800), accepted);
  EXPECT_TRUE(light.showing_result());
  EXPECT_EQ(trace(light, 2800, 3000), (Runs{{true, 200}}));
  EXPECT_EQ(light.pattern(), BacklightPattern::Steady);
  light.show_rejected(3000);
  EXPECT_EQ(trace(light, 3000, 4000),
            (Runs{{false, 100}, {true, 100}, {false, 100}, {true, 100}, {false, 100}, {true, 500}}));
}

TEST(Backlight, PrioritiesAndCoalescing) {
  Backlight light;
  light.pulse(0);
  light.pulse(30);  // restarts only the pulse
  EXPECT_FALSE(light.on(79));
  EXPECT_TRUE(light.on(80));
  light.show_accepted(100);
  light.pulse(120);  // a result outranks a pulse
  EXPECT_EQ(light.pattern(), BacklightPattern::Accepted);
  light.show_rejected(400);  // a rejection replaces it at once, starting with OFF
  EXPECT_EQ(light.pattern(), BacklightPattern::Rejected);
  EXPECT_FALSE(light.on(400));
  light.show_rejected(700);  // coalesced: not restarted
  light.update(999);
  EXPECT_EQ(light.pattern(), BacklightPattern::Rejected);
  light.update(1000);
  EXPECT_EQ(light.pattern(), BacklightPattern::Steady);
  light.show_rejected(1000);  // over: this is a new one
  EXPECT_FALSE(light.on(1000));
}

}  // namespace

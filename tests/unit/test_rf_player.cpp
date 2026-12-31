// The RF sequence as the pulse peripheral plays it, and its supervision
// (REQ-GATE-ACTUATOR §3 and §4.3 step 6).
#include <algorithm>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "fakes.h"
#include "opengate/rf_player.h"
#include "opengate/rf_symbols.h"
#include "simulated_pins.h"

namespace {

using namespace opengate;
using namespace opengate::testing;

ActuatorConfig default_config() {
  ActuatorConfig config;
  config.tx_gpio = 3;
  config.rf_key = 0xA5;  // synthetic
  return config;
}

// Neighbours of the same level joined: what can be seen at the pin.
std::vector<std::pair<bool, std::uint64_t>> levels(const RfSchedule& schedule) {
  std::vector<std::pair<bool, std::uint64_t>> out;
  for (const RfSegment& segment : schedule.segments) {
    if (!out.empty() && out.back().first == segment.high) {
      out.back().second += segment.duration_us;
    } else {
      out.emplace_back(segment.high, segment.duration_us);
    }
  }
  return out;
}

// --- symbols -----------------------------------------------------------------

TEST(RfSymbols, TheDefaultSequence) {
  const RfSchedule schedule = *build_rf_schedule(default_config());
  const std::vector<std::uint32_t> symbols = *rf_symbols(schedule);
  // 5000 us HIGH, 5000 us LOW; then 1 (2200/1800) and 0 (600/3400).
  EXPECT_EQ(symbols[0], (5000u | 0x8000u) | (5000u << 16));
  EXPECT_EQ(symbols[1], (2200u | 0x8000u) | (1800u << 16));
  EXPECT_EQ(symbols[2], (600u | 0x8000u) | (3400u << 16));
  // The last LOW of a frame and the gap are one LOW of 41800 us, in two parts.
  EXPECT_EQ(symbols[8], (2200u | 0x8000u) | (32767u << 16));
  EXPECT_EQ(symbols[9], (41800u - 32767u) | ((2200u | 0x8000u) << 16));
  EXPECT_EQ(symbols.size(), 43u);
  const RfSchedule played = decode_rf_symbols(symbols);
  EXPECT_EQ(played.total_us, 330000u);
  EXPECT_EQ(levels(played), levels(schedule));
}

TEST(RfSymbols, EveryValidConfigurationFitsAndIsPlayedExactly) {
  // Two halves per symbol. A level is split once per 32767 us, so the bounds of
  // the configuration also bound the number of halves.
  const ConfigLimits limits;
  EXPECT_LE(2 * (1 + 8 * std::uint64_t{limits.max_repeat_count}) +
                limits.max_schedule_us / kMaxRfSymbolUs + 1,
            2 * kMaxRfSymbols);

  std::mt19937 random(20261224);
  const auto up_to = [&](std::uint32_t most) {
    return static_cast<std::uint32_t>(1 + random() % most);
  };
  std::size_t longest = 0;
  int valid = 0;
  while (valid < 3000) {
    ActuatorConfig config = default_config();
    config.rf_key = static_cast<std::uint8_t>(random());
    config.bit_order = random() % 2 ? BitOrder::MsbFirst : BitOrder::LsbFirst;
    config.repeat_count = up_to(20);
    config.inter_frame_gap_us = random() % 4 ? up_to(120000) : 0;
    config.preamble_high_us = up_to(100000);
    config.preamble_low_us = up_to(100000);
    const std::uint32_t slot = 1 + up_to(9000);
    config.zero_high_us = up_to(slot - 1);
    config.zero_low_us = slot - config.zero_high_us;
    config.one_high_us = up_to(slot - 1);
    config.one_low_us = slot - config.one_high_us;
    const std::optional<RfSchedule> schedule = build_rf_schedule(config);
    if (!schedule) {
      continue;  // longer than allowed
    }
    ++valid;
    const std::optional<std::vector<std::uint32_t>> symbols = rf_symbols(*schedule);
    ASSERT_TRUE(symbols);
    longest = std::max(longest, symbols->size());
    const RfSchedule played = decode_rf_symbols(*symbols);
    ASSERT_EQ(played.total_us, schedule->total_us);
    ASSERT_EQ(levels(played), levels(*schedule));
    ASSERT_FALSE(played.segments.back().high);
  }
  EXPECT_GT(longest, 160u);
  EXPECT_LE(longest, kMaxRfSymbols);
}

TEST(RfSymbols, RefusesWhatThePeripheralCannotPlay) {
  const auto schedule = [](std::vector<RfSegment> segments) {
    RfSchedule out;
    out.segments = std::move(segments);
    return out;
  };
  EXPECT_FALSE(rf_symbols(schedule({})));
  EXPECT_FALSE(rf_symbols(schedule({{true, 10}}))) << "must end LOW";
  EXPECT_FALSE(rf_symbols(schedule({{true, 0}, {false, 10}}))) << "0 is the end mark";
  EXPECT_TRUE(rf_symbols(schedule({{true, 10}, {false, 10}})));
  // An odd number of parts leaves the second half of the last symbol 0.
  EXPECT_EQ(*rf_symbols(schedule({{true, 10}, {false, 32768}})),
            (std::vector<std::uint32_t>{(10u | 0x8000u) | (32767u << 16), 1u}));
  std::vector<RfSegment> many;
  for (std::size_t i = 0; i < kMaxRfSymbols; ++i) {
    many.push_back({true, 1});
    many.push_back({false, 1});
  }
  EXPECT_TRUE(rf_symbols(schedule(many)));
  many.push_back({true, 1});
  many.push_back({false, 1});
  EXPECT_FALSE(rf_symbols(schedule(many)));
}

// --- supervision -------------------------------------------------------------

struct Fixture {
  void expect_fault(const std::string& text) {
    EXPECT_EQ(player.status(), RfStatus::Fault);
    EXPECT_NE(player.problem().find(text), std::string::npos) << player.problem();
    EXPECT_FALSE(hardware.playing());
    EXPECT_FALSE(hardware.output_high());
    const std::size_t played = hardware.schedules.size();
    EXPECT_FALSE(player.start(schedule)) << "until the next restart";
    player.force_low();
    EXPECT_EQ(player.status(), RfStatus::Fault);
    EXPECT_EQ(hardware.schedules.size(), played);
  }

  FakeMonotonicClock clock;
  SimulatedPulses hardware{clock};
  RfPlayer player{hardware, clock, 3};
  const RfSchedule schedule = *build_rf_schedule(default_config());
};

TEST(RfPlayer, PlaysOneSequenceAtATimeAndDisconnectsThePin) {
  Fixture f;
  EXPECT_EQ(f.hardware.gpio, 3);
  EXPECT_EQ(f.player.status(), RfStatus::Idle);
  EXPECT_FALSE(f.player.last_sequence_us());
  for (int i = 1; i <= 3; ++i) {
    ASSERT_TRUE(f.player.start(f.schedule));
    EXPECT_FALSE(f.player.start(f.schedule));
    EXPECT_FALSE(f.hardware.overlapped);
    EXPECT_TRUE(f.hardware.output_high());
    f.clock.now += 329;
    EXPECT_EQ(f.player.status(), RfStatus::Transmitting);
    f.clock.now += 1;
    const int cuts = f.hardware.cuts;
    EXPECT_EQ(f.player.status(), RfStatus::Idle);
    EXPECT_EQ(f.hardware.cuts, cuts + 1);
    EXPECT_EQ(f.hardware.cut_short, 0);
    EXPECT_EQ(f.player.last_sequence_us(), 330000u);
    EXPECT_EQ(f.hardware.schedules.size(), static_cast<std::size_t>(i));
    EXPECT_EQ(levels(f.hardware.schedules.back()), levels(f.schedule));
  }
}

TEST(RfPlayer, ALateLookStillSeesACompleteSequence) {
  Fixture f;
  ASSERT_TRUE(f.player.start(f.schedule));
  f.clock.now += 5000;  // the main loop was busy; the hardware played on its own
  EXPECT_EQ(f.player.status(), RfStatus::Idle);
  EXPECT_EQ(f.player.problem(), "");
}

TEST(RfPlayer, ALateLookStillSeesThatASequenceTookTooLong) {
  // Both looked at 500 ms after the start of a 330 ms schedule.
  const auto look = [](std::uint64_t took_us) {
    Fixture f;
    f.hardware.ends_after_us = took_us;
    EXPECT_TRUE(f.player.start(f.schedule));
    f.clock.now += 500;
    const RfStatus status = f.player.status();
    EXPECT_EQ(f.player.last_sequence_us(), took_us);
    if (status == RfStatus::Fault) {
      f.expect_fault("took too long");
    }
    return status;
  };
  EXPECT_EQ(look(330000), RfStatus::Idle);
  EXPECT_EQ(look(330000 + kRfOverrunMs * 1000 - 1), RfStatus::Idle);
  EXPECT_EQ(look(330000 + kRfOverrunMs * 1000), RfStatus::Fault);
  EXPECT_EQ(look(460000), RfStatus::Fault);
}

TEST(RfPlayer, ForceLowEndsASequenceForGood) {
  Fixture f;
  ASSERT_TRUE(f.player.start(f.schedule));
  f.clock.now += 2;
  ASSERT_TRUE(f.hardware.output_high());
  f.player.force_low();
  EXPECT_FALSE(f.hardware.output_high());
  EXPECT_EQ(f.player.status(), RfStatus::Idle);
  f.clock.now += 1000;
  EXPECT_EQ(f.player.status(), RfStatus::Idle);
  EXPECT_FALSE(f.player.last_sequence_us()) << "it was not played to its end";
  EXPECT_EQ(f.hardware.schedules.size(), 1u);
  EXPECT_TRUE(f.player.start(f.schedule)) << "a new one is possible";
}

TEST(RfPlayer, HardwareThatCannotBeSetUp) {
  FakeMonotonicClock clock;
  SimulatedPulses hardware{clock};
  hardware.fail_begin = true;
  RfPlayer player{hardware, clock, 3};
  EXPECT_EQ(player.status(), RfStatus::Fault);
  EXPECT_FALSE(player.start(*build_rf_schedule(default_config())));
  EXPECT_TRUE(hardware.schedules.empty());
}

TEST(RfPlayer, HardwareThatDoesNotStart) {
  Fixture f;
  f.hardware.fail_play = true;
  EXPECT_FALSE(f.player.start(f.schedule));
  f.expect_fault("did not start");
}

TEST(RfPlayer, HardwareThatNeverEnds) {
  Fixture f;
  f.hardware.hang = true;
  ASSERT_TRUE(f.player.start(f.schedule));
  f.clock.now += 330 + kRfOverrunMs - 1;
  EXPECT_EQ(f.player.status(), RfStatus::Transmitting);
  f.clock.now += 1;
  f.expect_fault("did not end in time");
}

TEST(RfPlayer, HardwareThatEndsTooEarly) {
  Fixture f;
  f.hardware.ends_after_us = 329000;  // within the tolerance
  ASSERT_TRUE(f.player.start(f.schedule));
  f.clock.now += 329;
  EXPECT_EQ(f.player.status(), RfStatus::Idle);
  f.hardware.ends_after_us = 328000;
  ASSERT_TRUE(f.player.start(f.schedule));
  f.clock.now += 328;
  f.expect_fault("too early");
}

TEST(RfPlayer, APinHeldHighFromOutside) {
  Fixture before;
  before.hardware.shorted_high = true;
  EXPECT_FALSE(before.player.start(before.schedule));
  before.expect_fault("HIGH before");
  EXPECT_TRUE(before.hardware.schedules.empty());

  Fixture after;
  ASSERT_TRUE(after.player.start(after.schedule));
  after.hardware.shorted_high = true;
  after.clock.now += 330;
  after.expect_fault("HIGH after");
}

}  // namespace

// Diagnostic records and the publisher (REQ-ARCHIVE-NODE §5).
#include <gtest/gtest.h>

#include "fakes.h"
#include "opengate/diagnostic.h"

namespace {

using namespace opengate;
using opengate::testing::FakeMonotonicClock;
using opengate::testing::FakeMqttClient;
using opengate::testing::FakeWallClock;

TEST(Diagnostic, SerializesTheSpecificationExample) {
  Diagnostic diagnostic;
  diagnostic.node_id = "keypad-main";
  diagnostic.timestamp = 1797638400000;
  diagnostic.level = DiagnosticLevel::Info;
  diagnostic.event = "boot";
  diagnostic.message = "Node started";
  EXPECT_EQ(serialize_diagnostic(diagnostic),
            R"({"node_id":"keypad-main","timestamp":1797638400000,"level":"info",)"
            R"("event":"boot","message":"Node started"})");
}

TEST(Diagnostic, OptionalMembers) {
  Diagnostic diagnostic;
  diagnostic.node_id = "actuator-main";
  diagnostic.level = DiagnosticLevel::Error;
  diagnostic.event = "storage_fault";
  diagnostic.message = "Write failed";
  diagnostic.details = Json{{"code", 28}, {"path", "blocks"}};
  diagnostic.uptime_ms = 5123;
  diagnostic.site = "hoa-demo";
  // No timestamp: the wall clock is not valid, and uptime is not a substitute.
  EXPECT_EQ(serialize_diagnostic(diagnostic),
            R"({"node_id":"actuator-main","level":"error","event":"storage_fault",)"
            R"("message":"Write failed","details":{"code":28,"path":"blocks"},)"
            R"("uptime_ms":5123,"site":"hoa-demo"})");
  EXPECT_STREQ(diagnostic_level_name(DiagnosticLevel::Debug), "debug");
  EXPECT_STREQ(diagnostic_level_name(DiagnosticLevel::Warning), "warning");
}

TEST(Diagnostic, RejectsRecordsThatBreakTheContract) {
  Diagnostic good;
  good.node_id = "n";
  good.event = "e";
  good.message = "m";
  ASSERT_TRUE(serialize_diagnostic(good));
  Diagnostic bad = good;
  bad.node_id.clear();
  EXPECT_FALSE(serialize_diagnostic(bad));
  bad = good;
  bad.event.clear();
  EXPECT_FALSE(serialize_diagnostic(bad));
  bad = good;
  bad.message.clear();
  EXPECT_FALSE(serialize_diagnostic(bad));
  bad = good;
  bad.details = Json::array({1, 2});
  EXPECT_FALSE(serialize_diagnostic(bad));
  bad = good;
  bad.timestamp = -1;
  EXPECT_FALSE(serialize_diagnostic(bad));
}

struct PublisherFixture {
  FakeMqttClient client;
  FakeWallClock wall;
  FakeMonotonicClock monotonic;
  DiagnosticPublisher publisher{client, wall, monotonic, "main", "validator-main"};
};

TEST(DiagnosticPublisher, OneBootRecordOnTheFirstConnectionOnly) {
  PublisherFixture f;
  f.wall.now = 1797638400000;
  f.monotonic.now = 250;
  f.publisher.set_boot_record("Validator started", Json{{"reset_reason", "power_on"}});

  f.publisher.poll();
  EXPECT_TRUE(f.client.published.empty()) << "nothing while disconnected";
  EXPECT_FALSE(f.publisher.boot_reported());

  f.client.connect();
  f.publisher.poll();
  f.publisher.poll();
  ASSERT_EQ(f.client.published.size(), 1u);
  const MqttMessage& boot = f.client.published[0];
  EXPECT_EQ(boot.topic, "hoa/gate/main/log/validator-main");
  EXPECT_EQ(boot.qos, 1);
  EXPECT_FALSE(boot.retain);
  EXPECT_EQ(boot.payload,
            R"({"node_id":"validator-main","timestamp":1797638400000,"level":"info",)"
            R"("event":"boot","message":"Validator started",)"
            R"("details":{"reset_reason":"power_on"},"uptime_ms":250})");

  // Reconnects do not produce another boot record.
  for (int i = 0; i < 3; ++i) {
    f.client.disconnect();
    f.publisher.poll();
    f.client.connect();
    f.publisher.poll();
  }
  EXPECT_EQ(f.client.published.size(), 1u);
  EXPECT_TRUE(f.publisher.boot_reported());
}

TEST(DiagnosticPublisher, BootRecordWithoutAValidWallClock) {
  PublisherFixture f;
  f.wall.now = std::nullopt;
  f.monotonic.now = 4000;
  f.client.connect();
  f.publisher.poll();
  ASSERT_EQ(f.client.published.size(), 1u);
  EXPECT_EQ(f.client.published[0].payload,
            R"({"node_id":"validator-main","level":"info","event":"boot",)"
            R"("message":"Node started","uptime_ms":4000})");
}

TEST(DiagnosticPublisher, BootRecordIsRetriedUntilAccepted) {
  PublisherFixture f;
  f.client.connect();
  f.client.publish_result = PublishResult::TransportRefused;
  f.publisher.poll();
  EXPECT_FALSE(f.publisher.boot_reported());
  EXPECT_EQ(f.publisher.dropped(), 0u);
  f.client.publish_result = PublishResult::Accepted;
  f.publisher.poll();
  EXPECT_TRUE(f.publisher.boot_reported());
  EXPECT_EQ(f.client.published.size(), 1u);
}

TEST(DiagnosticPublisher, ReportsAreNeverQueued) {
  PublisherFixture f;
  f.wall.now = 1;
  EXPECT_FALSE(f.publisher.report(DiagnosticLevel::Warning, "mqtt_down", "Broker unreachable"));
  EXPECT_EQ(f.publisher.dropped(), 1u);
  f.client.connect();
  f.publisher.poll();
  ASSERT_EQ(f.client.published.size(), 1u) << "only the boot record; the dropped one is gone";
  EXPECT_TRUE(f.publisher.report(DiagnosticLevel::Info, "mqtt_reconnected", "Back online",
                                 Json{{"losses", 1}}));
  ASSERT_EQ(f.client.published.size(), 2u);
  EXPECT_NE(f.client.published[1].payload.find("\"event\":\"mqtt_reconnected\""),
            std::string::npos);
  // A record that breaks the contract is not sent.
  EXPECT_FALSE(f.publisher.report(DiagnosticLevel::Info, "", "no event name"));
  EXPECT_FALSE(f.publisher.report(DiagnosticLevel::Info, "x", "details not an object",
                                  Json::array()));
  EXPECT_EQ(f.client.published.size(), 2u);
}

}  // namespace

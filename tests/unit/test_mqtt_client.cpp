// The common MQTT session lifecycle (IMPLEMENTATION-PLAN §2), driven through
// a fake transport so every ordering is deterministic. The same lifecycle is
// exercised against a real broker with both real transports in
// tests/integration.
#include <atomic>
#include <chrono>
#include <string>
#include <thread>

#include <gtest/gtest.h>

#include "fakes.h"
#include "opengate/mqtt_client.h"
#include "opengate/topics.h"

namespace {

using namespace opengate;
using opengate::testing::FakeMonotonicClock;
using opengate::testing::FakeTransport;

constexpr char kStatus[] = "hoa/gate/main/node-1/status";

ManagedMqttConfig two_subscriptions() {
  ManagedMqttConfig config;
  config.brokers = {BrokerEndpoint{"10.0.0.1", 1883}, BrokerEndpoint{"10.0.0.2", 1884}};
  config.subscriptions = {MqttSubscription{"hoa/gate/main/a", 1},
                          MqttSubscription{"hoa/gate/main/b/+", 1}};
  config.status_topic = kStatus;
  config.inbound_queue_capacity = 4;
  config.max_inbound_payload = 1024;
  return config;
}

struct Fixture {
  explicit Fixture(ManagedMqttConfig config = two_subscriptions())
      : client(transport, clock, std::move(config)) {}

  // Connects and has every subscription granted.
  void bring_up() {
    client.poll();  // starts the attempt
    transport.sink().on_transport_connected(transport.current_attempt);
    const std::size_t first = transport.subscriptions.size();
    client.poll();  // sends the subscriptions
    for (std::size_t i = first; i < transport.subscriptions.size(); ++i) {
      transport.sink().on_transport_suback(
          transport.current_attempt,
          static_cast<std::uint16_t>(transport.next_packet_id -
                                     (transport.subscriptions.size() - i)),
          1);
    }
    client.poll();  // becomes active
  }

  void lose_connection() {
    transport.sink().on_transport_disconnected(transport.current_attempt, MqttFailure::Network);
  }

  FakeTransport transport;
  FakeMonotonicClock clock;
  ManagedMqttClient client;
};

TEST(MqttPacketSize, MatchesTheProtocol) {
  // 1 header + 1 length + 2 topic length + topic + payload.
  EXPECT_EQ(mqtt_publish_packet_size(3, 5, 0), 12u);
  EXPECT_EQ(mqtt_publish_packet_size(3, 5, 1), 14u);  // + packet id
  // The remaining length needs two bytes from 128.
  EXPECT_EQ(mqtt_publish_packet_size(10, 113, 1), 129u);
  EXPECT_EQ(mqtt_publish_packet_size(10, 114, 1), 131u);
  // The largest v1 message (REQ-MQTT-BROKER §5): 3,479 bytes of inventory on
  // hoa/gate/<64>/auth/codes/inventory/<64>.
  const std::size_t topic = std::string("hoa/gate//auth/codes/inventory/").size() + 64 + 64;
  EXPECT_EQ(mqtt_publish_packet_size(topic, 3479, 1), 3645u);
}

TEST(MqttClient, ConnectsSubscribesAndReportsOnline) {
  Fixture f;
  EXPECT_FALSE(f.client.status().connected);
  f.client.poll();
  ASSERT_EQ(f.transport.connects.size(), 1u);
  EXPECT_EQ(f.transport.connects[0].host, "10.0.0.1");
  EXPECT_FALSE(f.client.status().connected);

  f.transport.sink().on_transport_connected(f.transport.current_attempt);
  MqttStatus status = f.client.status();
  EXPECT_TRUE(status.connected);
  EXPECT_EQ(status.generation, 1u);
  EXPECT_FALSE(status.subscriptions_settled);

  f.client.poll();
  ASSERT_EQ(f.transport.subscriptions.size(), 2u);
  EXPECT_EQ(f.transport.subscriptions[0].filter, "hoa/gate/main/a");
  EXPECT_EQ(f.transport.subscriptions[1].qos, 1);
  EXPECT_FALSE(f.client.status().subscriptions_settled);
  EXPECT_TRUE(f.transport.publications.empty()) << "not online before the subscriptions";

  f.transport.sink().on_transport_suback(f.transport.current_attempt, 1, 1);
  f.client.poll();
  EXPECT_FALSE(f.client.status().subscriptions_settled) << "one acknowledgement is not all";
  f.transport.sink().on_transport_suback(f.transport.current_attempt, 2, 1);
  f.client.poll();

  status = f.client.status();
  EXPECT_TRUE(status.subscriptions_settled);
  EXPECT_TRUE(status.subscriptions_active);
  EXPECT_EQ(status.losses, 0u);
  ASSERT_EQ(f.transport.publications.size(), 1u);
  EXPECT_EQ(f.transport.publications[0].topic, kStatus);
  EXPECT_EQ(f.transport.publications[0].payload, "online");
  EXPECT_EQ(f.transport.publications[0].qos, 1);
  EXPECT_TRUE(f.transport.publications[0].retain);
}

TEST(MqttClient, AcknowledgementBeforeTheIdIsKnownStillCounts) {
  // The library's thread can deliver SUBACK before subscribe() has returned.
  Fixture f;
  f.client.poll();
  f.transport.sink().on_transport_connected(f.transport.current_attempt);
  f.transport.sink().on_transport_suback(f.transport.current_attempt, 1, 1);
  f.transport.sink().on_transport_suback(f.transport.current_attempt, 2, 1);
  f.client.poll();  // sends the subscriptions, finds both already answered
  f.client.poll();
  EXPECT_TRUE(f.client.status().subscriptions_active);
}

TEST(MqttClient, RefusedOrDowngradedSubscriptionIsNotActive) {
  for (const std::uint8_t answer : {std::uint8_t{0x80}, std::uint8_t{0}}) {
    Fixture f;
    f.client.poll();
    f.transport.sink().on_transport_connected(f.transport.current_attempt);
    f.client.poll();
    f.transport.sink().on_transport_suback(f.transport.current_attempt, 1, 1);
    f.transport.sink().on_transport_suback(f.transport.current_attempt, 2, answer);
    f.client.poll();
    const MqttStatus status = f.client.status();
    EXPECT_TRUE(status.connected);
    EXPECT_TRUE(status.subscriptions_settled);
    EXPECT_FALSE(status.subscriptions_active) << "QoS must not be silently downgraded";
    EXPECT_EQ(status.subscriptions_refused, 1u);
    // The granted filter still delivers.
    f.transport.deliver("hoa/gate/main/a", "x");
    MqttMessage message;
    EXPECT_TRUE(f.client.receive(message));
  }
}

TEST(MqttClient, PublishFailsWhileDisconnected) {
  Fixture f;
  EXPECT_EQ(f.client.publish("hoa/gate/main/x", "1", 1, false), PublishResult::NotConnected);
  f.client.poll();  // connecting, not connected
  EXPECT_EQ(f.client.publish("hoa/gate/main/x", "1", 1, false), PublishResult::NotConnected);
  f.bring_up();
  EXPECT_EQ(f.client.publish("hoa/gate/main/x", "1", 1, false), PublishResult::Accepted);
  f.lose_connection();
  // Refused from the moment of the loss, before the main loop has even polled.
  EXPECT_EQ(f.client.publish("hoa/gate/main/x", "2", 1, false), PublishResult::NotConnected);
  EXPECT_EQ(f.transport.publications.back().payload, "1");
}

TEST(MqttClient, PublishValidatesTopicQosAndSize) {
  Fixture f;
  f.bring_up();
  EXPECT_EQ(f.client.publish("", "x", 1, false), PublishResult::InvalidTopic);
  EXPECT_EQ(f.client.publish("hoa/gate/+/x", "x", 1, false), PublishResult::InvalidTopic);
  EXPECT_EQ(f.client.publish("hoa/gate/#", "x", 1, false), PublishResult::InvalidTopic);
  EXPECT_EQ(f.client.publish("hoa/gate/main/x", "x", 2, false), PublishResult::UnsupportedQos);

  const std::string topic = "hoa/gate/main/x";  // 15 bytes
  // 1 + 2 + 2 + 15 + 2 + payload = 4096 when the payload is 4074 bytes.
  EXPECT_EQ(f.client.publish(topic, std::string(4074, 'p'), 1, false), PublishResult::Accepted);
  EXPECT_EQ(f.client.publish(topic, std::string(4075, 'p'), 1, false), PublishResult::TooLarge);
  EXPECT_EQ(f.client.publish(topic, std::string(4076, 'p'), 0, false), PublishResult::Accepted);

  f.transport.publish_result = false;
  EXPECT_EQ(f.client.publish(topic, "x", 1, false), PublishResult::TransportRefused);
}

TEST(MqttClient, DeliversMessagesWithFlagsAndGeneration) {
  Fixture f;
  f.bring_up();
  f.transport.deliver("hoa/gate/main/a", "first", 1, /*retain=*/true, /*dup=*/false);
  f.transport.deliver("hoa/gate/main/b/x", "second", 1, /*retain=*/false, /*dup=*/true);
  MqttMessage message;
  ASSERT_TRUE(f.client.receive(message));
  EXPECT_EQ(message.topic, "hoa/gate/main/a");
  EXPECT_EQ(message.payload, "first");
  EXPECT_EQ(message.qos, 1);
  EXPECT_TRUE(message.retain);
  EXPECT_FALSE(message.dup);
  EXPECT_EQ(message.generation, 1u);
  EXPECT_TRUE(f.client.is_current(message));
  ASSERT_TRUE(f.client.receive(message));
  EXPECT_FALSE(message.retain);
  EXPECT_TRUE(message.dup);
  EXPECT_FALSE(f.client.receive(message));
}

TEST(MqttClient, LossDiscardsQueuedDeliveriesAndPendingPublications) {
  Fixture f;
  f.bring_up();
  f.transport.deliver("hoa/gate/main/a", "queued-1");
  f.transport.deliver("hoa/gate/main/a", "queued-2");
  MqttMessage taken;
  ASSERT_TRUE(f.client.receive(taken));  // taken before the loss, not yet acted on
  ASSERT_EQ(f.client.publish("hoa/gate/main/x", "unacknowledged", 1, false),
            PublishResult::Accepted);
  ASSERT_EQ(f.transport.pending_publications.size(), 2u);  // online + this one

  f.lose_connection();

  MqttStatus status = f.client.status();
  EXPECT_FALSE(status.connected);
  EXPECT_EQ(status.losses, 1u);
  EXPECT_EQ(status.last_failure, MqttFailure::Network);
  MqttMessage message;
  EXPECT_FALSE(f.client.receive(message)) << "queued-2 belongs to the lost generation";
  EXPECT_FALSE(f.client.is_current(taken)) << "work taken earlier is stale after the loss";
  EXPECT_EQ(f.client.counters().discarded_on_disconnect, 1u);

  // The main loop then makes the library drop its outbox.
  const int abandons_before = f.transport.abandons;
  f.client.poll();
  EXPECT_EQ(f.transport.abandons, abandons_before + 1);
  EXPECT_TRUE(f.transport.pending_publications.empty());
}

TEST(MqttClient, ReconnectStartsANewGenerationAndSubscribesAgain) {
  Fixture f;
  f.bring_up();
  f.transport.deliver("hoa/gate/main/a", "old");
  f.lose_connection();
  f.client.poll();  // observes the loss, schedules the retry

  f.clock.now += 499;
  f.client.poll();
  EXPECT_EQ(f.transport.connects.size(), 1u) << "no retry before the backoff";
  f.clock.now += 1;
  const std::size_t publications_before = f.transport.publications.size();
  f.bring_up();

  ASSERT_EQ(f.transport.connects.size(), 2u);
  EXPECT_EQ(f.transport.connects[1].host, "10.0.0.1") << "the working broker is tried first";
  EXPECT_EQ(f.transport.subscriptions.size(), 4u) << "subscriptions are restored";
  const MqttStatus status = f.client.status();
  EXPECT_TRUE(status.subscriptions_active);
  EXPECT_EQ(status.generation, 2u);
  EXPECT_EQ(status.losses, 1u);
  // Fresh status, not a cached packet.
  ASSERT_EQ(f.transport.publications.size(), publications_before + 1);
  EXPECT_EQ(f.transport.publications.back().payload, "online");

  MqttMessage message;
  EXPECT_FALSE(f.client.receive(message)) << "nothing of generation 1 survives";
  f.transport.deliver("hoa/gate/main/a", "new");
  ASSERT_TRUE(f.client.receive(message));
  EXPECT_EQ(message.payload, "new");
  EXPECT_EQ(message.generation, 2u);
}

TEST(MqttClient, EventsOfAnAbandonedConnectionAreIgnored) {
  Fixture f;
  f.bring_up();
  const std::uint32_t old_attempt = f.transport.current_attempt;
  f.lose_connection();
  f.client.poll();
  f.clock.now += 500;
  f.bring_up();  // generation 2 on a new attempt
  ASSERT_NE(f.transport.current_attempt, old_attempt);

  // Late events from the first connection.
  const std::string late = "late";
  f.transport.sink().on_transport_message(old_attempt, "hoa/gate/main/a",
                                          reinterpret_cast<const std::uint8_t*>(late.data()),
                                          late.size(), 0, late.size(), 1, false, false);
  f.transport.sink().on_transport_disconnected(old_attempt, MqttFailure::Network);
  f.transport.sink().on_transport_connected(old_attempt);
  f.transport.sink().on_transport_suback(old_attempt, 1, 0x80);

  const MqttStatus status = f.client.status();
  EXPECT_TRUE(status.connected);
  EXPECT_TRUE(status.subscriptions_active);
  EXPECT_EQ(status.generation, 2u);
  EXPECT_EQ(status.losses, 1u);
  MqttMessage message;
  EXPECT_FALSE(f.client.receive(message));
  EXPECT_EQ(f.client.counters().discarded_stale, 1u);
}

TEST(MqttClient, FullQueueDropsMessagesButNeverALoss) {
  Fixture f;  // queue capacity 4
  f.bring_up();
  for (int i = 0; i < 10; ++i) {
    f.transport.deliver("hoa/gate/main/a", "m" + std::to_string(i));
  }
  EXPECT_EQ(f.client.counters().received, 4u);
  EXPECT_EQ(f.client.counters().dropped_queue_full, 6u);

  // With the queue still full, the connection changes state twice.
  f.lose_connection();
  MqttStatus status = f.client.status();
  EXPECT_FALSE(status.connected) << "a full queue must not hide the disconnect";
  EXPECT_EQ(status.losses, 1u);
  f.client.poll();
  f.clock.now += 500;
  f.bring_up();
  f.lose_connection();
  status = f.client.status();
  EXPECT_FALSE(status.connected);
  EXPECT_EQ(status.losses, 2u);
  EXPECT_EQ(status.generation, 2u);

  f.client.poll();
  f.clock.now += 500;
  f.bring_up();
  MqttMessage message;
  EXPECT_FALSE(f.client.receive(message)) << "no message of an earlier generation is eligible";
  f.transport.deliver("hoa/gate/main/a", "fresh");
  ASSERT_TRUE(f.client.receive(message));
  EXPECT_EQ(message.payload, "fresh");
  EXPECT_EQ(message.generation, 3u);
}

TEST(MqttClient, ReassemblesChunkedPayloads) {
  Fixture f;
  f.bring_up();
  const std::string payload = std::string(300, 'a') + std::string(300, 'b') + std::string(100, 'c');
  const auto chunk = [&](std::size_t index, std::size_t size) {
    f.transport.sink().on_transport_message(
        f.transport.current_attempt, "hoa/gate/main/a",
        reinterpret_cast<const std::uint8_t*>(payload.data()) + index, size, index, payload.size(),
        1, /*retain=*/true, /*dup=*/false);
  };
  chunk(0, 300);
  chunk(300, 300);
  MqttMessage message;
  EXPECT_FALSE(f.client.receive(message)) << "incomplete";
  chunk(600, 100);
  ASSERT_TRUE(f.client.receive(message));
  EXPECT_EQ(message.payload, payload);
  EXPECT_TRUE(message.retain);
}

TEST(MqttClient, PartialAssemblyIsDiscardedOnDisconnect) {
  Fixture f;
  f.bring_up();
  const std::string payload(600, 'a');
  const auto* data = reinterpret_cast<const std::uint8_t*>(payload.data());
  f.transport.sink().on_transport_message(f.transport.current_attempt, "hoa/gate/main/a", data,
                                          300, 0, 600, 1, false, false);
  f.lose_connection();
  EXPECT_EQ(f.client.counters().discarded_on_disconnect, 1u);
  f.client.poll();
  f.clock.now += 500;
  f.bring_up();
  // The second half arrives on the new connection: it completes nothing.
  f.transport.sink().on_transport_message(f.transport.current_attempt, "hoa/gate/main/a",
                                          data + 300, 300, 300, 600, 1, false, false);
  MqttMessage message;
  EXPECT_FALSE(f.client.receive(message));
  EXPECT_EQ(f.client.counters().discarded_malformed, 1u);
  // A complete message afterwards is fine.
  f.transport.deliver("hoa/gate/main/a", "whole");
  ASSERT_TRUE(f.client.receive(message));
  EXPECT_EQ(message.payload, "whole");
}

TEST(MqttClient, RejectsOversizeAndOutOfSequenceInput) {
  Fixture f;  // max inbound payload 1024
  f.bring_up();
  f.transport.deliver("hoa/gate/main/a", std::string(1024, 'x'));
  f.transport.deliver("hoa/gate/main/a", std::string(1025, 'x'));
  // Oversize in chunks: every chunk is swallowed, nothing is stored.
  const std::string big(3000, 'y');
  const auto* data = reinterpret_cast<const std::uint8_t*>(big.data());
  for (std::size_t index = 0; index < big.size(); index += 1000) {
    f.transport.sink().on_transport_message(f.transport.current_attempt, "hoa/gate/main/a",
                                            data + index, 1000, index, big.size(), 1, false,
                                            false);
  }
  f.transport.deliver(std::string(300, 't'), "long topic");
  EXPECT_EQ(f.client.counters().rejected_oversize, 3u);

  // A chunk that does not continue the current message.
  f.transport.sink().on_transport_message(f.transport.current_attempt, "hoa/gate/main/a", data,
                                          100, 0, 300, 1, false, false);
  f.transport.sink().on_transport_message(f.transport.current_attempt, "hoa/gate/main/a",
                                          data + 200, 100, 200, 300, 1, false, false);
  // More bytes than announced.
  f.transport.sink().on_transport_message(f.transport.current_attempt, "hoa/gate/main/a", data,
                                          200, 0, 100, 1, false, false);
  EXPECT_EQ(f.client.counters().discarded_malformed, 2u);

  MqttMessage message;
  ASSERT_TRUE(f.client.receive(message));
  EXPECT_EQ(message.payload.size(), 1024u);
  EXPECT_FALSE(f.client.receive(message));
  f.transport.deliver("hoa/gate/main/a", "");  // an empty payload is a message
  ASSERT_TRUE(f.client.receive(message));
  EXPECT_TRUE(message.payload.empty());
}

TEST(MqttClient, WalksBrokerCandidatesWithBackoff) {
  ManagedMqttConfig config = two_subscriptions();
  config.backoff_min_ms = 100;
  config.backoff_max_ms = 350;
  config.connect_timeout_ms = 1000;
  Fixture f(config);

  f.client.poll();  // attempt 1: 10.0.0.1
  f.lose_connection();
  f.client.poll();
  EXPECT_EQ(f.client.status().last_failure, MqttFailure::Network);
  f.clock.now += 99;
  f.client.poll();
  EXPECT_EQ(f.transport.connects.size(), 1u);
  f.clock.now += 1;
  f.client.poll();  // attempt 2: 10.0.0.2, after 100 ms
  ASSERT_EQ(f.transport.connects.size(), 2u);
  EXPECT_EQ(f.transport.connects[1].host, "10.0.0.2");
  EXPECT_EQ(f.transport.connects[1].port, 1884);

  // No answer at all: the attempt times out.
  f.clock.now += 999;
  f.client.poll();
  EXPECT_EQ(f.transport.connects.size(), 2u);
  f.clock.now += 1;
  f.client.poll();
  EXPECT_EQ(f.client.status().last_failure, MqttFailure::Timeout);
  f.clock.now += 200;  // backoff doubled to 200 ms
  f.client.poll();
  ASSERT_EQ(f.transport.connects.size(), 3u);
  EXPECT_EQ(f.transport.connects[2].host, "10.0.0.1") << "wraps around";

  // begin_connect itself failing counts as a failed attempt too.
  f.transport.begin_connect_result = false;
  f.lose_connection();
  f.client.poll();
  f.clock.now += 350;  // 400 capped at the maximum
  f.client.poll();
  EXPECT_EQ(f.transport.connects.size(), 4u);
  f.clock.now += 349;
  f.client.poll();
  EXPECT_EQ(f.transport.connects.size(), 4u);
  f.clock.now += 1;
  f.transport.begin_connect_result = true;
  f.client.poll();
  EXPECT_EQ(f.transport.connects.size(), 5u);
  EXPECT_EQ(f.client.counters().failed_attempts, 4u);
  EXPECT_EQ(f.client.status().losses, 0u) << "never connected, so nothing was lost";
  // Every failed attempt was abandoned in the library.
  EXPECT_GE(f.transport.abandons, 4);
}

TEST(MqttClient, RefusedLoginIsReported) {
  Fixture f;
  f.client.poll();
  f.transport.sink().on_transport_disconnected(f.transport.current_attempt,
                                               MqttFailure::NotAuthorized);
  f.client.poll();
  const MqttStatus status = f.client.status();
  EXPECT_FALSE(status.connected);
  EXPECT_EQ(status.last_failure, MqttFailure::NotAuthorized);
  EXPECT_EQ(status.generation, 0u);
}

TEST(MqttClient, MissingSubackTimesOutAndReconnects) {
  Fixture f;
  f.client.poll();
  f.transport.sink().on_transport_connected(f.transport.current_attempt);
  f.client.poll();
  f.transport.sink().on_transport_suback(f.transport.current_attempt, 1, 1);
  f.clock.now += 10000;
  f.client.poll();
  const MqttStatus status = f.client.status();
  EXPECT_FALSE(status.connected);
  EXPECT_EQ(status.last_failure, MqttFailure::Timeout);
  EXPECT_EQ(status.losses, 1u) << "it was connected, so this is a loss";
}

TEST(MqttClient, SubscribeFailureAbandonsTheConnection) {
  Fixture f;
  f.transport.subscribe_result = false;
  f.client.poll();
  f.transport.sink().on_transport_connected(f.transport.current_attempt);
  f.client.poll();
  EXPECT_FALSE(f.client.status().connected);
  EXPECT_EQ(f.client.status().last_failure, MqttFailure::Subscribe);
}

TEST(MqttClient, StopPublishesOfflineAndDoesNotReconnect) {
  Fixture f;
  f.bring_up();
  f.client.stop();
  ASSERT_GE(f.transport.publications.size(), 2u);
  EXPECT_EQ(f.transport.publications.back().topic, kStatus);
  EXPECT_EQ(f.transport.publications.back().payload, "offline");
  EXPECT_TRUE(f.transport.publications.back().retain);
  EXPECT_FALSE(f.client.status().connected);
  f.clock.now += 100000;
  f.client.poll();
  EXPECT_EQ(f.transport.connects.size(), 1u);
  EXPECT_EQ(f.client.publish("hoa/gate/main/x", "x", 1, false), PublishResult::NotConnected);
}

TEST(MqttClient, SuspendEndsTheSessionUntilResume) {
  Fixture f;
  f.bring_up();
  f.transport.deliver("hoa/gate/main/a", "queued");
  const std::uint32_t generation = f.client.status().generation;
  f.client.suspend();
  EXPECT_TRUE(f.client.suspended());
  EXPECT_EQ(f.transport.publications.back().payload, "offline");
  EXPECT_FALSE(f.client.status().connected);
  EXPECT_EQ(f.client.status().losses, 1u);
  MqttMessage message;
  EXPECT_FALSE(f.client.receive(message));
  f.client.suspend();
  EXPECT_EQ(f.client.status().losses, 1u) << "once is enough";
  f.clock.now += 100000;
  f.client.poll();
  EXPECT_EQ(f.transport.connects.size(), 1u);
  EXPECT_EQ(f.client.publish("hoa/gate/main/x", "x", 1, false), PublishResult::NotConnected);

  f.client.resume();
  f.bring_up();
  EXPECT_EQ(f.transport.connects.size(), 2u);
  EXPECT_TRUE(f.client.status().subscriptions_active);
  EXPECT_GT(f.client.status().generation, generation);
  EXPECT_FALSE(f.client.receive(message)) << "nothing of the old session is left";
  f.client.resume();
  f.client.poll();
  EXPECT_EQ(f.transport.connects.size(), 2u) << "resuming a running session changes nothing";

  f.client.stop();
  f.client.resume();
  f.client.poll();
  EXPECT_EQ(f.transport.connects.size(), 2u) << "stopped is final";
}

TEST(MqttClient, SuspendedBeforeTheFirstAttemptNeverConnects) {
  Fixture f;
  f.client.suspend();
  f.client.poll();
  EXPECT_TRUE(f.transport.connects.empty());
  EXPECT_EQ(f.client.status().losses, 0u);
  f.client.resume();
  f.client.poll();
  EXPECT_EQ(f.transport.connects.size(), 1u);
}

TEST(MqttClient, NoSubscriptionsAndNoStatusTopic) {
  ManagedMqttConfig config;
  config.brokers = {BrokerEndpoint{"10.0.0.1", 1883}};
  Fixture f(config);
  f.bring_up();
  EXPECT_TRUE(f.client.status().subscriptions_active);
  EXPECT_TRUE(f.transport.publications.empty());
}

TEST(MqttClient, NodeSettingsComeFromTheConfiguration) {
  NodeConfig node;
  node.area = "main";
  node.node_id = "validator-main";
  node.client_id = "main-validator-main";
  node.mqtt_username = "opengate";
  node.mqtt_password = "pw";
  node.mqtt_brokers = {BrokerEndpoint{"127.0.0.1", 1883}};
  const MqttConnectOptions options = node_connect_options(node);
  EXPECT_EQ(options.client_id, "main-validator-main");
  EXPECT_EQ(options.username, "opengate");
  EXPECT_EQ(options.password, "pw");
  EXPECT_EQ(options.will_topic, "hoa/gate/main/validator-main/status");
  EXPECT_EQ(options.will_payload, "offline");
  EXPECT_EQ(options.will_qos, 1);
  EXPECT_TRUE(options.will_retain);
  const ManagedMqttConfig mqtt = node_mqtt_config(node, {MqttSubscription{"hoa/gate/main/x", 1}});
  EXPECT_EQ(mqtt.status_topic, options.will_topic);
  ASSERT_EQ(mqtt.brokers.size(), 1u);
  EXPECT_EQ(mqtt.subscriptions.size(), 1u);
}

// The library's thread delivers messages and changes connection state while
// the main loop polls and receives. Whatever the interleaving:
//  * every generation ends with exactly one counted loss, so a snapshot is
//    always "connected, losses == generation - 1" or "disconnected,
//    losses == generation": a loss can be neither missed nor counted twice;
//  * the main loop never receives a message from a later or, once
//    is_current() is asked, an earlier generation.
void expect_consistent(const MqttStatus& status) {
  if (status.connected) {
    ASSERT_EQ(status.losses + 1, status.generation);
  } else {
    ASSERT_EQ(status.losses, status.generation);
  }
}

TEST(MqttClient, ConcurrentDeliveriesAndStateChangesKeepGenerationsApart) {
  ManagedMqttConfig config = two_subscriptions();
  config.backoff_min_ms = 1;
  config.backoff_max_ms = 1;
  Fixture f(config);
  f.bring_up();
  std::atomic<bool> stop{false};
  std::atomic<std::uint32_t> disconnects_sent{0};

  std::thread library([&] {
    std::uint32_t round = 0;
    while (!stop.load()) {
      const std::uint32_t attempt = f.transport.current_attempt.load();
      for (int i = 0; i < 20; ++i) {
        f.transport.sink().on_transport_message(
            attempt, "hoa/gate/main/a", reinterpret_cast<const std::uint8_t*>("x"), 1, 0, 1, 1,
            false, false);
      }
      if (++round % 3 == 0) {
        f.transport.sink().on_transport_disconnected(attempt, MqttFailure::Network);
        disconnects_sent.fetch_add(1);
      }
      expect_consistent(f.client.status());
      std::this_thread::yield();
    }
  });

  // At least 20,000 turns, and on a busy machine as many more as it takes for
  // the two threads to have really met: messages delivered, connections lost.
  std::uint32_t received = 0;
  std::uint32_t last_losses = 0;
  const auto give_up = std::chrono::steady_clock::now() + std::chrono::seconds(20);
  for (int turn = 0; turn < 20000 || received == 0 || last_losses <= 10; ++turn) {
    if (turn >= 20000) {
      std::this_thread::yield();
      if (std::chrono::steady_clock::now() > give_up) {
        break;  // the checks after the loop report what is missing
      }
    }
    f.clock.now += 10;
    f.client.poll();
    const MqttStatus before = f.client.status();
    expect_consistent(before);
    ASSERT_GE(before.losses, last_losses);
    last_losses = before.losses;
    if (!before.connected && f.transport.current_attempt.load() != 0) {
      // Play the broker for the attempt in progress.
      f.transport.sink().on_transport_connected(f.transport.current_attempt.load());
      f.client.poll();
      // Acknowledge the newest subscriptions (two per connection).
      const std::uint16_t next = f.transport.next_packet_id;
      for (std::uint16_t id = static_cast<std::uint16_t>(next > 4 ? next - 4 : 1); id < next;
           ++id) {
        f.transport.sink().on_transport_suback(f.transport.current_attempt.load(), id, 1);
      }
    }
    MqttMessage message;
    while (f.client.receive(message)) {
      ++received;
      const bool current = f.client.is_current(message);
      const MqttStatus now = f.client.status();
      ASSERT_LE(message.generation, now.generation);
      if (current) {
        // Still current when asked, so no loss can have been counted before
        // the question for this generation.
        ASSERT_GE(message.generation, now.losses);
      }
    }
  }
  stop.store(true);
  library.join();

  const MqttStatus final_status = f.client.status();
  expect_consistent(final_status);
  EXPECT_GT(received, 0u);
  EXPECT_GT(final_status.losses, 10u) << "the test did cause losses";
  EXPECT_LE(final_status.losses, disconnects_sent.load());
}

}  // namespace

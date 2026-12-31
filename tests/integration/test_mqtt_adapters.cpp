// The common MQTT lifecycle with the real MQTT libraries against a real
// broker (IMPLEMENTATION-PLAN §2 and M1; REQ-MQTT-BROKER §7). Every test runs
// once per adapter:
//   Native   libmosquitto        (opengate-posix,   MosquittoTransport)
//   Arduino  espMqttClient 1.7.3 (opengate-arduino, EspMqttTransport), built
//            for Linux with a thread in place of the library's FreeRTOS task
#include <cerrno>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include <arpa/inet.h>
#include <fcntl.h>
#include <gtest/gtest.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include "integration.h"
#include "opengate/topics.h"
#include "probe_client.h"
#include "tcp_proxy.h"

namespace {

using namespace opengate;
using namespace opengate::testing;

struct Adapter {
  const char* name;
  HarnessFactory factory;
};

class MqttAdapter : public ::testing::TestWithParam<Adapter> {
 protected:
  void SetUp() override {
    area_ = unique_area();
    root_ = area_topic_root(area_);
  }

  std::unique_ptr<MqttNode> node(const std::string& node_id, std::uint16_t port,
                                 std::vector<MqttSubscription> subscriptions = {}) {
    return std::make_unique<MqttNode>(GetParam().factory, test_options(area_, node_id),
                                      test_config(area_, node_id, port, std::move(subscriptions)));
  }

  std::unique_ptr<ProbeClient> probe(const std::string& name) {
    TestBroker& broker = shared_broker();
    auto client = std::make_unique<ProbeClient>(area_ + "-" + name, broker.port(),
                                                broker.username(), broker.password());
    EXPECT_EQ(client->connect(), 0);
    return client;
  }

  static bool active(MqttClient& client) { return client.status().subscriptions_active; }

  std::string area_;
  std::string root_;
};

TEST_P(MqttAdapter, ConnectsSubscribesAndKeepsItsRetainedStatus) {
  TcpProxy proxy(shared_broker().port());
  auto watcher = probe("watcher");
  const std::string status = status_topic(area_, "node-1");
  ASSERT_TRUE(watcher->subscribe(status));

  auto n = node("node-1", proxy.port(), {MqttSubscription{root_ + "/in", 1}});
  ASSERT_TRUE(pump_until(*n->client, [&] { return active(*n->client); }));
  EXPECT_EQ(n->client->status().generation, 1u);
  ASSERT_TRUE(watcher->wait_for_messages(1));
  EXPECT_EQ(watcher->messages()[0].payload, "online");

  // Retained: a client that subscribes later still learns the status.
  auto late = probe("late");
  ASSERT_TRUE(late->subscribe(status));
  ASSERT_TRUE(late->wait_for_messages(1));
  EXPECT_EQ(late->messages()[0].payload, "online");
  EXPECT_TRUE(late->messages()[0].retain);

  // An abrupt loss makes the broker publish the will.
  proxy.set_refuse_connections(true);
  proxy.drop_connections();
  ASSERT_TRUE(watcher->wait_for_messages(2));
  EXPECT_EQ(watcher->messages()[1].payload, "offline");
  ASSERT_TRUE(pump_until(*n->client, [&] { return !n->client->status().connected; }));

  // Back again: fresh `online`, new generation.
  proxy.set_refuse_connections(false);
  ASSERT_TRUE(pump_until(*n->client, [&] { return active(*n->client); }));
  EXPECT_EQ(n->client->status().generation, 2u);
  EXPECT_EQ(n->client->status().losses, 1u);
  ASSERT_TRUE(watcher->wait_for_messages(3));
  EXPECT_EQ(watcher->messages()[2].payload, "online");

  // An orderly stop publishes retained `offline` itself.
  n->client->stop();
  ASSERT_TRUE(watcher->wait_for_messages(4));
  EXPECT_EQ(watcher->messages()[3].payload, "offline");
}

TEST_P(MqttAdapter, WrongPasswordAndAnonymousLoginAreRefused) {
  for (const bool anonymous : {false, true}) {
    MqttConnectOptions options = test_options(area_, anonymous ? "anon" : "wrong");
    if (anonymous) {
      options.username.clear();
      options.password.clear();
    } else {
      options.password += "-wrong";
    }
    MqttNode n(GetParam().factory, options,
               test_config(area_, "x", shared_broker().port(), {}));
    // The refusal must be reported as such. The broker closes the socket right
    // after its CONNACK, and a single attempt can end as a plain network
    // failure if the client sees the closure first (seen once on macOS with
    // Mosquitto 2.1.4), so wait for an attempt that reports the reason.
    ASSERT_TRUE(pump_until(*n.client, [&] {
      return n.client->counters().failed_attempts >= 2 &&
             n.client->status().last_failure == MqttFailure::NotAuthorized;
    })) << "the login refusal was never reported";
    const MqttStatus status = n.client->status();
    EXPECT_FALSE(status.connected);
    EXPECT_EQ(status.generation, 0u) << "never connected";
    EXPECT_EQ(n.client->publish(root_ + "/x", "{}", 1, false), PublishResult::NotConnected);
  }
}

TEST_P(MqttAdapter, DeliversQos1WithTheRetainFlag) {
  auto feeder = probe("feeder");
  ASSERT_TRUE(feeder->publish(root_ + "/state", R"({"state":"idle"})", 1, /*retain=*/true));

  auto n = node("node-1", shared_broker().port(),
                {MqttSubscription{root_ + "/state", 1}, MqttSubscription{root_ + "/cmd/+", 1}});
  MqttMessage message;
  ASSERT_TRUE(pump_until(*n->client, [&] { return n->client->receive(message); }));
  EXPECT_EQ(message.topic, root_ + "/state");
  EXPECT_EQ(message.payload, R"({"state":"idle"})");
  EXPECT_EQ(message.qos, 1);
  EXPECT_TRUE(message.retain) << "a retained delivery is marked as such";
  EXPECT_EQ(message.generation, 1u);
  EXPECT_TRUE(n->client->is_current(message));

  ASSERT_TRUE(pump_until(*n->client, [&] { return active(*n->client); }));
  ASSERT_TRUE(feeder->publish(root_ + "/cmd/open", R"({"cmd_id":"c-1"})", 1, false));
  ASSERT_TRUE(pump_until(*n->client, [&] { return n->client->receive(message); }));
  EXPECT_EQ(message.topic, root_ + "/cmd/open");
  EXPECT_EQ(message.qos, 1);
  EXPECT_FALSE(message.retain) << "a live message is not";
}

TEST_P(MqttAdapter, PublishFailsWhileDisconnected) {
  TcpProxy proxy(shared_broker().port());
  proxy.set_refuse_connections(true);
  auto watcher = probe("watcher");
  ASSERT_TRUE(watcher->subscribe(root_ + "/out"));

  auto n = node("node-1", proxy.port());
  pump_for(*n->client, 200);
  EXPECT_EQ(n->client->publish(root_ + "/out", "before", 1, false), PublishResult::NotConnected);

  proxy.set_refuse_connections(false);
  ASSERT_TRUE(pump_until(*n->client, [&] { return active(*n->client); }));
  EXPECT_EQ(n->client->publish(root_ + "/out", "during", 1, false), PublishResult::Accepted);
  ASSERT_TRUE(watcher->wait_for_messages(1));

  proxy.set_refuse_connections(true);
  proxy.drop_connections();
  ASSERT_TRUE(pump_until(*n->client, [&] { return !n->client->status().connected; }));
  EXPECT_EQ(n->client->publish(root_ + "/out", "after", 1, false), PublishResult::NotConnected);

  proxy.set_refuse_connections(false);
  ASSERT_TRUE(pump_until(*n->client, [&] { return active(*n->client); }));
  pump_for(*n->client, 300);
  // Nothing was queued for later: only the publish made while connected.
  ASSERT_EQ(watcher->messages().size(), 1u);
  EXPECT_EQ(watcher->messages()[0].payload, "during");
}

// The central no-replay rule: a QoS 1 publication that was not acknowledged
// when the connection died is never transmitted on the next connection.
TEST_P(MqttAdapter, UnacknowledgedPublicationIsNotSentAfterReconnect) {
  TcpProxy proxy(shared_broker().port());
  auto watcher = probe("watcher");
  ASSERT_TRUE(watcher->subscribe(root_ + "/out"));

  auto n = node("node-1", proxy.port(), {MqttSubscription{root_ + "/in", 1}});
  ASSERT_TRUE(pump_until(*n->client, [&] { return active(*n->client); }));

  // The broker stops hearing the client, so no PUBACK can come.
  proxy.set_swallow_client_bytes(true);
  ASSERT_EQ(n->client->publish(root_ + "/out", R"({"cmd_id":"lost"})", 1, false),
            PublishResult::Accepted);
  pump_for(*n->client, 200);
  ASSERT_TRUE(watcher->messages().empty());

  // Disconnect before PUBACK, then let the client reconnect.
  proxy.drop_connections();
  proxy.set_swallow_client_bytes(false);
  ASSERT_TRUE(pump_until(*n->client, [&] {
    const MqttStatus status = n->client->status();
    return status.generation == 2 && status.subscriptions_active;
  }));
  EXPECT_EQ(n->client->status().losses, 1u);

  // Fresh traffic works on the new connection...
  ASSERT_EQ(n->client->publish(root_ + "/out", R"({"cmd_id":"fresh"})", 1, false),
            PublishResult::Accepted);
  ASSERT_TRUE(watcher->wait_for_messages(1));
  // ...and the old publication never arrives, however long we wait.
  pump_for(*n->client, 1500);
  ASSERT_EQ(watcher->messages().size(), 1u);
  EXPECT_EQ(watcher->messages()[0].payload, R"({"cmd_id":"fresh"})");
}

TEST_P(MqttAdapter, QueuedDeliveriesOfTheOldConnectionAreDiscarded) {
  TcpProxy proxy(shared_broker().port());
  auto feeder = probe("feeder");
  auto n = node("node-1", proxy.port(), {MqttSubscription{root_ + "/in", 1}});
  ASSERT_TRUE(pump_until(*n->client, [&] { return active(*n->client); }));

  for (int i = 0; i < 5; ++i) {
    ASSERT_TRUE(feeder->publish(root_ + "/in", "old-" + std::to_string(i), 1, false));
  }
  // Delivered to the adapter, but the main loop has not taken them yet.
  ASSERT_TRUE(pump_until(*n->client, [&] { return n->client->counters().received == 5; }));

  proxy.drop_connections();
  ASSERT_TRUE(pump_until(*n->client, [&] {
    const MqttStatus status = n->client->status();
    return status.generation == 2 && status.subscriptions_active;
  }));
  MqttMessage message;
  EXPECT_FALSE(n->client->receive(message)) << "old deliveries are gone";
  EXPECT_EQ(n->client->counters().discarded_on_disconnect, 5u);

  // The restored subscription delivers new traffic.
  ASSERT_TRUE(feeder->publish(root_ + "/in", "new", 1, false));
  ASSERT_TRUE(pump_until(*n->client, [&] { return n->client->receive(message); }));
  EXPECT_EQ(message.payload, "new");
  EXPECT_EQ(message.generation, 2u);
}

TEST_P(MqttAdapter, FullQueueDoesNotHideAConnectionLoss) {
  TcpProxy proxy(shared_broker().port());
  auto feeder = probe("feeder");
  ManagedMqttConfig config = test_config(area_, "node-1", proxy.port(),
                                         {MqttSubscription{root_ + "/in", 1}});
  config.inbound_queue_capacity = 2;
  MqttNode n(GetParam().factory, test_options(area_, "node-1"), config);
  ASSERT_TRUE(pump_until(*n.client, [&] { return active(*n.client); }));

  for (int i = 0; i < 10; ++i) {
    ASSERT_TRUE(feeder->publish(root_ + "/in", "flood-" + std::to_string(i), 1, false));
  }
  ASSERT_TRUE(pump_until(*n.client, [&] {
    const MqttCounters counters = n.client->counters();
    return counters.received == 2 && counters.dropped_queue_full == 8;
  }));

  // The queue is full and stays full; the state change is still seen.
  proxy.set_refuse_connections(true);
  proxy.drop_connections();
  ASSERT_TRUE(wait_until([&] { return n.client->status().losses == 1; }))
      << "the loss is recorded without the main loop draining or even polling";
  EXPECT_FALSE(n.client->status().connected);
  MqttMessage message;
  EXPECT_FALSE(n.client->receive(message));

  proxy.set_refuse_connections(false);
  ASSERT_TRUE(pump_until(*n.client, [&] { return active(*n.client); }));
  EXPECT_FALSE(n.client->receive(message)) << "nothing from the first generation is eligible";
  ASSERT_TRUE(feeder->publish(root_ + "/in", "after", 1, false));
  ASSERT_TRUE(pump_until(*n.client, [&] { return n.client->receive(message); }));
  EXPECT_EQ(message.payload, "after");
  EXPECT_EQ(message.generation, 2u);
}

TEST_P(MqttAdapter, WalksToTheNextBrokerCandidate) {
  ManagedMqttConfig config = test_config(area_, "node-1", shared_broker().port(), {});
  // The first candidate is a port nobody listens on.
  config.brokers.insert(config.brokers.begin(), BrokerEndpoint{"127.0.0.1", pick_free_port()});
  MqttNode n(GetParam().factory, test_options(area_, "node-1"), config);
  ASSERT_TRUE(pump_until(*n.client, [&] { return active(*n.client); }));
  EXPECT_EQ(n.client->broker_index(), 1u);
  EXPECT_GE(n.client->counters().failed_attempts, 1u);
  EXPECT_EQ(n.client->status().losses, 0u);
}

// Where `localhost` is ::1 as well, as on Raspberry Pi OS, this also shows that
// the adapter takes the IPv4 address: the broker listens on no other.
TEST_P(MqttAdapter, FindsTheBrokerByName) {
  ManagedMqttConfig config = test_config(area_, "node-1", shared_broker().port(), {});
  config.brokers = {BrokerEndpoint{"localhost", shared_broker().port()}};
  MqttNode n(GetParam().factory, test_options(area_, "node-1"), config);
  ASSERT_TRUE(pump_until(*n.client, [&] { return active(*n.client); }));
  EXPECT_EQ(n.client->counters().failed_attempts, 0u);
}

TEST_P(MqttAdapter, StartsBeforeTheBrokerAndSurvivesABrokerRestart) {
  TestBroker& broker = shared_broker();
  broker.stop();
  auto n = node("node-1", broker.port(), {MqttSubscription{root_ + "/in", 1}});
  pump_for(*n->client, 400);
  EXPECT_FALSE(n->client->status().connected);
  EXPECT_GE(n->client->counters().failed_attempts, 1u);

  broker.start();
  ASSERT_TRUE(pump_until(*n->client, [&] { return active(*n->client); }));
  EXPECT_EQ(n->client->status().generation, 1u);

  broker.stop();
  ASSERT_TRUE(pump_until(*n->client, [&] { return !n->client->status().connected; }));
  broker.start();
  ASSERT_TRUE(pump_until(*n->client, [&] { return active(*n->client); }));
  EXPECT_EQ(n->client->status().generation, 2u);

  auto feeder = probe("feeder");
  ASSERT_TRUE(feeder->publish(root_ + "/in", "after restart", 1, false));
  MqttMessage message;
  ASSERT_TRUE(pump_until(*n->client, [&] { return n->client->receive(message); }));
  EXPECT_EQ(message.payload, "after restart");
}

TEST_P(MqttAdapter, CarriesTheLargestInventoryAndRefusesAnOversizePacket) {
  std::ifstream in(std::string(OPENGATE_FIXTURE_DIR) +
                       "/messages/inventory/well-formed/maximum-size.json",
                   std::ios::binary);
  std::ostringstream buffer;
  buffer << in.rdbuf();
  const std::string inventory = buffer.str();
  ASSERT_EQ(inventory.size(), 3479u);

  // Maximum-length names: 64-character area and validator id.
  const std::string area(64, 'a');
  const std::string validator = std::string(60, 'v') + "-" + GetParam().name[0] + "-1";
  ASSERT_EQ(validator.size(), 64u);
  const std::string topic = area_topic_root(area) + "/auth/codes/inventory/" + validator;

  MqttNode n(GetParam().factory, test_options(area_, "node-1"),
             test_config(area_, "node-1", shared_broker().port(), {MqttSubscription{topic, 1}}));
  ASSERT_TRUE(pump_until(*n.client, [&] { return active(*n.client); }));

  // Published and received through the adapter, byte for byte. espMqttClient
  // delivers a payload of this size in several chunks.
  ASSERT_EQ(n.client->publish(topic, inventory, 1, false), PublishResult::Accepted);
  MqttMessage message;
  ASSERT_TRUE(pump_until(*n.client, [&] { return n.client->receive(message); }));
  EXPECT_EQ(message.topic, topic);
  EXPECT_EQ(message.payload, inventory);

  // A packet over the broker's limit is refused locally, so the connection
  // is not lost.
  EXPECT_EQ(n.client->publish(topic, std::string(4096, 'x'), 1, false), PublishResult::TooLarge);
  pump_for(*n.client, 300);
  EXPECT_TRUE(n.client->status().connected);
  EXPECT_EQ(n.client->status().losses, 0u);
}

TEST_P(MqttAdapter, RejectsIncomingPayloadsOverItsLimit) {
  auto feeder = probe("feeder");
  ManagedMqttConfig config = test_config(area_, "node-1", shared_broker().port(),
                                         {MqttSubscription{root_ + "/in", 1}});
  config.max_inbound_payload = 1024;  // the ESP32 roles' bound
  MqttNode n(GetParam().factory, test_options(area_, "node-1"), config);
  ASSERT_TRUE(pump_until(*n.client, [&] { return active(*n.client); }));

  ASSERT_TRUE(feeder->publish(root_ + "/in", std::string(3000, 'x'), 1, false));
  ASSERT_TRUE(feeder->publish(root_ + "/in", std::string(1024, 'y'), 1, false));
  MqttMessage message;
  ASSERT_TRUE(pump_until(*n.client, [&] { return n.client->receive(message); }));
  EXPECT_EQ(message.payload, std::string(1024, 'y')) << "the oversize one was not delivered";
  EXPECT_EQ(n.client->counters().rejected_oversize, 1u);
  EXPECT_FALSE(n.client->receive(message));
}

std::string adapter_name(const ::testing::TestParamInfo<Adapter>& info) {
  return info.param.name;
}

// A loopback listener whose accept queue is full: the kernel leaves the TCP
// handshake of the next client pending until accept_connect_packet() makes
// room, as over a slow network.
class StalledListener {
 public:
  StalledListener() {
    listener_ = ::socket(AF_INET, SOCK_STREAM, 0);
    address_.sin_family = AF_INET;
    address_.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t length = sizeof address_;
    if (::bind(listener_, reinterpret_cast<sockaddr*>(&address_), sizeof address_) != 0 ||
        ::getsockname(listener_, reinterpret_cast<sockaddr*>(&address_), &length) != 0 ||
        ::listen(listener_, 1) != 0) {
      return;
    }
    ::fcntl(listener_, F_SETFL, O_NONBLOCK);
    for (int i = 0; i < 64 && !stalled_; ++i) {
      const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
      fillers_.push_back(fd);
      ::fcntl(fd, F_SETFL, O_NONBLOCK);
      if (::connect(fd, reinterpret_cast<sockaddr*>(&address_), sizeof address_) != 0) {
        pollfd ready{fd, POLLOUT, 0};
        stalled_ = errno == EINPROGRESS && ::poll(&ready, 1, 200) == 0;
      }
    }
  }
  ~StalledListener() {
    for (const int fd : fillers_) {
      ::close(fd);
    }
    for (const int fd : accepted_) {
      ::close(fd);
    }
    ::close(listener_);
  }
  StalledListener(const StalledListener&) = delete;
  StalledListener& operator=(const StalledListener&) = delete;

  bool stalled() const { return stalled_; }
  std::uint16_t port() const { return ntohs(address_.sin_port); }

  // Accepts whatever is waiting. True once a client has sent an MQTT CONNECT.
  bool accept_connect_packet() {
    for (int fd = ::accept(listener_, nullptr, nullptr); fd >= 0;
         fd = ::accept(listener_, nullptr, nullptr)) {
      ::fcntl(fd, F_SETFL, O_NONBLOCK);
      accepted_.push_back(fd);
    }
    for (const int fd : accepted_) {
      unsigned char first = 0;
      if (::recv(fd, &first, 1, 0) == 1 && first == 0x10) {
        return true;
      }
    }
    return false;
  }

 private:
  int listener_ = -1;
  sockaddr_in address_{};
  bool stalled_ = false;
  std::vector<int> fillers_;
  std::vector<int> accepted_;
};

// libmosquitto must not touch the socket before the TCP handshake is done:
// macOS answers a send on a connecting socket with ENOTCONN, which it takes
// for the end of the connection (Linux answers EAGAIN).
TEST(MosquittoTransport, WaitsForASlowTcpHandshake) {
  StalledListener listener;
  ASSERT_TRUE(listener.stalled());
  ManagedMqttConfig config = test_config("slow", "node-1", listener.port(), {});
  config.connect_timeout_ms = 10000;
  MqttConnectOptions options;
  options.client_id = "slow-node-1";
  MqttNode node(make_mosquitto_harness, options, std::move(config));

  pump_for(*node.client, 500);
  EXPECT_EQ(node.client->counters().failed_attempts, 0u) << "the attempt is still in progress";
  EXPECT_TRUE(pump_until(*node.client, [&] { return listener.accept_connect_packet(); }));
  EXPECT_EQ(node.client->counters().failed_attempts, 0u) << "the first attempt got through";
}

INSTANTIATE_TEST_SUITE_P(Native, MqttAdapter,
                         ::testing::Values(Adapter{"libmosquitto", &make_mosquitto_harness}),
                         adapter_name);
#if OPENGATE_HAVE_ESPMQTTCLIENT
TEST(EspMqttTransport, SaysWhenANameIsNotFoundAndGoesOnToTheNextBroker) {
  const std::string area = unique_area();
  ManagedMqttConfig config = test_config(area, "node-1", shared_broker().port(), {});
  // No DNS server is asked: a label cannot have more than 63 characters.
  config.brokers = {BrokerEndpoint{std::string(64, 'x') + ".local", shared_broker().port()},
                    BrokerEndpoint{"127.0.0.1", pick_free_port()},
                    BrokerEndpoint{"127.0.0.1", shared_broker().port()}};
  MqttNode n(make_esp_mqtt_harness, test_options(area, "node-1"), config);
  ASSERT_TRUE(pump_until(*n.client, [&] { return n.client->counters().failed_attempts == 1; }));
  EXPECT_EQ(n.client->status().last_failure, MqttFailure::NameNotFound);
  ASSERT_TRUE(pump_until(*n.client, [&] { return n.client->counters().failed_attempts == 2; }));
  EXPECT_EQ(n.client->status().last_failure, MqttFailure::Network) << "not for the next one";
  ASSERT_TRUE(pump_until(*n.client, [&] { return n.client->status().subscriptions_active; }));
  EXPECT_EQ(n.client->broker_index(), 2u);
}

INSTANTIATE_TEST_SUITE_P(Arduino, MqttAdapter,
                         ::testing::Values(Adapter{"espMqttClient", &make_esp_mqtt_harness}),
                         adapter_name);
#endif

}  // namespace

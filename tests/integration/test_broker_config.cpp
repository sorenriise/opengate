// The broker configuration itself (REQ-MQTT-BROKER §7), checked with a plain
// libmosquitto client against the isolated test broker.
#include <fstream>
#include <sstream>
#include <string>

#include <gtest/gtest.h>

#include "integration.h"
#include "probe_client.h"

namespace {

using namespace opengate::testing;

std::string fixture(const std::string& relative) {
  std::ifstream in(std::string(OPENGATE_FIXTURE_DIR) + "/" + relative, std::ios::binary);
  std::ostringstream out;
  out << in.rdbuf();
  return out.str();
}

TEST(Broker, TestBrokerIsLoopbackOnlyWithProductionSettings) {
  TestBroker& broker = shared_broker();
  const std::string conf = read_text_file(broker.directory() + "/broker/mosquitto.conf");
  ASSERT_FALSE(conf.empty());
  const std::string listener = "listener " + std::to_string(broker.port()) + " 127.0.0.1\n";
  EXPECT_NE(conf.find(listener), std::string::npos) << conf;
  const std::size_t first = conf.find("\nlistener ");
  ASSERT_NE(first, std::string::npos);
  EXPECT_EQ(conf.find("\nlistener ", first + 1), std::string::npos) << "exactly one listener";
  for (const std::string& line : read_lines(broker.directory() + "/broker/mosquitto.conf")) {
    if (!line.empty() && line[0] != '#') {
      EXPECT_EQ(line.find("192.168."), std::string::npos) << "no LAN address: " << line;
    }
  }
  for (const char* setting :
       {"\nallow_anonymous false\n", "\npersistence true\n", "\nmax_packet_size 4096\n",
        "\nretain_available true\n", "\nautosave_interval 60\n", "\npassword_file ",
        "\nper_listener_settings false\n"}) {
    EXPECT_NE(conf.find(setting), std::string::npos) << setting;
  }
  EXPECT_EQ(conf.find("acl_file"), std::string::npos);
  // The password is generated per broker and stored hashed.
  EXPECT_GE(broker.password().size(), 24u);
  const std::string passwd = read_text_file(broker.directory() + "/broker/passwd");
  EXPECT_EQ(passwd.rfind("opengate:$", 0), 0u);
  EXPECT_EQ(passwd.find(broker.password()), std::string::npos);
}

TEST(Broker, RefusesAnonymousAndWrongPasswordAcceptsTheSharedLogin) {
  TestBroker& broker = shared_broker();
  ProbeClient anonymous("probe-anonymous", broker.port(), "", "");
  EXPECT_EQ(anonymous.connect(), 5) << "CONNACK 5: not authorized";

  ProbeClient wrong_password("probe-wrong-password", broker.port(), broker.username(),
                             broker.password() + "x");
  EXPECT_EQ(wrong_password.connect(), 5);

  ProbeClient wrong_user("probe-wrong-user", broker.port(), "someone-else", broker.password());
  EXPECT_EQ(wrong_user.connect(), 5);

  ProbeClient right("probe-right", broker.port(), broker.username(), broker.password());
  EXPECT_EQ(right.connect(), 0);
}

TEST(Broker, SharedLoginPublishesAndSubscribesOnTheV1Topics) {
  TestBroker& broker = shared_broker();
  const std::string root = "hoa/gate/" + unique_area();
  ProbeClient subscriber("probe-v1-sub", broker.port(), broker.username(), broker.password());
  ProbeClient publisher("probe-v1-pub", broker.port(), broker.username(), broker.password());
  ASSERT_EQ(subscriber.connect(), 0);
  ASSERT_EQ(publisher.connect(), 0);
  // No ACL: one login reaches every v1 topic.
  ASSERT_TRUE(subscriber.subscribe(root + "/#"));
  const char* topics[] = {"/keypad/event",          "/keypad/feedback", "/auth/codes/block",
                          "/auth/codes/inventory/v", "/actuator/cmd/open", "/actuator/result",
                          "/actuator/state",        "/audit/keycode",   "/log/keypad-main",
                          "/keypad-main/status"};
  for (const char* topic : topics) {
    ASSERT_TRUE(publisher.publish(root + topic, "{}", 1, false)) << topic;
  }
  ASSERT_TRUE(subscriber.wait_for_messages(std::size(topics)));
  for (const ProbeMessage& message : subscriber.messages()) {
    EXPECT_EQ(message.qos, 1) << "QoS 1 is granted and delivered";
    EXPECT_FALSE(message.retain);
  }
}

TEST(Broker, LargestInventoryFitsAndALargerPacketDisconnectsTheSender) {
  TestBroker& broker = shared_broker();
  const std::string inventory = fixture("messages/inventory/well-formed/maximum-size.json");
  ASSERT_EQ(inventory.size(), 3479u);
  // Maximum-length topic: 64-character area and validator id.
  const std::string topic = "hoa/gate/" + std::string(64, 'a') + "/auth/codes/inventory/" +
                            std::string(64, 'v');
  ASSERT_EQ(opengate::mqtt_publish_packet_size(topic.size(), inventory.size(), 1), 3645u);

  ProbeClient subscriber("probe-inv-sub", broker.port(), broker.username(), broker.password());
  ProbeClient publisher("probe-inv-pub", broker.port(), broker.username(), broker.password());
  ASSERT_EQ(subscriber.connect(), 0);
  ASSERT_EQ(publisher.connect(), 0);
  ASSERT_TRUE(subscriber.subscribe(topic));
  ASSERT_TRUE(publisher.publish(topic, inventory, 1, false)) << "accepted and acknowledged";
  ASSERT_TRUE(subscriber.wait_for_messages(1));
  EXPECT_EQ(subscriber.messages()[0].payload, inventory);

  // OpenGate's limit counts the whole packet: 4096 bytes is accepted.
  const std::string small_topic = "hoa/gate/x/limit";  // 16 bytes
  const std::size_t at_limit = 4096 - (1 + 2 + 2 + small_topic.size() + 2);
  ASSERT_EQ(opengate::mqtt_publish_packet_size(small_topic.size(), at_limit, 1), 4096u);
  EXPECT_TRUE(publisher.publish(small_topic, std::string(at_limit, 'x'), 1, false));
  // Mosquitto 2.0 applies max_packet_size to "remaining length + 1", so it
  // tolerates the two extra length bytes of a packet this size (4098 bytes
  // on the wire). Three bytes over OpenGate's limit is refused by any reading.
  EXPECT_FALSE(publisher.publish(small_topic, std::string(at_limit + 3, 'x'), 1, false, 1500))
      << "no PUBACK for a 4099-byte packet";
  EXPECT_TRUE(publisher.wait_for_disconnect()) << "the broker disconnects the sender";
}

TEST(Broker, RetainedStatusAndInventorySurviveABrokerRestart) {
  TestBroker& broker = shared_broker();
  const std::string root = "hoa/gate/" + unique_area();
  const std::string inventory = fixture("messages/inventory/well-formed/block0-installed.json");
  {
    ProbeClient publisher("probe-retain-pub", broker.port(), broker.username(),
                          broker.password());
    ASSERT_EQ(publisher.connect(), 0);
    ASSERT_TRUE(publisher.publish(root + "/validator-main/status", "online", 1, true));
    ASSERT_TRUE(publisher.publish(root + "/auth/codes/inventory/validator-main", inventory, 1,
                                  true));
    // Not retained: must not come back.
    ASSERT_TRUE(publisher.publish(root + "/actuator/cmd/open", "{\"cmd_id\":\"c\"}", 1, false));
  }
  broker.stop();
  broker.start();

  ProbeClient subscriber("probe-retain-sub", broker.port(), broker.username(), broker.password());
  ASSERT_EQ(subscriber.connect(), 0);
  ASSERT_TRUE(subscriber.subscribe(root + "/#"));
  ASSERT_TRUE(subscriber.wait_for_messages(2));
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  ASSERT_EQ(subscriber.messages().size(), 2u) << "only the two retained messages";
  const auto status = subscriber.messages_on(root + "/validator-main/status");
  ASSERT_EQ(status.size(), 1u);
  EXPECT_EQ(status[0].payload, "online");
  EXPECT_TRUE(status[0].retain);
  const auto stored = subscriber.messages_on(root + "/auth/codes/inventory/validator-main");
  ASSERT_EQ(stored.size(), 1u);
  EXPECT_EQ(stored[0].payload, inventory);
}

}  // namespace

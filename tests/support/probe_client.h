// A plain libmosquitto client that tests use to observe and feed the broker,
// independent of the adapters under test.
#ifndef OPENGATE_TESTS_PROBE_CLIENT_H
#define OPENGATE_TESTS_PROBE_CLIENT_H

#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

struct mosquitto;
struct mosquitto_message;

namespace opengate::testing {

struct ProbeMessage {
  std::string topic;
  std::string payload;
  int qos = 0;
  bool retain = false;
};

class ProbeClient {
 public:
  // Pass an empty username for an anonymous connection.
  ProbeClient(std::string client_id, std::uint16_t port, std::string username,
              std::string password);
  ~ProbeClient();
  ProbeClient(const ProbeClient&) = delete;
  ProbeClient& operator=(const ProbeClient&) = delete;

  // Connects and waits for the broker's answer: the CONNACK return code
  // (0 accepted, 5 not authorized), or nullopt if there was none in time.
  std::optional<int> connect(int timeout_ms = 5000);
  // Subscribes and waits for the SUBACK. False if refused or timed out.
  bool subscribe(const std::string& filter, int qos = 1, int timeout_ms = 5000);
  // Publishes; for QoS 1 waits for the PUBACK. False if not acknowledged.
  bool publish(const std::string& topic, const std::string& payload, int qos = 1,
               bool retain = false, int timeout_ms = 5000);

  // Waits until at least `count` messages have arrived.
  bool wait_for_messages(std::size_t count, int timeout_ms = 5000);
  std::vector<ProbeMessage> messages();
  // Messages on one topic, in arrival order.
  std::vector<ProbeMessage> messages_on(const std::string& topic);
  void clear_messages();
  // True once the broker has closed the connection.
  bool wait_for_disconnect(int timeout_ms = 5000);

 private:
  static void on_connect(struct mosquitto*, void* self, int code);
  static void on_disconnect(struct mosquitto*, void* self, int code);
  static void on_subscribe(struct mosquitto*, void* self, int id, int count, const int* granted);
  static void on_publish(struct mosquitto*, void* self, int id);
  static void on_message(struct mosquitto*, void* self, const struct mosquitto_message* message);

  std::uint16_t port_;
  struct mosquitto* client_ = nullptr;
  // Ours, because libmosquitto does not join its own thread once that has ended
  // by itself (see MosquittoTransport).
  std::thread loop_;
  std::mutex mutex_;
  std::condition_variable changed_;
  std::optional<int> connack_;
  bool disconnected_ = false;
  std::vector<int> acked_publishes_;
  std::vector<std::pair<int, int>> subacks_;  // packet id, granted
  std::vector<ProbeMessage> messages_;
};

}  // namespace opengate::testing

#endif  // OPENGATE_TESTS_PROBE_CLIENT_H

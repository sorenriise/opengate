// Shared pieces of the broker integration tests.
#ifndef OPENGATE_TESTS_INTEGRATION_H
#define OPENGATE_TESTS_INTEGRATION_H

#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <thread>

#include "opengate/mqtt_client.h"
#include "opengate/posix/clocks.h"
#include "test_broker.h"

namespace opengate::testing {

// The one isolated broker of this test program, started on first use and
// stopped at exit.
TestBroker& shared_broker();

// A fresh area name, so tests never see each other's retained messages.
std::string unique_area();

// A real MQTT library behind MqttTransport, plus whatever drives it.
class TransportHarness {
 public:
  virtual ~TransportHarness() = default;
  virtual MqttTransport& transport() = 0;
};

// Creates the harness for one of the two adapters under test.
using HarnessFactory = std::unique_ptr<TransportHarness> (*)(const MqttConnectOptions&);

std::unique_ptr<TransportHarness> make_mosquitto_harness(const MqttConnectOptions& options);
#if OPENGATE_HAVE_ESPMQTTCLIENT
std::unique_ptr<TransportHarness> make_esp_mqtt_harness(const MqttConnectOptions& options);
#endif

// One node's MQTT side: transport, clock and the common client.
struct MqttNode {
  MqttNode(HarnessFactory factory, const MqttConnectOptions& options, ManagedMqttConfig config)
      : harness(factory(options)),
        client(std::make_unique<ManagedMqttClient>(harness->transport(), clock,
                                                   std::move(config))) {}
  // The client goes first: it detaches from the transport.
  ~MqttNode() { client.reset(); }

  std::unique_ptr<TransportHarness> harness;
  posix::SteadyClock clock;
  std::unique_ptr<ManagedMqttClient> client;
};

// Polls `client` until `done` returns true. False on timeout.
inline bool pump_until(MqttClient& client, const std::function<bool()>& done,
                       int timeout_ms = 8000) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  while (true) {
    client.poll();
    if (done()) {
      return true;
    }
    if (std::chrono::steady_clock::now() >= deadline) {
      return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
}

inline void pump_for(MqttClient& client, int duration_ms) {
  pump_until(client, [] { return false; }, duration_ms);
}

inline bool wait_until(const std::function<bool()>& done, int timeout_ms = 8000) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  while (!done()) {
    if (std::chrono::steady_clock::now() >= deadline) {
      return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return true;
}

// Connection options with the test broker's login and a retained `offline`
// will on the node's status topic.
MqttConnectOptions test_options(const std::string& area, const std::string& node_id);

// Fast timings for tests against a loopback broker.
ManagedMqttConfig test_config(const std::string& area, const std::string& node_id,
                              std::uint16_t port, std::vector<MqttSubscription> subscriptions);

}  // namespace opengate::testing

#endif  // OPENGATE_TESTS_INTEGRATION_H

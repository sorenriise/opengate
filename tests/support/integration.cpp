#include "integration.h"

#include <atomic>

#include "opengate/posix/mosquitto_transport.h"
#include "opengate/topics.h"

#if OPENGATE_HAVE_ESPMQTTCLIENT
#include <espMqttClient.h>

#include "opengate/arduino/esp_mqtt_transport.h"
#endif

namespace opengate::testing {
namespace {

class MosquittoHarness final : public TransportHarness {
 public:
  explicit MosquittoHarness(const MqttConnectOptions& options) : transport_(options) {}
  MqttTransport& transport() override { return transport_; }

 private:
  posix::MosquittoTransport transport_;
};

#if OPENGATE_HAVE_ESPMQTTCLIENT
// On the ESP32 the library runs its own FreeRTOS task. Here a thread plays
// that task, so the callbacks arrive on another thread exactly as on target.
class EspMqttHarness final : public TransportHarness {
 public:
  explicit EspMqttHarness(const MqttConnectOptions& options)
      : transport_(std::make_unique<arduino::EspMqttTransport>(client_, options,
                                                               /*drive_loop=*/false)),
        task_([this] {
          while (!stop_.load()) {
            client_.loop();
            std::this_thread::sleep_for(std::chrono::microseconds(200));
          }
        }) {}

  ~EspMqttHarness() override {
    // The library's callbacks point into the transport, so the task stops
    // before the transport goes away.
    transport_->set_sink(nullptr);
    client_.disconnect(true);
    for (int i = 0; i < 200 && !client_.disconnected(); ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    stop_.store(true);
    task_.join();
    transport_.reset();
  }

  MqttTransport& transport() override { return *transport_; }

 private:
  espMqttClient client_;
  std::unique_ptr<arduino::EspMqttTransport> transport_;
  std::atomic<bool> stop_{false};
  std::thread task_;
};
#endif

}  // namespace

TestBroker& shared_broker() {
  static TestBroker broker;
  return broker;
}

std::string unique_area() {
  static std::atomic<int> counter{0};
  return "area" + std::to_string(++counter);
}

std::unique_ptr<TransportHarness> make_mosquitto_harness(const MqttConnectOptions& options) {
  return std::make_unique<MosquittoHarness>(options);
}

#if OPENGATE_HAVE_ESPMQTTCLIENT
std::unique_ptr<TransportHarness> make_esp_mqtt_harness(const MqttConnectOptions& options) {
  return std::make_unique<EspMqttHarness>(options);
}
#endif

MqttConnectOptions test_options(const std::string& area, const std::string& node_id) {
  MqttConnectOptions options;
  options.client_id = area + "-" + node_id;
  options.username = shared_broker().username();
  options.password = shared_broker().password();
  // Short keepalive: espMqttClient's Linux port does not notice a closed
  // socket (it ignores a zero-length read), so there a lost connection is
  // only detected by the keepalive, after twice this period. On the ESP32 the
  // TCP client reports the closure itself.
  options.keepalive_s = 1;
  options.will_topic = status_topic(area, node_id);
  options.will_payload = kStatusOffline;
  return options;
}

ManagedMqttConfig test_config(const std::string& area, const std::string& node_id,
                              std::uint16_t port, std::vector<MqttSubscription> subscriptions) {
  ManagedMqttConfig config;
  config.brokers = {BrokerEndpoint{"127.0.0.1", port}};
  config.subscriptions = std::move(subscriptions);
  config.status_topic = status_topic(area, node_id);
  config.connect_timeout_ms = 3000;
  config.suback_timeout_ms = 3000;
  config.backoff_min_ms = 50;
  config.backoff_max_ms = 200;
  return config;
}

}  // namespace opengate::testing

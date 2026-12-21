// espMqttClient behind the portable MqttTransport interface: the Arduino MQTT
// adapter (IMPLEMENTATION-PLAN §2, "Arduino MQTT adapter").
//
// The session lifecycle itself (generations, bounded queue, chunk
// reassembly, subscription tracking, backoff over the broker candidates) is
// the portable ManagedMqttClient in opengate-core; this class only maps
// espMqttClient onto it. It also compiles on Linux, where the integration
// tests run it against a real Mosquitto broker.
//
// Required build flag: -D EMC_ALLOW_NOT_CONNECTED_PUBLISH=0, so that the
// library refuses a publish while disconnected instead of queueing it.
#ifndef OPENGATE_ARDUINO_ESP_MQTT_TRANSPORT_H
#define OPENGATE_ARDUINO_ESP_MQTT_TRANSPORT_H

#include <atomic>
#include <string>

#include <espMqttClient.h>

#include "opengate/mqtt.h"

#if EMC_ALLOW_NOT_CONNECTED_PUBLISH
#error "Build with -D EMC_ALLOW_NOT_CONNECTED_PUBLISH=0 (IMPLEMENTATION-PLAN §2)"
#endif

namespace opengate::arduino {

class EspMqttTransport final : public MqttTransport {
 public:
  // Use the synchronous `espMqttClient` class. `client` must outlive the
  // transport and must not be configured or used by anything else. The
  // library keeps callbacks and string pointers into the transport: destroy
  // the transport only once nothing calls client.loop() any more (firmware
  // keeps both for the life of the program).
  //
  // `drive_loop`: false when the library runs its own task (the ESP32
  // default) or another thread calls client.loop(); true to have this
  // transport call client.loop() from MqttClient::poll().
  EspMqttTransport(espMqttClient& client, MqttConnectOptions options, bool drive_loop);
  ~EspMqttTransport() override;

  EspMqttTransport(const EspMqttTransport&) = delete;
  EspMqttTransport& operator=(const EspMqttTransport&) = delete;

  void set_sink(MqttTransportSink* sink) override;
  bool begin_connect(const BrokerEndpoint& broker, std::uint32_t attempt) override;
  void abandon() override;
  std::uint16_t subscribe(const std::string& filter, std::uint8_t qos) override;
  bool publish(const std::string& topic, const std::string& payload, std::uint8_t qos,
               bool retain) override;
  void loop() override;

 private:
  espMqttClient& client_;
  // The library keeps pointers to the client id, login, will and host, so
  // these strings live as long as the transport and never change after the
  // constructor (the host only between connections).
  const MqttConnectOptions options_;
  std::string host_;
  const bool drive_loop_;
  // Read from the library's task in the callbacks.
  std::atomic<MqttTransportSink*> sink_{nullptr};
  std::atomic<std::uint32_t> attempt_{0};
};

}  // namespace opengate::arduino

#endif  // OPENGATE_ARDUINO_ESP_MQTT_TRANSPORT_H

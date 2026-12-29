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
#include <cstdint>
#include <string>

#include <espMqttClient.h>

#include "opengate/mqtt.h"

#if EMC_ALLOW_NOT_CONNECTED_PUBLISH
#error "Build with -D EMC_ALLOW_NOT_CONNECTED_PUBLISH=0 (IMPLEMENTATION-PLAN §2)"
#endif

namespace opengate::arduino {

// The library's synchronous client (as `espMqttClient`), but it looks up the
// broker's name itself. Unlike the framework's lookup, this one
//  - asks for an IPv4 address only, because the broker has no other;
//  - says when the name was not found. The framework goes on to connect to
//    0.0.0.0 then, which ends in a timeout.
// Names ending in .local are looked up by multicast (mDNS), others by DNS. The
// lookup runs on the library's task, before every connection, so the broker may
// get another address. It can take 7 seconds; the main loop does not wait.
class BrokerClient final : public MqttClientSetup<BrokerClient> {
 public:
  // On the ESP32 the library runs its own task, with espMqttClient's defaults.
  BrokerClient();

  // Whether the last connection attempt ended because nothing answered to the
  // name. For the library's callbacks.
  bool name_not_found() const { return connection_.name_not_found; }

 private:
#if defined(__linux__)
  using Tcp = espMqttClientInternals::ClientPosix;
#else
  using Tcp = espMqttClientInternals::ClientSync;
#endif
  struct Connection final : Tcp {
    using Tcp::connect;
    bool connect(const char* host, std::uint16_t port) override;
    bool name_not_found = false;
  };

  Connection connection_;
};

class EspMqttTransport final : public MqttTransport {
 public:
  // `client` must outlive the transport and must not be configured or used by
  // anything else. The library keeps callbacks and string pointers into the
  // transport: destroy the transport only once nothing calls client.loop() any
  // more (firmware keeps both for the life of the program).
  //
  // `drive_loop`: false when the library runs its own task (the ESP32
  // default) or another thread calls client.loop(); true to have this
  // transport call client.loop() from MqttClient::poll().
  EspMqttTransport(BrokerClient& client, MqttConnectOptions options, bool drive_loop);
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
  BrokerClient& client_;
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

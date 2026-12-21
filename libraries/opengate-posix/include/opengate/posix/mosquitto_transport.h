// libmosquitto behind the portable MqttTransport interface: the native MQTT
// adapter (IMPLEMENTATION-PLAN §2, "Native MQTT adapter").
//
// libmosquitto keeps unacknowledged QoS 1 publications and sends them again
// after a reconnect, whatever the clean-session flag says. To make that
// impossible, every connection attempt gets a new libmosquitto client with
// its own network thread, and abandon() destroys it together with its outbox;
// libmosquitto's own automatic reconnect is never used.
#ifndef OPENGATE_POSIX_MOSQUITTO_TRANSPORT_H
#define OPENGATE_POSIX_MOSQUITTO_TRANSPORT_H

#include <memory>

#include "opengate/mqtt.h"

namespace opengate::posix {

class MosquittoTransport final : public MqttTransport {
 public:
  explicit MosquittoTransport(MqttConnectOptions options);
  // Waits briefly for abandoned connections to close.
  ~MosquittoTransport() override;

  MosquittoTransport(const MosquittoTransport&) = delete;
  MosquittoTransport& operator=(const MosquittoTransport&) = delete;

  void set_sink(MqttTransportSink* sink) override;
  bool begin_connect(const BrokerEndpoint& broker, std::uint32_t attempt) override;
  // Never blocks: the old client is closed and destroyed on a helper thread.
  void abandon() override;
  std::uint16_t subscribe(const std::string& filter, std::uint8_t qos) override;
  bool publish(const std::string& topic, const std::string& payload, std::uint8_t qos,
               bool retain) override;

 private:
  struct Session;
  struct Reapers;

  MqttConnectOptions options_;
  MqttTransportSink* sink_ = nullptr;
  std::shared_ptr<Session> session_;
  std::shared_ptr<Reapers> reapers_;
};

}  // namespace opengate::posix

#endif  // OPENGATE_POSIX_MOSQUITTO_TRANSPORT_H

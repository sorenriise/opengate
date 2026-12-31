// Portable MQTT interface (IMPLEMENTATION-PLAN §2, "Common MQTT adapter
// session lifecycle").
//
// Roles talk to MqttClient. ManagedMqttClient (mqtt_client.h) implements it
// once for every platform on top of a small MqttTransport, which wraps the
// platform's MQTT library: libmosquitto on the Pi (opengate-posix) and
// espMqttClient on the ESP32 (opengate-arduino).
#ifndef OPENGATE_MQTT_H
#define OPENGATE_MQTT_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "opengate/config.h"

namespace opengate {

// The broker's max_packet_size (REQ-MQTT-BROKER §5). A larger packet makes
// the broker disconnect the sender, so publish() refuses it first.
inline constexpr std::size_t kMqttMaxPacketBytes = 4096;

// Size of the complete MQTT 3.1.1 PUBLISH packet for a topic and payload.
std::size_t mqtt_publish_packet_size(std::size_t topic_bytes, std::size_t payload_bytes,
                                     std::uint8_t qos);

struct MqttMessage {
  std::string topic;
  std::string payload;
  std::uint8_t qos = 0;
  bool retain = false;  // delivered as a retained message
  // QoS 1 redelivery flag. espMqttClient reports it; libmosquitto does not
  // expose it, so it is always false on the Pi services.
  bool dup = false;
  // The connection generation that delivered the message.
  std::uint32_t generation = 0;
};

struct MqttSubscription {
  std::string filter;
  std::uint8_t qos = 1;
};

// Fixed for the lifetime of a transport. Sessions are always clean.
struct MqttConnectOptions {
  std::string client_id;
  std::string username;
  std::string password;
  std::uint16_t keepalive_s = 30;
  // Last will: empty topic means none. Nodes use their status topic with the
  // retained payload `offline` at QoS 1.
  std::string will_topic;
  std::string will_payload;
  std::uint8_t will_qos = 1;
  bool will_retain = true;
};

enum class PublishResult {
  Accepted,          // handed to the MQTT library for the current connection
  NotConnected,      // nothing is ever queued for a later connection
  InvalidTopic,
  UnsupportedQos,    // v1 uses QoS 0 and 1 only
  TooLarge,          // the packet would exceed kMqttMaxPacketBytes
  TransportRefused,  // the MQTT library did not take it
};

const char* publish_result_name(PublishResult result);

// Why the most recent connection attempt or session ended.
enum class MqttFailure {
  None,
  Network,        // no TCP connection, or the connection was lost
  NotAuthorized,  // the broker refused the login
  Refused,        // the broker refused the connection for another reason
  Timeout,        // no CONNACK or SUBACK in time
  Subscribe,      // a SUBSCRIBE could not be sent
  NameNotFound,   // nothing answered to the broker's host name
};

const char* mqtt_failure_name(MqttFailure failure);

struct MqttStatus {
  bool connected = false;
  // Increases by one with every successful connection. Work belonging to an
  // earlier generation must be discarded.
  std::uint32_t generation = 0;
  // Every configured subscription has been answered by the broker.
  bool subscriptions_settled = false;
  // Answered and all granted: deliveries can be relied on.
  bool subscriptions_active = false;
  std::size_t subscriptions_refused = 0;
  // Number of established connections that have ended. It changes on every
  // loss, whatever happened to the message queue in between.
  std::uint32_t losses = 0;
  MqttFailure last_failure = MqttFailure::None;
};

struct MqttCounters {
  std::uint64_t connections = 0;
  std::uint64_t failed_attempts = 0;
  std::uint64_t received = 0;                // complete messages queued
  std::uint64_t dropped_queue_full = 0;
  std::uint64_t rejected_oversize = 0;       // payload or topic over the limit
  std::uint64_t discarded_on_disconnect = 0; // queued or partly assembled
  std::uint64_t discarded_stale = 0;         // arrived for a connection already given up
  std::uint64_t discarded_malformed = 0;     // chunks out of sequence
};

// What a role uses. Call everything from the role's main loop.
class MqttClient {
 public:
  virtual ~MqttClient() = default;

  // Drives connection, subscription and reconnection without blocking.
  virtual void poll() = 0;

  virtual MqttStatus status() = 0;

  // The next message of the current generation, or false. Check
  // is_current() again before acting on a message that was taken earlier.
  virtual bool receive(MqttMessage& out) = 0;
  virtual bool is_current(const MqttMessage& message) = 0;

  virtual PublishResult publish(std::string_view topic, std::string_view payload,
                                std::uint8_t qos, bool retain) = 0;

  virtual MqttCounters counters() = 0;
};

// Events from the MQTT library. May be called from the library's own thread
// or task; the implementation (ManagedMqttClient) is thread-safe and never
// blocks. `attempt` is the value given to begin_connect().
class MqttTransportSink {
 public:
  virtual ~MqttTransportSink() = default;
  virtual void on_transport_connected(std::uint32_t attempt) = 0;
  // The attempt failed or its connection ended.
  virtual void on_transport_disconnected(std::uint32_t attempt, MqttFailure reason) = 0;
  // `granted_qos` is the SUBACK return code; 0x80 means refused.
  virtual void on_transport_suback(std::uint32_t attempt, std::uint16_t packet_id,
                                   std::uint8_t granted_qos) = 0;
  // One chunk of a message: bytes [index, index + size) of `total`. Libraries
  // that deliver whole messages pass index 0 and size == total.
  virtual void on_transport_message(std::uint32_t attempt, std::string_view topic,
                                    const std::uint8_t* data, std::size_t size, std::size_t index,
                                    std::size_t total, std::uint8_t qos, bool retain,
                                    bool dup) = 0;
};

// The platform's MQTT library, reduced to what the common lifecycle needs.
// Called from the main loop only.
class MqttTransport {
 public:
  virtual ~MqttTransport() = default;

  // Where events go. Set once, before the first begin_connect().
  virtual void set_sink(MqttTransportSink* sink) = 0;

  // Starts connecting without blocking. False when it cannot even start.
  virtual bool begin_connect(const BrokerEndpoint& broker, std::uint32_t attempt) = 0;

  // Ends the current attempt or connection and discards everything the
  // library still holds for it, in particular unacknowledged QoS 1
  // publications: nothing of it may be sent on a later connection.
  virtual void abandon() = 0;

  // Sends SUBSCRIBE; returns its packet id, or 0 on failure.
  virtual std::uint16_t subscribe(const std::string& filter, std::uint8_t qos) = 0;

  virtual bool publish(const std::string& topic, const std::string& payload, std::uint8_t qos,
                       bool retain) = 0;

  // For libraries that have no thread or task of their own.
  virtual void loop() {}
};

}  // namespace opengate

#endif  // OPENGATE_MQTT_H

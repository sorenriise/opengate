// The common MQTT session lifecycle, shared by the native and Arduino
// adapters (IMPLEMENTATION-PLAN §2).
//
//  * A connection generation starts with a successful connection and ends at
//    the first observed loss. Its queued deliveries, partial message
//    assemblies and (through MqttTransport::abandon) pending publications are
//    discarded at that moment; nothing is kept for the next connection.
//  * Connection state, subscription acknowledgements and the loss counter are
//    kept under a lock, apart from the bounded message queue: a full queue
//    drops messages, never a state change.
//  * publish() fails while disconnected.
//  * After a loss the client reconnects with backoff, walking the broker
//    candidates in order, and subscribes again.
#ifndef OPENGATE_MQTT_CLIENT_H
#define OPENGATE_MQTT_CLIENT_H

#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

#include "opengate/clock.h"
#include "opengate/mqtt.h"

namespace opengate {

struct ManagedMqttConfig {
  std::vector<BrokerEndpoint> brokers;          // tried in order
  std::vector<MqttSubscription> subscriptions;  // restored on every connection
  // Retained `online` is published here once the subscriptions are settled.
  // Use the same topic as the transport's will. Empty: no status.
  std::string status_topic;

  std::size_t inbound_queue_capacity = 16;
  // Larger incoming payloads are rejected and counted, never truncated.
  std::size_t max_inbound_payload = kMqttMaxPacketBytes;
  std::size_t max_inbound_topic = 256;

  // Not specified by the requirements (REQ-NODE-CONFIGURATION §7); chosen for
  // a broker on the same LAN.
  std::uint32_t connect_timeout_ms = 10000;
  std::uint32_t suback_timeout_ms = 10000;
  std::uint32_t backoff_min_ms = 500;
  std::uint32_t backoff_max_ms = 30000;
};

// Connection settings every node derives from its configuration: its client
// id, the shared site login, and the retained `offline` will on its status
// topic (HOA_Gate_Architecture §4).
MqttConnectOptions node_connect_options(const NodeConfig& config);

// Brokers and status topic from the configuration, with the role's
// subscriptions.
ManagedMqttConfig node_mqtt_config(const NodeConfig& config,
                                   std::vector<MqttSubscription> subscriptions);

class ManagedMqttClient final : public MqttClient, private MqttTransportSink {
 public:
  // `transport` and `clock` must outlive the client.
  ManagedMqttClient(MqttTransport& transport, MonotonicClock& clock, ManagedMqttConfig config);
  ~ManagedMqttClient() override;

  ManagedMqttClient(const ManagedMqttClient&) = delete;
  ManagedMqttClient& operator=(const ManagedMqttClient&) = delete;

  void poll() override;
  MqttStatus status() override;
  bool receive(MqttMessage& out) override;
  bool is_current(const MqttMessage& message) override;
  PublishResult publish(std::string_view topic, std::string_view payload, std::uint8_t qos,
                        bool retain) override;
  MqttCounters counters() override;

  // Orderly end: publishes retained `offline` on the status topic when
  // connected, disconnects and does not reconnect.
  void stop();

  // Ends the connection the same way, but only until resume(). For a node whose
  // network is gone or that must not operate at the moment. The connection
  // generation ends at once, so everything that belongs to it is discarded.
  void suspend();
  void resume();
  bool suspended() const { return phase_ == Phase::Suspended; }

  // The broker candidate used by the current or most recent attempt.
  std::size_t broker_index() const { return broker_index_; }

 private:
  enum class Phase { Idle, Connecting, Subscribing, Active, Suspended, Stopped };
  enum class SubState : std::uint8_t { Pending, Granted, Refused };

  struct PendingAck {
    std::uint16_t packet_id;
    std::size_t subscription;
  };
  struct OrphanAck {
    std::uint16_t packet_id;
    std::uint8_t granted_qos;
  };
  struct Assembly {
    bool active = false;
    bool rejecting = false;
    MqttMessage message;
    std::size_t total = 0;
    std::size_t received = 0;
  };

  // MqttTransportSink (any thread).
  void on_transport_connected(std::uint32_t attempt) override;
  void on_transport_disconnected(std::uint32_t attempt, MqttFailure reason) override;
  void on_transport_suback(std::uint32_t attempt, std::uint16_t packet_id,
                           std::uint8_t granted_qos) override;
  void on_transport_message(std::uint32_t attempt, std::string_view topic,
                            const std::uint8_t* data, std::size_t size, std::size_t index,
                            std::size_t total, std::uint8_t qos, bool retain, bool dup) override;

  void end_connection();
  void start_attempt(std::uint64_t now);
  void fail_attempt(std::uint64_t now, MqttFailure reason);
  bool send_subscriptions();
  // Ends the current attempt: later events for it are ignored. Returns true
  // when an established connection was ended by this call.
  bool invalidate_attempt(MqttFailure reason);
  void end_generation_locked();
  void apply_ack_locked(std::size_t subscription, std::uint8_t granted_qos);
  bool settled_locked() const;

  MqttTransport& transport_;
  MonotonicClock& clock_;
  const ManagedMqttConfig config_;

  // Main loop only.
  Phase phase_ = Phase::Idle;
  std::uint64_t next_attempt_ms_ = 0;
  std::uint64_t deadline_ms_ = 0;
  std::uint32_t backoff_ms_ = 0;
  std::size_t broker_index_ = 0;
  std::uint32_t attempt_counter_ = 0;

  // Shared with the transport's thread.
  std::mutex mutex_;
  std::uint32_t attempt_ = 0;  // 0: no attempt accepts events
  bool connected_ = false;
  bool attempt_failed_ = false;
  bool subscriptions_sent_ = false;
  MqttFailure failure_ = MqttFailure::None;
  std::uint32_t generation_ = 0;
  std::uint32_t losses_ = 0;
  std::vector<SubState> sub_states_;
  std::vector<PendingAck> pending_acks_;
  std::vector<OrphanAck> orphan_acks_;
  std::deque<MqttMessage> queue_;
  Assembly assembly_;
  MqttCounters counters_;
};

}  // namespace opengate

#endif  // OPENGATE_MQTT_CLIENT_H

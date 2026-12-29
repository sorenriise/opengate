#include "opengate/mqtt_client.h"

#include <algorithm>
#include <utility>

#include "opengate/topics.h"

namespace opengate {
namespace {

constexpr std::uint8_t kSubackRefused = 0x80;
constexpr std::size_t kMaxOrphanAcks = 32;

}  // namespace

std::size_t mqtt_publish_packet_size(std::size_t topic_bytes, std::size_t payload_bytes,
                                     std::uint8_t qos) {
  // Variable header: topic length (2) + topic + packet id (2, QoS > 0).
  const std::size_t remaining = 2 + topic_bytes + (qos > 0 ? 2u : 0u) + payload_bytes;
  std::size_t length_bytes = 1;
  for (std::size_t value = remaining; value > 127; value /= 128) {
    ++length_bytes;
  }
  return 1 + length_bytes + remaining;
}

const char* publish_result_name(PublishResult result) {
  switch (result) {
    case PublishResult::Accepted:
      return "accepted";
    case PublishResult::NotConnected:
      return "not_connected";
    case PublishResult::InvalidTopic:
      return "invalid_topic";
    case PublishResult::UnsupportedQos:
      return "unsupported_qos";
    case PublishResult::TooLarge:
      return "too_large";
    case PublishResult::TransportRefused:
      return "transport_refused";
  }
  return "unknown";
}

const char* mqtt_failure_name(MqttFailure failure) {
  switch (failure) {
    case MqttFailure::None:
      return "none";
    case MqttFailure::Network:
      return "network";
    case MqttFailure::NotAuthorized:
      return "not_authorized";
    case MqttFailure::Refused:
      return "refused";
    case MqttFailure::Timeout:
      return "timeout";
    case MqttFailure::Subscribe:
      return "subscribe";
    case MqttFailure::NameNotFound:
      return "name_not_found";
  }
  return "unknown";
}

MqttConnectOptions node_connect_options(const NodeConfig& config) {
  MqttConnectOptions options;
  options.client_id = config.client_id;
  options.username = config.mqtt_username;
  options.password = config.mqtt_password;
  options.will_topic = status_topic(config.area, config.node_id);
  options.will_payload = kStatusOffline;
  options.will_qos = 1;
  options.will_retain = true;
  return options;
}

ManagedMqttConfig node_mqtt_config(const NodeConfig& config,
                                   std::vector<MqttSubscription> subscriptions) {
  ManagedMqttConfig out;
  out.brokers = config.mqtt_brokers;
  out.subscriptions = std::move(subscriptions);
  out.status_topic = status_topic(config.area, config.node_id);
  return out;
}

ManagedMqttClient::ManagedMqttClient(MqttTransport& transport, MonotonicClock& clock,
                                     ManagedMqttConfig config)
    : transport_(transport),
      clock_(clock),
      config_(std::move(config)),
      backoff_ms_(config_.backoff_min_ms),
      sub_states_(config_.subscriptions.size(), SubState::Pending) {
  if (config_.brokers.empty()) {
    phase_ = Phase::Stopped;  // nothing to connect to
  }
  transport_.set_sink(this);
}

ManagedMqttClient::~ManagedMqttClient() {
  invalidate_attempt(MqttFailure::None);
  transport_.abandon();
  transport_.set_sink(nullptr);
}

// --- main loop -------------------------------------------------------------

void ManagedMqttClient::poll() {
  transport_.loop();
  const std::uint64_t now = clock_.now_ms();

  bool connected = false;
  bool failed = false;
  bool settled = false;
  MqttFailure failure = MqttFailure::None;
  {
    const std::lock_guard<std::mutex> lock(mutex_);
    connected = connected_;
    failed = attempt_failed_;
    settled = settled_locked();
    failure = failure_;
  }

  switch (phase_) {
    case Phase::Stopped:
    case Phase::Suspended:
      return;

    case Phase::Idle:
      if (now >= next_attempt_ms_) {
        start_attempt(now);
      }
      return;

    case Phase::Connecting:
      if (failed) {
        fail_attempt(now, failure);
      } else if (connected) {
        if (!send_subscriptions()) {
          fail_attempt(now, MqttFailure::Subscribe);
          return;
        }
        phase_ = Phase::Subscribing;
        deadline_ms_ = now + config_.suback_timeout_ms;
      } else if (now >= deadline_ms_) {
        fail_attempt(now, MqttFailure::Timeout);
      }
      return;

    case Phase::Subscribing:
      if (failed || !connected) {
        fail_attempt(now, failure);
      } else if (settled) {
        phase_ = Phase::Active;
        backoff_ms_ = config_.backoff_min_ms;
        if (!config_.status_topic.empty()) {
          transport_.publish(config_.status_topic, kStatusOnline, 1, /*retain=*/true);
        }
      } else if (now >= deadline_ms_) {
        fail_attempt(now, MqttFailure::Timeout);
      }
      return;

    case Phase::Active:
      if (failed || !connected) {
        // The generation already ended when the loss was reported. Make the
        // library drop whatever it still holds, then retry the same broker.
        invalidate_attempt(failure);
        transport_.abandon();
        phase_ = Phase::Idle;
        next_attempt_ms_ = now + config_.backoff_min_ms;
      }
      return;
  }
}

void ManagedMqttClient::start_attempt(std::uint64_t now) {
  const std::uint32_t attempt = ++attempt_counter_ == 0 ? ++attempt_counter_ : attempt_counter_;
  {
    const std::lock_guard<std::mutex> lock(mutex_);
    attempt_ = attempt;
    connected_ = false;
    attempt_failed_ = false;
    subscriptions_sent_ = false;
    std::fill(sub_states_.begin(), sub_states_.end(), SubState::Pending);
    pending_acks_.clear();
    orphan_acks_.clear();
  }
  phase_ = Phase::Connecting;
  deadline_ms_ = now + config_.connect_timeout_ms;
  if (!transport_.begin_connect(config_.brokers[broker_index_], attempt)) {
    fail_attempt(now, MqttFailure::Network);
  }
}

void ManagedMqttClient::fail_attempt(std::uint64_t now, MqttFailure reason) {
  invalidate_attempt(reason);
  transport_.abandon();
  {
    const std::lock_guard<std::mutex> lock(mutex_);
    ++counters_.failed_attempts;
  }
  phase_ = Phase::Idle;
  next_attempt_ms_ = now + backoff_ms_;
  backoff_ms_ = static_cast<std::uint32_t>(
      std::min<std::uint64_t>(std::uint64_t{backoff_ms_} * 2, config_.backoff_max_ms));
  broker_index_ = (broker_index_ + 1) % config_.brokers.size();
}

bool ManagedMqttClient::send_subscriptions() {
  for (std::size_t i = 0; i < config_.subscriptions.size(); ++i) {
    const MqttSubscription& subscription = config_.subscriptions[i];
    const std::uint16_t packet_id = transport_.subscribe(subscription.filter, subscription.qos);
    if (packet_id == 0) {
      return false;
    }
    const std::lock_guard<std::mutex> lock(mutex_);
    // The acknowledgement may have arrived before we could note the id.
    const auto orphan =
        std::find_if(orphan_acks_.begin(), orphan_acks_.end(),
                     [&](const OrphanAck& ack) { return ack.packet_id == packet_id; });
    if (orphan != orphan_acks_.end()) {
      apply_ack_locked(i, orphan->granted_qos);
      orphan_acks_.erase(orphan);
    } else {
      pending_acks_.push_back(PendingAck{packet_id, i});
    }
  }
  const std::lock_guard<std::mutex> lock(mutex_);
  subscriptions_sent_ = true;
  return true;
}

bool ManagedMqttClient::invalidate_attempt(MqttFailure reason) {
  const std::lock_guard<std::mutex> lock(mutex_);
  const bool was_connected = connected_;
  if (connected_) {
    end_generation_locked();
  }
  if (reason != MqttFailure::None) {
    failure_ = reason;
  }
  attempt_ = 0;
  attempt_failed_ = false;
  return was_connected;
}

void ManagedMqttClient::end_generation_locked() {
  connected_ = false;
  subscriptions_sent_ = false;
  ++losses_;
  counters_.discarded_on_disconnect += queue_.size() + (assembly_.active ? 1u : 0u);
  queue_.clear();
  assembly_ = Assembly{};
  pending_acks_.clear();
  orphan_acks_.clear();
}

void ManagedMqttClient::apply_ack_locked(std::size_t subscription, std::uint8_t granted_qos) {
  const bool granted = granted_qos != kSubackRefused && granted_qos <= 2 &&
                       granted_qos >= config_.subscriptions[subscription].qos;
  sub_states_[subscription] = granted ? SubState::Granted : SubState::Refused;
}

bool ManagedMqttClient::settled_locked() const {
  return connected_ && subscriptions_sent_ &&
         std::none_of(sub_states_.begin(), sub_states_.end(),
                      [](SubState state) { return state == SubState::Pending; });
}

MqttStatus ManagedMqttClient::status() {
  const std::lock_guard<std::mutex> lock(mutex_);
  MqttStatus status;
  status.connected = connected_;
  status.generation = generation_;
  status.subscriptions_settled = settled_locked();
  status.subscriptions_refused =
      status.subscriptions_settled
          ? static_cast<std::size_t>(
                std::count(sub_states_.begin(), sub_states_.end(), SubState::Refused))
          : 0;
  status.subscriptions_active = status.subscriptions_settled && status.subscriptions_refused == 0;
  status.losses = losses_;
  status.last_failure = failure_;
  return status;
}

bool ManagedMqttClient::receive(MqttMessage& out) {
  const std::lock_guard<std::mutex> lock(mutex_);
  if (!connected_ || queue_.empty()) {
    return false;
  }
  out = std::move(queue_.front());
  queue_.pop_front();
  return true;
}

bool ManagedMqttClient::is_current(const MqttMessage& message) {
  const std::lock_guard<std::mutex> lock(mutex_);
  return connected_ && message.generation == generation_;
}

PublishResult ManagedMqttClient::publish(std::string_view topic, std::string_view payload,
                                         std::uint8_t qos, bool retain) {
  if (!is_valid_publish_topic(topic)) {
    return PublishResult::InvalidTopic;
  }
  if (qos > 1) {
    return PublishResult::UnsupportedQos;
  }
  if (mqtt_publish_packet_size(topic.size(), payload.size(), qos) > kMqttMaxPacketBytes) {
    return PublishResult::TooLarge;
  }
  {
    const std::lock_guard<std::mutex> lock(mutex_);
    if (!connected_) {
      return PublishResult::NotConnected;
    }
  }
  return transport_.publish(std::string(topic), std::string(payload), qos, retain)
             ? PublishResult::Accepted
             : PublishResult::TransportRefused;
}

MqttCounters ManagedMqttClient::counters() {
  const std::lock_guard<std::mutex> lock(mutex_);
  return counters_;
}

void ManagedMqttClient::stop() {
  if (phase_ != Phase::Stopped) {
    end_connection();
    phase_ = Phase::Stopped;
  }
}

void ManagedMqttClient::suspend() {
  if (phase_ != Phase::Stopped && phase_ != Phase::Suspended) {
    end_connection();
    phase_ = Phase::Suspended;
  }
}

void ManagedMqttClient::resume() {
  if (phase_ == Phase::Suspended) {
    phase_ = Phase::Idle;
    next_attempt_ms_ = clock_.now_ms();
    backoff_ms_ = config_.backoff_min_ms;
  }
}

void ManagedMqttClient::end_connection() {
  bool connected = false;
  {
    const std::lock_guard<std::mutex> lock(mutex_);
    connected = connected_;
  }
  if (connected && !config_.status_topic.empty()) {
    transport_.publish(config_.status_topic, kStatusOffline, 1, /*retain=*/true);
  }
  invalidate_attempt(MqttFailure::None);
  transport_.abandon();
}

// --- transport events (any thread) ------------------------------------------

void ManagedMqttClient::on_transport_connected(std::uint32_t attempt) {
  const std::lock_guard<std::mutex> lock(mutex_);
  if (attempt == 0 || attempt != attempt_ || connected_ || attempt_failed_) {
    return;
  }
  connected_ = true;
  ++generation_;
  ++counters_.connections;
  failure_ = MqttFailure::None;
  queue_.clear();
  assembly_ = Assembly{};
}

void ManagedMqttClient::on_transport_disconnected(std::uint32_t attempt, MqttFailure reason) {
  const std::lock_guard<std::mutex> lock(mutex_);
  if (attempt == 0 || attempt != attempt_ || attempt_failed_) {
    return;
  }
  if (connected_) {
    end_generation_locked();
  }
  attempt_failed_ = true;
  failure_ = reason == MqttFailure::None ? MqttFailure::Network : reason;
}

void ManagedMqttClient::on_transport_suback(std::uint32_t attempt, std::uint16_t packet_id,
                                            std::uint8_t granted_qos) {
  const std::lock_guard<std::mutex> lock(mutex_);
  if (attempt == 0 || attempt != attempt_ || !connected_) {
    return;
  }
  const auto pending =
      std::find_if(pending_acks_.begin(), pending_acks_.end(),
                   [&](const PendingAck& ack) { return ack.packet_id == packet_id; });
  if (pending != pending_acks_.end()) {
    apply_ack_locked(pending->subscription, granted_qos);
    pending_acks_.erase(pending);
  } else if (orphan_acks_.size() < kMaxOrphanAcks) {
    orphan_acks_.push_back(OrphanAck{packet_id, granted_qos});
  }
}

void ManagedMqttClient::on_transport_message(std::uint32_t attempt, std::string_view topic,
                                             const std::uint8_t* data, std::size_t size,
                                             std::size_t index, std::size_t total,
                                             std::uint8_t qos, bool retain, bool dup) {
  const std::lock_guard<std::mutex> lock(mutex_);
  if (attempt == 0 || attempt != attempt_ || !connected_) {
    ++counters_.discarded_stale;
    return;
  }

  if (index == 0) {
    if (assembly_.active) {
      ++counters_.discarded_malformed;  // the previous message never completed
    }
    assembly_ = Assembly{};
    assembly_.active = true;
    assembly_.total = total;
    if (total > config_.max_inbound_payload || topic.size() > config_.max_inbound_topic) {
      assembly_.rejecting = true;
      ++counters_.rejected_oversize;
    } else {
      assembly_.message.topic.assign(topic);
      assembly_.message.payload.reserve(total);
      assembly_.message.qos = qos;
      assembly_.message.retain = retain;
      assembly_.message.dup = dup;
      assembly_.message.generation = generation_;
    }
  } else if (!assembly_.active || index != assembly_.received || total != assembly_.total) {
    if (assembly_.active) {
      assembly_ = Assembly{};
    }
    ++counters_.discarded_malformed;
    return;
  }

  if (size > assembly_.total - assembly_.received) {
    assembly_ = Assembly{};
    ++counters_.discarded_malformed;
    return;
  }
  if (!assembly_.rejecting && size > 0) {
    assembly_.message.payload.append(reinterpret_cast<const char*>(data), size);
  }
  assembly_.received += size;
  if (assembly_.received < assembly_.total) {
    return;
  }

  if (!assembly_.rejecting) {
    if (queue_.size() >= config_.inbound_queue_capacity) {
      ++counters_.dropped_queue_full;
    } else {
      queue_.push_back(std::move(assembly_.message));
      ++counters_.received;
    }
  }
  assembly_ = Assembly{};
}

}  // namespace opengate

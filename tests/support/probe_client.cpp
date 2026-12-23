#include "probe_client.h"

#include <algorithm>
#include <chrono>
#include <utility>

#include <mosquitto.h>

namespace opengate::testing {

ProbeClient::ProbeClient(std::string client_id, std::uint16_t port, std::string username,
                         std::string password)
    : port_(port) {
  mosquitto_lib_init();
  client_ = mosquitto_new(client_id.c_str(), true, this);
  mosquitto_int_option(client_, MOSQ_OPT_PROTOCOL_VERSION, MQTT_PROTOCOL_V311);
  mosquitto_threaded_set(client_, true);
  if (!username.empty()) {
    mosquitto_username_pw_set(client_, username.c_str(), password.c_str());
  }
  mosquitto_connect_callback_set(client_, &ProbeClient::on_connect);
  mosquitto_disconnect_callback_set(client_, &ProbeClient::on_disconnect);
  mosquitto_subscribe_callback_set(client_, &ProbeClient::on_subscribe);
  mosquitto_publish_callback_set(client_, &ProbeClient::on_publish);
  mosquitto_message_callback_set(client_, &ProbeClient::on_message);
}

ProbeClient::~ProbeClient() {
  mosquitto_disconnect(client_);
  if (loop_.joinable()) {
    loop_.join();
  }
  mosquitto_destroy(client_);
}

void ProbeClient::on_connect(struct mosquitto* client, void* self, int code) {
  auto* probe = static_cast<ProbeClient*>(self);
  if (code != 0) {
    mosquitto_disconnect(client);  // no automatic retry after a refusal
  }
  const std::lock_guard<std::mutex> lock(probe->mutex_);
  probe->connack_ = code;
  probe->changed_.notify_all();
}

void ProbeClient::on_disconnect(struct mosquitto* client, void* self, int) {
  auto* probe = static_cast<ProbeClient*>(self);
  mosquitto_disconnect(client);  // the probe never reconnects by itself
  const std::lock_guard<std::mutex> lock(probe->mutex_);
  probe->disconnected_ = true;
  probe->changed_.notify_all();
}

void ProbeClient::on_subscribe(struct mosquitto*, void* self, int id, int count,
                               const int* granted) {
  auto* probe = static_cast<ProbeClient*>(self);
  const std::lock_guard<std::mutex> lock(probe->mutex_);
  probe->subacks_.emplace_back(id, count > 0 ? granted[0] : 0x80);
  probe->changed_.notify_all();
}

void ProbeClient::on_publish(struct mosquitto*, void* self, int id) {
  auto* probe = static_cast<ProbeClient*>(self);
  const std::lock_guard<std::mutex> lock(probe->mutex_);
  probe->acked_publishes_.push_back(id);
  probe->changed_.notify_all();
}

void ProbeClient::on_message(struct mosquitto*, void* self,
                             const struct mosquitto_message* message) {
  auto* probe = static_cast<ProbeClient*>(self);
  ProbeMessage copy;
  copy.topic = message->topic;
  copy.payload.assign(static_cast<const char*>(message->payload),
                      static_cast<std::size_t>(message->payloadlen));
  copy.qos = message->qos;
  copy.retain = message->retain;
  const std::lock_guard<std::mutex> lock(probe->mutex_);
  probe->messages_.push_back(std::move(copy));
  probe->changed_.notify_all();
}

std::optional<int> ProbeClient::connect(int timeout_ms) {
  if (mosquitto_connect(client_, "127.0.0.1", port_, 30) != MOSQ_ERR_SUCCESS) {
    return std::nullopt;
  }
  if (!loop_.joinable()) {
    loop_ = std::thread([client = client_] { mosquitto_loop_forever(client, 100, 1); });
  }
  std::unique_lock<std::mutex> lock(mutex_);
  changed_.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                    [&] { return connack_.has_value() || disconnected_; });
  return connack_;
}

bool ProbeClient::subscribe(const std::string& filter, int qos, int timeout_ms) {
  int id = 0;
  if (mosquitto_subscribe(client_, &id, filter.c_str(), qos) != MOSQ_ERR_SUCCESS) {
    return false;
  }
  std::unique_lock<std::mutex> lock(mutex_);
  int granted = 0x80;
  const bool answered = changed_.wait_for(lock, std::chrono::milliseconds(timeout_ms), [&] {
    for (const auto& ack : subacks_) {
      if (ack.first == id) {
        granted = ack.second;
        return true;
      }
    }
    return false;
  });
  return answered && granted != 0x80;
}

bool ProbeClient::publish(const std::string& topic, const std::string& payload, int qos,
                          bool retain, int timeout_ms) {
  int id = 0;
  if (mosquitto_publish(client_, &id, topic.c_str(), static_cast<int>(payload.size()),
                        payload.data(), qos, retain) != MOSQ_ERR_SUCCESS) {
    return false;
  }
  std::unique_lock<std::mutex> lock(mutex_);
  return changed_.wait_for(lock, std::chrono::milliseconds(timeout_ms), [&] {
    return std::find(acked_publishes_.begin(), acked_publishes_.end(), id) !=
           acked_publishes_.end();
  });
}

bool ProbeClient::wait_for_messages(std::size_t count, int timeout_ms) {
  std::unique_lock<std::mutex> lock(mutex_);
  return changed_.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                           [&] { return messages_.size() >= count; });
}

std::vector<ProbeMessage> ProbeClient::messages() {
  const std::lock_guard<std::mutex> lock(mutex_);
  return messages_;
}

std::vector<ProbeMessage> ProbeClient::messages_on(const std::string& topic) {
  const std::lock_guard<std::mutex> lock(mutex_);
  std::vector<ProbeMessage> out;
  for (const ProbeMessage& message : messages_) {
    if (message.topic == topic) {
      out.push_back(message);
    }
  }
  return out;
}

void ProbeClient::clear_messages() {
  const std::lock_guard<std::mutex> lock(mutex_);
  messages_.clear();
}

bool ProbeClient::wait_for_disconnect(int timeout_ms) {
  std::unique_lock<std::mutex> lock(mutex_);
  return changed_.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                           [&] { return disconnected_; });
}

}  // namespace opengate::testing

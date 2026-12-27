// Test doubles for the portable interfaces.
#ifndef OPENGATE_TESTS_FAKES_H
#define OPENGATE_TESTS_FAKES_H

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "opengate/clock.h"
#include "opengate/code_manager.h"
#include "opengate/credential_table.h"
#include "opengate/mqtt.h"

namespace opengate::testing {

class FakeMonotonicClock final : public MonotonicClock {
 public:
  std::uint64_t now_ms() override { return now; }
  std::uint64_t now = 0;
};

class FakeWallClock final : public WallClock {
 public:
  std::optional<std::int64_t> now_utc_ms() override {
    const std::optional<std::int64_t> value = now;
    if (now) {
      *now += advance_per_read;
    }
    return value;
  }
  std::optional<std::int64_t> now;  // nullopt: clock not valid
  std::int64_t advance_per_read = 0;  // time passing while the code runs
};

// Records what ManagedMqttClient asks of the MQTT library and lets a test play
// the library's events through sink().
class FakeTransport final : public MqttTransport {
 public:
  struct Publication {
    std::string topic;
    std::string payload;
    std::uint8_t qos;
    bool retain;
  };

  void set_sink(MqttTransportSink* sink) override { sink_ = sink; }
  bool begin_connect(const BrokerEndpoint& broker, std::uint32_t attempt) override {
    connects.push_back(broker);
    current_attempt = attempt;
    return begin_connect_result;
  }
  void abandon() override {
    if (on_abandon) {
      on_abandon();
    }
    ++abandons;
    // Like the real transports: whatever was pending is gone.
    pending_publications.clear();
  }
  std::uint16_t subscribe(const std::string& filter, std::uint8_t qos) override {
    if (!subscribe_result) {
      return 0;
    }
    subscriptions.push_back(MqttSubscription{filter, qos});
    return next_packet_id++;
  }
  bool publish(const std::string& topic, const std::string& payload, std::uint8_t qos,
               bool retain) override {
    if (!publish_result) {
      return false;
    }
    publications.push_back(Publication{topic, payload, qos, retain});
    pending_publications.push_back(publications.back());
    return true;
  }
  void loop() override { ++loops; }

  MqttTransportSink& sink() { return *sink_; }
  bool has_sink() const { return sink_ != nullptr; }

  // Shorthand for a whole message on the current attempt.
  void deliver(const std::string& topic, const std::string& payload, std::uint8_t qos = 1,
               bool retain = false, bool dup = false) {
    sink_->on_transport_message(current_attempt, topic,
                                reinterpret_cast<const std::uint8_t*>(payload.data()),
                                payload.size(), 0, payload.size(), qos, retain, dup);
  }

  std::vector<BrokerEndpoint> connects;
  std::vector<MqttSubscription> subscriptions;
  std::vector<Publication> publications;
  std::vector<Publication> pending_publications;  // cleared by abandon()
  // Atomic: one test reads it from a second thread.
  std::atomic<std::uint32_t> current_attempt{0};
  std::uint16_t next_packet_id = 1;
  std::function<void()> on_abandon;
  int abandons = 0;
  int loops = 0;
  bool begin_connect_result = true;
  bool subscribe_result = true;
  bool publish_result = true;

 private:
  MqttTransportSink* sink_ = nullptr;
};

// A scripted MqttClient for testing roles without a transport.
class FakeMqttClient final : public MqttClient {
 public:
  void poll() override { ++polls; }
  MqttStatus status() override { return current; }
  bool receive(MqttMessage& out) override {
    if (!current.connected || inbox.empty()) {
      return false;
    }
    out = inbox.front();
    inbox.pop_front();
    return true;
  }
  bool is_current(const MqttMessage& message) override {
    return current.connected && message.generation == current.generation;
  }
  PublishResult publish(std::string_view topic, std::string_view payload, std::uint8_t qos,
                        bool retain) override {
    if (before_publish) {
      before_publish(topic);
    }
    if (!current.connected) {
      return PublishResult::NotConnected;
    }
    if (publish_result == PublishResult::Accepted) {
      published.push_back(MqttMessage{std::string(topic), std::string(payload), qos, retain,
                                      false, current.generation});
    }
    return publish_result;
  }
  MqttCounters counters() override { return MqttCounters{}; }

  void connect() {
    current.connected = true;
    ++current.generation;
    current.subscriptions_settled = true;
    current.subscriptions_active = true;
  }
  void disconnect() {
    current.connected = false;
    current.subscriptions_settled = false;
    current.subscriptions_active = false;
    ++current.losses;
    inbox.clear();
  }
  void push(const std::string& topic, const std::string& payload, bool retain = false,
            bool dup = false) {
    inbox.push_back(MqttMessage{topic, payload, 1, retain, dup, current.generation});
  }
  // Payloads published on one topic, in order.
  std::vector<std::string> published_on(const std::string& topic) const {
    std::vector<std::string> out;
    for (const MqttMessage& message : published) {
      if (message.topic == topic) {
        out.push_back(message.payload);
      }
    }
    return out;
  }

  MqttStatus current;
  std::deque<MqttMessage> inbox;
  std::vector<MqttMessage> published;
  std::function<void(std::string_view topic)> before_publish;  // e.g. to cut the connection
  PublishResult publish_result = PublishResult::Accepted;
  int polls = 0;
};

// Block storage in memory, with switches for the failures a disk can have.
class MemoryBlockStore final : public BlockStore {
 public:
  LoadResult load(std::size_t index, BlockBytes& out) override {
    ++loads;
    const auto fault = load_faults.find(index);
    if (fault != load_faults.end()) {
      out.fill(0xEE);  // garbage the table must not use
      return fault->second;
    }
    const auto stored = blocks.find(index);
    if (stored == blocks.end()) {
      return LoadResult::NotProvisioned;
    }
    out = stored->second;
    return LoadResult::Loaded;
  }
  bool store(std::size_t index, const BlockBytes& bytes) override {
    ++store_attempts;
    if (fail_store) {
      return false;
    }
    blocks[index] = bytes;
    load_faults.erase(index);
    ++stores;
    return true;
  }

  std::map<std::size_t, BlockBytes> blocks;
  std::map<std::size_t, LoadResult> load_faults;  // Corrupt or Unreadable
  bool fail_store = false;
  int loads = 0;
  int store_attempts = 0;
  int stores = 0;  // committed
};

// update_id values "id-1", "id-2", ...
class SequenceIdGenerator final : public IdGenerator {
 public:
  std::string next_id() override { return "id-" + std::to_string(++issued); }
  int issued = 0;
};

}  // namespace opengate::testing

#endif  // OPENGATE_TESTS_FAKES_H

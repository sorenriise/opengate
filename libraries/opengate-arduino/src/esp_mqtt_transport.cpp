#include "opengate/arduino/esp_mqtt_transport.h"

#include <algorithm>
#include <utility>

#include <netdb.h>
#include <sys/socket.h>

#if defined(__linux__)
#include <arpa/inet.h>
#endif

namespace opengate::arduino {
namespace {

// The IPv4 address of a name (or of an address) as text; empty if not found.
std::string look_up(std::string name) {
  // The ESP32's resolver recognizes .local in lower case only.
  std::transform(name.begin(), name.end(), name.begin(), [](char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
  });
  addrinfo wanted{};
  wanted.ai_family = AF_INET;
  wanted.ai_socktype = SOCK_STREAM;
  addrinfo* found = nullptr;
  if (getaddrinfo(name.c_str(), nullptr, &wanted, &found) != 0 || found == nullptr) {
    return "";
  }
  sockaddr_in address{};
  std::copy_n(reinterpret_cast<const unsigned char*>(found->ai_addr), sizeof(address),
              reinterpret_cast<unsigned char*>(&address));
  freeaddrinfo(found);
  char text[INET_ADDRSTRLEN] = "";
  inet_ntop(AF_INET, &address.sin_addr, text, sizeof(text));
  return address.sin_addr.s_addr == 0 ? "" : text;
}

MqttFailure failure_from(espMqttClientTypes::DisconnectReason reason) {
  using espMqttClientTypes::DisconnectReason;
  switch (reason) {
    case DisconnectReason::MQTT_MALFORMED_CREDENTIALS:
    case DisconnectReason::MQTT_NOT_AUTHORIZED:
      return MqttFailure::NotAuthorized;
    case DisconnectReason::MQTT_UNACCEPTABLE_PROTOCOL_VERSION:
    case DisconnectReason::MQTT_IDENTIFIER_REJECTED:
    case DisconnectReason::MQTT_SERVER_UNAVAILABLE:
      return MqttFailure::Refused;
    case DisconnectReason::USER_OK:
    case DisconnectReason::TLS_BAD_FINGERPRINT:
    case DisconnectReason::TCP_DISCONNECTED:
      break;
  }
  return MqttFailure::Network;
}

}  // namespace

BrokerClient::BrokerClient()
#if defined(__linux__)
    : MqttClientSetup(espMqttClientTypes::UseInternalTask::NO) {
#else
    : MqttClientSetup(espMqttClientTypes::UseInternalTask::YES, /*priority=*/1, /*core=*/1) {
#endif
  _transport = &connection_;
}

bool BrokerClient::Connection::connect(const char* host, std::uint16_t port) {
  const std::string address = look_up(host);
  name_not_found = address.empty();
  return !name_not_found && Tcp::connect(address.c_str(), port);
}

EspMqttTransport::EspMqttTransport(BrokerClient& client, MqttConnectOptions options,
                                   bool drive_loop)
    : client_(client), options_(std::move(options)), drive_loop_(drive_loop) {
  client_.setClientId(options_.client_id.c_str());
  client_.setCleanSession(true);
  client_.setKeepAlive(options_.keepalive_s);
  if (!options_.username.empty()) {
    client_.setCredentials(options_.username.c_str(), options_.password.c_str());
  }
  if (!options_.will_topic.empty()) {
    client_.setWill(options_.will_topic.c_str(), options_.will_qos, options_.will_retain,
                    reinterpret_cast<const uint8_t*>(options_.will_payload.data()),
                    options_.will_payload.size());
  }

  // The callbacks run on the library's task. They only forward to the sink,
  // which is thread-safe and never blocks.
  client_.onConnect([this](bool /*session_present*/) {
    if (MqttTransportSink* sink = sink_.load()) {
      sink->on_transport_connected(attempt_.load());
    }
  });
  client_.onDisconnect([this](espMqttClientTypes::DisconnectReason reason) {
    // Required: without this the library keeps unacknowledged QoS 1
    // publications and sends them after the next connect.
    client_.clearQueue(true);
    if (MqttTransportSink* sink = sink_.load()) {
      sink->on_transport_disconnected(attempt_.load(), client_.name_not_found()
                                                           ? MqttFailure::NameNotFound
                                                           : failure_from(reason));
    }
  });
  client_.onSubscribe([this](uint16_t packet_id,
                             const espMqttClientTypes::SubscribeReturncode* codes, size_t count) {
    if (MqttTransportSink* sink = sink_.load()) {
      const std::uint8_t code = count > 0 ? static_cast<std::uint8_t>(codes[0]) : 0x80;
      sink->on_transport_suback(attempt_.load(), packet_id, code);
    }
  });
  client_.onMessage([this](const espMqttClientTypes::MessageProperties& properties,
                           const char* topic, const uint8_t* payload, size_t size, size_t index,
                           size_t total) {
    if (MqttTransportSink* sink = sink_.load()) {
      // Large payloads arrive in chunks; the sink reassembles them.
      sink->on_transport_message(attempt_.load(), topic, payload, size, index, total,
                                 properties.qos, properties.retain, properties.dup);
    }
  });
}

EspMqttTransport::~EspMqttTransport() {
  sink_.store(nullptr);
  attempt_.store(0);
  client_.disconnect(true);
  client_.clearQueue(true);
}

void EspMqttTransport::set_sink(MqttTransportSink* sink) {
  sink_.store(sink);
}

bool EspMqttTransport::begin_connect(const BrokerEndpoint& broker, std::uint32_t attempt) {
  if (!client_.disconnected()) {
    // The previous connection is still closing on the library's task. The
    // caller counts this as a failed attempt and retries after its backoff.
    client_.disconnect(true);
    return false;
  }
  client_.clearQueue(true);
  host_ = broker.host;
  client_.setServer(host_.c_str(), broker.port);
  attempt_.store(attempt);
  if (!client_.connect()) {
    attempt_.store(0);
    return false;
  }
  return true;
}

void EspMqttTransport::abandon() {
  // Events of the old connection are no longer attributed to any attempt.
  attempt_.store(0);
  client_.disconnect(true);
  client_.clearQueue(true);
}

std::uint16_t EspMqttTransport::subscribe(const std::string& filter, std::uint8_t qos) {
  return client_.subscribe(filter.c_str(), qos);
}

bool EspMqttTransport::publish(const std::string& topic, const std::string& payload,
                               std::uint8_t qos, bool retain) {
  // Returns 0 when not connected (EMC_ALLOW_NOT_CONNECTED_PUBLISH=0) or out
  // of memory. The library copies topic and payload.
  return client_.publish(topic.c_str(), qos, retain,
                         reinterpret_cast<const uint8_t*>(payload.data()), payload.size()) != 0;
}

void EspMqttTransport::loop() {
  if (drive_loop_) {
    client_.loop();
  }
}

}  // namespace opengate::arduino

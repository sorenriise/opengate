#include "opengate/posix/mosquitto_transport.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <mutex>
#include <thread>
#include <utility>

#include <mosquitto.h>
#include <poll.h>

#include "opengate/text.h"

namespace opengate::posix {
namespace {

constexpr int kConnackBadCredentials = 4;
constexpr int kConnackNotAuthorized = 5;
// How long the network thread waits for traffic before it looks at its stop
// flag again. A publish from the main loop wakes it at once.
constexpr int kLoopTimeoutMs = 100;
// How long an abandoned connection may take to send its last packets
// (retained `offline`, DISCONNECT) before it is closed anyway.
constexpr auto kDrainTime = std::chrono::seconds(2);

void init_library_once() {
  static std::once_flag once;
  std::call_once(once, [] {
    mosquitto_lib_init();
    // A broker that goes away must not kill the service with SIGPIPE.
    std::signal(SIGPIPE, SIG_IGN);
  });
}

}  // namespace

// One connection attempt: one libmosquitto client and one network thread.
// Callbacks run on that thread and reach the sink only while `sink` is set.
//
// The thread is ours, not mosquitto_loop_start()'s: libmosquitto cannot join
// its own thread once that thread has ended by itself (mosquitto_loop_stop()
// then returns an error), which would leak a thread for every lost
// connection. Running mosquitto_loop() here also means there is no automatic
// reconnect that could resend an old outbox.
struct MosquittoTransport::Session {
  std::mutex mutex;
  MqttTransportSink* sink = nullptr;  // guarded by mutex
  bool loss_reported = false;         // guarded by mutex
  std::uint32_t attempt = 0;
  struct mosquitto* client = nullptr;
  std::thread network;
  std::atomic<bool> stop{false};
  std::atomic<bool> connected{false};  // CONNACK accepted
  std::atomic<bool> finished{false};   // the network thread has ended

  // Reports the end of this connection once. Call with `mutex` held.
  void report_loss(MqttFailure reason) {
    if (!loss_reported) {
      loss_reported = true;
      if (sink != nullptr) {
        sink->on_transport_disconnected(attempt, reason);
      }
    }
  }

  // Waits until the TCP handshake has succeeded or failed. CONNECT is already
  // queued, and its wake-up makes mosquitto_loop() send at once, ready or not.
  // On a socket that is still connecting Linux answers EAGAIN, but macOS
  // answers ENOTCONN, which libmosquitto takes for the end of the connection.
  void wait_for_handshake() {
    pollfd socket{mosquitto_socket(client), POLLOUT, 0};
    while (!stop.load() && socket.fd >= 0 && ::poll(&socket, 1, kLoopTimeoutMs) <= 0) {
    }
  }

  void run() {
    wait_for_handshake();
    // Returns an error when the connection attempt fails or the connection
    // ends; this client is then finished.
    while (!stop.load() && mosquitto_loop(client, kLoopTimeoutMs, 1) == MOSQ_ERR_SUCCESS) {
    }
    {
      const std::lock_guard<std::mutex> lock(mutex);
      report_loss(MqttFailure::Network);
    }
    finished.store(true);
  }

  static void on_connect(struct mosquitto*, void* self, int code) {
    auto* session = static_cast<Session*>(self);
    const std::lock_guard<std::mutex> lock(session->mutex);
    if (code == 0) {
      session->connected.store(true);
      if (session->sink != nullptr) {
        session->sink->on_transport_connected(session->attempt);
      }
    } else {
      // Refused by the broker.
      const bool login = code == kConnackBadCredentials || code == kConnackNotAuthorized;
      session->report_loss(login ? MqttFailure::NotAuthorized : MqttFailure::Refused);
    }
  }

  static void on_disconnect(struct mosquitto*, void* self, int /*code*/) {
    auto* session = static_cast<Session*>(self);
    const std::lock_guard<std::mutex> lock(session->mutex);
    session->report_loss(MqttFailure::Network);
  }

  static void on_subscribe(struct mosquitto*, void* self, int packet_id, int count,
                           const int* granted) {
    auto* session = static_cast<Session*>(self);
    const std::lock_guard<std::mutex> lock(session->mutex);
    if (session->sink != nullptr) {
      const int code = count > 0 ? granted[0] : 0x80;
      session->sink->on_transport_suback(session->attempt, static_cast<std::uint16_t>(packet_id),
                                         static_cast<std::uint8_t>(code));
    }
  }

  static void on_message(struct mosquitto*, void* self, const struct mosquitto_message* message) {
    auto* session = static_cast<Session*>(self);
    const std::lock_guard<std::mutex> lock(session->mutex);
    if (session->sink == nullptr || message->topic == nullptr) {
      return;
    }
    const auto size = static_cast<std::size_t>(message->payloadlen > 0 ? message->payloadlen : 0);
    // libmosquitto delivers whole messages and does not expose the DUP flag.
    session->sink->on_transport_message(session->attempt, message->topic,
                                        static_cast<const std::uint8_t*>(message->payload), size,
                                        0, size, static_cast<std::uint8_t>(message->qos),
                                        message->retain, /*dup=*/false);
  }
};

// Counts the helper threads that are still closing abandoned clients.
struct MosquittoTransport::Reapers {
  std::mutex mutex;
  std::condition_variable changed;
  int running = 0;
};

MosquittoTransport::MosquittoTransport(MqttConnectOptions options)
    : options_(std::move(options)), reapers_(std::make_shared<Reapers>()) {
  init_library_once();
}

MosquittoTransport::~MosquittoTransport() {
  abandon();
  // Let a final DISCONNECT (and a retained `offline`) go out.
  std::unique_lock<std::mutex> lock(reapers_->mutex);
  reapers_->changed.wait_for(lock, kDrainTime + std::chrono::seconds(1),
                             [&] { return reapers_->running == 0; });
}

void MosquittoTransport::set_sink(MqttTransportSink* sink) {
  sink_ = sink;
  if (session_) {
    const std::lock_guard<std::mutex> lock(session_->mutex);
    session_->sink = sink;
  }
}

bool MosquittoTransport::begin_connect(const BrokerEndpoint& broker, std::uint32_t attempt) {
  abandon();

  auto session = std::make_shared<Session>();
  session->sink = sink_;
  session->attempt = attempt;
  session->client = mosquitto_new(options_.client_id.c_str(), /*clean_session=*/true,
                                  session.get());
  if (session->client == nullptr) {
    return false;
  }
  struct mosquitto* client = session->client;
  bool ok = mosquitto_int_option(client, MOSQ_OPT_PROTOCOL_VERSION, MQTT_PROTOCOL_V311) ==
            MOSQ_ERR_SUCCESS;
  if (!options_.username.empty()) {
    ok = ok && mosquitto_username_pw_set(client, options_.username.c_str(),
                                         options_.password.c_str()) == MOSQ_ERR_SUCCESS;
  }
  if (!options_.will_topic.empty()) {
    ok = ok && mosquitto_will_set(client, options_.will_topic.c_str(),
                                  static_cast<int>(options_.will_payload.size()),
                                  options_.will_payload.data(), options_.will_qos,
                                  options_.will_retain) == MOSQ_ERR_SUCCESS;
  }
  mosquitto_connect_callback_set(client, &Session::on_connect);
  mosquitto_disconnect_callback_set(client, &Session::on_disconnect);
  mosquitto_subscribe_callback_set(client, &Session::on_subscribe);
  mosquitto_message_callback_set(client, &Session::on_message);
  // The network thread below is ours; this makes libmosquitto wake it when
  // the main loop queues a packet.
  ok = ok && mosquitto_threaded_set(client, true) == MOSQ_ERR_SUCCESS;

  // The broker listens on IPv4 only, but `localhost` is usually ::1 as well, and
  // libmosquitto does not go on to the second address of a name.
  const std::string host =
      equal_ignoring_case(broker.host, "localhost") ? "127.0.0.1" : broker.host;

  // libmosquitto refuses a keepalive of 1 to 4 seconds.
  const int keepalive = options_.keepalive_s < 5 ? 5 : options_.keepalive_s;
  ok = ok && mosquitto_connect_async(client, host.c_str(), broker.port, keepalive) ==
                 MOSQ_ERR_SUCCESS;
  if (!ok) {
    mosquitto_destroy(client);
    return false;
  }
  session->network = std::thread([raw = session.get()] { raw->run(); });
  session_ = std::move(session);
  return true;
}

void MosquittoTransport::abandon() {
  if (!session_) {
    return;
  }
  std::shared_ptr<Session> session = std::move(session_);
  session_.reset();
  {
    // After this no callback of the old client reaches the sink.
    const std::lock_guard<std::mutex> lock(session->mutex);
    session->sink = nullptr;
  }
  // Queues DISCONNECT behind anything already published (the retained
  // `offline` of an orderly stop).
  mosquitto_disconnect(session->client);

  // Closing can take a moment, so it happens off the main loop. Destroying
  // the client discards its outbox: nothing of it can be sent on a later
  // connection.
  std::shared_ptr<Reapers> reapers = reapers_;
  {
    const std::lock_guard<std::mutex> lock(reapers->mutex);
    ++reapers->running;
  }
  std::thread([session = std::move(session), reapers = std::move(reapers)]() {
    if (session->connected.load()) {
      // An established connection ends by itself once DISCONNECT is sent.
      const auto deadline = std::chrono::steady_clock::now() + kDrainTime;
      while (!session->finished.load() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
    }
    session->stop.store(true);
    session->network.join();
    mosquitto_destroy(session->client);
    const std::lock_guard<std::mutex> lock(reapers->mutex);
    --reapers->running;
    reapers->changed.notify_all();
  }).detach();
}

std::uint16_t MosquittoTransport::subscribe(const std::string& filter, std::uint8_t qos) {
  if (!session_) {
    return 0;
  }
  int packet_id = 0;
  if (mosquitto_subscribe(session_->client, &packet_id, filter.c_str(), qos) !=
          MOSQ_ERR_SUCCESS ||
      packet_id <= 0 || packet_id > 0xFFFF) {
    return 0;
  }
  return static_cast<std::uint16_t>(packet_id);
}

bool MosquittoTransport::publish(const std::string& topic, const std::string& payload,
                                 std::uint8_t qos, bool retain) {
  if (!session_) {
    return false;
  }
  return mosquitto_publish(session_->client, nullptr, topic.c_str(),
                           static_cast<int>(payload.size()), payload.data(), qos,
                           retain) == MOSQ_ERR_SUCCESS;
}

}  // namespace opengate::posix

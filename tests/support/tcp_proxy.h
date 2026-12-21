// A loopback TCP relay between an MQTT client and the test broker, used to
// break connections in controlled ways.
#ifndef OPENGATE_TESTS_TCP_PROXY_H
#define OPENGATE_TESTS_TCP_PROXY_H

#include <atomic>
#include <cstdint>
#include <thread>

namespace opengate::testing {

class TcpProxy {
 public:
  explicit TcpProxy(std::uint16_t target_port);
  ~TcpProxy();
  TcpProxy(const TcpProxy&) = delete;
  TcpProxy& operator=(const TcpProxy&) = delete;

  std::uint16_t port() const { return port_; }

  // While set, bytes from the client are read and thrown away instead of
  // being forwarded: the broker hears nothing, so it sends no PUBACK.
  void set_swallow_client_bytes(bool on) { swallow_.store(on); }
  // While set, new connections are closed at once.
  void set_refuse_connections(bool on) { refuse_.store(on); }
  // Closes every relayed connection abruptly (no MQTT DISCONNECT).
  void drop_connections();
  int accepted_connections() const { return accepted_.load(); }

 private:
  void run();

  std::uint16_t target_port_;
  std::uint16_t port_ = 0;
  int listen_fd_ = -1;
  std::atomic<bool> stop_{false};
  std::atomic<bool> swallow_{false};
  std::atomic<bool> refuse_{false};
  std::atomic<int> drop_requests_{0};
  std::atomic<int> drops_done_{0};
  std::atomic<int> accepted_{0};
  std::thread thread_;
};

}  // namespace opengate::testing

#endif  // OPENGATE_TESTS_TCP_PROXY_H

// An isolated Mosquitto broker for integration tests, started through
// scripts/test-broker.sh: loopback only, generated password, temporary
// directory. It is never a deployed broker.
#ifndef OPENGATE_TESTS_TEST_BROKER_H
#define OPENGATE_TESTS_TEST_BROKER_H

#include <cstdint>
#include <string>

#include "opengate/config.h"
#include "temp_dir.h"

namespace opengate::testing {

class TestBroker {
 public:
  TestBroker();   // starts the broker; aborts the test program on failure
  ~TestBroker();  // stops it and removes its files

  void stop();   // clean shutdown; retained messages are saved
  void start();  // same port, password and state

  std::uint16_t port() const { return port_; }
  const std::string& username() const { return username_; }
  const std::string& password() const { return password_; }
  BrokerEndpoint endpoint() const { return BrokerEndpoint{"127.0.0.1", port_}; }
  const std::string& directory() const { return dir_.path(); }

 private:
  void run_script(const char* command, bool with_port);

  TempDir dir_;
  std::uint16_t port_ = 0;
  std::string username_ = "opengate";
  std::string password_;
  bool running_ = false;
};

// A loopback TCP port that was free a moment ago.
std::uint16_t pick_free_port();

}  // namespace opengate::testing

#endif  // OPENGATE_TESTS_TEST_BROKER_H

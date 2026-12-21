#include "test_broker.h"

#include <cstdlib>
#include <iostream>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef OPENGATE_TEST_BROKER_SCRIPT
#error "OPENGATE_TEST_BROKER_SCRIPT must name scripts/test-broker.sh"
#endif

namespace opengate::testing {

std::uint16_t pick_free_port() {
  const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  address.sin_port = 0;
  socklen_t length = sizeof address;
  if (fd < 0 || ::bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof address) != 0 ||
      ::getsockname(fd, reinterpret_cast<sockaddr*>(&address), &length) != 0) {
    std::cerr << "cannot find a free loopback port\n";
    std::abort();
  }
  ::close(fd);
  return ntohs(address.sin_port);
}

TestBroker::TestBroker() : port_(pick_free_port()) {
  start();
  password_ = read_text_file(dir_.file("broker/password"));
  if (password_.empty()) {
    std::cerr << "test broker wrote no password\n";
    std::abort();
  }
}

TestBroker::~TestBroker() {
  stop();
}

void TestBroker::run_script(const char* command, bool with_port) {
  const std::string broker_dir = dir_.file("broker");
  const std::string port = std::to_string(port_);
  const pid_t child = ::fork();
  if (child == 0) {
    if (with_port) {
      ::execl(OPENGATE_TEST_BROKER_SCRIPT, OPENGATE_TEST_BROKER_SCRIPT, command,
              broker_dir.c_str(), port.c_str(), static_cast<char*>(nullptr));
    } else {
      ::execl(OPENGATE_TEST_BROKER_SCRIPT, OPENGATE_TEST_BROKER_SCRIPT, command,
              broker_dir.c_str(), static_cast<char*>(nullptr));
    }
    ::_exit(127);
  }
  int status = 0;
  if (child < 0 || ::waitpid(child, &status, 0) != child || !WIFEXITED(status) ||
      WEXITSTATUS(status) != 0) {
    std::cerr << "scripts/test-broker.sh " << command << " failed\n"
              << read_text_file(broker_dir + "/mosquitto.log");
    std::abort();
  }
}

void TestBroker::start() {
  if (!running_) {
    run_script("start", true);
    running_ = true;
  }
}

void TestBroker::stop() {
  if (running_) {
    run_script("stop", false);
    running_ = false;
  }
}

}  // namespace opengate::testing

// Integration tests run against one isolated Mosquitto broker on loopback,
// started by scripts/test-broker.sh. They never connect anywhere else.
#include <csignal>

#include <gtest/gtest.h>

#include "integration.h"

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  std::signal(SIGPIPE, SIG_IGN);
  opengate::testing::shared_broker();  // start it before the first test
  return RUN_ALL_TESTS();
}

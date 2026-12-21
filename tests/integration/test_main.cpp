// Integration tests run against one isolated Mosquitto broker on loopback,
// started by scripts/test-broker.sh. They never connect anywhere else.
#include <csignal>

#include <gtest/gtest.h>

#include "integration.h"

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  std::signal(SIGPIPE, SIG_IGN);
  // The broker starts when the first test asks for it, so listing the tests
  // (CTest's discovery) starts nothing.
  return RUN_ALL_TESTS();
}

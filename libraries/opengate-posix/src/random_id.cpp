#include "opengate/posix/random_id.h"

#include <cstdint>
#include <random>

#include "opengate/hex.h"

namespace opengate::posix {

std::string RandomIdGenerator::next_id() {
  // std::random_device reads the OS source (getrandom, /dev/urandom or
  // arc4random) on Linux and macOS.
  std::random_device device;
  std::uint8_t bytes[16];
  for (std::size_t i = 0; i < sizeof(bytes); i += 4) {
    const std::uint32_t word = static_cast<std::uint32_t>(device());
    bytes[i] = static_cast<std::uint8_t>(word >> 24);
    bytes[i + 1] = static_cast<std::uint8_t>(word >> 16);
    bytes[i + 2] = static_cast<std::uint8_t>(word >> 8);
    bytes[i + 3] = static_cast<std::uint8_t>(word);
  }
  return to_hex_lower(bytes, sizeof(bytes));
}

}  // namespace opengate::posix

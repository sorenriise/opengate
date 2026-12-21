#include "opengate/crc32.h"

namespace opengate {

std::uint32_t crc32(const std::uint8_t* data, std::size_t size) noexcept {
  // Bitwise form: no lookup table, so no RAM or flash cost on the MCU builds.
  // Blocks are 200 bytes, so speed is not a concern.
  std::uint32_t crc = 0xFFFFFFFFu;
  for (std::size_t i = 0; i < size; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit) {
      const std::uint32_t mask = 0u - (crc & 1u);
      crc = (crc >> 1) ^ (0xEDB88320u & mask);
    }
  }
  return crc ^ 0xFFFFFFFFu;
}

}  // namespace opengate

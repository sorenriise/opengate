#include "opengate/hex.h"

namespace opengate {
namespace {

constexpr char kDigits[] = "0123456789abcdef";

}  // namespace

std::string to_hex_lower(const std::uint8_t* data, std::size_t size) {
  std::string out;
  out.reserve(size * 2);
  for (std::size_t i = 0; i < size; ++i) {
    out.push_back(kDigits[data[i] >> 4]);
    out.push_back(kDigits[data[i] & 0x0Fu]);
  }
  return out;
}

std::string crc32_to_hex(std::uint32_t crc) {
  const std::uint8_t bytes[4] = {
      static_cast<std::uint8_t>(crc >> 24), static_cast<std::uint8_t>(crc >> 16),
      static_cast<std::uint8_t>(crc >> 8), static_cast<std::uint8_t>(crc)};
  return to_hex_lower(bytes, sizeof(bytes));
}

}  // namespace opengate

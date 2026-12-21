#include "opengate/hex.h"

namespace opengate {
namespace {

constexpr char kDigits[] = "0123456789abcdef";

int digit_value(char c) {
  if (c >= '0' && c <= '9') {
    return c - '0';
  }
  if (c >= 'a' && c <= 'f') {
    return c - 'a' + 10;
  }
  return -1;
}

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

bool from_hex_lower(std::string_view text, std::uint8_t* out, std::size_t size) {
  if (text.size() != size * 2) {
    return false;
  }
  for (std::size_t i = 0; i < size; ++i) {
    const int high = digit_value(text[i * 2]);
    const int low = digit_value(text[i * 2 + 1]);
    if (high < 0 || low < 0) {
      return false;
    }
    out[i] = static_cast<std::uint8_t>((high << 4) | low);
  }
  return true;
}

}  // namespace opengate

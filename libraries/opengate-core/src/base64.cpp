#include "opengate/base64.h"

namespace opengate {
namespace {

constexpr char kAlphabet[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

// Returns 0-63, or -1 for a character outside the standard alphabet.
constexpr int sextet(char c) noexcept {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}

}  // namespace

std::string base64_encode(const std::uint8_t* data, std::size_t size) {
  std::string out;
  out.reserve(base64_encoded_size(size));
  std::size_t i = 0;
  for (; i + 3 <= size; i += 3) {
    const std::uint32_t chunk = (static_cast<std::uint32_t>(data[i]) << 16) |
                                (static_cast<std::uint32_t>(data[i + 1]) << 8) |
                                static_cast<std::uint32_t>(data[i + 2]);
    out.push_back(kAlphabet[(chunk >> 18) & 0x3Fu]);
    out.push_back(kAlphabet[(chunk >> 12) & 0x3Fu]);
    out.push_back(kAlphabet[(chunk >> 6) & 0x3Fu]);
    out.push_back(kAlphabet[chunk & 0x3Fu]);
  }
  const std::size_t rest = size - i;
  if (rest == 1) {
    const std::uint32_t chunk = static_cast<std::uint32_t>(data[i]) << 16;
    out.push_back(kAlphabet[(chunk >> 18) & 0x3Fu]);
    out.push_back(kAlphabet[(chunk >> 12) & 0x3Fu]);
    out.push_back('=');
    out.push_back('=');
  } else if (rest == 2) {
    const std::uint32_t chunk = (static_cast<std::uint32_t>(data[i]) << 16) |
                                (static_cast<std::uint32_t>(data[i + 1]) << 8);
    out.push_back(kAlphabet[(chunk >> 18) & 0x3Fu]);
    out.push_back(kAlphabet[(chunk >> 12) & 0x3Fu]);
    out.push_back(kAlphabet[(chunk >> 6) & 0x3Fu]);
    out.push_back('=');
  }
  return out;
}

std::optional<std::size_t> base64_decode(std::string_view text, std::uint8_t* out,
                                         std::size_t capacity) noexcept {
  if (text.size() % 4 != 0) {
    return std::nullopt;
  }
  if (text.empty()) {
    return 0;
  }

  // Padding may appear only as the last one or two characters.
  std::size_t padding = 0;
  if (text[text.size() - 1] == '=') {
    padding = (text[text.size() - 2] == '=') ? 2 : 1;
  }
  const std::size_t decoded_size = (text.size() / 4) * 3 - padding;
  if (decoded_size > capacity) {
    return std::nullopt;
  }

  std::size_t written = 0;
  for (std::size_t i = 0; i < text.size(); i += 4) {
    const bool last = (i + 4 == text.size());
    const std::size_t data_chars = last ? 4 - padding : 4;

    std::uint32_t chunk = 0;
    for (std::size_t j = 0; j < 4; ++j) {
      int value = 0;
      if (j < data_chars) {
        value = sextet(text[i + j]);
        if (value < 0) {
          return std::nullopt;  // includes '=' anywhere but the final padding
        }
      }
      chunk = (chunk << 6) | static_cast<std::uint32_t>(value);
    }

    if (data_chars == 4) {
      out[written++] = static_cast<std::uint8_t>(chunk >> 16);
      out[written++] = static_cast<std::uint8_t>(chunk >> 8);
      out[written++] = static_cast<std::uint8_t>(chunk);
    } else if (data_chars == 3) {
      if ((chunk & 0xFFu) != 0) {
        return std::nullopt;  // noncanonical: unused bits set
      }
      out[written++] = static_cast<std::uint8_t>(chunk >> 16);
      out[written++] = static_cast<std::uint8_t>(chunk >> 8);
    } else {  // data_chars == 2
      if ((chunk & 0xFFFFu) != 0) {
        return std::nullopt;  // noncanonical: unused bits set
      }
      out[written++] = static_cast<std::uint8_t>(chunk >> 16);
    }
  }
  return written;
}

}  // namespace opengate

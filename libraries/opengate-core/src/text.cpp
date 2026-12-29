#include "opengate/text.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace opengate {
namespace {

// Decodes one code point starting at `i`. Returns false on malformed input.
bool next_code_point(std::string_view text, std::size_t& i, std::uint32_t& code_point) {
  const auto byte = [&](std::size_t at) { return static_cast<std::uint8_t>(text[at]); };
  const std::uint8_t lead = byte(i);
  std::size_t length = 0;
  std::uint32_t minimum = 0;
  if (lead < 0x80) {
    code_point = lead;
    ++i;
    return true;
  }
  if ((lead & 0xE0) == 0xC0) {
    length = 2;
    minimum = 0x80;
    code_point = lead & 0x1Fu;
  } else if ((lead & 0xF0) == 0xE0) {
    length = 3;
    minimum = 0x800;
    code_point = lead & 0x0Fu;
  } else if ((lead & 0xF8) == 0xF0) {
    length = 4;
    minimum = 0x10000;
    code_point = lead & 0x07u;
  } else {
    return false;
  }
  if (text.size() - i < length) {
    return false;
  }
  for (std::size_t k = 1; k < length; ++k) {
    const std::uint8_t continuation = byte(i + k);
    if ((continuation & 0xC0) != 0x80) {
      return false;
    }
    code_point = (code_point << 6) | (continuation & 0x3Fu);
  }
  if (code_point < minimum || code_point > 0x10FFFF ||
      (code_point >= 0xD800 && code_point <= 0xDFFF)) {
    return false;
  }
  i += length;
  return true;
}

bool is_alnum(char c) {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

}  // namespace

bool is_valid_utf8(std::string_view text) {
  std::size_t i = 0;
  std::uint32_t code_point = 0;
  while (i < text.size()) {
    if (!next_code_point(text, i, code_point)) {
      return false;
    }
  }
  return true;
}

bool is_printable_utf8(std::string_view text) {
  std::size_t i = 0;
  std::uint32_t code_point = 0;
  while (i < text.size()) {
    if (!next_code_point(text, i, code_point)) {
      return false;
    }
    if (code_point < 0x20 || (code_point >= 0x7F && code_point <= 0x9F)) {
      return false;
    }
  }
  return true;
}

bool is_printable_ascii(std::string_view text) {
  for (const char c : text) {
    if (c < 0x20 || c > 0x7E) {
      return false;
    }
  }
  return true;
}

bool is_ipv4_address(std::string_view text) {
  int parts = 0;
  std::size_t i = 0;
  while (true) {
    const std::size_t start = i;
    int value = 0;
    while (i < text.size() && text[i] >= '0' && text[i] <= '9') {
      value = value * 10 + (text[i] - '0');
      ++i;
      if (i - start > 3) {
        return false;
      }
    }
    const std::size_t digits = i - start;
    if (digits == 0 || value > 255 || (digits > 1 && text[start] == '0')) {
      return false;
    }
    ++parts;
    if (i == text.size()) {
      return parts == 4;
    }
    if (text[i] != '.' || parts == 4) {
      return false;
    }
    ++i;
  }
}

bool is_hostname(std::string_view text) {
  if (text.empty() || text.size() > 253) {
    return false;
  }
  std::size_t label_start = 0;
  for (std::size_t i = 0; i <= text.size(); ++i) {
    if (i == text.size() || text[i] == '.') {
      const std::size_t length = i - label_start;
      if (length == 0 || length > 63 || text[label_start] == '-' || text[i - 1] == '-') {
        return false;
      }
      label_start = i + 1;
    } else if (!is_alnum(text[i]) && text[i] != '-') {
      return false;
    }
  }
  return true;
}

bool is_host(std::string_view text) {
  const bool numeric = text.find_first_not_of("0123456789.") == std::string_view::npos;
  return numeric ? is_ipv4_address(text) : is_hostname(text);
}

bool equal_ignoring_case(std::string_view a, std::string_view b) {
  const auto lower = [](char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
  };
  return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [&](char x, char y) {
           return lower(x) == lower(y);
         });
}

}  // namespace opengate

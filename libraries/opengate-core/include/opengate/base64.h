// Standard RFC 4648 Base64 with padding (REQ-KEYCODE-VALIDATOR §3.1).
#ifndef OPENGATE_BASE64_H
#define OPENGATE_BASE64_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace opengate {

// Number of characters produced for `size` input bytes, padding included.
constexpr std::size_t base64_encoded_size(std::size_t size) noexcept {
  return ((size + 2) / 3) * 4;
}

// Encodes with the standard alphabet and '=' padding, without line breaks.
// `data` may be null only when `size` is zero.
std::string base64_encode(const std::uint8_t* data, std::size_t size);

// Strict decoder: standard alphabet only, required '=' padding, no whitespace
// or other characters, and canonical encoding (unused trailing bits must be
// zero). Writes at most `capacity` bytes to `out` and returns the decoded
// length, or nullopt if the text is not valid or does not fit. `out` is
// unspecified after a failure.
std::optional<std::size_t> base64_decode(std::string_view text, std::uint8_t* out,
                                         std::size_t capacity) noexcept;

}  // namespace opengate

#endif  // OPENGATE_BASE64_H

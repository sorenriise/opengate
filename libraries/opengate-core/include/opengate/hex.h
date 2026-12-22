// Lowercase hexadecimal text for digests and checksums.
#ifndef OPENGATE_HEX_H
#define OPENGATE_HEX_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace opengate {

// Two lowercase hex digits per byte, in order. `data` may be null only when
// `size` is zero.
std::string to_hex_lower(const std::uint8_t* data, std::size_t size);

// Exactly eight lowercase hex digits, most significant first, as used for the
// block `checksum` field.
std::string crc32_to_hex(std::uint32_t crc);

// Strict inverse of to_hex_lower: `text` must be exactly 2 * `size` digits
// from 0-9 and a-f (no uppercase). False, with `out` unspecified, otherwise.
bool from_hex_lower(std::string_view text, std::uint8_t* out, std::size_t size);

}  // namespace opengate

#endif  // OPENGATE_HEX_H

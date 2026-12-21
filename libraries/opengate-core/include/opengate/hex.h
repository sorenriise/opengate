// Lowercase hexadecimal text for digests and checksums.
#ifndef OPENGATE_HEX_H
#define OPENGATE_HEX_H

#include <cstddef>
#include <cstdint>
#include <string>

namespace opengate {

// Two lowercase hex digits per byte, in order. `data` may be null only when
// `size` is zero.
std::string to_hex_lower(const std::uint8_t* data, std::size_t size);

// Exactly eight lowercase hex digits, most significant first, as used for the
// block `checksum` field.
std::string crc32_to_hex(std::uint32_t crc);

}  // namespace opengate

#endif  // OPENGATE_HEX_H

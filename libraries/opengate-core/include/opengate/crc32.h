// CRC-32/ISO-HDLC (REQ-KEYCODE-VALIDATOR §3.1).
#ifndef OPENGATE_CRC32_H
#define OPENGATE_CRC32_H

#include <cstddef>
#include <cstdint>

namespace opengate {

// Width 32, polynomial 0x04C11DB7 (reflected 0xEDB88320), initial value
// 0xFFFFFFFF, reflected input and output, final XOR 0xFFFFFFFF.
// Check value: crc32("123456789") == 0xCBF43926.
// `data` may be null only when `size` is zero.
std::uint32_t crc32(const std::uint8_t* data, std::size_t size) noexcept;

}  // namespace opengate

#endif  // OPENGATE_CRC32_H

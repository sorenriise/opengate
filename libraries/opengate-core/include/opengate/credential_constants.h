// Fixed credential-block geometry (REQ-KEYCODE-VALIDATOR §2, REQ-NODE-CONFIGURATION §6.5).
#ifndef OPENGATE_CREDENTIAL_CONSTANTS_H
#define OPENGATE_CREDENTIAL_CONSTANTS_H

#include <cstddef>
#include <cstdint>

namespace opengate {

inline constexpr std::size_t kBlockCount = 50;         // logical blocks, indices 0-49
inline constexpr std::size_t kEntriesPerBlock = 50;    // packed 32-bit entries per block
inline constexpr std::size_t kBlockSizeBytes = 200;    // raw bytes per block
inline constexpr std::size_t kBlockBase64Length = 268; // padded Base64 of 200 bytes
inline constexpr std::size_t kSha256HexLength = 64;
inline constexpr std::size_t kCrc32HexLength = 8;

// Validator inventory cadence (REQ-KEYCODE-VALIDATOR §3.3).
inline constexpr std::uint64_t kInventoryPeriodMs = 1800000;          // every 30 minutes
inline constexpr std::uint64_t kInventoryPostInstallWindowMs = 5000;  // after a change, at most

}  // namespace opengate

#endif  // OPENGATE_CREDENTIAL_CONSTANTS_H

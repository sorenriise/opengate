// SHA-256 (FIPS 180-4), portable implementation shared by every build.
#ifndef OPENGATE_SHA256_H
#define OPENGATE_SHA256_H

#include <array>
#include <cstddef>
#include <cstdint>

namespace opengate {

inline constexpr std::size_t kSha256DigestSize = 32;
using Sha256Digest = std::array<std::uint8_t, kSha256DigestSize>;

// Incremental hasher. Fixed-size state, no heap allocation.
class Sha256 {
 public:
  Sha256() noexcept;

  // `data` may be null only when `size` is zero.
  void update(const std::uint8_t* data, std::size_t size) noexcept;

  // Returns the digest. The object must not be updated afterwards; construct a
  // new one for another message.
  Sha256Digest finish() noexcept;

 private:
  void compress(const std::uint8_t* block) noexcept;

  std::array<std::uint32_t, 8> state_;
  std::array<std::uint8_t, 64> buffer_;
  std::uint64_t total_bytes_;
  std::size_t buffered_;
};

// One-shot digest of `size` bytes.
Sha256Digest sha256(const std::uint8_t* data, std::size_t size) noexcept;

}  // namespace opengate

#endif  // OPENGATE_SHA256_H

// Source of unpredictable bytes for session and anti-forgery tokens.
#ifndef OPENGATE_RANDOM_H
#define OPENGATE_RANDOM_H

#include <cstddef>
#include <cstdint>

namespace opengate {

class RandomSource {
 public:
  virtual ~RandomSource() = default;
  // Cryptographically strong bytes.
  virtual void fill(std::uint8_t* out, std::size_t size) = 0;
};

}  // namespace opengate

#endif  // OPENGATE_RANDOM_H

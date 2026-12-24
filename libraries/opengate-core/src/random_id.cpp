#include "opengate/random_id.h"

#include <cstdint>

#include "opengate/hex.h"

namespace opengate {

std::string RandomIds::next_id() {
  std::uint8_t bytes[16];
  random_.fill(bytes, sizeof(bytes));
  return to_hex_lower(bytes, sizeof(bytes));
}

}  // namespace opengate

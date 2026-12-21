// Unique identifiers from the operating system's random source.
#ifndef OPENGATE_POSIX_RANDOM_ID_H
#define OPENGATE_POSIX_RANDOM_ID_H

#include <string>

#include "opengate/code_manager.h"

namespace opengate::posix {

// 128 random bits as 32 lowercase hex digits.
class RandomIdGenerator final : public IdGenerator {
 public:
  std::string next_id() override;
};

}  // namespace opengate::posix

#endif  // OPENGATE_POSIX_RANDOM_ID_H

// Unique identifiers from the node's random source.
#ifndef OPENGATE_RANDOM_ID_H
#define OPENGATE_RANDOM_ID_H

#include <string>

#include "opengate/id_generator.h"
#include "opengate/random.h"

namespace opengate {

// 128 random bits as 32 lowercase hex digits.
class RandomIds final : public IdGenerator {
 public:
  // `random` must outlive the generator.
  explicit RandomIds(RandomSource& random) : random_(random) {}
  std::string next_id() override;

 private:
  RandomSource& random_;
};

}  // namespace opengate

#endif  // OPENGATE_RANDOM_ID_H

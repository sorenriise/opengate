// Source of globally unique IDs: `update_id` of a block publication and
// `event_id` of a keypad entry.
#ifndef OPENGATE_ID_GENERATOR_H
#define OPENGATE_ID_GENERATOR_H

#include <string>

namespace opengate {

class IdGenerator {
 public:
  virtual ~IdGenerator() = default;
  // A nonempty string of at most 128 bytes, different on every call and
  // across restarts. Made from random bits, not from a stored counter.
  virtual std::string next_id() = 0;
};

}  // namespace opengate

#endif  // OPENGATE_ID_GENERATOR_H

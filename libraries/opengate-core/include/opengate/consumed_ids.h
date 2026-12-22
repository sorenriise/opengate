// Command IDs the Actuator has already dealt with (REQ-GATE-ACTUATOR §4.3).
//
// In RAM only: it starts empty at every boot, survives reconnects within a
// boot, and is never written to flash.
#ifndef OPENGATE_CONSUMED_IDS_H
#define OPENGATE_CONSUMED_IDS_H

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <string>

namespace opengate {

// An ID is kept until its command's expiry plus this grace period.
inline constexpr std::int64_t kConsumedIdGraceMs = 60000;

class ConsumedIds {
 public:
  explicit ConsumedIds(std::size_t capacity) : capacity_(capacity) {}

  bool contains(const std::string& cmd_id) const { return ids_.count(cmd_id) != 0; }

  // Records an ID. False when the store is full or already holds it; an entry
  // is never evicted to make room.
  bool insert(const std::string& cmd_id, std::int64_t expires_at) {
    return ids_.size() < capacity_ && ids_.emplace(cmd_id, expires_at).second;
  }

  // Drops the entries whose grace period is over. Only with a valid clock.
  void prune(std::int64_t now_utc_ms) {
    for (auto it = ids_.begin(); it != ids_.end();) {
      it = now_utc_ms >= it->second + kConsumedIdGraceMs ? ids_.erase(it) : std::next(it);
    }
  }

  std::size_t size() const { return ids_.size(); }

 private:
  std::size_t capacity_;
  std::map<std::string, std::int64_t> ids_;  // cmd_id -> expires_at
};

}  // namespace opengate

#endif  // OPENGATE_CONSUMED_IDS_H

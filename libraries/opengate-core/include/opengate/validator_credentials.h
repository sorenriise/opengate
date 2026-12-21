// The Validator's side of the credential data plane (REQ-KEYCODE-VALIDATOR
// §3): accepts full-block provisions into the local table and publishes the
// hashes of the blocks actually installed.
//
// Portable role logic. The service owns the main loop: it polls the MQTT
// client, passes every received message to handle() and then calls poll().
#ifndef OPENGATE_VALIDATOR_CREDENTIALS_H
#define OPENGATE_VALIDATOR_CREDENTIALS_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "opengate/clock.h"
#include "opengate/credential_table.h"
#include "opengate/mqtt.h"

namespace opengate {

// After the first change since the last report, further changes are awaited
// for this long so that a burst of repairs gives one report. Not specified;
// any value below the 5000 ms post-install window satisfies §3.3.
inline constexpr std::uint64_t kInventoryCoalesceMs = 1000;
// Pause before trying again when an inventory could not be handed to the
// MQTT library or has no timestamp.
inline constexpr std::uint64_t kInventoryRetryMs = 1000;

struct ValidatorCredentialCounters {
  std::uint64_t blocks_installed = 0;
  std::uint64_t blocks_unchanged = 0;       // equal bytes: no write, no report
  std::uint64_t blocks_rejected_retained = 0;
  std::uint64_t blocks_rejected_invalid = 0;
  std::uint64_t persist_failures = 0;
  std::uint64_t inventories_published = 0;
};

// What the service wants to hear about, for its local log and diagnostics.
// Never carries block bytes, codes or digests.
class ValidatorCredentialsObserver {
 public:
  virtual ~ValidatorCredentialsObserver() = default;
  virtual void block_installed(std::size_t /*index*/) {}
  // `reason`: "retained" or a code_block_error_name().
  virtual void block_rejected(const char* /*reason*/) {}
  // The block was valid but could not be committed; the previous one stays.
  virtual void block_persist_failed(std::size_t /*index*/) {}
  virtual void inventory_published() {}
};

class ValidatorCredentials {
 public:
  // All references must outlive this object. `table` should already be
  // recovered; until it is, nothing is installed or reported.
  ValidatorCredentials(MqttClient& client, WallClock& wall_clock, MonotonicClock& monotonic_clock,
                       CredentialTable& table, std::string_view area,
                       std::string_view validator_id,
                       ValidatorCredentialsObserver* observer = nullptr);

  // The QoS 1 subscription this module needs: the area's block topic.
  static std::vector<MqttSubscription> subscriptions(std::string_view area);

  // True when the message was on the block topic (and has been dealt with).
  bool handle(const MqttMessage& message);

  // Publishes the inventory when one is due: once per connection as soon as
  // the block subscription is active, every 30 minutes after the last report,
  // and after an installation. Never blocks; queues nothing while offline.
  void poll();

  const ValidatorCredentialCounters& counters() const { return counters_; }
  const std::string& block_topic() const { return block_topic_; }
  const std::string& inventory_topic() const { return inventory_topic_; }

 private:
  bool publish_inventory();

  MqttClient& client_;
  WallClock& wall_clock_;
  MonotonicClock& monotonic_clock_;
  CredentialTable& table_;
  ValidatorCredentialsObserver* observer_;
  std::string validator_id_;
  std::string block_topic_;
  std::string inventory_topic_;
  ValidatorCredentialCounters counters_;

  std::uint32_t reported_generation_ = 0;  // connection that has had its report
  std::uint64_t last_report_ms_ = 0;
  bool change_pending_ = false;            // installed since the last report
  std::uint64_t first_change_ms_ = 0;
  bool retry_pending_ = false;
  std::uint32_t retry_generation_ = 0;
  std::uint64_t retry_at_ms_ = 0;
};

}  // namespace opengate

#endif  // OPENGATE_VALIDATOR_CREDENTIALS_H

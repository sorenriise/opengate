#include "opengate/validator_credentials.h"

#include "opengate/topics.h"

namespace opengate {

ValidatorCredentials::ValidatorCredentials(MqttClient& client, WallClock& wall_clock,
                                           MonotonicClock& monotonic_clock, CredentialTable& table,
                                           std::string_view area, std::string_view validator_id,
                                           ValidatorCredentialsObserver* observer)
    : client_(client),
      wall_clock_(wall_clock),
      monotonic_clock_(monotonic_clock),
      table_(table),
      observer_(observer),
      validator_id_(validator_id),
      block_topic_(code_block_topic(area)),
      inventory_topic_(opengate::inventory_topic(area, validator_id)) {}

std::vector<MqttSubscription> ValidatorCredentials::subscriptions(std::string_view area) {
  return {MqttSubscription{code_block_topic(area), 1}};
}

bool ValidatorCredentials::handle(const MqttMessage& message) {
  if (message.topic != block_topic_) {
    return false;
  }
  const auto reject = [this](const char* reason, std::uint64_t& counter) {
    ++counter;
    if (observer_ != nullptr) {
      observer_->block_rejected(reason);
    }
    return true;
  };

  // Block messages are never retained; one delivered as retained on
  // subscription is legacy data, whatever it contains.
  if (message.retain) {
    return reject("retained", counters_.blocks_rejected_retained);
  }
  const CodeBlockParseResult parsed = parse_code_block_message(message.payload);
  if (!parsed.ok()) {
    return reject(code_block_error_name(parsed.error), counters_.blocks_rejected_invalid);
  }

  switch (table_.install(parsed.message.block_index, parsed.message.bytes)) {
    case CredentialTable::InstallResult::Installed:
      ++counters_.blocks_installed;
      if (!change_pending_) {
        change_pending_ = true;
        first_change_ms_ = monotonic_clock_.now_ms();
      }
      if (observer_ != nullptr) {
        observer_->block_installed(parsed.message.block_index);
      }
      break;
    case CredentialTable::InstallResult::Unchanged:
      ++counters_.blocks_unchanged;
      break;
    case CredentialTable::InstallResult::PersistFailed:
      ++counters_.persist_failures;
      if (observer_ != nullptr) {
        observer_->block_persist_failed(parsed.message.block_index);
      }
      break;
    case CredentialTable::InstallResult::Malformed:
      // Cannot happen after a successful parse; counted rather than assumed.
      return reject(code_block_error_name(CodeBlockError::MalformedEntry),
                    counters_.blocks_rejected_invalid);
    case CredentialTable::InstallResult::NotRecovered:
      return reject("not_ready", counters_.blocks_rejected_invalid);
  }
  return true;
}

void ValidatorCredentials::poll() {
  const MqttStatus status = client_.status();
  // Only after local recovery and with the block subscription active, so the
  // manager's corrections can be received. Nothing is prepared while offline:
  // the report on the next connection describes the table as it is then.
  if (!status.connected || !status.subscriptions_active || !table_.recovered()) {
    return;
  }
  const std::uint64_t now = monotonic_clock_.now_ms();
  if (status.generation == reported_generation_) {
    const bool periodic = now - last_report_ms_ >= kInventoryPeriodMs;
    const bool after_change = change_pending_ && now - first_change_ms_ >= kInventoryCoalesceMs;
    if (!periodic && !after_change) {
      return;
    }
  }
  // A failed attempt is repeated after a pause, not on every turn of the
  // loop. The pause belongs to the connection it was scheduled on.
  if (retry_pending_ && retry_generation_ == status.generation && now < retry_at_ms_) {
    return;
  }

  if (publish_inventory()) {
    reported_generation_ = status.generation;
    last_report_ms_ = now;  // every report starts a new 30-minute interval
    change_pending_ = false;
    retry_pending_ = false;
  } else {
    retry_pending_ = true;
    retry_generation_ = status.generation;
    retry_at_ms_ = now + kInventoryRetryMs;
  }
}

bool ValidatorCredentials::publish_inventory() {
  const std::optional<std::int64_t> timestamp = wall_clock_.now_utc_ms();
  if (!timestamp) {
    return false;  // the report needs a timestamp
  }
  InventoryMessage message;
  message.timestamp = *timestamp;
  message.validator_id = validator_id_;
  message.digests = table_.digests();  // one consistent view of the table
  const std::optional<std::string> payload = serialize_inventory_message(message);
  if (!payload ||
      client_.publish(inventory_topic_, *payload, 1, /*retain=*/true) != PublishResult::Accepted) {
    return false;
  }
  ++counters_.inventories_published;
  if (observer_ != nullptr) {
    observer_->inventory_published();
  }
  return true;
}

}  // namespace opengate

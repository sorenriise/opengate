#include "opengate/code_manager.h"

#include "opengate/topics.h"

namespace opengate {

BlockBytes make_stub_block0() {
  BlockBytes block{};
  const std::optional<CodeValue> code0 = parse_code(kStubCode0);
  const std::optional<CodeValue> code1 = parse_code(kStubCode1);
  if (code0 && code1) {
    if (const std::optional<std::uint32_t> word = pack_entry(kStubMeta0, *code0)) {
      set_block_word(block, 0, *word);
    }
    if (const std::optional<std::uint32_t> word = pack_entry(kStubMeta1, *code1)) {
      set_block_word(block, 1, *word);
    }
  }
  return block;
}

StubDesiredBlocks::StubDesiredBlocks()
    : block0_(make_stub_block0()), digest0_(block_digest(block0_)) {}

const BlockBytes& StubDesiredBlocks::block(std::size_t index) const {
  return index == 0 ? block0_ : empty_;
}

const Sha256Digest& StubDesiredBlocks::digest(std::size_t index) const {
  return index == 0 ? digest0_ : empty_block_digest();
}

CodeManager::CodeManager(MqttClient& client, WallClock& wall_clock, IdGenerator& ids,
                         const DesiredBlocks& desired, std::string_view area,
                         std::string_view node_id, CodeManagerObserver* observer)
    : client_(client),
      wall_clock_(wall_clock),
      ids_(ids),
      desired_(desired),
      observer_(observer),
      area_(area),
      node_id_(node_id),
      block_topic_(code_block_topic(area)),
      inventory_filter_(opengate::inventory_filter(area)) {}

std::vector<MqttSubscription> CodeManager::subscriptions(std::string_view area) {
  return {MqttSubscription{opengate::inventory_filter(area), 1}};
}

bool CodeManager::handle(const MqttMessage& message) {
  if (!topic_matches_filter(inventory_filter_, message.topic)) {
    return false;  // not an inventory of this area: never acted on
  }
  const auto reject = [this](const char* reason) {
    ++counters_.inventories_rejected;
    if (observer_ != nullptr) {
      observer_->inventory_rejected(reason);
    }
    return true;
  };

  const std::string_view topic_id = inventory_topic_validator_id(area_, message.topic);
  if (topic_id.empty()) {
    return reject("topic");
  }
  const InventoryParseResult parsed = parse_inventory_message(message.payload);
  if (!parsed.ok()) {
    return reject(inventory_error_name(parsed.error));
  }
  if (parsed.message.validator_id != topic_id) {
    return reject("validator_id_mismatch");
  }

  // One complete desired block for every index that differs, the empty block
  // included. Matching indices are not published. Nothing is remembered as
  // installed: only a later matching inventory says so.
  std::size_t mismatches = 0;
  std::size_t published = 0;
  bool can_publish = true;
  for (std::size_t index = 0; index < kBlockCount; ++index) {
    if (parsed.message.digests[index] == desired_.digest(index)) {
      continue;
    }
    ++mismatches;
    if (can_publish) {
      if (publish_block(index)) {
        ++published;
        ++counters_.repairs_published;
      } else {
        // Nothing is queued: the Validator's next report triggers the repair.
        can_publish = false;
      }
    }
  }
  if (mismatches == 0) {
    ++counters_.inventories_matching;
  } else {
    ++counters_.inventories_mismatching;
  }
  if (observer_ != nullptr) {
    observer_->inventory_compared(topic_id, message.retain, mismatches, published);
  }
  return true;
}

void CodeManager::poll() {
  const MqttStatus status = client_.status();
  if (!status.connected || !status.subscriptions_settled ||
      status.generation == pushed_generation_) {
    return;
  }
  if (publish_block(0)) {
    pushed_generation_ = status.generation;
    ++counters_.initial_pushes;
  }
}

bool CodeManager::publish_block(std::size_t index) {
  const std::optional<std::int64_t> timestamp = wall_clock_.now_utc_ms();
  if (!timestamp) {
    ++counters_.publish_failures;
    return false;  // the message needs a timestamp
  }
  CodeBlockMessage message;
  message.update_id = ids_.next_id();
  message.timestamp = *timestamp;
  message.source_node_id = node_id_;
  message.version = std::string(desired_.version());
  message.block_index = index;
  message.bytes = desired_.block(index);
  const std::optional<std::string> payload = serialize_code_block_message(message);
  if (!payload ||
      client_.publish(block_topic_, *payload, 1, /*retain=*/false) != PublishResult::Accepted) {
    ++counters_.publish_failures;
    return false;
  }
  return true;
}

}  // namespace opengate

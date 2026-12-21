// The stub Code Manager's role logic (REQ-CODE-MANAGER): owns the desired
// credential table, pushes Block 0 on every connection and repairs whatever a
// Validator inventory reports differently.
//
// Portable. The service owns the main loop: it polls the MQTT client, passes
// every received message to handle() and then calls poll().
#ifndef OPENGATE_CODE_MANAGER_H
#define OPENGATE_CODE_MANAGER_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "opengate/clock.h"
#include "opengate/credential.h"
#include "opengate/credential_messages.h"
#include "opengate/mqtt.h"

namespace opengate {

// The table the manager wants every Validator to hold.
class DesiredBlocks {
 public:
  virtual ~DesiredBlocks() = default;
  virtual const BlockBytes& block(std::size_t index) const = 0;
  virtual const Sha256Digest& digest(std::size_t index) const = 0;
  // Source revision published with every block of this table.
  virtual std::string_view version() const = 0;
};

inline constexpr char kStubVersion[] = "stub-v0.1";
// The two synthetic test credentials (REQ-KEYCODE-VALIDATOR §2). Fixtures for
// testing only, never real access codes.
inline constexpr char kStubCode0[] = "1882";
inline constexpr std::uint16_t kStubMeta0 = 1;
inline constexpr char kStubCode1[] = "111222";
inline constexpr std::uint16_t kStubMeta1 = 2;

// Stub Block 0: the two fixture entries in slots 0 and 1, 48 unused slots.
BlockBytes make_stub_block0();

// The stub's fixed table: Block 0 above, Blocks 1-49 empty. Holds one copy of
// each distinct block, not 50 buffers.
class StubDesiredBlocks final : public DesiredBlocks {
 public:
  StubDesiredBlocks();
  const BlockBytes& block(std::size_t index) const override;
  const Sha256Digest& digest(std::size_t index) const override;
  std::string_view version() const override { return kStubVersion; }

 private:
  BlockBytes block0_;
  Sha256Digest digest0_;
  BlockBytes empty_{};
};

// Source of `update_id` values: unique for every logical publication.
class IdGenerator {
 public:
  virtual ~IdGenerator() = default;
  virtual std::string next_id() = 0;
};

struct CodeManagerCounters {
  std::uint64_t initial_pushes = 0;         // Block 0 after a connection
  std::uint64_t repairs_published = 0;      // blocks sent because of a mismatch
  std::uint64_t inventories_matching = 0;
  std::uint64_t inventories_mismatching = 0;
  std::uint64_t inventories_rejected = 0;   // malformed, or ID not the topic's
  std::uint64_t publish_failures = 0;
};

// For the service's local log. Never carries block bytes or digests.
class CodeManagerObserver {
 public:
  virtual ~CodeManagerObserver() = default;
  // `reason`: "topic", "validator_id_mismatch" or an inventory_error_name().
  virtual void inventory_rejected(const char* /*reason*/) {}
  // A valid inventory was compared: `mismatches` indices differed and
  // `published` replacement blocks were handed to the MQTT library.
  virtual void inventory_compared(std::string_view /*validator_id*/, bool /*retained*/,
                                  std::size_t /*mismatches*/, std::size_t /*published*/) {}
};

class CodeManager {
 public:
  // All references must outlive this object.
  CodeManager(MqttClient& client, WallClock& wall_clock, IdGenerator& ids,
              const DesiredBlocks& desired, std::string_view area, std::string_view node_id,
              CodeManagerObserver* observer = nullptr);

  // The QoS 1 subscription this role needs: the area's inventory topics.
  static std::vector<MqttSubscription> subscriptions(std::string_view area);

  // True when the message was on one of the area's inventory topics (and has
  // been dealt with). Live and retained inventories are both compared.
  bool handle(const MqttMessage& message);

  // Publishes desired Block 0 once per connection, after the subscription
  // has been answered. There is no reconciliation timer.
  void poll();

  const CodeManagerCounters& counters() const { return counters_; }
  const std::string& block_topic() const { return block_topic_; }

 private:
  bool publish_block(std::size_t index);

  MqttClient& client_;
  WallClock& wall_clock_;
  IdGenerator& ids_;
  const DesiredBlocks& desired_;
  CodeManagerObserver* observer_;
  std::string area_;
  std::string node_id_;
  std::string block_topic_;
  std::string inventory_filter_;
  CodeManagerCounters counters_;
  std::uint32_t pushed_generation_ = 0;
};

}  // namespace opengate

#endif  // OPENGATE_CODE_MANAGER_H

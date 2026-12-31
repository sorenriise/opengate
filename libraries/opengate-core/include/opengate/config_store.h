// The committed configuration of an ESP32 node in flash (REQ-ESP32-COMMON §4.3
// and §7).
//
// Two slots, of which the newest intact one counts. A new configuration is
// written to the other slot, read back and compared, so an interrupted write
// leaves the old configuration in force. Flash is written only by commit() and
// reset_credentials(); nothing else on a node is persisted.
#ifndef OPENGATE_CONFIG_STORE_H
#define OPENGATE_CONFIG_STORE_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "opengate/config.h"
#include "opengate/json.h"

namespace opengate {

inline constexpr std::size_t kConfigSlots = 2;
// Room for the longest allowed names and passwords, short of absurd
// combinations, which are refused. The 20 KB NVS partition holds no more: next
// to the radio's own data, two records of 6000 bytes could not be rewritten.
inline constexpr std::size_t kMaxStoredConfigBytes = 5500;

// Two named records in nonvolatile storage (NVS on the ESP32).
class ConfigFlash {
 public:
  enum class ReadStatus {
    Stored,  // `record` is what the slot holds, intact or not
    Empty,   // confirmed: nothing is stored in that slot
    Failed,  // the slot could not be read and may hold a record
  };
  struct ReadResult {
    ReadStatus status = ReadStatus::Failed;
    std::string record;
  };
  virtual ~ConfigFlash() = default;
  virtual ReadResult read(std::size_t slot) = 0;
  virtual bool write(std::size_t slot, std::string_view record) = 0;
  virtual bool erase(std::size_t slot) = 0;
};

struct StoredConfig {
  enum class State {
    Empty,               // never configured
    Valid,
    NeedsAdminPassword,  // valid except that a recovery command removed it
    Invalid,             // intact, but not valid for this firmware
    Damaged,             // records exist, none is intact
    // At least one slot could not be read. What it holds may be newer than the
    // other slot, so nothing is used and nothing is written.
    Unreadable,
  };
  State state = State::Empty;
  // The stored settings, with secrets; an empty object when there are none.
  Json document = Json::object();
  std::optional<NodeConfig> config;  // Valid only
  std::vector<ConfigIssue> issues;   // Invalid only
};

const char* stored_config_state_name(StoredConfig::State state);

class ConfigStore {
 public:
  ConfigStore(ConfigFlash& flash, Role role, ConfigLimits limits = ConfigLimits{});

  // Reads flash. Call at start, and again while the state is Unreadable.
  const StoredConfig& load();
  const StoredConfig& current() const { return current_; }

  enum class CommitResult {
    Saved,
    Unchanged,     // the same configuration is already stored; nothing written
    TooLarge,
    WriteFailed,   // the previous configuration is still in force
  };
  // Makes a validated configuration the stored one. It takes effect at the next
  // start; current() keeps describing the running one.
  CommitResult commit(const NodeConfig& config);

  // The recovery command: removes the web administrator password and restores
  // the default setup access point password. Everything else stays.
  CommitResult reset_credentials();

  // Records written since start, for tests and the overview.
  std::uint32_t writes() const { return writes_; }

 private:
  CommitResult write_document(const Json& document);

  ConfigFlash& flash_;
  const Role role_;
  const ConfigLimits limits_;
  StoredConfig current_;
  std::string stored_text_;  // what the newest intact record holds
  std::optional<std::size_t> active_slot_;
  std::uint32_t generation_ = 0;
  std::uint32_t writes_ = 0;
};

// Exposed for tests: marker "OGC1", generation, length, JSON text, CRC-32 over
// everything before it; numbers most significant byte first.
std::string encode_config_record(std::uint32_t generation, std::string_view text);
struct ConfigRecord {
  std::uint32_t generation = 0;
  std::string text;
};
std::optional<ConfigRecord> decode_config_record(std::string_view record);

}  // namespace opengate

#endif  // OPENGATE_CONFIG_STORE_H

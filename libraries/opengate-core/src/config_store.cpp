#include "opengate/config_store.h"

#include <utility>

#include "opengate/crc32.h"

namespace opengate {
namespace {

constexpr char kMarker[] = "OGC1";
constexpr std::size_t kMarkerBytes = 4;
constexpr std::size_t kHeaderBytes = kMarkerBytes + 8;
constexpr std::size_t kCrcBytes = 4;

void append_u32(std::string& out, std::uint32_t value) {
  for (int shift = 24; shift >= 0; shift -= 8) {
    out.push_back(static_cast<char>(static_cast<std::uint8_t>(value >> shift)));
  }
}

std::uint32_t read_u32(std::string_view bytes) {
  std::uint32_t value = 0;
  for (std::size_t i = 0; i < 4; ++i) {
    value = (value << 8) | static_cast<std::uint8_t>(bytes[i]);
  }
  return value;
}

std::uint32_t crc_of(std::string_view bytes) {
  return crc32(reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size());
}

bool only_admin_password_missing(const Json& document, const std::vector<ConfigIssue>& issues) {
  return json_member(document, "web_admin_password") == nullptr && issues.size() == 1 &&
         issues.front().field == "web_admin_password";
}

}  // namespace

const char* stored_config_state_name(StoredConfig::State state) {
  switch (state) {
    case StoredConfig::State::Empty:
      return "empty";
    case StoredConfig::State::Valid:
      return "valid";
    case StoredConfig::State::NeedsAdminPassword:
      return "needs_admin_password";
    case StoredConfig::State::Invalid:
      return "invalid";
    case StoredConfig::State::Damaged:
      return "damaged";
    case StoredConfig::State::Unreadable:
      return "unreadable";
  }
  return "empty";
}

std::string encode_config_record(std::uint32_t generation, std::string_view text) {
  std::string out(kMarker, kMarkerBytes);
  out.reserve(kHeaderBytes + text.size() + kCrcBytes);
  append_u32(out, generation);
  append_u32(out, static_cast<std::uint32_t>(text.size()));
  out.append(text);
  append_u32(out, crc_of(out));
  return out;
}

std::optional<ConfigRecord> decode_config_record(std::string_view record) {
  if (record.size() < kHeaderBytes + kCrcBytes ||
      record.substr(0, kMarkerBytes) != std::string_view(kMarker, kMarkerBytes)) {
    return std::nullopt;
  }
  const std::string_view body = record.substr(0, record.size() - kCrcBytes);
  if (read_u32(record.substr(kMarkerBytes + 4)) != body.size() - kHeaderBytes ||
      read_u32(record.substr(body.size())) != crc_of(body)) {
    return std::nullopt;
  }
  return ConfigRecord{read_u32(record.substr(kMarkerBytes)),
                      std::string(body.substr(kHeaderBytes))};
}

ConfigStore::ConfigStore(ConfigFlash& flash, Role role, ConfigLimits limits)
    : flash_(flash), role_(role), limits_(std::move(limits)) {}

const StoredConfig& ConfigStore::load() {
  current_ = StoredConfig{};
  active_slot_.reset();
  stored_text_.clear();
  generation_ = 0;

  bool found_any = false;
  for (std::size_t slot = 0; slot < kConfigSlots; ++slot) {
    const ConfigFlash::ReadResult read = flash_.read(slot);
    if (read.status == ConfigFlash::ReadStatus::Failed) {
      active_slot_.reset();
      stored_text_.clear();
      generation_ = 0;
      current_.state = StoredConfig::State::Unreadable;
      return current_;
    }
    if (read.status == ConfigFlash::ReadStatus::Empty) {
      continue;
    }
    found_any = true;
    std::optional<ConfigRecord> record = decode_config_record(read.record);
    if (record && (!active_slot_ || record->generation > generation_)) {
      active_slot_ = slot;
      generation_ = record->generation;
      stored_text_ = std::move(record->text);
    }
  }
  if (!active_slot_) {
    current_.state = found_any ? StoredConfig::State::Damaged : StoredConfig::State::Empty;
    return current_;
  }

  JsonLimits json_limits;
  json_limits.max_bytes = kMaxStoredConfigBytes;
  JsonParseResult parsed = parse_json(stored_text_, json_limits);
  if (!parsed.ok() || !parsed.value.is_object()) {
    current_.state = StoredConfig::State::Damaged;
    return current_;
  }
  current_.document = std::move(parsed.value);
  ConfigParseResult result =
      parse_node_config(current_.document, role_, Platform::Esp32, limits_);
  if (result.ok()) {
    current_.state = StoredConfig::State::Valid;
    current_.config = std::move(result.config);
  } else if (only_admin_password_missing(current_.document, result.issues)) {
    current_.state = StoredConfig::State::NeedsAdminPassword;
  } else {
    current_.state = StoredConfig::State::Invalid;
    current_.issues = std::move(result.issues);
  }
  return current_;
}

ConfigStore::CommitResult ConfigStore::commit(const NodeConfig& config) {
  return write_document(node_config_to_json(config, SecretMode::Include));
}

ConfigStore::CommitResult ConfigStore::reset_credentials() {
  Json document = Json::object();
  for (auto it = current_.document.begin(); it != current_.document.end(); ++it) {
    if (it.key() != "web_admin_password" && it.key() != "setup_ap_password") {
      document[it.key()] = it.value();
    }
  }
  if (document.empty()) {
    return CommitResult::Unchanged;  // an unconfigured node already uses the defaults
  }
  return write_document(document);
}

ConfigStore::CommitResult ConfigStore::write_document(const Json& document) {
  if (current_.state == StoredConfig::State::Unreadable) {
    return CommitResult::WriteFailed;  // it could overwrite the only good record
  }
  std::string text = to_compact_json(document);
  if (text.size() > kMaxStoredConfigBytes) {
    return CommitResult::TooLarge;
  }
  if (active_slot_ && text == stored_text_) {
    return CommitResult::Unchanged;
  }
  // Slots are used in turn. The old record in this slot goes first, so that
  // storage never has to hold three records.
  const std::size_t slot = active_slot_ ? (*active_slot_ + 1) % kConfigSlots : 0;
  const std::string record = encode_config_record(generation_ + 1, text);
  ++writes_;
  flash_.erase(slot);  // an erase that failed shows below
  const bool written = flash_.write(slot, record);
  const ConfigFlash::ReadResult stored = flash_.read(slot);
  if (!written || stored.status != ConfigFlash::ReadStatus::Stored || stored.record != record) {
    flash_.erase(slot);  // never leave a half-trusted newer record behind
    return CommitResult::WriteFailed;
  }
  active_slot_ = slot;
  ++generation_;
  stored_text_ = std::move(text);
  return CommitResult::Saved;
}

}  // namespace opengate

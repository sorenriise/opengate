#include "opengate/credential_messages.h"

#include "opengate/base64.h"
#include "opengate/hex.h"
#include "opengate/json.h"
#include "opengate/topics.h"

namespace opengate {
namespace {

constexpr char kEncodingBase64[] = "base64";

std::optional<std::string> nonempty_string_member(const Json& object, std::string_view name) {
  const Json* value = json_member(object, name);
  if (value == nullptr) {
    return std::nullopt;
  }
  std::optional<std::string> text = json_string(*value);
  if (!text || text->empty()) {
    return std::nullopt;
  }
  return text;
}

std::optional<std::int64_t> timestamp_member(const Json& object) {
  const Json* value = json_member(object, "timestamp");
  if (value == nullptr) {
    return std::nullopt;
  }
  const std::optional<std::uint64_t> timestamp = json_safe_uint(*value);
  if (!timestamp) {
    return std::nullopt;
  }
  return static_cast<std::int64_t>(*timestamp);
}

bool timestamp_in_range(std::int64_t timestamp) {
  return timestamp >= 0 && static_cast<std::uint64_t>(timestamp) <= kJsonMaxSafeInteger;
}

}  // namespace

const char* code_block_error_name(CodeBlockError error) {
  switch (error) {
    case CodeBlockError::None:
      return "none";
    case CodeBlockError::NotJson:
      return "not_json";
    case CodeBlockError::NotObject:
      return "not_object";
    case CodeBlockError::UpdateId:
      return "update_id";
    case CodeBlockError::Timestamp:
      return "timestamp";
    case CodeBlockError::SourceNodeId:
      return "source_node_id";
    case CodeBlockError::Version:
      return "version";
    case CodeBlockError::BlockIndex:
      return "block_index";
    case CodeBlockError::Encoding:
      return "encoding";
    case CodeBlockError::Payload:
      return "payload";
    case CodeBlockError::Checksum:
      return "checksum";
    case CodeBlockError::ChecksumMismatch:
      return "checksum_mismatch";
    case CodeBlockError::MalformedEntry:
      return "malformed_entry";
  }
  return "unknown";
}

CodeBlockParseResult parse_code_block_message(std::string_view payload) {
  CodeBlockParseResult result;
  const auto fail = [&result](CodeBlockError error) {
    result.error = error;
    return result;
  };

  const JsonParseResult parsed = parse_json(payload);
  if (!parsed.ok()) {
    return fail(CodeBlockError::NotJson);
  }
  const Json& object = parsed.value;
  if (!object.is_object()) {
    return fail(CodeBlockError::NotObject);
  }

  CodeBlockMessage& message = result.message;
  if (std::optional<std::string> text = nonempty_string_member(object, "update_id")) {
    message.update_id = std::move(*text);
  } else {
    return fail(CodeBlockError::UpdateId);
  }
  if (const std::optional<std::int64_t> timestamp = timestamp_member(object)) {
    message.timestamp = *timestamp;
  } else {
    return fail(CodeBlockError::Timestamp);
  }
  if (std::optional<std::string> text = nonempty_string_member(object, "source_node_id")) {
    message.source_node_id = std::move(*text);
  } else {
    return fail(CodeBlockError::SourceNodeId);
  }
  if (std::optional<std::string> text = nonempty_string_member(object, "version")) {
    message.version = std::move(*text);
  } else {
    return fail(CodeBlockError::Version);
  }

  const Json* index_member = json_member(object, "block_index");
  const std::optional<std::int64_t> index =
      index_member != nullptr ? json_int(*index_member) : std::nullopt;
  if (!index || *index < 0 || *index >= static_cast<std::int64_t>(kBlockCount)) {
    return fail(CodeBlockError::BlockIndex);
  }
  message.block_index = static_cast<std::size_t>(*index);

  const Json* encoding_member = json_member(object, "encoding");
  const std::optional<std::string> encoding =
      encoding_member != nullptr ? json_string(*encoding_member) : std::nullopt;
  if (!encoding || *encoding != kEncodingBase64) {
    return fail(CodeBlockError::Encoding);
  }

  const Json* payload_member = json_member(object, "payload_200b");
  const std::optional<std::string> text =
      payload_member != nullptr ? json_string(*payload_member) : std::nullopt;
  if (!text || text->size() != kBlockBase64Length) {
    return fail(CodeBlockError::Payload);
  }
  const std::optional<std::size_t> decoded =
      base64_decode(*text, message.bytes.data(), message.bytes.size());
  if (!decoded || *decoded != kBlockSizeBytes) {
    return fail(CodeBlockError::Payload);
  }

  const Json* checksum_member = json_member(object, "checksum");
  const std::optional<std::string> checksum =
      checksum_member != nullptr ? json_string(*checksum_member) : std::nullopt;
  std::uint8_t checksum_bytes[4];
  if (!checksum || !from_hex_lower(*checksum, checksum_bytes, sizeof(checksum_bytes))) {
    return fail(CodeBlockError::Checksum);
  }
  if (*checksum != crc32_to_hex(block_crc32(message.bytes))) {
    return fail(CodeBlockError::ChecksumMismatch);
  }
  if (first_malformed_slot(message.bytes)) {
    return fail(CodeBlockError::MalformedEntry);
  }
  return result;
}

std::optional<std::string> serialize_code_block_message(const CodeBlockMessage& message) {
  if (message.update_id.empty() || message.source_node_id.empty() || message.version.empty() ||
      !timestamp_in_range(message.timestamp) || message.block_index >= kBlockCount ||
      first_malformed_slot(message.bytes)) {
    return std::nullopt;
  }
  Json object = Json::object();
  object["update_id"] = message.update_id;
  object["timestamp"] = message.timestamp;
  object["source_node_id"] = message.source_node_id;
  object["version"] = message.version;
  object["block_index"] = message.block_index;
  object["encoding"] = kEncodingBase64;
  object["payload_200b"] = base64_encode(message.bytes.data(), message.bytes.size());
  object["checksum"] = crc32_to_hex(block_crc32(message.bytes));
  return to_compact_json(object);
}

const char* inventory_error_name(InventoryError error) {
  switch (error) {
    case InventoryError::None:
      return "none";
    case InventoryError::NotJson:
      return "not_json";
    case InventoryError::NotObject:
      return "not_object";
    case InventoryError::Timestamp:
      return "timestamp";
    case InventoryError::ValidatorId:
      return "validator_id";
    case InventoryError::Digests:
      return "block_sha256";
  }
  return "unknown";
}

InventoryParseResult parse_inventory_message(std::string_view payload) {
  InventoryParseResult result;
  const auto fail = [&result](InventoryError error) {
    result.error = error;
    return result;
  };

  const JsonParseResult parsed = parse_json(payload);
  if (!parsed.ok()) {
    return fail(InventoryError::NotJson);
  }
  const Json& object = parsed.value;
  if (!object.is_object()) {
    return fail(InventoryError::NotObject);
  }
  if (const std::optional<std::int64_t> timestamp = timestamp_member(object)) {
    result.message.timestamp = *timestamp;
  } else {
    return fail(InventoryError::Timestamp);
  }
  std::optional<std::string> validator_id = nonempty_string_member(object, "validator_id");
  if (!validator_id || !is_valid_identifier(*validator_id)) {
    return fail(InventoryError::ValidatorId);
  }
  result.message.validator_id = std::move(*validator_id);

  const Json* digests = json_member(object, "block_sha256");
  if (digests == nullptr || !digests->is_array() || digests->size() != kBlockCount) {
    return fail(InventoryError::Digests);
  }
  std::size_t index = 0;
  for (const Json& element : *digests) {
    const std::optional<std::string> text = json_string(element);
    Sha256Digest& digest = result.message.digests[index++];
    if (!text || !from_hex_lower(*text, digest.data(), digest.size())) {
      return fail(InventoryError::Digests);
    }
  }
  return result;
}

std::optional<std::string> serialize_inventory_message(const InventoryMessage& message) {
  if (!is_valid_identifier(message.validator_id) || !timestamp_in_range(message.timestamp)) {
    return std::nullopt;
  }
  Json digests = Json::array();
  for (const Sha256Digest& digest : message.digests) {
    digests.push_back(to_hex_lower(digest.data(), digest.size()));
  }
  Json object = Json::object();
  object["timestamp"] = message.timestamp;
  object["validator_id"] = message.validator_id;
  object["block_sha256"] = std::move(digests);
  return to_compact_json(object);
}

}  // namespace opengate

// Wire messages of the credential data plane (REQ-KEYCODE-VALIDATOR §3.1 and
// §3.3): the full-block message and the Validator inventory. Each encoding
// and validation rule exists once, here, for both the Validator and the Code
// Manager.
#ifndef OPENGATE_CREDENTIAL_MESSAGES_H
#define OPENGATE_CREDENTIAL_MESSAGES_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "opengate/credential.h"

namespace opengate {

// --- hoa/gate/<area>/auth/codes/block ---------------------------------------

struct CodeBlockMessage {
  std::string update_id;       // unique per logical publication
  std::int64_t timestamp = 0;  // UTC epoch milliseconds
  std::string source_node_id;
  std::string version;         // opaque source revision
  std::size_t block_index = 0; // 0-49
  BlockBytes bytes{};
};

enum class CodeBlockError {
  None,
  NotJson,       // not one JSON value, invalid UTF-8, duplicate member, too large or deep
  NotObject,
  UpdateId,      // missing, not a string, or empty
  Timestamp,     // missing or not an integer 0 .. 2^53 - 1
  SourceNodeId,
  Version,
  BlockIndex,    // missing, not an integer, or outside 0-49
  Encoding,      // missing or not exactly "base64"
  Payload,       // missing, not standard padded canonical Base64, or not 200 bytes
  Checksum,      // missing or not eight lowercase hex digits
  ChecksumMismatch,
  MalformedEntry,  // a word that is neither unused nor a valid entry
};

// A stable lowercase name for diagnostics, e.g. "checksum_mismatch".
const char* code_block_error_name(CodeBlockError error);

struct CodeBlockParseResult {
  CodeBlockMessage message;  // meaningful only when ok()
  CodeBlockError error = CodeBlockError::None;
  bool ok() const { return error == CodeBlockError::None; }
};

// Validates a received payload completely: field types and values, Base64,
// length, checksum and every entry. Unknown members are ignored.
CodeBlockParseResult parse_code_block_message(std::string_view payload);

// The message as compact JSON with `encoding` "base64" and the CRC-32 of the
// bytes. nullopt when a field breaks the contract (empty string, index or
// timestamp out of range, malformed entry).
std::optional<std::string> serialize_code_block_message(const CodeBlockMessage& message);

// --- hoa/gate/<area>/auth/codes/inventory/<validator_id> --------------------

using InventoryDigests = std::array<Sha256Digest, kBlockCount>;

struct InventoryMessage {
  std::int64_t timestamp = 0;  // UTC epoch milliseconds
  std::string validator_id;    // equals the topic suffix
  InventoryDigests digests{};  // element i describes active block i
};

enum class InventoryError {
  None,
  NotJson,
  NotObject,
  Timestamp,
  ValidatorId,  // missing, not a string, or not a valid node identifier
  Digests,      // missing, not an array of exactly 50, or an element that is not
                // 64 lowercase hex digits
};

const char* inventory_error_name(InventoryError error);

struct InventoryParseResult {
  InventoryMessage message;  // meaningful only when ok()
  InventoryError error = InventoryError::None;
  bool ok() const { return error == InventoryError::None; }
};

InventoryParseResult parse_inventory_message(std::string_view payload);

// Compact JSON, at most 3,479 bytes. nullopt for an invalid validator_id or a
// timestamp out of range.
std::optional<std::string> serialize_inventory_message(const InventoryMessage& message);

}  // namespace opengate

#endif  // OPENGATE_CREDENTIAL_MESSAGES_H

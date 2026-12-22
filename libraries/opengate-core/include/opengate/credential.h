// Packed credential entries and 200-byte blocks (REQ-KEYCODE-VALIDATOR §2).
//
// The one implementation of the entry encoding, used by the Validator and the
// Code Manager.
#ifndef OPENGATE_CREDENTIAL_H
#define OPENGATE_CREDENTIAL_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "opengate/credential_constants.h"
#include "opengate/sha256.h"

namespace opengate {

// The raw bytes of one block: 50 big-endian 32-bit words.
using BlockBytes = std::array<std::uint8_t, kBlockSizeBytes>;

inline constexpr std::uint32_t kEntryMetaMask = 0xFFC00000u;
inline constexpr unsigned kEntryMetaShift = 22;
inline constexpr std::uint32_t kEntryLengthMask = 0x00300000u;
inline constexpr unsigned kEntryLengthShift = 20;
inline constexpr std::uint32_t kEntryCodeMask = 0x000FFFFFu;
// A word with none of these bits set is an unused slot.
inline constexpr std::uint32_t kEntryUsedMask = 0xFFF00000u;
inline constexpr std::uint16_t kEntryMetaMax = 1023;

inline constexpr std::size_t kCodeMinDigits = 4;
inline constexpr std::size_t kCodeMaxDigits = 6;

// An access code as it is matched: its original number of digits and its
// base-10 value. "0042" and "00042" are different codes.
struct CodeValue {
  std::uint8_t digits = 0;  // 4, 5 or 6
  std::uint32_t value = 0;  // 0 .. 10^digits - 1

  friend bool operator==(const CodeValue& a, const CodeValue& b) {
    return a.digits == b.digits && a.value == b.value;
  }
  friend bool operator!=(const CodeValue& a, const CodeValue& b) { return !(a == b); }
};

// Largest value of a code with `digits` digits (9999, 99999, 999999); 0 for
// any other number of digits.
std::uint32_t code_max_value(std::size_t digits);

// A code from its text: exactly 4-6 ASCII decimal digits, nothing else.
std::optional<CodeValue> parse_code(std::string_view text);

// (entry_meta << 22) | (length_flag << 20) | code_value, or nullopt when the
// metadata, the number of digits or the value is out of range.
std::optional<std::uint32_t> pack_entry(std::uint16_t entry_meta, CodeValue code);

enum class EntryKind {
  Unused,     // (word & 0xFFF00000) == 0: never matches
  Valid,
  Malformed,  // zero length flag, or a value too large for its length
};

struct Entry {
  EntryKind kind = EntryKind::Unused;
  std::uint16_t entry_meta = 0;  // meaningful for Valid only
  CodeValue code;                // meaningful for Valid only
};

Entry decode_entry(std::uint32_t word);

// The word in `slot` (0-49), read and written most significant byte first.
std::uint32_t block_word(const BlockBytes& block, std::size_t slot);
void set_block_word(BlockBytes& block, std::size_t slot, std::uint32_t word);

// The first malformed slot, or nullopt when every word is unused or valid.
std::optional<std::size_t> first_malformed_slot(const BlockBytes& block);

struct BlockMatch {
  std::size_t slot = 0;
  std::uint16_t entry_meta = 0;
};

// The lowest slot holding `code` (same number of digits and same value).
// Unused and malformed words never match.
std::optional<BlockMatch> find_code_in_block(const BlockBytes& block, CodeValue code);

bool block_is_empty(const BlockBytes& block);  // 200 zero bytes

// SHA-256 and CRC-32/ISO-HDLC over exactly the 200 raw bytes.
Sha256Digest block_digest(const BlockBytes& block);
std::uint32_t block_crc32(const BlockBytes& block);

// Digest of the empty block (200 zero bytes), computed once.
const Sha256Digest& empty_block_digest();

}  // namespace opengate

#endif  // OPENGATE_CREDENTIAL_H

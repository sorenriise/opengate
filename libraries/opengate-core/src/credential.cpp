#include "opengate/credential.h"

#include "opengate/crc32.h"

namespace opengate {

std::uint32_t code_max_value(std::size_t digits) {
  switch (digits) {
    case 4:
      return 9999u;
    case 5:
      return 99999u;
    case 6:
      return 999999u;
    default:
      return 0u;
  }
}

std::optional<CodeValue> parse_code(std::string_view text) {
  if (text.size() < kCodeMinDigits || text.size() > kCodeMaxDigits) {
    return std::nullopt;
  }
  std::uint32_t value = 0;
  for (const char c : text) {
    if (c < '0' || c > '9') {
      return std::nullopt;
    }
    value = value * 10u + static_cast<std::uint32_t>(c - '0');
  }
  return CodeValue{static_cast<std::uint8_t>(text.size()), value};
}

std::optional<std::uint32_t> pack_entry(std::uint16_t entry_meta, CodeValue code) {
  if (entry_meta > kEntryMetaMax || code.digits < kCodeMinDigits ||
      code.digits > kCodeMaxDigits || code.value > code_max_value(code.digits)) {
    return std::nullopt;
  }
  const std::uint32_t length_flag = static_cast<std::uint32_t>(code.digits) - 3u;
  return (static_cast<std::uint32_t>(entry_meta) << kEntryMetaShift) |
         (length_flag << kEntryLengthShift) | code.value;
}

Entry decode_entry(std::uint32_t word) {
  Entry entry;
  if ((word & kEntryUsedMask) == 0) {
    entry.kind = EntryKind::Unused;
    return entry;
  }
  const std::uint32_t length_flag = (word & kEntryLengthMask) >> kEntryLengthShift;
  const std::uint32_t value = word & kEntryCodeMask;
  if (length_flag == 0 || value > code_max_value(length_flag + 3u)) {
    entry.kind = EntryKind::Malformed;
    return entry;
  }
  entry.kind = EntryKind::Valid;
  entry.entry_meta = static_cast<std::uint16_t>((word & kEntryMetaMask) >> kEntryMetaShift);
  entry.code = CodeValue{static_cast<std::uint8_t>(length_flag + 3u), value};
  return entry;
}

std::uint32_t block_word(const BlockBytes& block, std::size_t slot) {
  const std::size_t at = slot * 4;
  return (static_cast<std::uint32_t>(block[at]) << 24) |
         (static_cast<std::uint32_t>(block[at + 1]) << 16) |
         (static_cast<std::uint32_t>(block[at + 2]) << 8) |
         static_cast<std::uint32_t>(block[at + 3]);
}

void set_block_word(BlockBytes& block, std::size_t slot, std::uint32_t word) {
  const std::size_t at = slot * 4;
  block[at] = static_cast<std::uint8_t>(word >> 24);
  block[at + 1] = static_cast<std::uint8_t>(word >> 16);
  block[at + 2] = static_cast<std::uint8_t>(word >> 8);
  block[at + 3] = static_cast<std::uint8_t>(word);
}

std::optional<std::size_t> first_malformed_slot(const BlockBytes& block) {
  for (std::size_t slot = 0; slot < kEntriesPerBlock; ++slot) {
    if (decode_entry(block_word(block, slot)).kind == EntryKind::Malformed) {
      return slot;
    }
  }
  return std::nullopt;
}

std::optional<BlockMatch> find_code_in_block(const BlockBytes& block, CodeValue code) {
  for (std::size_t slot = 0; slot < kEntriesPerBlock; ++slot) {
    const Entry entry = decode_entry(block_word(block, slot));
    if (entry.kind == EntryKind::Valid && entry.code == code) {
      return BlockMatch{slot, entry.entry_meta};
    }
  }
  return std::nullopt;
}

bool block_is_empty(const BlockBytes& block) {
  for (const std::uint8_t byte : block) {
    if (byte != 0) {
      return false;
    }
  }
  return true;
}

Sha256Digest block_digest(const BlockBytes& block) { return sha256(block.data(), block.size()); }

std::uint32_t block_crc32(const BlockBytes& block) { return crc32(block.data(), block.size()); }

const Sha256Digest& empty_block_digest() {
  static const Sha256Digest digest = block_digest(BlockBytes{});
  return digest;
}

}  // namespace opengate

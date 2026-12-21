// Packed entries and blocks (REQ-KEYCODE-VALIDATOR §2 and §6, unit tests).
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "opengate/code_manager.h"
#include "opengate/credential.h"
#include "opengate/hex.h"
#include "opengate/posix/file_io.h"

namespace {

using namespace opengate;

CodeValue code(const std::string& text) {
  const std::optional<CodeValue> parsed = parse_code(text);
  EXPECT_TRUE(parsed.has_value()) << text;
  return parsed.value_or(CodeValue{});
}

std::uint32_t packed(std::uint16_t meta, const std::string& text) {
  const std::optional<std::uint32_t> word = pack_entry(meta, code(text));
  EXPECT_TRUE(word.has_value()) << text;
  return word.value_or(0);
}

BlockBytes fixture_block(const std::string& name) {
  const auto bytes = posix::read_file(std::string(OPENGATE_FIXTURE_DIR) + "/blocks/" + name);
  BlockBytes block{};
  EXPECT_TRUE(bytes && bytes->size() == block.size()) << name;
  if (bytes && bytes->size() == block.size()) {
    std::copy(bytes->begin(), bytes->end(), block.begin());
  }
  return block;
}

TEST(Credential, MasksAndShiftsAreTheSpecifiedOnes) {
  EXPECT_EQ(kEntryMetaMask, 0xFFC00000u);
  EXPECT_EQ(kEntryMetaShift, 22u);
  EXPECT_EQ(kEntryLengthMask, 0x00300000u);
  EXPECT_EQ(kEntryLengthShift, 20u);
  EXPECT_EQ(kEntryCodeMask, 0x000FFFFFu);
  EXPECT_EQ(kEntryMetaMask | kEntryLengthMask | kEntryCodeMask, 0xFFFFFFFFu);
  EXPECT_EQ(kEntryMetaMask & kEntryLengthMask, 0u);
  EXPECT_EQ(kEntryLengthMask & kEntryCodeMask, 0u);
  EXPECT_EQ(kEntriesPerBlock * 4, kBlockSizeBytes);
  EXPECT_EQ(kBlockCount * kEntriesPerBlock, 2500u);
}

TEST(Credential, CanonicalVectors) {
  EXPECT_EQ(packed(1, "1882"), 0x0050075Au);
  EXPECT_EQ(packed(2, "111222"), 0x00B1B276u);

  BlockBytes block{};
  set_block_word(block, 0, 0x0050075Au);
  set_block_word(block, 1, 0x00B1B276u);
  // Big-endian on the wire, whatever the host's byte order.
  EXPECT_EQ(to_hex_lower(block.data(), 12), "0050075a00b1b27600000000");
  EXPECT_EQ(block_word(block, 0), 0x0050075Au);
  EXPECT_EQ(block_word(block, 1), 0x00B1B276u);
  EXPECT_EQ(block_word(block, 49), 0u);

  EXPECT_EQ(block, fixture_block("block0.bin"));
  EXPECT_EQ(make_stub_block0(), fixture_block("block0.bin"));
  EXPECT_EQ(crc32_to_hex(block_crc32(block)), "3b90b063");
  EXPECT_EQ(to_hex_lower(block_digest(block).data(), kSha256DigestSize),
            "9f3e44e08165fab59a912d82bbad02858bfdc038125950ca6cdf508f35371bb0");

  const BlockBytes empty{};
  EXPECT_EQ(empty, fixture_block("empty.bin"));
  EXPECT_TRUE(block_is_empty(empty));
  EXPECT_FALSE(block_is_empty(block));
  EXPECT_EQ(crc32_to_hex(block_crc32(empty)), "c971a876");
  EXPECT_EQ(to_hex_lower(empty_block_digest().data(), kSha256DigestSize),
            "6d9c54dee5660c46886f32d80e57e9dd0ffa57ee0cd2a762b036d9c8e0c3a33a");
  EXPECT_EQ(block_digest(empty), empty_block_digest());
}

TEST(Credential, StubBlock0HasTwoEntriesAndFortyEightZeroWords) {
  const BlockBytes block = make_stub_block0();
  const Entry first = decode_entry(block_word(block, 0));
  ASSERT_EQ(first.kind, EntryKind::Valid);
  EXPECT_EQ(first.entry_meta, 1);
  EXPECT_EQ(first.code, code("1882"));
  const Entry second = decode_entry(block_word(block, 1));
  ASSERT_EQ(second.kind, EntryKind::Valid);
  EXPECT_EQ(second.entry_meta, 2);
  EXPECT_EQ(second.code, code("111222"));
  for (std::size_t slot = 2; slot < kEntriesPerBlock; ++slot) {
    EXPECT_EQ(block_word(block, slot), 0u) << slot;
  }
}

TEST(Credential, ParseCodeAcceptsOnlyFourToSixAsciiDigits) {
  EXPECT_EQ(code("1882"), (CodeValue{4, 1882}));
  EXPECT_EQ(code("0000"), (CodeValue{4, 0}));
  EXPECT_EQ(code("9999"), (CodeValue{4, 9999}));
  EXPECT_EQ(code("00042"), (CodeValue{5, 42}));
  EXPECT_EQ(code("99999"), (CodeValue{5, 99999}));
  EXPECT_EQ(code("000000"), (CodeValue{6, 0}));
  EXPECT_EQ(code("999999"), (CodeValue{6, 999999}));

  for (const char* bad : {"", "1", "123", "1234567", "12a4", "12 4", " 1234", "1234 ", "1234#",
                          "+1234", "-1234", "12.34", "0x12", "１２３４"}) {
    EXPECT_FALSE(parse_code(bad).has_value()) << bad;
  }
  EXPECT_FALSE(parse_code(std::string_view("12\0004", 4)).has_value());
}

TEST(Credential, PackChecksRangesAndCoversEveryLengthFlag) {
  EXPECT_EQ(packed(0, "0000"), 0x00100000u);
  EXPECT_EQ(packed(0, "00000"), 0x00200000u);
  EXPECT_EQ(packed(0, "000000"), 0x00300000u);
  EXPECT_EQ(packed(1023, "9999"), 0xFFC00000u | 0x00100000u | 9999u);
  EXPECT_EQ(packed(1023, "99999"), 0xFFC00000u | 0x00200000u | 99999u);
  EXPECT_EQ(packed(1023, "999999"), 0xFFC00000u | 0x00300000u | 999999u);

  EXPECT_FALSE(pack_entry(1024, code("1234")).has_value());
  EXPECT_FALSE(pack_entry(1, CodeValue{3, 123}).has_value());
  EXPECT_FALSE(pack_entry(1, CodeValue{7, 1234567}).has_value());
  EXPECT_FALSE(pack_entry(1, CodeValue{4, 10000}).has_value());
  EXPECT_FALSE(pack_entry(1, CodeValue{5, 100000}).has_value());
  EXPECT_FALSE(pack_entry(1, CodeValue{6, 1000000}).has_value());
}

TEST(Credential, DecodeRoundTripsAndClassifiesWords) {
  for (const std::uint16_t meta : std::initializer_list<std::uint16_t>{0, 1, 511, 1023}) {
    for (const char* text : {"0000", "0042", "9999", "00000", "00042", "99999", "000000",
                             "000042", "999999"}) {
      const Entry entry = decode_entry(packed(meta, text));
      ASSERT_EQ(entry.kind, EntryKind::Valid) << text;
      EXPECT_EQ(entry.entry_meta, meta);
      EXPECT_EQ(entry.code, code(text));
    }
  }
  // Unused: top twelve bits zero, whatever the low bits are.
  EXPECT_EQ(decode_entry(0x00000000u).kind, EntryKind::Unused);
  EXPECT_EQ(decode_entry(0x000FFFFFu).kind, EntryKind::Unused);
  EXPECT_EQ(decode_entry(0x0000075Au).kind, EntryKind::Unused);
  // Malformed: metadata with a zero length flag, or a value too large.
  EXPECT_EQ(decode_entry(0x00400000u).kind, EntryKind::Malformed);
  EXPECT_EQ(decode_entry(0xFFC0075Au).kind, EntryKind::Malformed);
  EXPECT_EQ(decode_entry(0x00100000u | 10000u).kind, EntryKind::Malformed);
  EXPECT_EQ(decode_entry(0x00200000u | 100000u).kind, EntryKind::Malformed);
  EXPECT_EQ(decode_entry(0x00300000u | 1000000u).kind, EntryKind::Malformed);
  EXPECT_EQ(decode_entry(0x003FFFFFu).kind, EntryKind::Malformed);
  // The largest values are valid.
  EXPECT_EQ(decode_entry(0x00100000u | 9999u).kind, EntryKind::Valid);
  EXPECT_EQ(decode_entry(0x00300000u | 999999u).kind, EntryKind::Valid);
}

TEST(Credential, MatchingNeedsTheSameLengthAndValue) {
  BlockBytes block{};
  set_block_word(block, 3, packed(7, "0042"));
  set_block_word(block, 10, packed(8, "000042"));
  set_block_word(block, 11, 0x0000002Au);  // unused word with the value 42 in its low bits

  const std::optional<BlockMatch> four = find_code_in_block(block, code("0042"));
  ASSERT_TRUE(four.has_value());
  EXPECT_EQ(four->slot, 3u);
  EXPECT_EQ(four->entry_meta, 7);
  const std::optional<BlockMatch> six = find_code_in_block(block, code("000042"));
  ASSERT_TRUE(six.has_value());
  EXPECT_EQ(six->slot, 10u);
  EXPECT_EQ(six->entry_meta, 8);
  // Same number, another length: a different code.
  EXPECT_FALSE(find_code_in_block(block, code("00042")).has_value());
  EXPECT_FALSE(find_code_in_block(block, code("0043")).has_value());
  // An empty block matches nothing, not even code 0000.
  EXPECT_FALSE(find_code_in_block(BlockBytes{}, code("0000")).has_value());
  EXPECT_FALSE(find_code_in_block(BlockBytes{}, code("000000")).has_value());
}

TEST(Credential, DuplicateInOneBlockMatchesTheLowestSlotAndIgnoresMetadata) {
  BlockBytes block{};
  set_block_word(block, 20, packed(5, "4711"));
  set_block_word(block, 4, packed(9, "4711"));
  set_block_word(block, 49, packed(1, "4711"));
  const std::optional<BlockMatch> match = find_code_in_block(block, code("4711"));
  ASSERT_TRUE(match.has_value());
  EXPECT_EQ(match->slot, 4u);
  EXPECT_EQ(match->entry_meta, 9);
}

TEST(Credential, MalformedSlotIsFoundAndNeverMatches) {
  BlockBytes block = make_stub_block0();
  EXPECT_FALSE(first_malformed_slot(block).has_value());
  EXPECT_FALSE(first_malformed_slot(BlockBytes{}).has_value());
  set_block_word(block, 49, 0x00400000u);
  EXPECT_EQ(first_malformed_slot(block), 49u);
  set_block_word(block, 7, 0x00100000u | 10000u);
  EXPECT_EQ(first_malformed_slot(block), 7u);
  EXPECT_FALSE(find_code_in_block(block, CodeValue{4, 10000}).has_value());

  // A full block of maximum values is well formed.
  BlockBytes full{};
  for (std::size_t slot = 0; slot < kEntriesPerBlock; ++slot) {
    set_block_word(full, slot, packed(1023, "999999"));
  }
  EXPECT_FALSE(first_malformed_slot(full).has_value());
}

TEST(Credential, HexDecodingIsStrict) {
  std::uint8_t out[4] = {};
  ASSERT_TRUE(from_hex_lower("3b90b063", out, 4));
  EXPECT_EQ(to_hex_lower(out, 4), "3b90b063");
  EXPECT_FALSE(from_hex_lower("3B90B063", out, 4));
  EXPECT_FALSE(from_hex_lower("3b90b06", out, 4));
  EXPECT_FALSE(from_hex_lower("3b90b0630", out, 4));
  EXPECT_FALSE(from_hex_lower("3b90b06g", out, 4));
  EXPECT_FALSE(from_hex_lower("0x90b063", out, 4));
  EXPECT_TRUE(from_hex_lower("", out, 0));
}

}  // namespace

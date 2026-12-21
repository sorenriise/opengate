#include <cstdint>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "opengate/crc32.h"

namespace {

std::uint32_t crc_of(std::string_view text) {
  return opengate::crc32(reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
}

}  // namespace

// REQ-KEYCODE-VALIDATOR §3.1 check vector.
TEST(Crc32, CheckVector) { EXPECT_EQ(crc_of("123456789"), 0xCBF43926u); }

TEST(Crc32, EmptyInput) {
  EXPECT_EQ(opengate::crc32(nullptr, 0), 0x00000000u);
  EXPECT_EQ(crc_of(""), 0x00000000u);
}

TEST(Crc32, KnownValues) {
  EXPECT_EQ(crc_of("a"), 0xE8B7BE43u);
  EXPECT_EQ(crc_of("The quick brown fox jumps over the lazy dog"), 0x414FA339u);
}

TEST(Crc32, SingleZeroByteDiffersFromEmpty) {
  const std::uint8_t zero = 0;
  EXPECT_EQ(opengate::crc32(&zero, 1), 0xD202EF8Du);
}

// REQ-CODE-MANAGER §3.1: checksum of a 200-byte zero block.
TEST(Crc32, EmptyBlock) {
  const std::vector<std::uint8_t> block(200, 0);
  EXPECT_EQ(opengate::crc32(block.data(), block.size()), 0xC971A876u);
}

TEST(Crc32, DetectsSingleBitChange) {
  std::vector<std::uint8_t> block(200, 0);
  const std::uint32_t before = opengate::crc32(block.data(), block.size());
  block[199] ^= 0x01u;
  EXPECT_NE(opengate::crc32(block.data(), block.size()), before);
}

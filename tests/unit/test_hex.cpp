#include <cstdint>

#include <gtest/gtest.h>

#include "opengate/hex.h"

TEST(Hex, LowercaseTwoDigitsPerByte) {
  const std::uint8_t bytes[] = {0x00, 0x0f, 0xa5, 0xff};
  EXPECT_EQ(opengate::to_hex_lower(bytes, sizeof(bytes)), "000fa5ff");
}

TEST(Hex, EmptyInput) { EXPECT_EQ(opengate::to_hex_lower(nullptr, 0), ""); }

TEST(Hex, Crc32IsEightDigitsMostSignificantFirst) {
  EXPECT_EQ(opengate::crc32_to_hex(0x3B90B063u), "3b90b063");
  EXPECT_EQ(opengate::crc32_to_hex(0x00000001u), "00000001");
  EXPECT_EQ(opengate::crc32_to_hex(0u), "00000000");
}

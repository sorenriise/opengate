#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "opengate/base64.h"

namespace {

std::string encode(std::string_view text) {
  return opengate::base64_encode(reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
}

// Decodes into a generous buffer; nullopt when the text is rejected.
std::optional<std::string> decode(std::string_view text) {
  std::array<std::uint8_t, 512> buffer{};
  const std::optional<std::size_t> size =
      opengate::base64_decode(text, buffer.data(), buffer.size());
  if (!size) {
    return std::nullopt;
  }
  return std::string(reinterpret_cast<const char*>(buffer.data()), *size);
}

}  // namespace

// RFC 4648 §10 test vectors.
TEST(Base64, Rfc4648Vectors) {
  const std::pair<const char*, const char*> vectors[] = {
      {"", ""},           {"f", "Zg=="},         {"fo", "Zm8="},        {"foo", "Zm9v"},
      {"foob", "Zm9vYg=="}, {"fooba", "Zm9vYmE="}, {"foobar", "Zm9vYmFy"}};
  for (const auto& [plain, encoded] : vectors) {
    EXPECT_EQ(encode(plain), encoded);
    EXPECT_EQ(decode(encoded), std::optional<std::string>(plain));
  }
}

TEST(Base64, EncodedSize) {
  EXPECT_EQ(opengate::base64_encoded_size(0), 0u);
  EXPECT_EQ(opengate::base64_encoded_size(1), 4u);
  EXPECT_EQ(opengate::base64_encoded_size(3), 4u);
  EXPECT_EQ(opengate::base64_encoded_size(4), 8u);
  EXPECT_EQ(opengate::base64_encoded_size(200), 268u);  // one credential block
}

TEST(Base64, AllByteValuesRoundTrip) {
  std::vector<std::uint8_t> bytes(256);
  for (std::size_t i = 0; i < bytes.size(); ++i) {
    bytes[i] = static_cast<std::uint8_t>(i);
  }
  const std::string text = opengate::base64_encode(bytes.data(), bytes.size());
  std::vector<std::uint8_t> back(256);
  const std::optional<std::size_t> size = opengate::base64_decode(text, back.data(), back.size());
  ASSERT_TRUE(size.has_value());
  EXPECT_EQ(*size, 256u);
  EXPECT_EQ(back, bytes);
}

TEST(Base64, UsesStandardAlphabet) {
  const std::uint8_t bytes[] = {0xfb, 0xff, 0xfe};
  EXPECT_EQ(opengate::base64_encode(bytes, sizeof(bytes)), "+//+");
  EXPECT_EQ(decode("+//+"), std::optional<std::string>("\xfb\xff\xfe"));
}

TEST(Base64, RejectsUrlSafeAlphabet) {
  EXPECT_FALSE(decode("-__-").has_value());
  EXPECT_FALSE(decode("Zm9_").has_value());
}

TEST(Base64, RejectsMissingPadding) {
  EXPECT_FALSE(decode("Zg").has_value());
  EXPECT_FALSE(decode("Zm8").has_value());
  EXPECT_FALSE(decode("Zg=").has_value());
}

TEST(Base64, RejectsMisplacedOrExcessPadding) {
  EXPECT_FALSE(decode("=").has_value());
  EXPECT_FALSE(decode("====").has_value());
  EXPECT_FALSE(decode("Z===").has_value());
  EXPECT_FALSE(decode("Zg==Zg==").has_value());
  EXPECT_FALSE(decode("Z=g=").has_value());
  EXPECT_FALSE(decode("=Zg=").has_value());
  EXPECT_FALSE(decode("Zm9v====").has_value());
}

TEST(Base64, RejectsWhitespaceAndOtherCharacters) {
  EXPECT_FALSE(decode("Zm9v\n").has_value());
  EXPECT_FALSE(decode("Zm 9v").has_value());
  EXPECT_FALSE(decode(" Zm9v").has_value());
  EXPECT_FALSE(decode("Zm9v\r\nYmFy").has_value());
  EXPECT_FALSE(decode("Zm9*").has_value());
  EXPECT_FALSE(decode(std::string_view("Zm9\0", 4)).has_value());
  EXPECT_FALSE(decode("Zm\xc3\xa9").has_value());
}

// Unused trailing bits must be zero: "Zh==" and "Zm9=" decode to the same
// bytes as "Zg==" and "Zm8=" in a lax decoder.
TEST(Base64, RejectsNoncanonicalTrailingBits) {
  EXPECT_FALSE(decode("Zh==").has_value());
  EXPECT_FALSE(decode("Zm9=").has_value());
  EXPECT_TRUE(decode("Zg==").has_value());
  EXPECT_TRUE(decode("Zm8=").has_value());
}

TEST(Base64, RejectsOutputLargerThanCapacity) {
  std::array<std::uint8_t, 3> small{};
  EXPECT_EQ(opengate::base64_decode("Zm9v", small.data(), small.size()),
            std::optional<std::size_t>(3u));
  EXPECT_FALSE(opengate::base64_decode("Zm9vYg==", small.data(), small.size()).has_value());
  EXPECT_EQ(opengate::base64_decode("", nullptr, 0), std::optional<std::size_t>(0u));
}

// The canonical credential-block fixtures agree with the values published in
// REQ-KEYCODE-VALIDATOR §2 and §3 and REQ-CODE-MANAGER §3.1, as computed by
// the portable core. scripts/check_fixtures.py repeats the check with an
// unrelated implementation.
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "opengate/base64.h"
#include "opengate/crc32.h"
#include "opengate/credential_constants.h"
#include "opengate/hex.h"
#include "opengate/posix/file_io.h"
#include "opengate/sha256.h"

namespace {

const std::string kBlocks = std::string(OPENGATE_FIXTURE_DIR) + "/blocks/";

std::vector<std::uint8_t> read_block(const std::string& name) {
  const auto bytes = opengate::posix::read_file(kBlocks + name);
  EXPECT_TRUE(bytes.has_value()) << "cannot read " << kBlocks << name;
  return bytes.value_or(std::vector<std::uint8_t>{});
}

// Text sidecar files hold one value followed by a newline.
std::string read_value(const std::string& name) {
  const std::vector<std::uint8_t> bytes = read_block(name);
  std::string text(bytes.begin(), bytes.end());
  while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) {
    text.pop_back();
  }
  return text;
}

std::string sha256_hex(const std::vector<std::uint8_t>& bytes) {
  const opengate::Sha256Digest digest = opengate::sha256(bytes.data(), bytes.size());
  return opengate::to_hex_lower(digest.data(), digest.size());
}

struct BlockCase {
  const char* name;
  const char* spec_crc32;
  const char* spec_sha256;
  std::string spec_base64;
};

const BlockCase kCases[] = {
    {"block0", "3b90b063", "9f3e44e08165fab59a912d82bbad02858bfdc038125950ca6cdf508f35371bb0",
     "AFAHWgCxsnY" + std::string(256, 'A') + "="},
    {"empty", "c971a876", "6d9c54dee5660c46886f32d80e57e9dd0ffa57ee0cd2a762b036d9c8e0c3a33a",
     std::string(267, 'A') + "="},
};

}  // namespace

TEST(FixtureBlocks, GeometryConstants) {
  EXPECT_EQ(opengate::kBlockSizeBytes, opengate::kEntriesPerBlock * 4);
  EXPECT_EQ(opengate::kBlockCount * opengate::kEntriesPerBlock, 2500u);
  EXPECT_EQ(opengate::base64_encoded_size(opengate::kBlockSizeBytes), opengate::kBlockBase64Length);
}

TEST(FixtureBlocks, Block0HasTheTwoSyntheticEntriesBigEndian) {
  const std::vector<std::uint8_t> block = read_block("block0.bin");
  ASSERT_EQ(block.size(), opengate::kBlockSizeBytes);
  // Slot 0: code 1882, metadata 1 -> 0x0050075A. Slot 1: code 111222,
  // metadata 2 -> 0x00B1B276. Most significant byte first.
  const std::array<std::uint8_t, 8> expected = {0x00, 0x50, 0x07, 0x5A, 0x00, 0xB1, 0xB2, 0x76};
  for (std::size_t i = 0; i < expected.size(); ++i) {
    EXPECT_EQ(block[i], expected[i]) << "byte " << i;
  }
  for (std::size_t i = expected.size(); i < block.size(); ++i) {
    EXPECT_EQ(block[i], 0u) << "byte " << i;
  }
}

TEST(FixtureBlocks, EmptyBlockIsAllZero) {
  const std::vector<std::uint8_t> block = read_block("empty.bin");
  ASSERT_EQ(block.size(), opengate::kBlockSizeBytes);
  for (std::size_t i = 0; i < block.size(); ++i) {
    EXPECT_EQ(block[i], 0u) << "byte " << i;
  }
}

TEST(FixtureBlocks, ChecksumsMatchSpecAndSidecarFiles) {
  for (const BlockCase& item : kCases) {
    SCOPED_TRACE(item.name);
    const std::string name = item.name;
    const std::vector<std::uint8_t> block = read_block(name + ".bin");
    ASSERT_EQ(block.size(), opengate::kBlockSizeBytes);

    const std::string crc = opengate::crc32_to_hex(opengate::crc32(block.data(), block.size()));
    EXPECT_EQ(crc, item.spec_crc32);
    EXPECT_EQ(crc.size(), opengate::kCrc32HexLength);
    EXPECT_EQ(read_value(name + ".crc32"), crc);

    const std::string sha = sha256_hex(block);
    EXPECT_EQ(sha, item.spec_sha256);
    EXPECT_EQ(sha.size(), opengate::kSha256HexLength);
    EXPECT_EQ(read_value(name + ".sha256"), sha);
  }
}

TEST(FixtureBlocks, Base64MatchesSpecAndRoundTrips) {
  for (const BlockCase& item : kCases) {
    SCOPED_TRACE(item.name);
    const std::string name = item.name;
    const std::vector<std::uint8_t> block = read_block(name + ".bin");
    ASSERT_EQ(block.size(), opengate::kBlockSizeBytes);

    const std::string text = opengate::base64_encode(block.data(), block.size());
    EXPECT_EQ(text.size(), opengate::kBlockBase64Length);
    EXPECT_EQ(text, item.spec_base64);
    EXPECT_EQ(read_value(name + ".b64"), text);

    std::vector<std::uint8_t> decoded(opengate::kBlockSizeBytes);
    const std::optional<std::size_t> size =
        opengate::base64_decode(text, decoded.data(), decoded.size());
    ASSERT_TRUE(size.has_value());
    EXPECT_EQ(*size, opengate::kBlockSizeBytes);
    EXPECT_EQ(decoded, block);
  }
}

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "opengate/hex.h"
#include "opengate/sha256.h"

namespace {

std::string sha_hex(std::string_view text) {
  const opengate::Sha256Digest digest =
      opengate::sha256(reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
  return opengate::to_hex_lower(digest.data(), digest.size());
}

}  // namespace

// FIPS 180-4 / NIST example vectors.
TEST(Sha256, EmptyMessage) {
  EXPECT_EQ(sha_hex(""), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
}

TEST(Sha256, Abc) {
  EXPECT_EQ(sha_hex("abc"), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

TEST(Sha256, TwoBlockMessage) {
  EXPECT_EQ(sha_hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"),
            "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
}

TEST(Sha256, MillionA) {
  const std::string message(1000000, 'a');
  EXPECT_EQ(sha_hex(message), "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

// Lengths around the padding boundaries (55, 56, 63, 64, 65 bytes) must agree
// between one-shot and byte-at-a-time hashing.
TEST(Sha256, IncrementalMatchesOneShotAtPaddingBoundaries) {
  for (const std::size_t length : {0u, 1u, 55u, 56u, 57u, 63u, 64u, 65u, 119u, 120u, 128u, 200u}) {
    std::vector<std::uint8_t> message(length);
    for (std::size_t i = 0; i < length; ++i) {
      message[i] = static_cast<std::uint8_t>(i * 7u + 3u);
    }
    const opengate::Sha256Digest whole = opengate::sha256(message.data(), message.size());

    opengate::Sha256 hasher;
    for (const std::uint8_t byte : message) {
      hasher.update(&byte, 1);
    }
    EXPECT_EQ(hasher.finish(), whole) << "length " << length;

    opengate::Sha256 split;
    const std::size_t half = length / 2;
    split.update(message.data(), half);
    split.update(message.data() + half, length - half);
    EXPECT_EQ(split.finish(), whole) << "length " << length;
  }
}

// REQ-KEYCODE-VALIDATOR §3.3: digest of 200 zero bytes.
TEST(Sha256, EmptyBlock) {
  const std::vector<std::uint8_t> block(200, 0);
  const opengate::Sha256Digest digest = opengate::sha256(block.data(), block.size());
  EXPECT_EQ(opengate::to_hex_lower(digest.data(), digest.size()),
            "6d9c54dee5660c46886f32d80e57e9dd0ffa57ee0cd2a762b036d9c8e0c3a33a");
}

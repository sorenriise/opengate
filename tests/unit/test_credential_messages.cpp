// The block and inventory wire messages (REQ-KEYCODE-VALIDATOR §3.1, §3.3),
// checked against the shared fixture files and the published vectors.
#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "opengate/code_manager.h"
#include "opengate/credential_messages.h"
#include "opengate/hex.h"
#include "opengate/json.h"
#include "opengate/mqtt.h"
#include "opengate/topics.h"
#include "temp_dir.h"

namespace {

using namespace opengate;
using opengate::testing::read_text_file;

const std::string kMessages = std::string(OPENGATE_FIXTURE_DIR) + "/messages/";
const char kBlock0Sha[] = "9f3e44e08165fab59a912d82bbad02858bfdc038125950ca6cdf508f35371bb0";
const char kEmptySha[] = "6d9c54dee5660c46886f32d80e57e9dd0ffa57ee0cd2a762b036d9c8e0c3a33a";

std::vector<std::string> fixture_files(const std::string& kind, const std::string& group) {
  std::vector<std::string> files;
  for (const auto& entry : std::filesystem::directory_iterator(kMessages + kind + "/" + group)) {
    files.push_back(entry.path().string());
  }
  std::sort(files.begin(), files.end());
  EXPECT_FALSE(files.empty()) << kind << "/" << group;
  return files;
}

std::string fixture(const std::string& relative) { return read_text_file(kMessages + relative); }

std::string sha_hex(const Sha256Digest& digest) {
  return to_hex_lower(digest.data(), digest.size());
}

CodeBlockError block_error(const std::string& name) {
  return parse_code_block_message(fixture("code-block/malformed/" + name + ".json")).error;
}

InventoryError inventory_error(const std::string& name) {
  return parse_inventory_message(fixture("inventory/malformed/" + name + ".json")).error;
}

// --- block messages ----------------------------------------------------------

TEST(CodeBlockMessage, EveryWellFormedFixtureIsAcceptedAndEveryMalformedOneRejected) {
  for (const std::string& path : fixture_files("code-block", "well-formed")) {
    const CodeBlockParseResult parsed = parse_code_block_message(read_text_file(path));
    EXPECT_TRUE(parsed.ok()) << path << ": " << code_block_error_name(parsed.error);
  }
  for (const std::string& path : fixture_files("code-block", "malformed")) {
    EXPECT_FALSE(parse_code_block_message(read_text_file(path)).ok()) << path;
  }
}

TEST(CodeBlockMessage, ParsesTheCanonicalBlock0Message) {
  const CodeBlockParseResult parsed =
      parse_code_block_message(fixture("code-block/well-formed/block0.json"));
  ASSERT_TRUE(parsed.ok());
  EXPECT_EQ(parsed.message.update_id, "upd-0f6e2d1c-4b3a-4a59-8877-665544332211");
  EXPECT_EQ(parsed.message.timestamp, 1766016000000);
  EXPECT_EQ(parsed.message.source_node_id, "code-manager-main");
  EXPECT_EQ(parsed.message.version, "stub-v0.1");
  EXPECT_EQ(parsed.message.block_index, 0u);
  EXPECT_EQ(parsed.message.bytes, make_stub_block0());

  const CodeBlockParseResult last =
      parse_code_block_message(fixture("code-block/well-formed/block0-bytes-at-index-49.json"));
  ASSERT_TRUE(last.ok());
  EXPECT_EQ(last.message.block_index, 49u);
  EXPECT_EQ(last.message.bytes, make_stub_block0());

  const CodeBlockParseResult empty =
      parse_code_block_message(fixture("code-block/well-formed/empty-block-index-49.json"));
  ASSERT_TRUE(empty.ok());
  EXPECT_TRUE(block_is_empty(empty.message.bytes));
}

TEST(CodeBlockMessage, RejectionsNameTheBrokenRule) {
  EXPECT_EQ(block_error("not-json-truncated"), CodeBlockError::NotJson);
  EXPECT_EQ(block_error("empty-payload"), CodeBlockError::NotJson);
  EXPECT_EQ(block_error("duplicate-member"), CodeBlockError::NotJson);
  EXPECT_EQ(block_error("array"), CodeBlockError::NotObject);
  EXPECT_EQ(block_error("missing-update-id"), CodeBlockError::UpdateId);
  EXPECT_EQ(block_error("update-id-empty"), CodeBlockError::UpdateId);
  EXPECT_EQ(block_error("update-id-number"), CodeBlockError::UpdateId);
  EXPECT_EQ(block_error("missing-timestamp"), CodeBlockError::Timestamp);
  EXPECT_EQ(block_error("timestamp-negative"), CodeBlockError::Timestamp);
  EXPECT_EQ(block_error("timestamp-string"), CodeBlockError::Timestamp);
  EXPECT_EQ(block_error("missing-source-node-id"), CodeBlockError::SourceNodeId);
  EXPECT_EQ(block_error("source-node-id-empty"), CodeBlockError::SourceNodeId);
  EXPECT_EQ(block_error("missing-version"), CodeBlockError::Version);
  EXPECT_EQ(block_error("version-empty"), CodeBlockError::Version);
  EXPECT_EQ(block_error("version-number"), CodeBlockError::Version);
  EXPECT_EQ(block_error("missing-block-index"), CodeBlockError::BlockIndex);
  EXPECT_EQ(block_error("block-number-instead-of-block-index"), CodeBlockError::BlockIndex);
  EXPECT_EQ(block_error("block-index-50"), CodeBlockError::BlockIndex);
  EXPECT_EQ(block_error("block-index-negative"), CodeBlockError::BlockIndex);
  EXPECT_EQ(block_error("block-index-fraction"), CodeBlockError::BlockIndex);
  EXPECT_EQ(block_error("block-index-string"), CodeBlockError::BlockIndex);
  EXPECT_EQ(block_error("block-index-null"), CodeBlockError::BlockIndex);
  EXPECT_EQ(block_error("missing-encoding"), CodeBlockError::Encoding);
  EXPECT_EQ(block_error("encoding-hex"), CodeBlockError::Encoding);
  EXPECT_EQ(block_error("encoding-uppercase"), CodeBlockError::Encoding);
  EXPECT_EQ(block_error("encoding-raw-binary-label"), CodeBlockError::Encoding);
  EXPECT_EQ(block_error("missing-payload-200b"), CodeBlockError::Payload);
  EXPECT_EQ(block_error("payload-number"), CodeBlockError::Payload);
  EXPECT_EQ(block_error("payload-empty"), CodeBlockError::Payload);
  EXPECT_EQ(block_error("payload-199-bytes"), CodeBlockError::Payload);
  EXPECT_EQ(block_error("payload-201-bytes"), CodeBlockError::Payload);
  EXPECT_EQ(block_error("payload-line-break"), CodeBlockError::Payload);
  EXPECT_EQ(block_error("payload-trailing-space"), CodeBlockError::Payload);
  EXPECT_EQ(block_error("payload-missing-padding"), CodeBlockError::Payload);
  EXPECT_EQ(block_error("payload-url-safe-alphabet"), CodeBlockError::Payload);
  EXPECT_EQ(block_error("payload-noncanonical-trailing-bits"), CodeBlockError::Payload);
  EXPECT_EQ(block_error("missing-checksum"), CodeBlockError::Checksum);
  EXPECT_EQ(block_error("checksum-number"), CodeBlockError::Checksum);
  EXPECT_EQ(block_error("checksum-seven-digits"), CodeBlockError::Checksum);
  EXPECT_EQ(block_error("checksum-uppercase"), CodeBlockError::Checksum);
  EXPECT_EQ(block_error("checksum-with-0x-prefix"), CodeBlockError::Checksum);
  EXPECT_EQ(block_error("checksum-mismatch"), CodeBlockError::ChecksumMismatch);
  EXPECT_EQ(block_error("entry-zero-length-flag-with-metadata"), CodeBlockError::MalformedEntry);
  EXPECT_EQ(block_error("entry-four-digit-code-value-10000"), CodeBlockError::MalformedEntry);
  EXPECT_EQ(block_error("entry-five-digit-code-value-100000"), CodeBlockError::MalformedEntry);
  EXPECT_EQ(block_error("entry-six-digit-code-value-1000000"), CodeBlockError::MalformedEntry);
  EXPECT_EQ(block_error("entry-malformed-in-last-slot"), CodeBlockError::MalformedEntry);
}

TEST(CodeBlockMessage, SerializesTheExactContract) {
  CodeBlockMessage message;
  message.update_id = "id-1";
  message.timestamp = 1766016000000;
  message.source_node_id = "code-manager-main";
  message.version = "stub-v0.1";
  message.block_index = 0;
  message.bytes = make_stub_block0();
  const std::optional<std::string> block0 = serialize_code_block_message(message);
  ASSERT_TRUE(block0.has_value());
  const std::string base64 = "AFAHWgCxsnY" + std::string(256, 'A') + "=";
  ASSERT_EQ(base64.size(), 268u);
  EXPECT_EQ(*block0,
            R"({"update_id":"id-1","timestamp":1766016000000,"source_node_id":"code-manager-main",)"
            R"("version":"stub-v0.1","block_index":0,"encoding":"base64","payload_200b":")" +
                base64 + R"(","checksum":"3b90b063"})");

  // Field names and JSON types.
  const JsonParseResult parsed = parse_json(*block0);
  ASSERT_TRUE(parsed.ok());
  EXPECT_EQ(parsed.value.size(), 8u);
  EXPECT_TRUE(json_member(parsed.value, "update_id")->is_string());
  EXPECT_TRUE(json_member(parsed.value, "timestamp")->is_number_integer());
  EXPECT_TRUE(json_member(parsed.value, "source_node_id")->is_string());
  EXPECT_TRUE(json_member(parsed.value, "version")->is_string());
  EXPECT_TRUE(json_member(parsed.value, "block_index")->is_number_integer());
  EXPECT_TRUE(json_member(parsed.value, "encoding")->is_string());
  EXPECT_TRUE(json_member(parsed.value, "payload_200b")->is_string());
  EXPECT_TRUE(json_member(parsed.value, "checksum")->is_string());

  message.block_index = 49;
  message.bytes = BlockBytes{};
  const std::optional<std::string> empty = serialize_code_block_message(message);
  ASSERT_TRUE(empty.has_value());
  EXPECT_NE(empty->find("\"payload_200b\":\"" + std::string(267, 'A') + "=\""), std::string::npos);
  EXPECT_NE(empty->find(R"("checksum":"c971a876")"), std::string::npos);
  EXPECT_NE(empty->find(R"("block_index":49)"), std::string::npos);

  // What was serialized parses back to the same message.
  const CodeBlockParseResult back = parse_code_block_message(*empty);
  ASSERT_TRUE(back.ok());
  EXPECT_EQ(back.message.update_id, message.update_id);
  EXPECT_EQ(back.message.block_index, 49u);
  EXPECT_EQ(back.message.bytes, message.bytes);
}

TEST(CodeBlockMessage, RefusesToSerializeWhatBreaksTheContract) {
  CodeBlockMessage good;
  good.update_id = "id-1";
  good.timestamp = 1;
  good.source_node_id = "m";
  good.version = "v";
  ASSERT_TRUE(serialize_code_block_message(good).has_value());

  CodeBlockMessage bad = good;
  bad.update_id.clear();
  EXPECT_FALSE(serialize_code_block_message(bad).has_value());
  bad = good;
  bad.source_node_id.clear();
  EXPECT_FALSE(serialize_code_block_message(bad).has_value());
  bad = good;
  bad.version.clear();
  EXPECT_FALSE(serialize_code_block_message(bad).has_value());
  bad = good;
  bad.timestamp = -1;
  EXPECT_FALSE(serialize_code_block_message(bad).has_value());
  bad = good;
  bad.block_index = 50;
  EXPECT_FALSE(serialize_code_block_message(bad).has_value());
  bad = good;
  set_block_word(bad.bytes, 0, 0x00400000u);
  EXPECT_FALSE(serialize_code_block_message(bad).has_value());
}

// --- inventories -------------------------------------------------------------

TEST(InventoryMessage, EveryWellFormedFixtureIsAcceptedAndEveryMalformedOneRejected) {
  for (const std::string& path : fixture_files("inventory", "well-formed")) {
    const InventoryParseResult parsed = parse_inventory_message(read_text_file(path));
    EXPECT_TRUE(parsed.ok()) << path << ": " << inventory_error_name(parsed.error);
  }
  for (const std::string& path : fixture_files("inventory", "malformed")) {
    EXPECT_FALSE(parse_inventory_message(read_text_file(path)).ok()) << path;
  }
}

TEST(InventoryMessage, RejectionsNameTheBrokenRule) {
  EXPECT_EQ(inventory_error("not-json-truncated"), InventoryError::NotJson);
  EXPECT_EQ(inventory_error("empty-payload"), InventoryError::NotJson);
  EXPECT_EQ(inventory_error("duplicate-member"), InventoryError::NotJson);
  EXPECT_EQ(inventory_error("array"), InventoryError::NotObject);
  EXPECT_EQ(inventory_error("missing-timestamp"), InventoryError::Timestamp);
  EXPECT_EQ(inventory_error("timestamp-negative"), InventoryError::Timestamp);
  EXPECT_EQ(inventory_error("timestamp-string"), InventoryError::Timestamp);
  EXPECT_EQ(inventory_error("timestamp-above-max-safe-integer"), InventoryError::Timestamp);
  EXPECT_EQ(inventory_error("missing-validator-id"), InventoryError::ValidatorId);
  EXPECT_EQ(inventory_error("validator-id-empty"), InventoryError::ValidatorId);
  EXPECT_EQ(inventory_error("validator-id-number"), InventoryError::ValidatorId);
  EXPECT_EQ(inventory_error("validator-id-slash"), InventoryError::ValidatorId);
  EXPECT_EQ(inventory_error("validator-id-65-characters"), InventoryError::ValidatorId);
  for (const char* name :
       {"missing-block-sha256", "no-digests", "49-digests", "51-digests", "block-sha256-object",
        "block-sha256-string", "digest-63-characters", "digest-65-characters",
        "digest-not-hexadecimal", "digest-null", "digest-number", "digest-uppercase"}) {
    EXPECT_EQ(inventory_error(name), InventoryError::Digests) << name;
  }
}

TEST(InventoryMessage, ParsesDigestsInIndexOrder) {
  const InventoryParseResult parsed =
      parse_inventory_message(fixture("inventory/well-formed/block0-installed.json"));
  ASSERT_TRUE(parsed.ok());
  EXPECT_EQ(parsed.message.timestamp, 1766016000000);
  EXPECT_EQ(parsed.message.validator_id, "validator-main");
  EXPECT_EQ(sha_hex(parsed.message.digests[0]), kBlock0Sha);
  for (std::size_t index = 1; index < kBlockCount; ++index) {
    EXPECT_EQ(sha_hex(parsed.message.digests[index]), kEmptySha) << index;
  }
}

TEST(InventoryMessage, SerializesCompactJsonWithFiftyDigests) {
  InventoryMessage message;
  message.timestamp = 1766016000000;
  message.validator_id = "validator-main";
  message.digests.fill(empty_block_digest());
  message.digests[0] = block_digest(make_stub_block0());
  const std::optional<std::string> payload = serialize_inventory_message(message);
  ASSERT_TRUE(payload.has_value());
  // Byte for byte the fixture, which an unrelated implementation checks.
  EXPECT_EQ(*payload, fixture("inventory/well-formed/block0-installed.json"));
  EXPECT_EQ(payload->find(' '), std::string::npos);
  EXPECT_EQ(payload->find('\n'), std::string::npos);
  EXPECT_EQ(payload->rfind(R"({"timestamp":1766016000000,"validator_id":"validator-main",)"
                           R"("block_sha256":[")",
                           0),
            0u);

  const InventoryParseResult back = parse_inventory_message(*payload);
  ASSERT_TRUE(back.ok());
  EXPECT_EQ(back.message.digests, message.digests);

  message.validator_id = "has/slash";
  EXPECT_FALSE(serialize_inventory_message(message).has_value());
  message.validator_id = "validator-main";
  message.timestamp = -5;
  EXPECT_FALSE(serialize_inventory_message(message).has_value());
}

TEST(InventoryMessage, LargestInventoryIs3479BytesAndFitsTheBrokerPacketLimit) {
  InventoryMessage message;
  message.timestamp = static_cast<std::int64_t>(kJsonMaxSafeInteger);
  message.validator_id = std::string(64, 'V');
  message.digests.fill(empty_block_digest());
  const std::optional<std::string> payload = serialize_inventory_message(message);
  ASSERT_TRUE(payload.has_value());
  EXPECT_EQ(payload->size(), 3479u);
  EXPECT_EQ(payload->size(), fixture("inventory/well-formed/maximum-size.json").size());
  const std::string topic = inventory_topic(std::string(64, 'a'), message.validator_id);
  EXPECT_LE(mqtt_publish_packet_size(topic.size(), payload->size(), 1), kMqttMaxPacketBytes);
}

TEST(CredentialTopics, NamesAndValidatorIdExtraction) {
  EXPECT_EQ(code_block_topic("main"), "hoa/gate/main/auth/codes/block");
  EXPECT_EQ(inventory_topic("main", "validator-main"),
            "hoa/gate/main/auth/codes/inventory/validator-main");
  EXPECT_EQ(inventory_filter("main"), "hoa/gate/main/auth/codes/inventory/+");
  EXPECT_EQ(inventory_topic_validator_id("main",
                                         "hoa/gate/main/auth/codes/inventory/validator-main"),
            "validator-main");
  for (const char* topic :
       {"hoa/gate/main/auth/codes/inventory/", "hoa/gate/main/auth/codes/inventory",
        "hoa/gate/main/auth/codes/inventory/a/b", "hoa/gate/other/auth/codes/inventory/v",
        "hoa/gate/main/auth/codes/block", "hoa/gate/main/auth/codes/inventory/bad id",
        "hoa/gate/mainx/auth/codes/inventory/v"}) {
    EXPECT_TRUE(inventory_topic_validator_id("main", topic).empty()) << topic;
  }
}

}  // namespace

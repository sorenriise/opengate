// The stub Code Manager with a scripted MQTT client (REQ-CODE-MANAGER §2-§5):
// desired table, Block 0 push, inventory comparison and repair. The same code
// runs against a real broker in tests/integration.
#include <cstdio>
#include <filesystem>
#include <set>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "code_manager_service.h"
#include "fakes.h"
#include "opengate/code_manager.h"
#include "opengate/hex.h"
#include "opengate/json.h"
#include "opengate/posix/random_id.h"
#include "temp_dir.h"

namespace {

using namespace opengate;
using namespace opengate::testing;

const char kBlockTopic[] = "hoa/gate/main/auth/codes/block";
const std::string kInventoryPrefix = "hoa/gate/main/auth/codes/inventory/";
const std::string kInventories = std::string(OPENGATE_FIXTURE_DIR) + "/messages/inventory/";

BlockBytes block_with(const std::string& text) {
  BlockBytes block{};
  set_block_word(block, 0, pack_entry(1, parse_code(text).value_or(CodeValue{})).value_or(0));
  return block;
}

// An inventory that matches the stub's desired table.
InventoryDigests desired_digests() {
  InventoryDigests digests;
  digests.fill(empty_block_digest());
  digests[0] = block_digest(make_stub_block0());
  return digests;
}

std::string inventory(const std::string& validator_id, const InventoryDigests& digests) {
  InventoryMessage message;
  message.timestamp = 1766016000000;
  message.validator_id = validator_id;
  message.digests = digests;
  return serialize_inventory_message(message).value_or("");
}

struct Events final : CodeManagerObserver {
  void inventory_rejected(const char* reason) override { rejected.emplace_back(reason); }
  void inventory_compared(std::string_view validator_id, bool retained, std::size_t mismatches,
                          std::size_t published) override {
    compared.push_back(std::string(validator_id) + (retained ? " retained " : " live ") +
                       std::to_string(mismatches) + "/" + std::to_string(published));
  }
  std::vector<std::string> rejected;
  std::vector<std::string> compared;
};

struct Fixture {
  Fixture() : manager(client, wall, ids, desired, "main", "code-manager-main", &events) {
    wall.now = 1766016000000;
  }

  // Connects and lets the manager push Block 0, then forgets that push.
  void connect_and_settle() {
    client.connect();
    manager.poll();
    ASSERT_EQ(client.published.size(), 1u);
    client.published.clear();
  }
  void deliver(const std::string& validator_id, const std::string& payload, bool retain = false) {
    client.push(kInventoryPrefix + validator_id, payload, retain);
    MqttMessage message;
    while (client.receive(message)) {
      EXPECT_TRUE(manager.handle(message));
    }
    manager.poll();
  }
  // The blocks published since the last clear, parsed.
  std::vector<CodeBlockMessage> blocks() const {
    std::vector<CodeBlockMessage> out;
    for (const MqttMessage& message : client.published) {
      EXPECT_EQ(message.topic, kBlockTopic);
      EXPECT_EQ(message.qos, 1);
      EXPECT_FALSE(message.retain) << "block messages are never retained";
      const CodeBlockParseResult parsed = parse_code_block_message(message.payload);
      EXPECT_TRUE(parsed.ok()) << code_block_error_name(parsed.error);
      out.push_back(parsed.message);
    }
    return out;
  }
  std::vector<std::size_t> published_indices() const {
    std::vector<std::size_t> out;
    for (const CodeBlockMessage& block : blocks()) {
      out.push_back(block.block_index);
    }
    return out;
  }

  FakeMqttClient client;
  FakeWallClock wall;
  SequenceIdGenerator ids;
  StubDesiredBlocks desired;
  Events events;
  CodeManager manager;
};

TEST(StubDesiredBlocks, IsBlock0PlusFortyNineEmptyBlocks) {
  const StubDesiredBlocks desired;
  EXPECT_EQ(desired.version(), "stub-v0.1");
  EXPECT_EQ(desired.block(0), make_stub_block0());
  EXPECT_EQ(to_hex_lower(desired.digest(0).data(), kSha256DigestSize),
            "9f3e44e08165fab59a912d82bbad02858bfdc038125950ca6cdf508f35371bb0");
  for (std::size_t index = 1; index < kBlockCount; ++index) {
    EXPECT_TRUE(block_is_empty(desired.block(index))) << index;
    EXPECT_EQ(to_hex_lower(desired.digest(index).data(), kSha256DigestSize),
              "6d9c54dee5660c46886f32d80e57e9dd0ffa57ee0cd2a762b036d9c8e0c3a33a")
        << index;
    // Every desired digest is the hash of the desired bytes.
    EXPECT_EQ(desired.digest(index), block_digest(desired.block(index)));
  }
  EXPECT_EQ(desired.digest(0), block_digest(desired.block(0)));
}

TEST(CodeManager, SubscribesToTheAreaInventoriesAtQos1Only) {
  const std::vector<MqttSubscription> subscriptions = CodeManager::subscriptions("main");
  ASSERT_EQ(subscriptions.size(), 1u);
  EXPECT_EQ(subscriptions[0].filter, "hoa/gate/main/auth/codes/inventory/+");
  EXPECT_EQ(subscriptions[0].qos, 1);
}

TEST(CodeManager, PublishesBlock0OncePerConnectionAfterSubscribing) {
  Fixture f;
  f.manager.poll();
  EXPECT_TRUE(f.client.published.empty()) << "nothing while disconnected";

  f.client.connect();
  f.client.current.subscriptions_settled = false;
  f.client.current.subscriptions_active = false;
  f.manager.poll();
  EXPECT_TRUE(f.client.published.empty()) << "not before the inventory subscription";
  f.client.current.subscriptions_settled = true;
  f.client.current.subscriptions_active = true;
  f.manager.poll();
  f.manager.poll();
  f.manager.poll();

  ASSERT_EQ(f.client.published.size(), 1u) << "Block 0 once, and none of the 49 empty blocks";
  const std::string base64 = "AFAHWgCxsnY" + std::string(256, 'A') + "=";
  EXPECT_EQ(f.client.published[0].payload,
            R"({"update_id":"id-1","timestamp":1766016000000,"source_node_id":"code-manager-main",)"
            R"("version":"stub-v0.1","block_index":0,"encoding":"base64","payload_200b":")" +
                base64 + R"(","checksum":"3b90b063"})");
  EXPECT_EQ(f.blocks()[0].bytes, make_stub_block0());

  // Reconnect: once more, with a fresh update_id.
  f.client.disconnect();
  f.manager.poll();
  f.client.connect();
  f.manager.poll();
  f.manager.poll();
  ASSERT_EQ(f.client.published.size(), 2u);
  EXPECT_EQ(f.blocks()[1].update_id, "id-2");
  EXPECT_EQ(f.blocks()[1].block_index, 0u);
  EXPECT_EQ(f.manager.counters().initial_pushes, 2u);
}

TEST(CodeManager, MatchingInventoryPublishesNothing) {
  Fixture f;
  f.connect_and_settle();
  f.deliver("validator-main", inventory("validator-main", desired_digests()));
  f.deliver("validator-main", read_text_file(kInventories + "well-formed/block0-installed.json"));
  EXPECT_TRUE(f.client.published.empty());
  EXPECT_EQ(f.manager.counters().inventories_matching, 2u);
  EXPECT_EQ(f.manager.counters().repairs_published, 0u);
  EXPECT_EQ(f.events.compared[0], "validator-main live 0/0");
}

TEST(CodeManager, AllEmptyInventoryGetsOnlyBlock0) {
  Fixture f;
  f.connect_and_settle();
  f.deliver("validator-main", read_text_file(kInventories + "well-formed/all-blocks-empty.json"));
  ASSERT_EQ(f.published_indices(), (std::vector<std::size_t>{0}));
  EXPECT_EQ(f.blocks()[0].bytes, make_stub_block0());
  EXPECT_EQ(f.blocks()[0].version, "stub-v0.1");
  EXPECT_EQ(f.blocks()[0].source_node_id, "code-manager-main");
  EXPECT_EQ(f.events.compared.back(), "validator-main live 1/1");
}

TEST(CodeManager, NonemptyBlockAtANormallyEmptyIndexGetsAnExplicitZeroBlock) {
  Fixture f;
  f.connect_and_settle();
  InventoryDigests digests = desired_digests();
  digests[17] = block_digest(block_with("4711"));
  f.deliver("validator-main", inventory("validator-main", digests));
  ASSERT_EQ(f.published_indices(), (std::vector<std::size_t>{17}));
  EXPECT_TRUE(block_is_empty(f.blocks()[0].bytes));
  const std::string& payload = f.client.published[0].payload;
  EXPECT_NE(payload.find("\"payload_200b\":\"" + std::string(267, 'A') + "=\""),
            std::string::npos);
  EXPECT_NE(payload.find(R"("checksum":"c971a876")"), std::string::npos);
  EXPECT_NE(payload.find(R"("block_index":17)"), std::string::npos);
}

TEST(CodeManager, SeveralMismatchesGetOneBlockEachAndMatchingIndicesNone) {
  Fixture f;
  f.connect_and_settle();
  InventoryDigests digests = desired_digests();
  digests[0] = empty_block_digest();                    // missing Block 0
  digests[1] = block_digest(make_stub_block0());        // Block 0's bytes at the wrong index
  digests[25] = block_digest(block_with("4711"));
  digests[49] = block_digest(block_with("5822"));
  f.deliver("validator-main", inventory("validator-main", digests));

  ASSERT_EQ(f.published_indices(), (std::vector<std::size_t>{0, 1, 25, 49}));
  const std::vector<CodeBlockMessage> blocks = f.blocks();
  EXPECT_EQ(blocks[0].bytes, make_stub_block0());
  EXPECT_TRUE(block_is_empty(blocks[1].bytes));
  EXPECT_TRUE(block_is_empty(blocks[2].bytes));
  EXPECT_TRUE(block_is_empty(blocks[3].bytes));
  // A fresh update_id for every logical publication.
  std::set<std::string> ids;
  for (const CodeBlockMessage& block : blocks) {
    ids.insert(block.update_id);
  }
  EXPECT_EQ(ids.size(), 4u);
  EXPECT_EQ(f.manager.counters().repairs_published, 4u);
  EXPECT_EQ(f.manager.counters().inventories_mismatching, 1u);

  // Everything differs: all 50, in index order.
  f.client.published.clear();
  InventoryDigests all_wrong;
  all_wrong.fill(block_digest(block_with("9999")));
  f.deliver("validator-main", inventory("validator-main", all_wrong));
  const std::vector<std::size_t> indices = f.published_indices();
  ASSERT_EQ(indices.size(), kBlockCount);
  for (std::size_t index = 0; index < kBlockCount; ++index) {
    EXPECT_EQ(indices[index], index);
  }
}

TEST(CodeManager, MalformedInventoriesPublishNoCorrections) {
  Fixture f;
  f.connect_and_settle();
  std::size_t count = 0;
  for (const auto& entry : std::filesystem::directory_iterator(kInventories + "malformed")) {
    f.deliver("validator-main", read_text_file(entry.path().string()));
    ++count;
  }
  ASSERT_GT(count, 20u);
  EXPECT_TRUE(f.client.published.empty());
  EXPECT_EQ(f.manager.counters().inventories_rejected, count);
  EXPECT_EQ(f.events.rejected.size(), count);
  EXPECT_TRUE(f.events.compared.empty());
}

TEST(CodeManager, InventoryMustCarryTheValidatorIdOfItsTopic) {
  Fixture f;
  f.connect_and_settle();
  InventoryDigests wrong;
  wrong.fill(empty_block_digest());
  // Valid payload, but published under another Validator's topic.
  f.deliver("validator-main", inventory("validator-2", wrong));
  f.deliver("validator-2", inventory("validator-main", wrong));
  // Same letters, another case: not the same identifier.
  f.deliver("validator-main", inventory("Validator-Main", wrong));
  EXPECT_TRUE(f.client.published.empty());
  EXPECT_EQ(f.events.rejected,
            (std::vector<std::string>(3, "validator_id_mismatch")));

  // A topic level that is not a valid identifier.
  f.deliver("bad id", inventory("validator-main", wrong));
  EXPECT_TRUE(f.client.published.empty());
  EXPECT_EQ(f.events.rejected.back(), "topic");
}

TEST(CodeManager, NeverActsOnOtherTopicsOrAreas) {
  Fixture f;
  f.connect_and_settle();
  InventoryDigests wrong;
  wrong.fill(empty_block_digest());
  const std::string payload = inventory("validator-main", wrong);
  for (const char* topic :
       {"hoa/gate/other/auth/codes/inventory/validator-main",
        "hoa/gate/main/auth/codes/inventory/validator-main/extra",
        "hoa/gate/main/auth/codes/inventory", "hoa/gate/main/auth/codes/block",
        "hoa/gate/main/auth/codes/state", "hoa/gate/main/validator-main/status"}) {
    MqttMessage message{topic, payload, 1, false, false, f.client.current.generation};
    EXPECT_FALSE(f.manager.handle(message)) << topic;
  }
  EXPECT_TRUE(f.client.published.empty());
  EXPECT_EQ(f.manager.counters().inventories_rejected, 0u);
}

TEST(CodeManager, InventoriesOfSeveralValidatorsAreComparedSeparately) {
  Fixture f;
  f.connect_and_settle();
  InventoryDigests empty;
  empty.fill(empty_block_digest());
  InventoryDigests stale = desired_digests();
  stale[3] = block_digest(block_with("4711"));

  f.deliver("validator-a", inventory("validator-a", desired_digests()));
  EXPECT_TRUE(f.client.published.empty());
  // A matching report from one Validator says nothing about another.
  f.deliver("validator-b", inventory("validator-b", empty));
  ASSERT_EQ(f.published_indices(), (std::vector<std::size_t>{0}));
  f.deliver("validator-c", inventory("validator-c", stale));
  ASSERT_EQ(f.published_indices(), (std::vector<std::size_t>{0, 3}));
  f.deliver("validator-a", inventory("validator-a", desired_digests()));
  EXPECT_EQ(f.client.published.size(), 2u);
  EXPECT_EQ(f.events.compared,
            (std::vector<std::string>{"validator-a live 0/0", "validator-b live 1/1",
                                      "validator-c live 1/1", "validator-a live 0/0"}));
}

TEST(CodeManager, RetainedInventoriesAreUsedAndRepeatedReportsRepairAgainWithoutALoop) {
  Fixture f;
  f.connect_and_settle();
  InventoryDigests empty;
  empty.fill(empty_block_digest());
  // A retained report from before the manager started.
  f.deliver("validator-main", inventory("validator-main", empty), /*retain=*/true);
  ASSERT_EQ(f.published_indices(), (std::vector<std::size_t>{0}));
  EXPECT_EQ(f.events.compared.back(), "validator-main retained 1/1");

  // The same stale report again: the identical block is published again,
  // exactly once per report.
  f.deliver("validator-main", inventory("validator-main", empty));
  f.deliver("validator-main", inventory("validator-main", empty));
  EXPECT_EQ(f.published_indices(), (std::vector<std::size_t>{0, 0, 0}));
  const std::vector<CodeBlockMessage> blocks = f.blocks();
  EXPECT_EQ(blocks[0].bytes, blocks[2].bytes);
  EXPECT_NE(blocks[0].update_id, blocks[2].update_id);

  // Without a report nothing is published, however often the loop runs.
  for (int i = 0; i < 1000; ++i) {
    f.manager.poll();
  }
  EXPECT_EQ(f.client.published.size(), 3u);
  // Once the Validator reports the desired table, publication stops.
  f.deliver("validator-main", inventory("validator-main", desired_digests()));
  EXPECT_EQ(f.client.published.size(), 3u);
}

TEST(CodeManager, QueuesNothingWhenItCannotPublish) {
  Fixture f;
  f.connect_and_settle();
  InventoryDigests wrong;
  wrong.fill(block_digest(block_with("9999")));
  f.client.publish_result = PublishResult::TransportRefused;
  f.deliver("validator-main", inventory("validator-main", wrong));
  EXPECT_TRUE(f.client.published.empty());
  EXPECT_EQ(f.events.compared.back(), "validator-main live 50/0");
  EXPECT_EQ(f.manager.counters().publish_failures, 1u) << "stops at the first failure";

  // Publishing works again: nothing from the earlier report appears by itself.
  f.client.publish_result = PublishResult::Accepted;
  f.manager.poll();
  EXPECT_TRUE(f.client.published.empty());
  // The Validator's next report triggers the repair.
  f.deliver("validator-main", inventory("validator-main", wrong));
  EXPECT_EQ(f.client.published.size(), kBlockCount);

  // No valid wall clock: a block message cannot be timestamped.
  f.client.published.clear();
  f.wall.now.reset();
  f.deliver("validator-main", inventory("validator-main", wrong));
  EXPECT_TRUE(f.client.published.empty());
}

TEST(RandomIdGenerator, IdsAreNonemptyAndDistinct) {
  posix::RandomIdGenerator ids;
  std::set<std::string> seen;
  for (int i = 0; i < 200; ++i) {
    const std::string id = ids.next_id();
    EXPECT_EQ(id.size(), 32u);
    seen.insert(id);
  }
  EXPECT_EQ(seen.size(), 200u);
}

// --- the service wrapper -----------------------------------------------------

NodeConfig manager_config() {
  NodeConfig config;
  config.role = Role::CodeManager;
  config.area = "main";
  config.node_id = "code-manager-main";
  config.client_id = "main-code-manager-main";
  config.mqtt_brokers = {BrokerEndpoint{"127.0.0.1", 1883}};
  config.mqtt_username = "opengate";
  config.mqtt_password = "broker-password";
  return config;
}

TEST(CodeManagerService, PublishesOnlyBlocksAndItsDiagnosticsAndLogsNoHashes) {
  TempDir dir;
  std::FILE* console_file = std::fopen(dir.file("console.txt").c_str(), "w");
  {
    posix::Console console("opengate-code-manager", console_file);
    const NodeConfig config = manager_config();
    EXPECT_TRUE(validate_node_config(config, Platform::Pi).empty());
    const ManagedMqttConfig mqtt = code_manager::code_manager_mqtt_config(config);
    ASSERT_EQ(mqtt.subscriptions.size(), 1u);
    EXPECT_EQ(mqtt.subscriptions[0].filter, "hoa/gate/main/auth/codes/inventory/+");
    EXPECT_EQ(mqtt.status_topic, "hoa/gate/main/code-manager-main/status");

    FakeMqttClient client;
    FakeWallClock wall;
    wall.now = 1766016000000;
    FakeMonotonicClock monotonic;
    SequenceIdGenerator ids;
    code_manager::CodeManagerService service(config, client, wall, monotonic, ids, console);
    client.connect();
    service.poll();

    InventoryDigests stale = desired_digests();
    stale[9] = block_digest(block_with("4711"));
    client.push(kInventoryPrefix + "validator-main", inventory("validator-main", stale));
    client.push(kInventoryPrefix + "validator-main", "not json");
    client.push(kInventoryPrefix + "validator-main", inventory("validator-main", desired_digests()),
                /*retain=*/true);
    client.push("hoa/gate/main/keypad/event", R"({"code":"1882"})");
    service.poll();

    std::size_t blocks = 0;
    std::size_t diagnostics = 0;
    for (const MqttMessage& message : client.published) {
      if (message.topic == kBlockTopic) {
        ++blocks;
      } else {
        EXPECT_EQ(message.topic, "hoa/gate/main/log/code-manager-main");
        ++diagnostics;
        EXPECT_EQ(message.payload.find("payload_200b"), std::string::npos);
        EXPECT_NE(message.payload.find(R"("event":"boot")"), std::string::npos);
        EXPECT_NE(message.payload.find(R"("details":{"version":"stub-v0.1"})"),
                  std::string::npos);
      }
    }
    EXPECT_EQ(blocks, 2u) << "Block 0 on connect and one repair of block 9";
    EXPECT_EQ(diagnostics, 1u);
    EXPECT_EQ(service.counters().inventories_rejected, 1u);
    EXPECT_EQ(service.unexpected_messages(), 1u);
    EXPECT_NE(service.summary().find("repairs published 1"), std::string::npos);
  }
  std::fclose(console_file);
  const std::string console = read_text_file(dir.file("console.txt"));
  EXPECT_NE(console.find("inventory of validator-main differs in 1 blocks; published 1"),
            std::string::npos)
      << console;
  EXPECT_NE(console.find("retained inventory of validator-main matches"), std::string::npos);
  EXPECT_NE(console.find("ignored an inventory report (not_json)"), std::string::npos);
  // No digest and no code in the ordinary log.
  EXPECT_EQ(console.find("9f3e44e0"), std::string::npos);
  EXPECT_EQ(console.find("6d9c54de"), std::string::npos);
  EXPECT_EQ(console.find("1882"), std::string::npos);
}

}  // namespace

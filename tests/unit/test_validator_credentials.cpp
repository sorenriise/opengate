// The Validator's credential data plane with a scripted MQTT client and
// injected clocks (REQ-KEYCODE-VALIDATOR §3 and §6): block acceptance and the
// exact inventory schedule. The same code runs against a real broker in
// tests/integration.
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "fakes.h"
#include "opengate/code_manager.h"
#include "opengate/gate_messages.h"
#include "opengate/hex.h"
#include "opengate/json.h"
#include "opengate/validator_credentials.h"
#include "temp_dir.h"
#include "validator_service.h"

namespace {

using namespace opengate;
using namespace opengate::testing;

const char kBlockTopic[] = "hoa/gate/main/auth/codes/block";
const char kInventoryTopic[] = "hoa/gate/main/auth/codes/inventory/validator-main";
const std::string kMessages = std::string(OPENGATE_FIXTURE_DIR) + "/messages/code-block/";

CodeValue code(const std::string& text) { return parse_code(text).value_or(CodeValue{}); }

BlockBytes block_with(const std::string& text) {
  BlockBytes block{};
  set_block_word(block, 0, pack_entry(1, code(text)).value_or(0));
  return block;
}

std::string block_message(std::size_t index, const BlockBytes& bytes,
                          const std::string& update_id = "u-1") {
  CodeBlockMessage message;
  message.update_id = update_id;
  message.timestamp = 1766016000000;
  message.source_node_id = "code-manager-main";
  message.version = "test";
  message.block_index = index;
  message.bytes = bytes;
  return serialize_code_block_message(message).value_or("");
}

struct Events final : ValidatorCredentialsObserver {
  void block_installed(std::size_t index) override { installed.push_back(index); }
  void block_rejected(const char* reason) override { rejected.emplace_back(reason); }
  void block_persist_failed(std::size_t index) override { persist_failed.push_back(index); }
  void inventory_published() override { ++inventories; }
  std::vector<std::size_t> installed;
  std::vector<std::string> rejected;
  std::vector<std::size_t> persist_failed;
  int inventories = 0;
};

struct Fixture {
  explicit Fixture(bool recover = true)
      : table(store),
        credentials(client, wall, monotonic, table, "main", "validator-main", &events) {
    wall.now = 1766016000000;
    monotonic.now = 1000;
    if (recover) {
      table.recover();
    }
  }

  // Delivers a message and runs one turn of the loop.
  void deliver(const std::string& topic, const std::string& payload, bool retain = false) {
    client.push(topic, payload, retain);
    turn();
  }
  void turn() {
    MqttMessage message;
    while (client.receive(message)) {
      credentials.handle(message);
    }
    credentials.poll();
  }
  void advance(std::uint64_t ms) {
    monotonic.now += ms;
    *wall.now += static_cast<std::int64_t>(ms);
    turn();
  }
  std::vector<MqttMessage> inventories() const {
    std::vector<MqttMessage> out;
    for (const MqttMessage& message : client.published) {
      if (message.topic == kInventoryTopic) {
        out.push_back(message);
      }
    }
    return out;
  }
  InventoryMessage last_inventory() const {
    const std::vector<MqttMessage> all = inventories();
    EXPECT_FALSE(all.empty());
    const InventoryParseResult parsed =
        parse_inventory_message(all.empty() ? std::string() : all.back().payload);
    EXPECT_TRUE(parsed.ok());
    return parsed.message;
  }

  MemoryBlockStore store;
  FakeMqttClient client;
  FakeWallClock wall;
  FakeMonotonicClock monotonic;
  Events events;
  CredentialTable table;
  ValidatorCredentials credentials;
};

TEST(ValidatorCredentials, SubscribesToTheBlockTopicAtQos1Only) {
  const std::vector<MqttSubscription> subscriptions = ValidatorCredentials::subscriptions("main");
  ASSERT_EQ(subscriptions.size(), 1u);
  EXPECT_EQ(subscriptions[0].filter, kBlockTopic);
  EXPECT_EQ(subscriptions[0].qos, 1);
}

// --- inventory schedule ------------------------------------------------------

TEST(ValidatorCredentials, FirstReportOnConnectIsRetainedQos1WithFiftyHashes) {
  Fixture f;
  f.turn();
  EXPECT_TRUE(f.client.published.empty()) << "nothing while disconnected";

  f.client.connect();
  f.turn();
  ASSERT_EQ(f.client.published.size(), 1u);
  const MqttMessage& report = f.client.published[0];
  EXPECT_EQ(report.topic, kInventoryTopic);
  EXPECT_EQ(report.qos, 1);
  EXPECT_TRUE(report.retain);
  // First boot: an all-empty table is reported as it is.
  const InventoryMessage inventory = f.last_inventory();
  EXPECT_EQ(inventory.timestamp, 1766016000000);
  EXPECT_EQ(inventory.validator_id, "validator-main");
  for (std::size_t index = 0; index < kBlockCount; ++index) {
    EXPECT_EQ(inventory.digests[index], empty_block_digest()) << index;
  }
  // Schema: exactly the three members, compact.
  const JsonParseResult parsed = parse_json(report.payload);
  ASSERT_TRUE(parsed.ok());
  EXPECT_EQ(parsed.value.size(), 3u);
  EXPECT_EQ(report.payload.find(' '), std::string::npos);
  EXPECT_EQ(f.events.inventories, 1);

  f.turn();
  f.advance(60000);
  EXPECT_EQ(f.inventories().size(), 1u) << "one report per connection, then the timer";
}

TEST(ValidatorCredentials, WaitsForRecoveryAndTheBlockSubscription) {
  Fixture f(/*recover=*/false);
  f.client.connect();
  f.turn();
  EXPECT_TRUE(f.client.published.empty()) << "local recovery is not complete";
  f.table.recover();
  f.turn();
  EXPECT_EQ(f.inventories().size(), 1u);

  // A new connection whose subscription is not answered yet.
  f.client.disconnect();
  f.client.connect();
  f.client.current.subscriptions_active = false;
  f.client.current.subscriptions_settled = false;
  f.turn();
  f.advance(5000);
  EXPECT_EQ(f.inventories().size(), 1u);
  f.client.current.subscriptions_settled = true;
  f.client.current.subscriptions_active = true;
  f.turn();
  EXPECT_EQ(f.inventories().size(), 2u);

  // A refused subscription never becomes active: no report on that connection.
  f.client.disconnect();
  f.client.connect();
  f.client.current.subscriptions_active = false;
  f.client.current.subscriptions_refused = 1;
  f.advance(kInventoryPeriodMs);
  EXPECT_EQ(f.inventories().size(), 2u);
}

TEST(ValidatorCredentials, ReportsRestoredBlocksOnTheFirstConnection) {
  Fixture f(/*recover=*/false);
  f.store.blocks[0] = make_stub_block0();
  f.store.blocks[49] = block_with("4711");
  f.table.recover();
  f.client.connect();
  f.turn();
  const InventoryMessage inventory = f.last_inventory();
  EXPECT_EQ(to_hex_lower(inventory.digests[0].data(), kSha256DigestSize),
            "9f3e44e08165fab59a912d82bbad02858bfdc038125950ca6cdf508f35371bb0");
  EXPECT_EQ(inventory.digests[49], block_digest(block_with("4711")));
  EXPECT_EQ(inventory.digests[1], empty_block_digest());
  // The reported hashes are those of the active bytes, index by index.
  for (std::size_t index = 0; index < kBlockCount; ++index) {
    EXPECT_EQ(inventory.digests[index], block_digest(f.table.block(index))) << index;
  }
}

TEST(ValidatorCredentials, PeriodicReportEveryThirtyMinutesOfMonotonicTime) {
  Fixture f;
  f.client.connect();
  f.turn();
  ASSERT_EQ(f.inventories().size(), 1u);

  f.advance(kInventoryPeriodMs - 1);
  EXPECT_EQ(f.inventories().size(), 1u);
  f.advance(1);
  EXPECT_EQ(f.inventories().size(), 2u) << "at exactly 1,800,000 ms, with no change needed";
  f.advance(kInventoryPeriodMs - 1);
  EXPECT_EQ(f.inventories().size(), 2u);
  f.advance(1);
  EXPECT_EQ(f.inventories().size(), 3u);

  // The wall clock jumping does not move the schedule; only the timestamp.
  *f.wall.now += 7 * 24 * 3600 * 1000LL;
  f.turn();
  EXPECT_EQ(f.inventories().size(), 3u);
  f.advance(kInventoryPeriodMs);
  EXPECT_EQ(f.inventories().size(), 4u);
  EXPECT_EQ(f.last_inventory().timestamp, *f.wall.now);
}

TEST(ValidatorCredentials, ReconnectReportStartsANewPeriodicInterval) {
  Fixture f;
  f.client.connect();
  f.turn();
  f.advance(kInventoryPeriodMs - 1000);
  f.client.disconnect();
  f.turn();
  f.client.connect();
  f.turn();
  ASSERT_EQ(f.inventories().size(), 2u) << "immediately on reconnect";
  f.advance(1000);
  EXPECT_EQ(f.inventories().size(), 2u) << "the old interval no longer applies";
  f.advance(kInventoryPeriodMs - 1001);
  EXPECT_EQ(f.inventories().size(), 2u);
  f.advance(1);
  EXPECT_EQ(f.inventories().size(), 3u);
}

TEST(ValidatorCredentials, InstallationsAreReportedOnceWithinFiveSeconds) {
  Fixture f;
  f.client.connect();
  f.turn();
  ASSERT_EQ(f.inventories().size(), 1u);

  f.advance(10000);
  f.deliver(kBlockTopic, block_message(0, make_stub_block0()));
  EXPECT_EQ(f.inventories().size(), 1u) << "further changes are awaited briefly";
  // More installations inside the window are coalesced into the same report.
  f.advance(300);
  f.deliver(kBlockTopic, block_message(7, block_with("4711")));
  f.advance(300);
  f.deliver(kBlockTopic, block_message(49, block_with("5822")));
  EXPECT_EQ(f.inventories().size(), 1u);
  f.advance(kInventoryCoalesceMs - 601);
  EXPECT_EQ(f.inventories().size(), 1u);
  f.advance(1);
  ASSERT_EQ(f.inventories().size(), 2u);
  EXPECT_LT(kInventoryCoalesceMs, kInventoryPostInstallWindowMs);

  const InventoryMessage inventory = f.last_inventory();
  EXPECT_EQ(inventory.digests[0], block_digest(make_stub_block0()));
  EXPECT_EQ(inventory.digests[7], block_digest(block_with("4711")));
  EXPECT_EQ(inventory.digests[49], block_digest(block_with("5822")));
  EXPECT_EQ(inventory.digests[1], empty_block_digest());

  f.advance(kInventoryPostInstallWindowMs * 4);
  EXPECT_EQ(f.inventories().size(), 2u) << "one report for the burst";
  // The post-install report restarted the periodic interval.
  f.advance(kInventoryPeriodMs - kInventoryPostInstallWindowMs * 4 - 1);
  EXPECT_EQ(f.inventories().size(), 2u);
  f.advance(1);
  EXPECT_EQ(f.inventories().size(), 3u);
}

TEST(ValidatorCredentials, PeriodicReportInTheWindowSatisfiesThePostInstallReport) {
  Fixture f;
  f.client.connect();
  f.turn();
  f.advance(kInventoryPeriodMs - 200);
  f.deliver(kBlockTopic, block_message(0, make_stub_block0()));
  EXPECT_EQ(f.inventories().size(), 1u);
  f.advance(200);  // the 30-minute report, 200 ms after the change
  ASSERT_EQ(f.inventories().size(), 2u);
  EXPECT_EQ(f.last_inventory().digests[0], block_digest(make_stub_block0()));
  f.advance(kInventoryPostInstallWindowMs);
  EXPECT_EQ(f.inventories().size(), 2u) << "no second report for the same change";
}

TEST(ValidatorCredentials, IdenticalBlocksNeitherRewriteStorageNorTriggerAReport) {
  Fixture f;
  f.client.connect();
  f.turn();
  f.deliver(kBlockTopic, block_message(0, make_stub_block0(), "u-1"));
  f.advance(kInventoryCoalesceMs);
  ASSERT_EQ(f.inventories().size(), 2u);
  ASSERT_EQ(f.store.stores, 1);

  for (int i = 0; i < 5; ++i) {
    f.deliver(kBlockTopic, block_message(0, make_stub_block0(), "repeat-" + std::to_string(i)));
  }
  f.deliver(kBlockTopic, block_message(12, BlockBytes{}));  // empty over empty
  f.advance(kInventoryPostInstallWindowMs * 2);
  EXPECT_EQ(f.inventories().size(), 2u);
  EXPECT_EQ(f.store.store_attempts, 1);
  EXPECT_EQ(f.credentials.counters().blocks_unchanged, 6u);
  EXPECT_EQ(f.credentials.counters().blocks_installed, 1u);
  EXPECT_EQ(f.events.installed, (std::vector<std::size_t>{0}));
}

TEST(ValidatorCredentials, NothingIsQueuedWhileDisconnectedAndReconnectReportsTheCurrentTable) {
  Fixture f;
  f.client.connect();
  f.turn();
  f.deliver(kBlockTopic, block_message(0, make_stub_block0()));
  // The connection is lost before the post-install report.
  f.client.disconnect();
  f.advance(kInventoryPeriodMs * 3);
  ASSERT_EQ(f.inventories().size(), 1u) << "no report was produced or kept while offline";
  EXPECT_TRUE(f.table.find(code("1882")).has_value()) << "installed blocks stay in use offline";

  f.client.connect();
  f.turn();
  ASSERT_EQ(f.inventories().size(), 2u);
  EXPECT_EQ(f.last_inventory().digests[0], block_digest(make_stub_block0()))
      << "the table as it is now, not an obsolete report";
  f.advance(kInventoryPostInstallWindowMs);
  EXPECT_EQ(f.inventories().size(), 2u) << "the reconnect report covered the change";
}

TEST(ValidatorCredentials, FailedPublicationIsRetriedAfterAPauseNotQueued) {
  Fixture f;
  f.client.connect();
  f.client.publish_result = PublishResult::TransportRefused;
  f.turn();
  f.turn();
  f.advance(kInventoryRetryMs - 1);
  EXPECT_TRUE(f.client.published.empty());
  EXPECT_EQ(f.credentials.counters().inventories_published, 0u);
  f.client.publish_result = PublishResult::Accepted;
  f.turn();
  EXPECT_TRUE(f.client.published.empty()) << "paused";
  f.advance(1);
  EXPECT_EQ(f.inventories().size(), 1u);

  // Without a valid wall clock there is no timestamp, so no report.
  f.client.disconnect();
  f.client.connect();
  const std::int64_t wall = *f.wall.now;
  f.wall.now.reset();
  f.turn();
  EXPECT_EQ(f.inventories().size(), 1u);
  f.wall.now = wall;
  f.monotonic.now += kInventoryRetryMs;
  f.turn();
  EXPECT_EQ(f.inventories().size(), 2u);
}

// --- block acceptance --------------------------------------------------------

TEST(ValidatorCredentials, InstallsAValidBlockDurablyAndMakesItsCodesMatch) {
  Fixture f;
  f.client.connect();
  f.turn();
  EXPECT_FALSE(f.table.find(code("1882")).has_value());

  f.deliver(kBlockTopic, opengate::testing::read_text_file(kMessages + "well-formed/block0.json"));
  EXPECT_EQ(f.events.installed, (std::vector<std::size_t>{0}));
  EXPECT_EQ(f.store.blocks.at(0), make_stub_block0());
  const std::optional<CredentialTable::Match> first = f.table.find(code("1882"));
  ASSERT_TRUE(first.has_value());
  EXPECT_EQ(first->block_index, 0u);
  EXPECT_EQ(first->slot, 0u);
  EXPECT_EQ(first->entry_meta, 1);
  const std::optional<CredentialTable::Match> second = f.table.find(code("111222"));
  ASSERT_TRUE(second.has_value());
  EXPECT_EQ(second->slot, 1u);
  EXPECT_EQ(second->entry_meta, 2);
  // Other lengths of the same digits and other codes do not match.
  for (const char* other : {"01882", "001882", "11222", "1883", "0000", "000000", "111223"}) {
    EXPECT_FALSE(f.table.find(code(other)).has_value()) << other;
  }
}

TEST(ValidatorCredentials, RejectsEveryMalformedFixtureWithoutChangingTheTable) {
  Fixture f;
  f.client.connect();
  f.deliver(kBlockTopic, block_message(0, make_stub_block0()));
  f.deliver(kBlockTopic, block_message(49, block_with("4711")));
  f.advance(kInventoryCoalesceMs);
  const InventoryDigests before = f.table.digests();
  const int stores_before = f.store.store_attempts;
  const std::size_t reports_before = f.inventories().size();

  std::size_t count = 0;
  for (const auto& entry : std::filesystem::directory_iterator(kMessages + "malformed")) {
    f.deliver(kBlockTopic, opengate::testing::read_text_file(entry.path().string()));
    ++count;
  }
  ASSERT_GT(count, 40u);
  f.advance(kInventoryPostInstallWindowMs);
  EXPECT_EQ(f.credentials.counters().blocks_rejected_invalid, count);
  EXPECT_EQ(f.events.rejected.size(), count);
  EXPECT_EQ(f.table.digests(), before);
  EXPECT_EQ(f.table.block(0), make_stub_block0());
  EXPECT_EQ(f.store.store_attempts, stores_before);
  EXPECT_EQ(f.inventories().size(), reports_before) << "a rejection triggers no report";
  EXPECT_TRUE(f.table.find(code("1882")).has_value());
}

TEST(ValidatorCredentials, RejectsRetainedBlocksEvenWhenTheyAreValid) {
  Fixture f;
  f.client.connect();
  f.turn();
  f.deliver(kBlockTopic, block_message(0, make_stub_block0()), /*retain=*/true);
  EXPECT_EQ(f.credentials.counters().blocks_rejected_retained, 1u);
  EXPECT_EQ(f.events.rejected, (std::vector<std::string>{"retained"}));
  EXPECT_TRUE(block_is_empty(f.table.block(0)));
  EXPECT_EQ(f.store.store_attempts, 0);
  EXPECT_FALSE(f.table.find(code("1882")).has_value());

  // A retained (legacy) message cannot clear an installed block either.
  f.deliver(kBlockTopic, block_message(0, make_stub_block0()));
  f.deliver(kBlockTopic, block_message(0, BlockBytes{}), /*retain=*/true);
  EXPECT_EQ(f.table.block(0), make_stub_block0());
}

TEST(ValidatorCredentials, IgnoresOtherTopicsIncludingAlternateBlockContracts) {
  Fixture f;
  f.client.connect();
  f.turn();
  const std::string valid = block_message(0, make_stub_block0());
  for (const char* topic :
       {"hoa/gate/main/auth/codes/update", "hoa/gate/main/auth/codes/state",
        "hoa/gate/other/auth/codes/block", "hoa/gate/main/auth/codes/block/0",
        "hoa/gate/main/auth/codes/inventory/validator-main"}) {
    MqttMessage message{topic, valid, 1, false, false, f.client.current.generation};
    EXPECT_FALSE(f.credentials.handle(message)) << topic;
  }
  EXPECT_TRUE(block_is_empty(f.table.block(0)));
  EXPECT_EQ(f.store.store_attempts, 0);
}

TEST(ValidatorCredentials, PersistenceFailureKeepsTheOldBlockAndReportsNoChange) {
  Fixture f;
  f.client.connect();
  f.turn();
  f.deliver(kBlockTopic, block_message(3, block_with("4711")));
  f.advance(kInventoryCoalesceMs);
  ASSERT_EQ(f.inventories().size(), 2u);

  f.store.fail_store = true;
  f.deliver(kBlockTopic, block_message(3, block_with("5822")));
  f.deliver(kBlockTopic, block_message(0, make_stub_block0()));
  EXPECT_EQ(f.events.persist_failed, (std::vector<std::size_t>{3, 0}));
  EXPECT_EQ(f.credentials.counters().persist_failures, 2u);
  EXPECT_TRUE(f.table.find(code("4711")).has_value());
  EXPECT_FALSE(f.table.find(code("5822")).has_value());
  EXPECT_FALSE(f.table.find(code("1882")).has_value());
  f.advance(kInventoryPostInstallWindowMs);
  EXPECT_EQ(f.inventories().size(), 2u) << "nothing was installed, so nothing new to report";

  // The next periodic report still describes the old bytes, so the manager
  // repairs again; with storage working the repair installs.
  f.advance(kInventoryPeriodMs);
  ASSERT_EQ(f.inventories().size(), 3u);
  EXPECT_EQ(f.last_inventory().digests[3], block_digest(block_with("4711")));
  EXPECT_EQ(f.last_inventory().digests[0], empty_block_digest());
  f.store.fail_store = false;
  f.deliver(kBlockTopic, block_message(0, make_stub_block0()));
  f.advance(kInventoryCoalesceMs);
  EXPECT_EQ(f.last_inventory().digests[0], block_digest(make_stub_block0()));
}

TEST(ValidatorCredentials, DigestChangesOnlyAfterASuccessfulInstallation) {
  Fixture f;
  f.client.connect();
  f.turn();
  const Sha256Digest before = f.table.digests()[5];
  f.deliver(kBlockTopic,
            opengate::testing::read_text_file(kMessages + "malformed/checksum-mismatch.json"));
  EXPECT_EQ(f.table.digests()[5], before);
  f.deliver(kBlockTopic, block_message(5, block_with("4711")));
  EXPECT_EQ(f.table.digests()[5], block_digest(block_with("4711")));
  // The digest is computed from the installed bytes, not taken from a message.
  EXPECT_EQ(f.table.digests()[5], sha256(f.table.block(5).data(), kBlockSizeBytes));
}

// --- the service wrapper -----------------------------------------------------

NodeConfig validator_config() {
  NodeConfig config;
  config.role = Role::Validator;
  config.area = "main";
  config.node_id = "validator-main";
  config.client_id = "main-validator-main";
  config.mqtt_brokers = {BrokerEndpoint{"127.0.0.1", 1883}};
  config.mqtt_username = "opengate";
  config.mqtt_password = "broker-password";
  config.validator.emplace();
  config.validator->data_dir = "/var/lib/opengate/validator-main";
  return config;
}

struct ServiceFixture {
  ServiceFixture() : console_file(std::fopen(dir.file("console.txt").c_str(), "w")),
                     console("opengate-validator", console_file),
                     table(store) {
    wall.now = 1766016000000;
  }
  ~ServiceFixture() { std::fclose(console_file); }
  std::string console_text() {
    std::fflush(console_file);
    return read_text_file(dir.file("console.txt"));
  }
  std::vector<Json> diagnostics() const {
    std::vector<Json> out;
    for (const MqttMessage& message : client.published) {
      if (message.topic == "hoa/gate/main/log/validator-main") {
        EXPECT_EQ(message.qos, 1);
        EXPECT_FALSE(message.retain);
        out.push_back(parse_json(message.payload).value);
      }
    }
    return out;
  }

  TempDir dir;
  NodeConfig config = validator_config();
  std::FILE* console_file;
  posix::Console console;
  MemoryBlockStore store;
  FakeMqttClient client;
  FakeWallClock wall;
  FakeMonotonicClock monotonic;
  CredentialTable table;
};

TEST(ValidatorService, MqttSettingsHoldACompleteRepair) {
  const ManagedMqttConfig mqtt = validator::validator_mqtt_config(validator_config());
  ASSERT_EQ(mqtt.subscriptions.size(), 2u);
  EXPECT_EQ(mqtt.subscriptions[0].filter, kBlockTopic);
  EXPECT_EQ(mqtt.subscriptions[1].filter, "hoa/gate/main/keypad/event") << "events last";
  EXPECT_EQ(mqtt.status_topic, "hoa/gate/main/validator-main/status");
  EXPECT_GE(mqtt.inbound_queue_capacity, kBlockCount);
}

TEST(ValidatorService, DecidesEventsAndKeepsCodesAndHashesOutOfLogs) {
  ServiceFixture f;
  f.table.recover();
  validator::ValidatorService service(f.config, f.client, f.wall, f.monotonic, f.table, f.console);
  service.poll();
  EXPECT_TRUE(f.client.published.empty());

  f.client.connect();
  service.poll();
  f.client.push(kBlockTopic, block_message(0, make_stub_block0()));
  for (const char* code : {"1882", "4711"}) {
    f.client.push("hoa/gate/main/keypad/event",
                  *serialize_keypad_event(KeypadEvent{"e-1", 1766016000000, "keypad-main", code}));
  }
  f.client.push("hoa/gate/main/keypad/event", R"({"code":"1882"})");
  f.client.push("hoa/gate/main/other", "{}");
  service.poll();
  f.monotonic.now += kInventoryCoalesceMs;
  service.poll();

  for (const MqttMessage& message : f.client.published) {
    EXPECT_EQ(message.payload.find("\"code\""), std::string::npos) << message.topic;
    EXPECT_EQ(message.payload.find("4711"), std::string::npos) << message.topic;
    // No digest ever appears in a diagnostic record.
    if (message.topic != kInventoryTopic) {
      EXPECT_EQ(message.payload.find("9f3e44e0"), std::string::npos);
      EXPECT_EQ(message.payload.find("6d9c54de"), std::string::npos);
    }
  }
  const std::vector<Json> diagnostics = f.diagnostics();
  ASSERT_EQ(diagnostics.size(), 1u);
  EXPECT_EQ(json_string(*json_member(diagnostics[0], "event")), "boot");
  EXPECT_EQ(to_compact_json(*json_member(diagnostics[0], "details")),
            R"({"blocks_restored":0,"storage_faults":0})");
  EXPECT_EQ(service.counters().blocks_installed, 1u);
  EXPECT_EQ(service.counters().inventories_published, 2u);
  EXPECT_EQ(service.unexpected_messages(), 1u);
  EXPECT_EQ(f.client.published_on("hoa/gate/main/keypad/feedback").size(), 2u);
  EXPECT_EQ(f.client.published_on("hoa/gate/main/actuator/cmd/open").size(), 1u);
  EXPECT_EQ(f.client.published_on("hoa/gate/main/audit/keycode").size(), 3u);
  const std::string console = f.console_text();
  EXPECT_NE(console.find("installed credential block 0"), std::string::npos) << console;
  EXPECT_EQ(console.find("1882"), std::string::npos);
  EXPECT_EQ(console.find("4711"), std::string::npos);
  EXPECT_NE(console.find("accepted a code from keypad keypad-main (keycode_match)"),
            std::string::npos)
      << console;
  EXPECT_NE(console.find("rejected a code from an unidentified keypad (malformed_event)"),
            std::string::npos)
      << console;
  EXPECT_NE(service.summary().find("blocks installed 1"), std::string::npos);
}

TEST(ValidatorService, ReportsStorageFaultsLocallyAndOnceAsADiagnostic) {
  ServiceFixture f;
  f.store.blocks[0] = make_stub_block0();
  f.store.blocks[4] = block_with("4711");
  f.store.load_faults[4] = BlockStore::LoadResult::Corrupt;
  f.store.blocks[9] = block_with("5822");
  f.store.load_faults[9] = BlockStore::LoadResult::Unreadable;
  f.table.recover();
  validator::ValidatorService service(f.config, f.client, f.wall, f.monotonic, f.table, f.console);

  std::string console = f.console_text();
  EXPECT_NE(console.find("stored block 4 is unusable (corrupt)"), std::string::npos) << console;
  EXPECT_NE(console.find("stored block 9 is unusable (unreadable)"), std::string::npos) << console;
  EXPECT_NE(console.find("restored 1 stored credential blocks"), std::string::npos) << console;

  f.client.connect();
  service.poll();
  f.client.disconnect();
  service.poll();
  f.client.connect();
  service.poll();
  std::vector<Json> diagnostics = f.diagnostics();
  ASSERT_EQ(diagnostics.size(), 2u) << "boot and one storage fault record, not one per connection";
  EXPECT_EQ(to_compact_json(*json_member(diagnostics[0], "details")),
            R"({"blocks_restored":1,"storage_faults":2})");
  EXPECT_EQ(json_string(*json_member(diagnostics[1], "event")), "storage_fault");
  EXPECT_EQ(json_string(*json_member(diagnostics[1], "level")), "error");
  EXPECT_EQ(to_compact_json(*json_member(diagnostics[1], "details")),
            R"({"operation":"recover","block_indices":[4,9]})");

  // A write failure later is reported when it happens.
  f.store.fail_store = true;
  f.client.push(kBlockTopic, block_message(4, block_with("6933")));
  service.poll();
  diagnostics = f.diagnostics();
  ASSERT_EQ(diagnostics.size(), 3u);
  EXPECT_EQ(to_compact_json(*json_member(diagnostics[2], "details")),
            R"({"operation":"store","block_indices":[4]})");
  console = f.console_text();
  EXPECT_NE(console.find("cannot store credential block 4"), std::string::npos) << console;

  f.client.push(kBlockTopic, "not json");
  f.client.push(kBlockTopic, block_message(0, BlockBytes{}), /*retain=*/true);
  service.poll();
  console = f.console_text();
  EXPECT_NE(console.find("rejected a credential block message (not_json)"), std::string::npos);
  EXPECT_NE(console.find("rejected a credential block message (retained)"), std::string::npos);
  EXPECT_EQ(f.table.block(0), make_stub_block0());
}

}  // namespace

// The credential data plane against a real broker (IMPLEMENTATION-PLAN M2,
// REQ-KEYCODE-VALIDATOR §6 and REQ-CODE-MANAGER §5, integration tests): the
// Validator and the stub Code Manager services in this process, and both real
// programs. Only synthetic test codes; nothing here can open a gate.
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>
#include <sys/stat.h>

#include "code_manager_service.h"
#include "integration.h"
#include "opengate/code_manager.h"
#include "opengate/credential_messages.h"
#include "opengate/hex.h"
#include "opengate/json.h"
#include "opengate/posix/file_block_store.h"
#include "opengate/posix/mosquitto_transport.h"
#include "opengate/posix/random_id.h"
#include "opengate/topics.h"
#include "probe_client.h"
#include "service_program.h"
#include "tcp_proxy.h"
#include "temp_dir.h"
#include "validator_service.h"

namespace {

using namespace opengate;
using namespace opengate::testing;
using opengate::posix::FileBlockStore;

CodeValue code(const std::string& text) { return parse_code(text).value_or(CodeValue{}); }

BlockBytes block_with(const std::string& text) {
  BlockBytes block{};
  set_block_word(block, 0, pack_entry(1, code(text)).value_or(0));
  return block;
}

InventoryDigests desired_digests() {
  InventoryDigests digests;
  digests.fill(empty_block_digest());
  digests[0] = block_digest(make_stub_block0());
  return digests;
}

NodeConfig base_config(Role role, const std::string& area, const std::string& node_id,
                       std::uint16_t port) {
  NodeConfig config;
  config.role = role;
  config.area = area;
  config.node_id = node_id;
  config.client_id = area + "-" + node_id;
  config.mqtt_brokers = {BrokerEndpoint{"127.0.0.1", port}};
  config.mqtt_username = shared_broker().username();
  config.mqtt_password = shared_broker().password();
  return config;
}

NodeConfig validator_config(const std::string& area, const std::string& node_id,
                            std::uint16_t port, const std::string& data_dir) {
  NodeConfig config = base_config(Role::Validator, area, node_id, port);
  config.validator.emplace();
  config.validator->data_dir = data_dir;
  return config;
}

ManagedMqttConfig fast(ManagedMqttConfig mqtt) {
  mqtt.backoff_min_ms = 50;
  mqtt.backoff_max_ms = 200;
  return mqtt;
}

// Real elapsed time plus whatever a test adds, to pass 30 minutes at once.
class SkippableClock final : public MonotonicClock {
 public:
  std::uint64_t now_ms() override { return real_.now_ms() + skipped_.load(); }
  void skip(std::uint64_t ms) { skipped_.fetch_add(ms); }

 private:
  posix::SteadyClock real_;
  std::atomic<std::uint64_t> skipped_{0};
};

// The Validator service in this process: real block files, real libmosquitto.
struct RunningValidator {
  RunningValidator(const NodeConfig& node_config, const std::string& console_path)
      : config(node_config),
        console_file(std::fopen(console_path.c_str(), "a")),
        console("opengate-validator", console_file),
        store(config.validator->data_dir),
        table(store),
        transport(node_connect_options(config)),
        client(transport, mqtt_clock, fast(validator::validator_mqtt_config(config))) {
    opened = store.open(config.area, config.node_id);
    EXPECT_EQ(opened, FileBlockStore::OpenResult::Ok);
    table.recover();
    service = std::make_unique<validator::ValidatorService>(config, client, wall, clock, table,
                                                            console);
  }
  ~RunningValidator() {
    client.stop();
    std::fclose(console_file);
  }
  void poll() { service->poll(); }

  NodeConfig config;
  std::FILE* console_file;
  posix::Console console;
  FileBlockStore store;
  FileBlockStore::OpenResult opened = FileBlockStore::OpenResult::DirectoryFailed;
  CredentialTable table;
  posix::SystemWallClock wall;
  posix::SteadyClock mqtt_clock;
  SkippableClock clock;  // inventory schedule
  posix::MosquittoTransport transport;
  ManagedMqttClient client;
  std::unique_ptr<validator::ValidatorService> service;
};

struct RunningManager {
  RunningManager(const NodeConfig& node_config, const std::string& console_path)
      : config(node_config),
        console_file(std::fopen(console_path.c_str(), "a")),
        console("opengate-code-manager", console_file),
        transport(node_connect_options(config)),
        client(transport, clock, fast(code_manager::code_manager_mqtt_config(config))),
        service(config, client, wall, clock, ids, console) {}
  ~RunningManager() {
    client.stop();
    std::fclose(console_file);
  }
  void poll() { service.poll(); }

  NodeConfig config;
  std::FILE* console_file;
  posix::Console console;
  posix::SystemWallClock wall;
  posix::SteadyClock clock;
  posix::RandomIdGenerator ids;
  posix::MosquittoTransport transport;
  ManagedMqttClient client;
  code_manager::CodeManagerService service;
};

class CredentialIntegration : public ::testing::Test {
 protected:
  void SetUp() override {
    area_ = unique_area();
    root_ = area_topic_root(area_);
    block_topic_ = code_block_topic(area_);
    watcher_ = probe("watcher");
    ASSERT_TRUE(watcher_->subscribe(root_ + "/auth/codes/#"));
  }
  void TearDown() override {
    // Services stop before the directory with their files goes away.
    manager_.reset();
    validators_.clear();
  }

  std::unique_ptr<ProbeClient> probe(const std::string& name) {
    TestBroker& broker = shared_broker();
    auto client = std::make_unique<ProbeClient>(area_ + "-" + name, broker.port(),
                                                broker.username(), broker.password());
    EXPECT_EQ(client->connect(), 0);
    return client;
  }

  std::string data_dir(const std::string& node_id) const { return dir_.file("data-" + node_id); }

  RunningValidator& start_validator(const std::string& node_id = "validator-main",
                                    std::uint16_t port = 0) {
    validators_.push_back(std::make_unique<RunningValidator>(
        validator_config(area_, node_id, port != 0 ? port : shared_broker().port(),
                         data_dir(node_id)),
        dir_.file("console-" + node_id + ".txt")));
    return *validators_.back();
  }
  void stop_validator(RunningValidator& validator) {
    for (auto it = validators_.begin(); it != validators_.end(); ++it) {
      if (it->get() == &validator) {
        validators_.erase(it);
        return;
      }
    }
  }
  RunningManager& start_manager() {
    manager_ = std::make_unique<RunningManager>(
        base_config(Role::CodeManager, area_, "code-manager-main", shared_broker().port()),
        dir_.file("console-manager.txt"));
    return *manager_;
  }

  // Runs every service in this process until `done`.
  bool run_until(const std::function<bool()>& done, int timeout_ms = 10000) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (true) {
      for (const auto& validator : validators_) {
        validator->poll();
      }
      if (manager_) {
        manager_->poll();
      }
      if (done()) {
        return true;
      }
      if (std::chrono::steady_clock::now() >= deadline) {
        return false;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  }
  void run_for(int duration_ms) {
    run_until([] { return false; }, duration_ms);
  }

  // Stores blocks in a Validator's data directory before it starts.
  void preload(const std::string& node_id,
               const std::vector<std::pair<std::size_t, BlockBytes>>& blocks) {
    FileBlockStore store(data_dir(node_id));
    ASSERT_EQ(store.open(area_, node_id), FileBlockStore::OpenResult::Ok);
    for (const auto& [index, bytes] : blocks) {
      ASSERT_TRUE(store.store(index, bytes));
    }
  }

  // Block messages the watcher has seen, in order.
  std::vector<CodeBlockMessage> blocks_seen() {
    std::vector<CodeBlockMessage> out;
    for (const ProbeMessage& message : watcher_->messages_on(block_topic_)) {
      EXPECT_EQ(message.qos, 1);
      EXPECT_FALSE(message.retain);
      const CodeBlockParseResult parsed = parse_code_block_message(message.payload);
      EXPECT_TRUE(parsed.ok()) << code_block_error_name(parsed.error);
      out.push_back(parsed.message);
    }
    return out;
  }
  std::vector<std::size_t> block_indices_seen() {
    std::vector<std::size_t> out;
    for (const CodeBlockMessage& block : blocks_seen()) {
      out.push_back(block.block_index);
    }
    return out;
  }
  // Inventories of one Validator the watcher has seen, in order.
  std::vector<InventoryMessage> inventories_seen(const std::string& node_id = "validator-main") {
    std::vector<InventoryMessage> out;
    for (const ProbeMessage& message : watcher_->messages_on(inventory_topic(area_, node_id))) {
      const InventoryParseResult parsed = parse_inventory_message(message.payload);
      EXPECT_TRUE(parsed.ok()) << inventory_error_name(parsed.error);
      out.push_back(parsed.message);
    }
    return out;
  }
  bool last_inventory_is(const InventoryDigests& digests,
                         const std::string& node_id = "validator-main") {
    const std::vector<InventoryMessage> all = inventories_seen(node_id);
    return !all.empty() && all.back().digests == digests;
  }

  // The retained inventory, as a client subscribing now receives it.
  std::optional<ProbeMessage> retained_inventory(const std::string& node_id = "validator-main") {
    auto late = probe("late-" + std::to_string(++late_probes_));
    EXPECT_TRUE(late->subscribe(inventory_topic(area_, node_id)));
    if (!late->wait_for_messages(1, 3000)) {
      return std::nullopt;
    }
    return late->messages()[0];
  }

  // The reported hashes describe the bytes that are active and on disk.
  void expect_inventory_matches_table(RunningValidator& validator) {
    const std::optional<ProbeMessage> retained = retained_inventory(validator.config.node_id);
    ASSERT_TRUE(retained.has_value());
    EXPECT_TRUE(retained->retain);
    EXPECT_EQ(retained->qos, 1);
    const InventoryParseResult parsed = parse_inventory_message(retained->payload);
    ASSERT_TRUE(parsed.ok());
    EXPECT_EQ(parsed.message.validator_id, validator.config.node_id);
    for (std::size_t index = 0; index < kBlockCount; ++index) {
      EXPECT_EQ(parsed.message.digests[index], block_digest(validator.table.block(index)))
          << index;
      BlockBytes stored{};
      const BlockStore::LoadResult loaded = FileBlockStore::read_block_file(
          FileBlockStore::block_path(validator.config.validator->data_dir, index), stored);
      if (loaded == BlockStore::LoadResult::Loaded) {
        EXPECT_EQ(stored, validator.table.block(index)) << index;
      } else {
        EXPECT_TRUE(block_is_empty(validator.table.block(index))) << index;
      }
    }
  }

  void expect_stub_codes_match(const CredentialTable& table) {
    const std::optional<CredentialTable::Match> first = table.find(code("1882"));
    ASSERT_TRUE(first.has_value());
    EXPECT_EQ(first->block_index, 0u);
    EXPECT_EQ(first->entry_meta, 1);
    const std::optional<CredentialTable::Match> second = table.find(code("111222"));
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(second->entry_meta, 2);
    // Other lengths of the same digits, and other codes, are rejected.
    for (const char* other : {"01882", "001882", "11222", "1883", "0000", "111223"}) {
      EXPECT_FALSE(table.find(code(other)).has_value()) << other;
    }
  }

  TempDir dir_;
  std::string area_;
  std::string root_;
  std::string block_topic_;
  std::unique_ptr<ProbeClient> watcher_;
  std::vector<std::unique_ptr<RunningValidator>> validators_;
  std::unique_ptr<RunningManager> manager_;
  int late_probes_ = 0;
};

// --- startup order -----------------------------------------------------------

TEST_F(CredentialIntegration, ManagerFirstThenAnEmptyValidatorObtainsBlock0) {
  RunningManager& manager = start_manager();
  ASSERT_TRUE(run_until([&] { return manager.service.counters().initial_pushes == 1; }));
  // Block 0 once after subscribing, none of the 49 empty blocks.
  ASSERT_TRUE(watcher_->wait_for_messages(1));
  EXPECT_EQ(block_indices_seen(), (std::vector<std::size_t>{0}));

  RunningValidator& validator = start_validator();
  EXPECT_FALSE(validator.table.find(code("1882")).has_value()) << "first boot: nothing installed";
  ASSERT_TRUE(run_until([&] { return last_inventory_is(desired_digests()); }));

  // First report: the all-empty table. Then Block 0 arrives and is reported.
  const std::vector<InventoryMessage> reports = inventories_seen();
  ASSERT_EQ(reports.size(), 2u);
  for (const Sha256Digest& digest : reports[0].digests) {
    EXPECT_EQ(digest, empty_block_digest());
  }
  EXPECT_EQ(block_indices_seen(), (std::vector<std::size_t>{0, 0}))
      << "the connect push and one repair of index 0";
  EXPECT_EQ(blocks_seen()[1].bytes, make_stub_block0());
  EXPECT_EQ(blocks_seen()[1].version, "stub-v0.1");
  EXPECT_EQ(blocks_seen()[1].source_node_id, "code-manager-main");
  EXPECT_NE(blocks_seen()[0].update_id, blocks_seen()[1].update_id);
  expect_stub_codes_match(validator.table);
  expect_inventory_matches_table(validator);

  // The matching report is answered with nothing: no publication loop.
  run_for(400);
  EXPECT_EQ(block_indices_seen().size(), 2u);
  EXPECT_EQ(inventories_seen().size(), 2u);
  EXPECT_EQ(manager.service.counters().inventories_matching, 1u);

  // Block messages are not retained: a late subscriber gets none.
  auto late = probe("late-blocks");
  ASSERT_TRUE(late->subscribe(block_topic_));
  EXPECT_FALSE(late->wait_for_messages(1, 300));
}

TEST_F(CredentialIntegration, ValidatorFirstThenTheManagerUsesItsRetainedInventory) {
  RunningValidator& validator = start_validator();
  ASSERT_TRUE(run_until([&] { return inventories_seen().size() == 1; }));
  run_for(200);
  EXPECT_TRUE(blocks_seen().empty());
  EXPECT_FALSE(validator.table.find(code("1882")).has_value());

  // The manager starts later and learns the difference from the retained
  // report, without the Validator saying anything new.
  RunningManager& manager = start_manager();
  ASSERT_TRUE(run_until([&] { return last_inventory_is(desired_digests()); }));
  expect_stub_codes_match(validator.table);
  expect_inventory_matches_table(validator);
  EXPECT_EQ(manager.service.counters().inventories_mismatching, 1u);
  for (const CodeBlockMessage& block : blocks_seen()) {
    EXPECT_EQ(block.block_index, 0u) << "only Block 0 differs from an empty table";
  }
  run_for(400);
  EXPECT_LE(blocks_seen().size(), 2u);
  EXPECT_EQ(inventories_seen().size(), 2u);
}

// --- stale, missed and corrupt data ------------------------------------------

TEST_F(CredentialIntegration, StaleBlocksIncludingNonzeroIndicesAreReplaced) {
  // An earlier table: something else at index 0, and codes at indices the
  // stub leaves empty.
  preload("validator-main", {{0, block_with("4711")},
                             {7, block_with("5822")},
                             {49, block_with("6933")}});
  RunningValidator& validator = start_validator();
  ASSERT_TRUE(run_until([&] { return inventories_seen().size() == 1; }));
  // With the manager offline the installed (stale) blocks stay in use.
  EXPECT_TRUE(validator.table.find(code("4711")).has_value());
  EXPECT_TRUE(validator.table.find(code("6933")).has_value());
  EXPECT_EQ(inventories_seen()[0].digests[7], block_digest(block_with("5822")));

  start_manager();
  ASSERT_TRUE(run_until([&] { return last_inventory_is(desired_digests()); }));
  expect_stub_codes_match(validator.table);
  for (const char* stale : {"4711", "5822", "6933"}) {
    EXPECT_FALSE(validator.table.find(code(stale)).has_value()) << stale;
  }
  // Explicit zero blocks were sent for the nonzero indices, and stored.
  bool zero_at_7 = false;
  bool zero_at_49 = false;
  for (const CodeBlockMessage& block : blocks_seen()) {
    EXPECT_TRUE(block.block_index == 0 || block.block_index == 7 || block.block_index == 49)
        << "matching indices are not published: " << block.block_index;
    zero_at_7 = zero_at_7 || (block.block_index == 7 && block_is_empty(block.bytes));
    zero_at_49 = zero_at_49 || (block.block_index == 49 && block_is_empty(block.bytes));
  }
  EXPECT_TRUE(zero_at_7);
  EXPECT_TRUE(zero_at_49);
  BlockBytes stored = block_with("9999");
  ASSERT_EQ(FileBlockStore::read_block_file(
                FileBlockStore::block_path(data_dir("validator-main"), 49), stored),
            BlockStore::LoadResult::Loaded);
  EXPECT_TRUE(block_is_empty(stored));
  expect_inventory_matches_table(validator);
}

TEST_F(CredentialIntegration, MissedRepairIsMadeUpAtTheNextReport) {
  preload("validator-main", {{5, block_with("4711")}});
  TcpProxy proxy(shared_broker().port());
  RunningValidator& validator = start_validator("validator-main", proxy.port());
  ASSERT_TRUE(run_until([&] { return inventories_seen().size() == 1; }));

  // The Validator loses its connection; the manager then repairs from the
  // retained report, and those blocks go past the Validator.
  proxy.set_refuse_connections(true);
  proxy.drop_connections();
  ASSERT_TRUE(run_until([&] { return !validator.client.status().connected; }));
  RunningManager& manager = start_manager();
  ASSERT_TRUE(run_until([&] { return manager.service.counters().repairs_published >= 2; }));
  run_for(300);
  EXPECT_TRUE(validator.table.find(code("4711")).has_value()) << "nothing arrived";
  EXPECT_FALSE(validator.table.find(code("1882")).has_value());
  const std::size_t missed = blocks_seen().size();

  // Back online: the Validator reports its table as it is now, and the
  // manager repairs it. Nothing was queued for it in between.
  proxy.set_refuse_connections(false);
  ASSERT_TRUE(run_until([&] { return last_inventory_is(desired_digests()); }));
  EXPECT_GT(blocks_seen().size(), missed);
  expect_stub_codes_match(validator.table);
  EXPECT_FALSE(validator.table.find(code("4711")).has_value());
  expect_inventory_matches_table(validator);
}

TEST_F(CredentialIntegration, FailedInstallationIsRepairedAtThePeriodicReport) {
  RunningManager& manager = start_manager();
  RunningValidator& validator = start_validator();
  // Block 0 cannot be written: a directory has the name of its temporary file.
  const std::string obstacle = data_dir("validator-main") + "/block-00.tmp";
  ASSERT_EQ(::mkdir(obstacle.c_str(), 0700), 0);

  ASSERT_TRUE(run_until([&] { return validator.service->counters().persist_failures >= 1; }));
  run_for(1500);
  EXPECT_FALSE(validator.table.find(code("1882")).has_value())
      << "a block that was not committed never authorizes";
  // The Validator did not claim the block and did not report again; the
  // manager does not retry by itself.
  EXPECT_EQ(inventories_seen().size(), 1u);
  const std::size_t published = manager.service.counters().repairs_published;
  run_for(500);
  EXPECT_EQ(manager.service.counters().repairs_published, published) << "no retry loop";

  // Storage works again. Thirty minutes pass (injected): the periodic report
  // still shows the empty block, and the manager repairs it.
  ASSERT_EQ(::rmdir(obstacle.c_str()), 0);
  validator.clock.skip(kInventoryPeriodMs);
  ASSERT_TRUE(run_until([&] { return last_inventory_is(desired_digests()); }));
  expect_stub_codes_match(validator.table);
  expect_inventory_matches_table(validator);
  const std::string console = read_text_file(dir_.file("console-validator-main.txt"));
  EXPECT_NE(console.find("cannot store credential block 0"), std::string::npos) << console;
}

TEST_F(CredentialIntegration, CorruptStoredBlocksNeverAuthorizeAndAreRepaired) {
  preload("validator-main", {{0, make_stub_block0()}, {9, block_with("4711")}});
  // Damage both files: one byte flipped, one cut off.
  const std::string path0 = FileBlockStore::block_path(data_dir("validator-main"), 0);
  std::string content = read_text_file(path0);
  ASSERT_EQ(content.size(), posix::kBlockFileSize);
  content[10] = static_cast<char>(content[10] ^ 0x40);
  write_text_file(path0, content);
  const std::string path9 = FileBlockStore::block_path(data_dir("validator-main"), 9);
  write_text_file(path9, read_text_file(path9).substr(0, 120));

  RunningValidator& validator = start_validator();
  EXPECT_EQ(validator.table.recovery().faults, 2u);
  EXPECT_FALSE(validator.table.find(code("1882")).has_value());
  EXPECT_FALSE(validator.table.find(code("111222")).has_value());
  EXPECT_FALSE(validator.table.find(code("4711")).has_value());
  ASSERT_TRUE(run_until([&] { return inventories_seen().size() == 1; }));
  const InventoryMessage first_report = inventories_seen()[0];
  for (const Sha256Digest& digest : first_report.digests) {
    EXPECT_EQ(digest, empty_block_digest()) << "corrupt blocks are reported as empty";
  }
  const std::string console = read_text_file(dir_.file("console-validator-main.txt"));
  EXPECT_NE(console.find("stored block 0 is unusable (corrupt)"), std::string::npos) << console;
  EXPECT_NE(console.find("stored block 9 is unusable (corrupt)"), std::string::npos) << console;

  // The storage fault also goes out as a diagnostic record, without hashes.
  auto diagnostics = probe("diagnostics");
  ASSERT_TRUE(diagnostics->subscribe(diagnostic_topic(area_, "validator-main")));
  stop_validator(validator);
  RunningValidator& restarted = start_validator();
  ASSERT_TRUE(run_until([&] { return diagnostics->messages().size() >= 2; }));
  const std::string fault = diagnostics->messages()[1].payload;
  EXPECT_NE(fault.find(R"("event":"storage_fault")"), std::string::npos) << fault;
  EXPECT_NE(fault.find(R"("block_indices":[0,9])"), std::string::npos) << fault;

  start_manager();
  ASSERT_TRUE(run_until([&] { return last_inventory_is(desired_digests()); }));
  expect_stub_codes_match(restarted.table);
  expect_inventory_matches_table(restarted);
  BlockBytes stored{};
  EXPECT_EQ(FileBlockStore::read_block_file(path0, stored), BlockStore::LoadResult::Loaded);
  EXPECT_EQ(stored, make_stub_block0());
}

TEST_F(CredentialIntegration, InvalidAndRetainedBlockMessagesDoNotOverwriteInstalledBlocks) {
  preload("validator-main", {{0, make_stub_block0()}, {3, block_with("4711")}});
  // Legacy retained data on the block topic: valid in itself, and it would
  // clear Block 0.
  CodeBlockMessage legacy;
  legacy.update_id = "legacy";
  legacy.timestamp = 1766016000000;
  legacy.source_node_id = "someone";
  legacy.version = "old";
  legacy.block_index = 0;
  auto intruder = probe("intruder");
  ASSERT_TRUE(intruder->publish(block_topic_, *serialize_code_block_message(legacy), 1, true));

  RunningValidator& validator = start_validator();
  ASSERT_TRUE(run_until(
      [&] { return validator.service->counters().blocks_rejected_retained == 1; }));
  EXPECT_EQ(validator.table.block(0), make_stub_block0());

  // Live, but invalid.
  const std::string fixtures = std::string(OPENGATE_FIXTURE_DIR) + "/messages/code-block/";
  std::uint64_t sent = 0;
  for (const char* name : {"checksum-mismatch", "payload-199-bytes", "block-index-50",
                           "entry-malformed-in-last-slot", "encoding-hex", "not-json-truncated",
                           "block-number-instead-of-block-index"}) {
    ASSERT_TRUE(intruder->publish(
        block_topic_, read_text_file(fixtures + "malformed/" + name + ".json"), 1, false));
    ++sent;
  }
  // Other block contracts are not even subscribed.
  ASSERT_TRUE(intruder->publish(root_ + "/auth/codes/update",
                                read_text_file(fixtures + "well-formed/empty-block-index-0.json"),
                                1, false));
  ASSERT_TRUE(run_until(
      [&] { return validator.service->counters().blocks_rejected_invalid == sent; }));
  run_for(1500);

  EXPECT_EQ(validator.table.block(0), make_stub_block0());
  EXPECT_EQ(validator.table.block(3), block_with("4711"));
  EXPECT_EQ(validator.service->counters().blocks_installed, 0u);
  EXPECT_EQ(validator.service->unexpected_messages(), 0u);
  EXPECT_EQ(inventories_seen().size(), 1u) << "rejections trigger no report";
  expect_inventory_matches_table(validator);
  // Remove the retained test message from the broker.
  ASSERT_TRUE(intruder->publish(block_topic_, "", 1, true));
}

// --- restarts and outages ----------------------------------------------------

TEST_F(CredentialIntegration, CachedBlocksSurviveRestartAndWorkWithTheManagerOffline) {
  start_manager();
  RunningValidator& first = start_validator();
  ASSERT_TRUE(run_until([&] { return last_inventory_is(desired_digests()); }));
  manager_.reset();        // the manager goes away
  stop_validator(first);   // and the Validator restarts
  watcher_->clear_messages();

  RunningValidator& validator = start_validator();
  // Usable straight after local recovery, before any connection.
  EXPECT_EQ(validator.table.recovery().restored, 1u);
  expect_stub_codes_match(validator.table);
  ASSERT_TRUE(run_until([&] { return inventories_seen().size() == 1; }));
  EXPECT_EQ(inventories_seen()[0].digests, desired_digests())
      << "the report after restart describes the restored blocks";
  expect_inventory_matches_table(validator);
  run_for(300);
  EXPECT_TRUE(blocks_seen().empty());

  // A restarted manager pushes Block 0 once and finds nothing to repair.
  RunningManager& manager = start_manager();
  ASSERT_TRUE(run_until([&] { return manager.service.counters().inventories_matching >= 1; }));
  run_for(1500);
  EXPECT_EQ(block_indices_seen(), (std::vector<std::size_t>{0}));
  EXPECT_EQ(manager.service.counters().repairs_published, 0u);
  EXPECT_EQ(validator.service->counters().blocks_unchanged, 1u);
  EXPECT_EQ(validator.service->counters().blocks_installed, 0u);
  EXPECT_EQ(inventories_seen().size(), 1u) << "an identical block triggers no report";
}

TEST_F(CredentialIntegration, BrokerRestartReconnectsBothAndKeepsTheTable) {
  RunningManager& manager = start_manager();
  RunningValidator& validator = start_validator();
  ASSERT_TRUE(run_until([&] { return last_inventory_is(desired_digests()); }));

  TestBroker& broker = shared_broker();
  broker.stop();
  ASSERT_TRUE(run_until([&] {
    return !validator.client.status().connected && !manager.client.status().connected;
  }));
  // Offline: the installed blocks keep working.
  expect_stub_codes_match(validator.table);
  broker.start();
  ASSERT_TRUE(run_until([&] {
    return validator.client.status().generation == 2 && manager.client.status().generation == 2 &&
           validator.service->counters().inventories_published >= 3 &&
           manager.service.counters().initial_pushes == 2;
  }, 20000));
  run_for(1500);

  expect_stub_codes_match(validator.table);
  EXPECT_EQ(validator.service->counters().blocks_installed, 1u) << "nothing was reinstalled";
  EXPECT_EQ(manager.service.counters().repairs_published, 1u) << "nothing needed repair again";
  watcher_ = probe("watcher-after-restart");
  expect_inventory_matches_table(validator);
}

TEST_F(CredentialIntegration, PeriodicReportsOfAMatchingTableCauseNoPublication) {
  RunningManager& manager = start_manager();
  RunningValidator& validator = start_validator();
  ASSERT_TRUE(run_until([&] { return last_inventory_is(desired_digests()); }));
  const std::size_t blocks = blocks_seen().size();
  const std::size_t reports = inventories_seen().size();

  // Three 30-minute periods, by injected time.
  for (std::size_t period = 1; period <= 3; ++period) {
    validator.clock.skip(kInventoryPeriodMs);
    ASSERT_TRUE(run_until([&] { return inventories_seen().size() == reports + period; }));
    EXPECT_EQ(inventories_seen().back().digests, desired_digests());
  }
  ASSERT_TRUE(run_until([&] { return manager.service.counters().inventories_matching == 4; }));
  run_for(300);
  EXPECT_EQ(blocks_seen().size(), blocks) << "unchanged blocks are not republished";
  // Less than a period: no report.
  validator.clock.skip(kInventoryPeriodMs - 60000);
  run_for(300);
  EXPECT_EQ(inventories_seen().size(), reports + 3);
}

// --- several Validators, other areas, unauthorized reports -------------------

TEST_F(CredentialIntegration, ValidatorsAreReconciledSeparatelyAndRepairsAreHarmlessToOthers) {
  start_manager();
  RunningValidator& first = start_validator("validator-a");
  ASSERT_TRUE(run_until([&] { return last_inventory_is(desired_digests(), "validator-a"); }));
  const std::size_t first_reports = inventories_seen("validator-a").size();

  // A second Validator with a stale block joins the area.
  preload("validator-b", {{20, block_with("4711")}});
  RunningValidator& second = start_validator("validator-b");
  ASSERT_TRUE(run_until([&] { return last_inventory_is(desired_digests(), "validator-b"); }));
  expect_stub_codes_match(second.table);
  EXPECT_FALSE(second.table.find(code("4711")).has_value());
  run_for(1500);

  // The first Validator received the same repairs: equal bytes, so no write
  // and no extra report.
  EXPECT_GE(first.service->counters().blocks_unchanged, 2u);
  EXPECT_EQ(first.service->counters().blocks_installed, 1u);
  EXPECT_EQ(inventories_seen("validator-a").size(), first_reports);
  expect_inventory_matches_table(first);
  expect_inventory_matches_table(second);
}

TEST_F(CredentialIntegration, ManagerIgnoresMismatchedIdsAndOtherAreas) {
  RunningManager& manager = start_manager();
  ASSERT_TRUE(run_until([&] { return manager.service.counters().initial_pushes == 1; }));
  ASSERT_TRUE(watcher_->wait_for_messages(1));

  // An all-empty inventory would need Block 0, but its validator_id is not
  // the one of its topic.
  InventoryMessage report;
  report.timestamp = 1766016000000;
  report.validator_id = "validator-other";
  report.digests.fill(empty_block_digest());
  auto intruder = probe("intruder");
  ASSERT_TRUE(intruder->publish(inventory_topic(area_, "validator-main"),
                                *serialize_inventory_message(report), 1, false));
  ASSERT_TRUE(intruder->publish(inventory_topic(area_, "validator-main"), "{}", 1, false));
  ASSERT_TRUE(run_until([&] { return manager.service.counters().inventories_rejected == 2; }));

  // A Validator of another area: its inventory is on another area's topic.
  const std::string other_area = unique_area();
  auto other_watcher = probe("other-watcher");
  ASSERT_TRUE(other_watcher->subscribe(area_topic_root(other_area) + "/auth/codes/block"));
  validators_.push_back(std::make_unique<RunningValidator>(
      validator_config(other_area, "validator-main", shared_broker().port(),
                       dir_.file("data-other-area")),
      dir_.file("console-other-area.txt")));
  RunningValidator& other = *validators_.back();
  ASSERT_TRUE(run_until([&] { return other.service->counters().inventories_published == 1; }));
  run_for(700);

  EXPECT_EQ(block_indices_seen(), (std::vector<std::size_t>{0})) << "only the connect push";
  EXPECT_EQ(manager.service.counters().repairs_published, 0u);
  EXPECT_TRUE(other_watcher->messages().empty()) << "nothing was published into the other area";
  EXPECT_FALSE(other.table.find(code("1882")).has_value());
  EXPECT_EQ(manager.service.unexpected_messages(), 0u);
}

TEST_F(CredentialIntegration, MaximumSizeInventoryPassesTheBrokerPacketLimit) {
  // The longest area and Validator ID, and a table whose 50 hashes all differ
  // from the empty block.
  area_ = std::string(64 - area_.size(), 'a') + area_;
  const std::string node_id(64, 'V');
  std::vector<std::pair<std::size_t, BlockBytes>> blocks;
  for (std::size_t index = 0; index < kBlockCount; ++index) {
    blocks.emplace_back(index, block_with(std::to_string(100000 + index)));
  }
  preload(node_id, blocks);
  auto subscriber = probe("max-size");
  ASSERT_TRUE(subscriber->subscribe(inventory_topic(area_, node_id)));

  RunningValidator& validator = start_validator(node_id);
  ASSERT_TRUE(run_until([&] { return !subscriber->messages().empty(); }));
  const ProbeMessage report = subscriber->messages()[0];
  EXPECT_EQ(report.topic.size(), 159u);
  EXPECT_GE(report.payload.size(), 3479u - 3u) << "timestamps today have 13 digits, not 16";
  EXPECT_LE(mqtt_publish_packet_size(report.topic.size(), report.payload.size(), 1),
            kMqttMaxPacketBytes);
  const InventoryParseResult parsed = parse_inventory_message(report.payload);
  ASSERT_TRUE(parsed.ok());
  EXPECT_EQ(parsed.message.digests, validator.table.digests());
  EXPECT_TRUE(validator.client.status().connected) << "the broker did not disconnect the sender";
}

// --- the real programs -------------------------------------------------------

class CredentialPrograms : public CredentialIntegration {
 protected:
  // The programs run on their own, so a failure is only explained by what they
  // and the broker logged.
  void TearDown() override {
    if (HasFailure()) {
      for (const char* name : {"validator.txt", "validator-2.txt", "manager.txt"}) {
        print_log(name, dir_.file(name));
      }
      print_log("broker", shared_broker().directory() + "/broker/mosquitto.log");
    }
    CredentialIntegration::TearDown();
  }
  static void print_log(const std::string& name, const std::string& path) {
    std::istringstream lines(read_text_file(path));
    for (std::string line; std::getline(lines, line);) {
      std::cout << "service-log " << name << ": " << line << '\n';
    }
  }

  void write_configs() {
    const std::uint16_t port = shared_broker().port();
    write_text_file(dir_.file("validator.json"),
                    to_compact_json(node_config_to_json(
                        validator_config(area_, "validator-main", port,
                                         data_dir("validator-main")),
                        SecretMode::Include)));
    write_text_file(dir_.file("code-manager.json"),
                    to_compact_json(node_config_to_json(
                        base_config(Role::CodeManager, area_, "code-manager-main", port),
                        SecretMode::Include)));
  }
  std::unique_ptr<ServiceProgram> validator_program(const std::string& log = "validator.txt") {
    return std::make_unique<ServiceProgram>(OPENGATE_VALIDATOR_BINARY,
                                            dir_.file("validator.json"), dir_.file(log));
  }
  std::unique_ptr<ServiceProgram> manager_program(const std::string& log = "manager.txt") {
    return std::make_unique<ServiceProgram>(OPENGATE_CODE_MANAGER_BINARY,
                                            dir_.file("code-manager.json"), dir_.file(log));
  }
  bool wait_for_inventory(const InventoryDigests& digests, int timeout_ms = 20000) {
    return wait_until([&] { return last_inventory_is(digests); }, timeout_ms);
  }
  BlockStore::LoadResult stored_block(std::size_t index, BlockBytes& out) {
    return FileBlockStore::read_block_file(
        FileBlockStore::block_path(data_dir("validator-main"), index), out);
  }
  void expect_no_secrets(const std::string& log) {
    EXPECT_EQ(log.find(shared_broker().password()), std::string::npos);
    EXPECT_EQ(log.find("1882"), std::string::npos) << "no access code in a service log";
    EXPECT_EQ(log.find("111222"), std::string::npos);
    EXPECT_EQ(log.find("9f3e44e0"), std::string::npos) << "no inventory hash in a service log";
    EXPECT_EQ(log.find("6d9c54de"), std::string::npos);
  }
};

TEST_F(CredentialPrograms, ValidatorThenManagerReconcileAndStopCleanly) {
  write_configs();
  auto statuses = probe("statuses");
  ASSERT_TRUE(statuses->subscribe(root_ + "/+/status"));

  auto validator = validator_program();
  InventoryDigests empty;
  empty.fill(empty_block_digest());
  ASSERT_TRUE(wait_for_inventory(empty));
  BlockBytes stored{};
  EXPECT_EQ(stored_block(0, stored), BlockStore::LoadResult::NotProvisioned);

  auto manager = manager_program();
  ASSERT_TRUE(wait_for_inventory(desired_digests()));
  ASSERT_EQ(stored_block(0, stored), BlockStore::LoadResult::Loaded);
  EXPECT_EQ(stored, make_stub_block0());
  for (std::size_t index = 1; index < kBlockCount; ++index) {
    EXPECT_EQ(stored_block(index, stored), BlockStore::LoadResult::NotProvisioned) << index;
  }
  struct stat info {};
  ASSERT_EQ(::stat(FileBlockStore::block_path(data_dir("validator-main"), 0).c_str(), &info), 0);
  EXPECT_EQ(static_cast<unsigned>(info.st_mode) & 0777u, 0600u);

  // Retained inventory and retained status for both nodes.
  const std::optional<ProbeMessage> retained = retained_inventory();
  ASSERT_TRUE(retained.has_value());
  EXPECT_TRUE(retained->retain);
  ASSERT_TRUE(statuses->wait_for_messages(2));
  // The watcher can see the matching report before the manager has handled
  // it; let the manager compare it before it is told to stop.
  ASSERT_TRUE(wait_until([&] {
    return read_text_file(dir_.file("manager.txt")).find("matches the desired table") !=
           std::string::npos;
  }));

  EXPECT_EQ(validator->terminate(), 0);
  EXPECT_EQ(manager->terminate(), 0);
  ASSERT_TRUE(wait_until([&] {
    return statuses->messages_on(status_topic(area_, "validator-main")).size() == 2 &&
           statuses->messages_on(status_topic(area_, "code-manager-main")).size() == 2;
  }));
  EXPECT_EQ(statuses->messages_on(status_topic(area_, "validator-main"))[1].payload, "offline");
  EXPECT_EQ(statuses->messages_on(status_topic(area_, "code-manager-main"))[1].payload,
            "offline");

  const std::string validator_log = read_text_file(dir_.file("validator.txt"));
  EXPECT_NE(validator_log.find("installed credential block 0"), std::string::npos)
      << validator_log;
  EXPECT_NE(validator_log.find("stopping: blocks installed 1"), std::string::npos)
      << validator_log;
  const std::string manager_log = read_text_file(dir_.file("manager.txt"));
  EXPECT_NE(manager_log.find("differs in 1 blocks; published 1 replacements"), std::string::npos)
      << manager_log;
  EXPECT_NE(manager_log.find("matches the desired table"), std::string::npos) << manager_log;
  expect_no_secrets(validator_log);
  expect_no_secrets(manager_log);
}

TEST_F(CredentialPrograms, ManagerFirstRepairsAPreloadedValidatorAndBlocksSurviveAKill) {
  write_configs();
  preload("validator-main", {{0, block_with("4711")}, {31, block_with("5822")}});

  auto manager = manager_program();
  ASSERT_TRUE(wait_until([&] { return block_indices_seen().size() == 1; }, 20000));
  auto validator = validator_program();
  ASSERT_TRUE(wait_for_inventory(desired_digests()));
  BlockBytes stored{};
  ASSERT_EQ(stored_block(0, stored), BlockStore::LoadResult::Loaded);
  EXPECT_EQ(stored, make_stub_block0());
  ASSERT_EQ(stored_block(31, stored), BlockStore::LoadResult::Loaded);
  EXPECT_TRUE(block_is_empty(stored)) << "the stale block was cleared by an explicit zero block";

  // Both programs die without warning, the manager stays down, and the
  // Validator starts again: its first report shows the committed blocks.
  validator->kill_now();
  manager->kill_now();
  watcher_->clear_messages();
  auto restarted = validator_program("validator-2.txt");
  ASSERT_TRUE(wait_for_inventory(desired_digests()));
  EXPECT_EQ(inventories_seen().size(), 1u);
  const std::string log = read_text_file(dir_.file("validator-2.txt"));
  EXPECT_NE(log.find("restored 2 stored credential blocks"), std::string::npos) << log;
  EXPECT_EQ(restarted->terminate(), 0);
}

TEST_F(CredentialPrograms, BothStartBeforeTheBrokerAndReconcileOnceItIsThere) {
  write_configs();
  TestBroker& broker = shared_broker();
  watcher_.reset();
  broker.stop();
  auto validator = validator_program();
  auto manager = manager_program();
  std::this_thread::sleep_for(std::chrono::milliseconds(700));
  broker.start();

  watcher_ = probe("watcher-late");
  ASSERT_TRUE(watcher_->subscribe(inventory_topic(area_, "validator-main")));
  ASSERT_TRUE(wait_for_inventory(desired_digests(), 30000));
  BlockBytes stored{};
  ASSERT_EQ(stored_block(0, stored), BlockStore::LoadResult::Loaded);
  EXPECT_EQ(stored, make_stub_block0());
  EXPECT_EQ(validator->terminate(), 0);
  EXPECT_EQ(manager->terminate(), 0);
}

TEST_F(CredentialPrograms, ValidatorRefusesADataDirectoryOfAnotherIdentityOrInUse) {
  write_configs();
  // The directory already belongs to a Validator of another area.
  {
    FileBlockStore other(data_dir("validator-main"));
    ASSERT_EQ(other.open("some-other-area", "validator-main"), FileBlockStore::OpenResult::Ok);
    ASSERT_TRUE(other.store(0, block_with("4711")));
  }
  auto wrong_owner = validator_program("wrong-owner.txt");
  EXPECT_EQ(wrong_owner->wait(), 78);
  EXPECT_NE(read_text_file(dir_.file("wrong-owner.txt")).find("another area or Validator"),
            std::string::npos);
  BlockBytes stored{};
  ASSERT_EQ(stored_block(0, stored), BlockStore::LoadResult::Loaded);
  EXPECT_EQ(stored, block_with("4711")) << "nothing was deleted or overwritten";

  // A directory that another process is using.
  std::filesystem::remove_all(data_dir("validator-main"));
  FileBlockStore holder(data_dir("validator-main"));
  ASSERT_EQ(holder.open(area_, "validator-main"), FileBlockStore::OpenResult::Ok);
  auto locked = validator_program("locked.txt");
  EXPECT_EQ(locked->wait(), 1);
  EXPECT_NE(read_text_file(dir_.file("locked.txt")).find("in use by another process"),
            std::string::npos);
  run_for(200);
  EXPECT_TRUE(inventories_seen().empty()) << "neither run connected or reported anything";
}

}  // namespace

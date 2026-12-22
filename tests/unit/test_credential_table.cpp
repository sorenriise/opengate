// The Validator's local table (REQ-KEYCODE-VALIDATOR §3.2 and §6): independent
// installation, durable commit before activation, recovery and lookup.
#include <optional>
#include <string>

#include <gtest/gtest.h>

#include "fakes.h"
#include "opengate/code_manager.h"
#include "opengate/credential_table.h"
#include "opengate/hex.h"

namespace {

using namespace opengate;
using opengate::testing::MemoryBlockStore;

CodeValue code(const std::string& text) { return parse_code(text).value_or(CodeValue{}); }

BlockBytes block_with(std::size_t slot, std::uint16_t meta, const std::string& text) {
  BlockBytes block{};
  set_block_word(block, slot, pack_entry(meta, code(text)).value_or(0));
  return block;
}

TEST(CredentialTable, NothingInstallsOrMatchesBeforeRecovery) {
  MemoryBlockStore store;
  store.blocks[0] = make_stub_block0();
  CredentialTable table(store);
  EXPECT_FALSE(table.recovered());
  EXPECT_FALSE(table.find(code("1882")).has_value());
  EXPECT_EQ(table.install(0, make_stub_block0()), CredentialTable::InstallResult::NotRecovered);
  EXPECT_EQ(store.store_attempts, 0);
}

TEST(CredentialTable, FirstBootIsAnAllEmptyTableWithoutFaults) {
  MemoryBlockStore store;
  CredentialTable table(store);
  const CredentialTable::Recovery recovery = table.recover();
  EXPECT_TRUE(table.recovered());
  EXPECT_EQ(recovery.restored, 0u);
  EXPECT_EQ(recovery.faults, 0u);
  EXPECT_EQ(store.loads, 50);
  for (std::size_t index = 0; index < kBlockCount; ++index) {
    EXPECT_TRUE(block_is_empty(table.block(index)));
    EXPECT_EQ(table.digests()[index], empty_block_digest());
    EXPECT_EQ(table.fault(index), BlockFault::None);
  }
  EXPECT_FALSE(table.find(code("0000")).has_value());
  EXPECT_FALSE(table.find(code("1882")).has_value());
  EXPECT_EQ(store.store_attempts, 0) << "recovery writes nothing";
}

TEST(CredentialTable, InstallsAnyIndexIndependently) {
  MemoryBlockStore store;
  CredentialTable table(store);
  table.recover();

  // The last index first, without any other block or metadata.
  const BlockBytes last = block_with(49, 1023, "999999");
  EXPECT_EQ(table.install(49, last), CredentialTable::InstallResult::Installed);
  EXPECT_EQ(table.block(49), last);
  EXPECT_EQ(table.digests()[49], block_digest(last));
  EXPECT_EQ(store.blocks.at(49), last);
  for (std::size_t index = 0; index < 49; ++index) {
    EXPECT_TRUE(block_is_empty(table.block(index))) << index;
    EXPECT_EQ(table.digests()[index], empty_block_digest()) << index;
  }

  EXPECT_EQ(table.install(0, make_stub_block0()), CredentialTable::InstallResult::Installed);
  EXPECT_EQ(table.block(49), last) << "other blocks are untouched";
  EXPECT_EQ(to_hex_lower(table.digests()[0].data(), kSha256DigestSize),
            "9f3e44e08165fab59a912d82bbad02858bfdc038125950ca6cdf508f35371bb0");
  EXPECT_EQ(table.revision(), 2u);
  EXPECT_EQ(store.stores, 2);

  const std::optional<CredentialTable::Match> match = table.find(code("999999"));
  ASSERT_TRUE(match.has_value());
  EXPECT_EQ(match->block_index, 49u);
  EXPECT_EQ(match->slot, 49u);
  EXPECT_EQ(match->entry_meta, 1023);
}

TEST(CredentialTable, EqualBytesAreANoOpThatDoesNotTouchStorage) {
  MemoryBlockStore store;
  CredentialTable table(store);
  table.recover();
  ASSERT_EQ(table.install(0, make_stub_block0()), CredentialTable::InstallResult::Installed);
  EXPECT_EQ(table.install(0, make_stub_block0()), CredentialTable::InstallResult::Unchanged);
  // An empty block over an unprovisioned index is equal bytes too.
  EXPECT_EQ(table.install(7, BlockBytes{}), CredentialTable::InstallResult::Unchanged);
  EXPECT_EQ(store.store_attempts, 1);
  EXPECT_EQ(table.revision(), 1u);
  EXPECT_EQ(store.blocks.count(7), 0u);
}

TEST(CredentialTable, AllZeroBlockClearsExactlyThatIndex) {
  MemoryBlockStore store;
  CredentialTable table(store);
  table.recover();
  ASSERT_EQ(table.install(0, make_stub_block0()), CredentialTable::InstallResult::Installed);
  ASSERT_EQ(table.install(5, block_with(0, 3, "4711")), CredentialTable::InstallResult::Installed);

  EXPECT_EQ(table.install(5, BlockBytes{}), CredentialTable::InstallResult::Installed);
  EXPECT_TRUE(block_is_empty(table.block(5)));
  EXPECT_EQ(table.digests()[5], empty_block_digest());
  EXPECT_TRUE(block_is_empty(store.blocks.at(5))) << "the cleared block is committed like any other";
  EXPECT_FALSE(table.find(code("4711")).has_value());
  EXPECT_TRUE(table.find(code("1882")).has_value());
}

TEST(CredentialTable, MalformedBlockOrIndexChangesNothing) {
  MemoryBlockStore store;
  CredentialTable table(store);
  table.recover();
  ASSERT_EQ(table.install(0, make_stub_block0()), CredentialTable::InstallResult::Installed);

  BlockBytes malformed = make_stub_block0();
  set_block_word(malformed, 30, 0x00400000u);
  EXPECT_EQ(table.install(0, malformed), CredentialTable::InstallResult::Malformed);
  EXPECT_EQ(table.install(50, make_stub_block0()), CredentialTable::InstallResult::Malformed);
  EXPECT_EQ(table.block(0), make_stub_block0());
  EXPECT_EQ(store.store_attempts, 1);
  EXPECT_EQ(table.revision(), 1u);
}

TEST(CredentialTable, PersistenceFailureKeepsThePreviousBlockAndDigest) {
  MemoryBlockStore store;
  CredentialTable table(store);
  table.recover();
  const BlockBytes old_block = block_with(0, 1, "4711");
  ASSERT_EQ(table.install(3, old_block), CredentialTable::InstallResult::Installed);

  store.fail_store = true;
  EXPECT_EQ(table.install(3, block_with(0, 1, "5822")),
            CredentialTable::InstallResult::PersistFailed);
  EXPECT_EQ(table.install(4, make_stub_block0()), CredentialTable::InstallResult::PersistFailed);
  EXPECT_EQ(table.block(3), old_block);
  EXPECT_EQ(table.digests()[3], block_digest(old_block));
  EXPECT_TRUE(block_is_empty(table.block(4)));
  EXPECT_EQ(table.digests()[4], empty_block_digest());
  EXPECT_TRUE(table.find(code("4711")).has_value());
  EXPECT_FALSE(table.find(code("5822")).has_value()) << "an uninstalled block never authorizes";
  EXPECT_FALSE(table.find(code("1882")).has_value());
  EXPECT_EQ(table.revision(), 1u);

  // Storage works again: the same block now installs.
  store.fail_store = false;
  EXPECT_EQ(table.install(3, block_with(0, 1, "5822")), CredentialTable::InstallResult::Installed);
  EXPECT_TRUE(table.find(code("5822")).has_value());
  EXPECT_FALSE(table.find(code("4711")).has_value());
}

TEST(CredentialTable, RebootRestoresCommittedBlocks) {
  MemoryBlockStore store;
  {
    CredentialTable table(store);
    table.recover();
    ASSERT_EQ(table.install(0, make_stub_block0()), CredentialTable::InstallResult::Installed);
    ASSERT_EQ(table.install(49, block_with(49, 5, "00042")),
              CredentialTable::InstallResult::Installed);
    ASSERT_EQ(table.install(20, BlockBytes{}), CredentialTable::InstallResult::Unchanged);
  }
  CredentialTable table(store);
  const CredentialTable::Recovery recovery = table.recover();
  EXPECT_EQ(recovery.restored, 2u);
  EXPECT_EQ(recovery.faults, 0u);
  EXPECT_EQ(table.block(0), make_stub_block0());
  EXPECT_EQ(table.digests()[0], block_digest(make_stub_block0()));
  EXPECT_EQ(table.digests()[49], block_digest(block_with(49, 5, "00042")));
  EXPECT_EQ(table.digests()[20], empty_block_digest());
  // Usable at once, with no manager and no connection.
  EXPECT_TRUE(table.find(code("1882")).has_value());
  EXPECT_TRUE(table.find(code("111222")).has_value());
  EXPECT_TRUE(table.find(code("00042")).has_value());
  EXPECT_EQ(table.revision(), 0u) << "recovery is not a change";
}

TEST(CredentialTable, UnusableStoredBlocksAreEmptyAndReportedAsFaults) {
  MemoryBlockStore store;
  store.blocks[0] = make_stub_block0();
  store.blocks[1] = block_with(0, 1, "4711");
  store.load_faults[1] = BlockStore::LoadResult::Corrupt;
  store.blocks[2] = block_with(0, 1, "5822");
  store.load_faults[2] = BlockStore::LoadResult::Unreadable;
  // Stored intact (so its checksum holds), but with a malformed entry.
  BlockBytes malformed = block_with(0, 1, "6933");
  set_block_word(malformed, 1, 0x00400000u);
  store.blocks[3] = malformed;

  CredentialTable table(store);
  const CredentialTable::Recovery recovery = table.recover();
  EXPECT_EQ(recovery.restored, 1u);
  EXPECT_EQ(recovery.faults, 3u);
  EXPECT_EQ(table.fault(0), BlockFault::None);
  EXPECT_EQ(table.fault(1), BlockFault::Corrupt);
  EXPECT_EQ(table.fault(2), BlockFault::Unreadable);
  EXPECT_EQ(table.fault(3), BlockFault::MalformedEntry);
  EXPECT_EQ(table.fault(4), BlockFault::None) << "an unprovisioned block is normal";
  for (const std::size_t index : {1u, 2u, 3u}) {
    EXPECT_TRUE(block_is_empty(table.block(index))) << index;
    EXPECT_EQ(table.digests()[index], empty_block_digest()) << index;
  }
  EXPECT_TRUE(table.find(code("1882")).has_value());
  EXPECT_FALSE(table.find(code("4711")).has_value()) << "no authorization from a corrupt block";
  EXPECT_FALSE(table.find(code("5822")).has_value());
  EXPECT_FALSE(table.find(code("6933")).has_value());
}

TEST(CredentialTable, ReplacingAFaultyIndexCommitsEvenEqualBytes) {
  MemoryBlockStore store;
  store.blocks[1] = block_with(0, 1, "4711");
  store.load_faults[1] = BlockStore::LoadResult::Corrupt;
  CredentialTable table(store);
  table.recover();

  // The active block is empty; an explicit empty block equals it, but storage
  // still holds the corrupt copy, so the bytes are committed once.
  EXPECT_EQ(table.install(1, BlockBytes{}), CredentialTable::InstallResult::Unchanged);
  EXPECT_EQ(store.stores, 1);
  EXPECT_TRUE(block_is_empty(store.blocks.at(1)));
  EXPECT_EQ(table.fault(1), BlockFault::None);
  EXPECT_EQ(table.revision(), 0u) << "the active bytes did not change";
  EXPECT_EQ(table.install(1, BlockBytes{}), CredentialTable::InstallResult::Unchanged);
  EXPECT_EQ(store.stores, 1);

  CredentialTable rebooted(store);
  EXPECT_EQ(rebooted.recover().faults, 0u);
}

TEST(CredentialTable, DuplicateCodesMatchLowestBlockThenLowestSlot) {
  MemoryBlockStore store;
  CredentialTable table(store);
  table.recover();
  BlockBytes high = block_with(0, 100, "4711");
  BlockBytes low = block_with(30, 200, "4711");
  set_block_word(low, 40, pack_entry(300, code("4711")).value_or(0));
  ASSERT_EQ(table.install(12, high), CredentialTable::InstallResult::Installed);
  ASSERT_EQ(table.install(3, low), CredentialTable::InstallResult::Installed);

  const std::optional<CredentialTable::Match> match = table.find(code("4711"));
  ASSERT_TRUE(match.has_value());
  EXPECT_EQ(match->block_index, 3u);
  EXPECT_EQ(match->slot, 30u);
  EXPECT_EQ(match->entry_meta, 200);
  // Same value, different lengths: not the same code.
  EXPECT_FALSE(table.find(code("04711")).has_value());
  EXPECT_FALSE(table.find(code("004711")).has_value());

  // Removing the first leaves the later duplicate.
  ASSERT_EQ(table.install(3, BlockBytes{}), CredentialTable::InstallResult::Installed);
  const std::optional<CredentialTable::Match> later = table.find(code("4711"));
  ASSERT_TRUE(later.has_value());
  EXPECT_EQ(later->block_index, 12u);
  EXPECT_EQ(later->entry_meta, 100);
}

TEST(CredentialTable, HoldsAllTwoThousandFiveHundredSlots) {
  MemoryBlockStore store;
  CredentialTable table(store);
  table.recover();
  // Block b, slot s holds the six-digit code b * 50 + s.
  for (std::size_t index = 0; index < kBlockCount; ++index) {
    BlockBytes block{};
    for (std::size_t slot = 0; slot < kEntriesPerBlock; ++slot) {
      const CodeValue value{6, static_cast<std::uint32_t>(index * kEntriesPerBlock + slot)};
      set_block_word(block, slot,
                     pack_entry(static_cast<std::uint16_t>(slot), value).value_or(0));
    }
    ASSERT_EQ(table.install(index, block), CredentialTable::InstallResult::Installed);
  }
  for (const std::uint32_t value : {0u, 49u, 50u, 1234u, 2499u}) {
    const std::optional<CredentialTable::Match> match = table.find(CodeValue{6, value});
    ASSERT_TRUE(match.has_value()) << value;
    EXPECT_EQ(match->block_index, value / 50);
    EXPECT_EQ(match->slot, value % 50);
  }
  EXPECT_FALSE(table.find(CodeValue{6, 2500}).has_value());
  EXPECT_FALSE(table.find(CodeValue{4, 1234}).has_value());
}

}  // namespace

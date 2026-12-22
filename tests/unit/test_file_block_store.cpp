// The Validator's block files (REQ-KEYCODE-VALIDATOR §3.2): atomic
// replacement, integrity check, and what a power failure can leave behind.
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>

#include <gtest/gtest.h>
#include <sys/stat.h>

#include "opengate/code_manager.h"
#include "opengate/credential_table.h"
#include "opengate/posix/file_block_store.h"
#include "opengate/posix/file_io.h"
#include "temp_dir.h"

namespace {

using namespace opengate;
using opengate::posix::FileBlockStore;
using opengate::testing::read_text_file;
using opengate::testing::TempDir;
using opengate::testing::write_text_file;

using Load = BlockStore::LoadResult;
using Open = FileBlockStore::OpenResult;

BlockBytes block_with(const std::string& text) {
  BlockBytes block{};
  set_block_word(block, 0, pack_entry(1, parse_code(text).value_or(CodeValue{})).value_or(0));
  return block;
}

TEST(FileBlockStore, CreatesTheDirectoryAndStoresBlocksIndependently) {
  TempDir dir;
  const std::string data = dir.file("validator-main");
  FileBlockStore store(data);
  BlockBytes out{};
  EXPECT_EQ(store.load(0, out), Load::Unreadable) << "not opened yet";
  EXPECT_FALSE(store.store(0, make_stub_block0()));

  ASSERT_EQ(store.open("main", "validator-main"), Open::Ok);
  struct stat info {};
  ASSERT_EQ(::stat(data.c_str(), &info), 0);
  EXPECT_EQ(static_cast<unsigned>(info.st_mode) & 0777u, 0700u)
      << "writable by the service account only";

  for (std::size_t index = 0; index < kBlockCount; ++index) {
    EXPECT_EQ(store.load(index, out), Load::NotProvisioned) << index;
  }
  ASSERT_TRUE(store.store(0, make_stub_block0()));
  ASSERT_TRUE(store.store(49, block_with("4711")));
  EXPECT_EQ(store.load(0, out), Load::Loaded);
  EXPECT_EQ(out, make_stub_block0());
  EXPECT_EQ(store.load(49, out), Load::Loaded);
  EXPECT_EQ(out, block_with("4711"));
  EXPECT_EQ(store.load(1, out), Load::NotProvisioned);
  EXPECT_EQ(store.load(50, out), Load::Unreadable);
  EXPECT_FALSE(store.store(50, make_stub_block0()));

  // The documented layout: marker, 200 bytes, CRC-32 most significant first.
  const auto file = posix::read_file(FileBlockStore::block_path(data, 0));
  ASSERT_TRUE(file.has_value());
  ASSERT_EQ(file->size(), 208u);
  EXPECT_EQ(std::string(file->begin(), file->begin() + 4), "OGB1");
  EXPECT_TRUE(std::equal(file->begin() + 4, file->begin() + 204, make_stub_block0().begin()));
  EXPECT_EQ((*file)[204], 0x3b);
  EXPECT_EQ((*file)[205], 0x90);
  EXPECT_EQ((*file)[206], 0xb0);
  EXPECT_EQ((*file)[207], 0x63);
  ASSERT_EQ(::stat(FileBlockStore::block_path(data, 0).c_str(), &info), 0);
  EXPECT_EQ(static_cast<unsigned>(info.st_mode) & 0777u, 0600u);
  EXPECT_EQ(FileBlockStore::block_path("/d", 7), "/d/block-07.bin");
  EXPECT_FALSE(std::filesystem::exists(data + "/block-00.tmp")) << "no temporary file is left";
}

TEST(FileBlockStore, ReplacementIsCompleteAndSurvivesReopening) {
  TempDir dir;
  {
    FileBlockStore store(dir.path());
    ASSERT_EQ(store.open("main", "validator-main"), Open::Ok);
    ASSERT_TRUE(store.store(3, block_with("4711")));
    ASSERT_TRUE(store.store(3, block_with("5822")));
    ASSERT_TRUE(store.store(4, BlockBytes{}));  // an explicit empty block is stored too
  }
  FileBlockStore store(dir.path());
  ASSERT_EQ(store.open("main", "validator-main"), Open::Ok);
  BlockBytes out{};
  EXPECT_EQ(store.load(3, out), Load::Loaded);
  EXPECT_EQ(out, block_with("5822"));
  EXPECT_EQ(store.load(4, out), Load::Loaded);
  EXPECT_TRUE(block_is_empty(out));
}

TEST(FileBlockStore, DamagedFilesAreCorruptNotLoaded) {
  TempDir dir;
  FileBlockStore store(dir.path());
  ASSERT_EQ(store.open("main", "validator-main"), Open::Ok);
  ASSERT_TRUE(store.store(0, make_stub_block0()));
  const std::string good = read_text_file(FileBlockStore::block_path(dir.path(), 0));
  ASSERT_EQ(good.size(), 208u);

  const auto load_from = [&](std::size_t index, const std::string& content) {
    write_text_file(FileBlockStore::block_path(dir.path(), index), content);
    BlockBytes out = block_with("9999");
    const Load result = store.load(index, out);
    if (result != Load::Loaded) {
      EXPECT_EQ(out, block_with("9999")) << "a failed load leaves the output alone";
    }
    return result;
  };

  EXPECT_EQ(load_from(1, good), Load::Loaded) << "a complete file is valid at any index";
  EXPECT_EQ(load_from(1, ""), Load::Corrupt) << "created but never written";
  EXPECT_EQ(load_from(1, good.substr(0, 100)), Load::Corrupt) << "cut off";
  EXPECT_EQ(load_from(1, good.substr(0, 207)), Load::Corrupt);
  EXPECT_EQ(load_from(1, good + "x"), Load::Corrupt) << "too long";
  std::string flipped = good;
  flipped[4] = static_cast<char>(flipped[4] ^ 0x01);  // one bit in the block bytes
  EXPECT_EQ(load_from(1, flipped), Load::Corrupt);
  flipped = good;
  flipped[207] = static_cast<char>(flipped[207] ^ 0x80);  // one bit in the checksum
  EXPECT_EQ(load_from(1, flipped), Load::Corrupt);
  flipped = good;
  flipped[0] = 'X';
  EXPECT_EQ(load_from(1, flipped), Load::Corrupt) << "wrong marker";
  EXPECT_EQ(load_from(1, std::string(208, '\0')), Load::Corrupt);

  // A directory where the file should be cannot be read as a block.
  ASSERT_EQ(::mkdir(FileBlockStore::block_path(dir.path(), 2).c_str(), 0700), 0);
  BlockBytes out{};
  EXPECT_EQ(store.load(2, out), Load::Unreadable);
}

TEST(FileBlockStore, InterruptedReplacementLeavesTheOldBlock) {
  TempDir dir;
  FileBlockStore store(dir.path());
  ASSERT_EQ(store.open("main", "validator-main"), Open::Ok);
  ASSERT_TRUE(store.store(0, block_with("4711")));
  // Power was lost while the replacement was still being written: the
  // temporary file is incomplete and was never renamed.
  write_text_file(dir.file("block-00.tmp"), "OGB1 half a new bl");

  CredentialTable table(store);
  const CredentialTable::Recovery recovery = table.recover();
  EXPECT_EQ(recovery.restored, 1u);
  EXPECT_EQ(recovery.faults, 0u);
  EXPECT_EQ(table.block(0), block_with("4711"));

  // The next replacement simply overwrites the leftover.
  EXPECT_EQ(table.install(0, block_with("5822")), CredentialTable::InstallResult::Installed);
  EXPECT_FALSE(std::filesystem::exists(dir.file("block-00.tmp")));
  BlockBytes out{};
  EXPECT_EQ(store.load(0, out), Load::Loaded);
  EXPECT_EQ(out, block_with("5822"));
}

TEST(FileBlockStore, FailedWriteKeepsTheOldFileAndReportsFailure) {
  TempDir dir;
  const std::string data = dir.file("data");
  FileBlockStore store(data);
  ASSERT_EQ(store.open("main", "validator-main"), Open::Ok);
  ASSERT_TRUE(store.store(0, block_with("4711")));
  CredentialTable table(store);
  table.recover();

  // The temporary file cannot be created: a directory has its name.
  ASSERT_EQ(::mkdir((data + "/block-00.tmp").c_str(), 0700), 0);
  EXPECT_FALSE(store.store(0, block_with("5822")));
  EXPECT_NE(store.last_errno(), 0);
  EXPECT_EQ(table.install(0, block_with("5822")), CredentialTable::InstallResult::PersistFailed);
  EXPECT_EQ(table.block(0), block_with("4711"));
  BlockBytes out{};
  EXPECT_EQ(store.load(0, out), Load::Loaded);
  EXPECT_EQ(out, block_with("4711")) << "the committed block is untouched";

  // The whole data directory disappears.
  std::filesystem::rename(data, dir.file("moved-away"));
  EXPECT_FALSE(store.store(1, block_with("5822")));
  EXPECT_EQ(table.install(1, block_with("5822")), CredentialTable::InstallResult::PersistFailed);
  EXPECT_TRUE(block_is_empty(table.block(1)));
}

TEST(FileBlockStore, OneProcessPerDirectoryAndOneOwnerPerDirectory) {
  TempDir dir;
  auto first = std::make_unique<FileBlockStore>(dir.path());
  ASSERT_EQ(first->open("main", "validator-main"), Open::Ok);
  EXPECT_EQ(first->open("main", "validator-main"), Open::Ok) << "opening twice is harmless";
  ASSERT_TRUE(first->store(0, make_stub_block0()));
  EXPECT_EQ(read_text_file(dir.file("owner.json")),
            "{\"area\":\"main\",\"node_id\":\"validator-main\"}\n");

  {
    FileBlockStore second(dir.path() + "/");  // the same directory
    EXPECT_EQ(second.open("main", "validator-main"), Open::Locked);
    EXPECT_FALSE(second.is_open());
    BlockBytes out{};
    EXPECT_EQ(second.load(0, out), Load::Unreadable);
  }
  first.reset();  // the first process ends; its lock goes with it

  // Blocks persisted for one area or Validator are not used by another.
  FileBlockStore other_area(dir.path());
  EXPECT_EQ(other_area.open("north", "validator-main"), Open::WrongOwner);
  FileBlockStore other_node(dir.path());
  EXPECT_EQ(other_node.open("main", "validator-2"), Open::WrongOwner);
  // Nothing was deleted or changed by the refusals.
  BlockBytes out{};
  EXPECT_EQ(FileBlockStore::read_block_file(FileBlockStore::block_path(dir.path(), 0), out),
            Load::Loaded);
  EXPECT_EQ(out, make_stub_block0());
  FileBlockStore same(dir.path());
  EXPECT_EQ(same.open("main", "validator-main"), Open::Ok);
}

TEST(FileBlockStore, UnusableDirectoryIsReported) {
  TempDir dir;
  FileBlockStore missing_parent(dir.file("no/such/parent"));
  EXPECT_EQ(missing_parent.open("main", "validator-main"), Open::DirectoryFailed);
  EXPECT_NE(missing_parent.last_errno(), 0);

  write_text_file(dir.file("a-file"), "x");
  FileBlockStore not_a_directory(dir.file("a-file"));
  EXPECT_EQ(not_a_directory.open("main", "validator-main"), Open::DirectoryFailed);
}

}  // namespace

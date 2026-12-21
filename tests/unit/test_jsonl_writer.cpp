// The Logger's JSON Lines file (REQ-ARCHIVE-NODE §4 and §6, file tests).
#include <string>
#include <vector>

#include <gtest/gtest.h>
#include <sys/stat.h>
#include <unistd.h>

#include "opengate/posix/jsonl_writer.h"
#include "temp_dir.h"

namespace {

using opengate::posix::JsonlWriter;
using opengate::testing::read_lines;
using opengate::testing::read_text_file;
using opengate::testing::TempDir;
using opengate::testing::write_text_file;

TEST(JsonlWriter, CreatesAMissingFilePrivateToTheOwner) {
  TempDir dir;
  const std::string path = dir.file("new.jsonl");
  JsonlWriter writer(path);
  ASSERT_EQ(writer.append(R"({"a":1})"), JsonlWriter::Result::Ok);
  ASSERT_EQ(writer.append(R"({"a":2})"), JsonlWriter::Result::Ok);
  EXPECT_EQ(read_text_file(path), "{\"a\":1}\n{\"a\":2}\n");
  EXPECT_EQ(writer.records_written(), 2u);
  struct stat info {};
  ASSERT_EQ(::stat(path.c_str(), &info), 0);
  EXPECT_EQ(info.st_mode & 0777, 0600u & ~0u) << "created without group/other access";
}

TEST(JsonlWriter, AppendsToAnExistingFileAndKeepsItAcrossRestarts) {
  TempDir dir;
  const std::string path = dir.file("log.jsonl");
  write_text_file(path, "{\"old\":1}\n{\"old\":2}\n");
  {
    JsonlWriter writer(path);
    ASSERT_EQ(writer.append(R"({"new":1})"), JsonlWriter::Result::Ok);
    EXPECT_EQ(writer.tail_bytes_removed(), 0u);
  }
  {
    JsonlWriter writer(path);  // "restart"
    ASSERT_EQ(writer.append(R"({"new":2})"), JsonlWriter::Result::Ok);
  }
  EXPECT_EQ(read_lines(path), (std::vector<std::string>{R"({"old":1})", R"({"old":2})",
                                                        R"({"new":1})", R"({"new":2})"}));
}

TEST(JsonlWriter, RemovesOnlyAnIncompleteFinalRecord) {
  TempDir dir;
  const std::string path = dir.file("log.jsonl");
  write_text_file(path, "{\"complete\":1}\n{\"complete\":2}\n{\"partial\":");
  JsonlWriter writer(path);
  ASSERT_EQ(writer.open(), JsonlWriter::Result::Ok);
  EXPECT_EQ(writer.tail_bytes_removed(), 11u);
  EXPECT_EQ(read_text_file(path), "{\"complete\":1}\n{\"complete\":2}\n");
  ASSERT_EQ(writer.append(R"({"next":3})"), JsonlWriter::Result::Ok);
  EXPECT_EQ(read_text_file(path), "{\"complete\":1}\n{\"complete\":2}\n{\"next\":3}\n");
}

TEST(JsonlWriter, RepairsFilesOfAnyShape) {
  TempDir dir;
  // No newline at all: the whole content is one incomplete record.
  const std::string only_partial = dir.file("partial.jsonl");
  write_text_file(only_partial, "{\"never finished");
  JsonlWriter first(only_partial);
  ASSERT_EQ(first.append("{}"), JsonlWriter::Result::Ok);
  EXPECT_EQ(read_text_file(only_partial), "{}\n");

  // A long incomplete tail, longer than the scan buffer.
  const std::string long_tail = dir.file("long.jsonl");
  write_text_file(long_tail, "{\"kept\":true}\n" + std::string(10000, 'x'));
  JsonlWriter second(long_tail);
  ASSERT_EQ(second.append("{}"), JsonlWriter::Result::Ok);
  EXPECT_EQ(second.tail_bytes_removed(), 10000u);
  EXPECT_EQ(read_text_file(long_tail), "{\"kept\":true}\n{}\n");

  // An empty file and a complete file are left alone.
  const std::string empty = dir.file("empty.jsonl");
  write_text_file(empty, "");
  JsonlWriter third(empty);
  ASSERT_EQ(third.open(), JsonlWriter::Result::Ok);
  EXPECT_EQ(third.tail_bytes_removed(), 0u);
  const std::string blank_lines = dir.file("blank.jsonl");
  write_text_file(blank_lines, "{\"a\":1}\n\n");
  JsonlWriter fourth(blank_lines);
  ASSERT_EQ(fourth.open(), JsonlWriter::Result::Ok);
  EXPECT_EQ(read_text_file(blank_lines), "{\"a\":1}\n\n");
}

TEST(JsonlWriter, UnwritableLocationFailsAndRecoversLater) {
  TempDir dir;
  const std::string path = dir.file("missing-directory/log.jsonl");
  JsonlWriter writer(path);
  EXPECT_EQ(writer.append(R"({"lost":1})"), JsonlWriter::Result::OpenFailed);
  EXPECT_EQ(writer.append(R"({"lost":2})"), JsonlWriter::Result::OpenFailed);
  EXPECT_NE(writer.last_errno(), 0);
  EXPECT_EQ(writer.records_written(), 0u);
  // The location becomes available: later records are written; the lost ones
  // were never queued.
  ASSERT_EQ(::mkdir(dir.file("missing-directory").c_str(), 0700), 0);
  EXPECT_EQ(writer.append(R"({"written":3})"), JsonlWriter::Result::Ok);
  EXPECT_EQ(read_text_file(path), "{\"written\":3}\n");
}

TEST(JsonlWriter, WriteFailureIsReportedAndTheFileStaysConsistent) {
  // /dev/full accepts the open and fails every write with ENOSPC (Linux).
  if (::access("/dev/full", W_OK) != 0) {
    GTEST_SKIP() << "/dev/full is not available on this system";
  }
  JsonlWriter writer("/dev/full");
  EXPECT_EQ(writer.append(R"({"a":1})"), JsonlWriter::Result::WriteFailed);
  EXPECT_EQ(writer.last_errno(), ENOSPC);
  EXPECT_EQ(writer.append(R"({"a":2})"), JsonlWriter::Result::WriteFailed);
  EXPECT_EQ(writer.records_written(), 0u);
}

TEST(JsonlWriter, OneWriterPerFile) {
  TempDir dir;
  const std::string path = dir.file("log.jsonl");
  JsonlWriter first(path);
  ASSERT_EQ(first.append("{}"), JsonlWriter::Result::Ok);
  JsonlWriter second(path);
  EXPECT_EQ(second.append("{}"), JsonlWriter::Result::OpenFailed);
  first.close();
  EXPECT_EQ(second.append("{}"), JsonlWriter::Result::Ok);
  EXPECT_EQ(read_text_file(path), "{}\n{}\n");
}

}  // namespace

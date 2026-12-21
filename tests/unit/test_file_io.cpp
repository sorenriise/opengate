#include <string>

#include <gtest/gtest.h>

#include "opengate/posix/file_io.h"

namespace {

const std::string kFixtures = OPENGATE_FIXTURE_DIR;

}  // namespace

TEST(FileIo, ReadsWholeBinaryFile) {
  const auto bytes = opengate::posix::read_file(kFixtures + "/blocks/empty.bin");
  ASSERT_TRUE(bytes.has_value());
  EXPECT_EQ(bytes->size(), 200u);
}

TEST(FileIo, MissingFileIsNullopt) {
  EXPECT_FALSE(opengate::posix::read_file(kFixtures + "/blocks/does-not-exist.bin").has_value());
}

TEST(FileIo, RespectsSizeLimit) {
  EXPECT_TRUE(opengate::posix::read_file(kFixtures + "/blocks/empty.bin", 200).has_value());
  EXPECT_FALSE(opengate::posix::read_file(kFixtures + "/blocks/empty.bin", 199).has_value());
}

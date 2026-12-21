#include <cstdio>
#include <string>

#include <gtest/gtest.h>

#include "opengate/posix/console.h"
#include "opengate/redact.h"
#include "temp_dir.h"

namespace {

TEST(Redactor, ReplacesEveryOccurrence) {
  opengate::Redactor redactor;
  redactor.add_secret("hunter2");
  redactor.add_secrets({"", "wifi-pass-1", "hunter2"});
  EXPECT_EQ(redactor.redact("login hunter2 then hunter2, wifi wifi-pass-1."),
            "login <redacted> then <redacted>, wifi <redacted>.");
  EXPECT_EQ(redactor.redact("nothing secret"), "nothing secret");
  EXPECT_EQ(redactor.redact(""), "");
}

TEST(Redactor, LongerSecretWinsOverItsPrefix) {
  opengate::Redactor redactor;
  redactor.add_secret("12345678");
  redactor.add_secret("12345678-and-more");
  EXPECT_EQ(redactor.redact("x 12345678-and-more y 12345678 z"), "x <redacted> y <redacted> z");
}

TEST(Console, RedactsSecretsAndKeepsOneLinePerMessage) {
  opengate::testing::TempDir dir;
  const std::string path = dir.file("console.txt");
  std::FILE* out = std::fopen(path.c_str(), "w");
  ASSERT_NE(out, nullptr);
  {
    opengate::posix::Console console("opengate-test", out);
    console.redactor().add_secret("s3cr3t-password");
    console.info("connecting with s3cr3t-password");
    console.error("line one\nopengate-test: info: forged");
    console.log(opengate::posix::LogLevel::Debug, "hidden by default");
    console.warning("careful");
  }
  std::fclose(out);
  const std::vector<std::string> lines = opengate::testing::read_lines(path);
  ASSERT_EQ(lines.size(), 3u);
  EXPECT_EQ(lines[0], "opengate-test: info: connecting with <redacted>");
  EXPECT_EQ(lines[1], "opengate-test: error: line one opengate-test: info: forged");
  EXPECT_EQ(lines[2], "opengate-test: warning: careful");
}

}  // namespace

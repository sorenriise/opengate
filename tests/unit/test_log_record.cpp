// JSON Lines records of the stub Logger (REQ-ARCHIVE-NODE §3-§4, §6).
#include <string>

#include <gtest/gtest.h>

#include "opengate/json.h"
#include "opengate/log_record.h"

namespace {

using opengate::LogRecordError;
using opengate::make_log_record;

TEST(LogRecord, SpecificationExample) {
  const auto record = make_log_record(
      R"({"node_id":"keypad-main","timestamp":1797638400000,"level":"info","event":"boot","message":"Node started"})",
      "hoa-demo");
  ASSERT_TRUE(record.ok());
  EXPECT_EQ(record.line,
            R"({"node_id":"keypad-main","timestamp":1797638400000,"level":"info","event":"boot","message":"Node started","site":"hoa-demo"})");
}

TEST(LogRecord, SiteIsAddedOnlyWhenTheTopLevelMemberIsAbsent) {
  EXPECT_EQ(make_log_record(R"({"a":1})", "hoa-demo").line, R"({"a":1,"site":"hoa-demo"})");
  // Present: kept exactly, whatever it is.
  EXPECT_EQ(make_log_record(R"({"site":"other-site","a":1})", "hoa-demo").line,
            R"({"site":"other-site","a":1})");
  EXPECT_EQ(make_log_record(R"({"site":null})", "hoa-demo").line, R"({"site":null})");
  EXPECT_EQ(make_log_record(R"({"site":7})", "hoa-demo").line, R"({"site":7})");
  EXPECT_EQ(make_log_record(R"({"site":""})", "hoa-demo").line, R"({"site":""})");
  // Only nested: the top level still gets one.
  EXPECT_EQ(make_log_record(R"({"details":{"site":"inner"}})", "hoa-demo").line,
            R"({"details":{"site":"inner"},"site":"hoa-demo"})");
  EXPECT_EQ(make_log_record("{}", "hoa-demo").line, R"({"site":"hoa-demo"})");
}

TEST(LogRecord, PreservesValuesTypesAndStructure) {
  const std::string input =
      R"({"int":9007199254740991,"neg":-42,"zero":0,"big":18446744073709551615,)"
      R"("float":1.5,"exp":1e-07,"t":true,"f":false,"n":null,"s":"text",)"
      R"("arr":[1,"two",[3,{"four":4}],null],"obj":{"a":{"b":{"c":[]}}},"empty":{},)"
      R"("unknown_extra_field":"kept","site":"s"})";
  const auto record = make_log_record(input, "hoa-demo");
  ASSERT_TRUE(record.ok());
  EXPECT_EQ(record.line, input);
}

TEST(LogRecord, CompactsWhitespaceWithoutChangingContent) {
  const auto record = make_log_record("  {\n  \"a\" : [ 1 , 2 ] ,\r\n \"b\" : \"x y\"\n}\n", "s");
  ASSERT_TRUE(record.ok());
  EXPECT_EQ(record.line, R"({"a":[1,2],"b":"x y","site":"s"})");
}

TEST(LogRecord, StringsWithNewlinesStayOnOneLine) {
  const auto record = make_log_record(R"({"message":"line one\nline two\r\n\ttabbed"})", "s");
  ASSERT_TRUE(record.ok());
  EXPECT_EQ(record.line.find('\n'), std::string::npos);
  EXPECT_EQ(record.line.find('\r'), std::string::npos);
  EXPECT_EQ(record.line, R"({"message":"line one\nline two\r\n\ttabbed","site":"s"})");
}

TEST(LogRecord, KeepsUnicode) {
  const auto record =
      make_log_record("{\"name\":\"Caf\xc3\xa9 \xe2\x9c\x93 \\u00e9 \\ud83d\\udeaa\"}", "s");
  ASSERT_TRUE(record.ok());
  // Escapes and literal UTF-8 denote the same characters; output is UTF-8.
  EXPECT_EQ(record.line,
            "{\"name\":\"Caf\xc3\xa9 \xe2\x9c\x93 \xc3\xa9 \xf0\x9f\x9a\xaa\",\"site\":\"s\"}");
  // The line parses back to the same value.
  EXPECT_TRUE(opengate::parse_json(record.line).ok());
}

TEST(LogRecord, AddsNoEnvelopeTopicOrTimestamp) {
  const auto record = make_log_record(R"({"event":"x"})", "s");
  ASSERT_TRUE(record.ok());
  const auto parsed = opengate::parse_json(record.line);
  ASSERT_TRUE(parsed.ok());
  EXPECT_EQ(parsed.value.size(), 2u);  // the original member and `site`
}

TEST(LogRecord, RejectsWhatIsNotARecord) {
  EXPECT_EQ(make_log_record("online", "s").error, LogRecordError::NotJson);
  EXPECT_EQ(make_log_record("offline", "s").error, LogRecordError::NotJson);
  EXPECT_EQ(make_log_record("", "s").error, LogRecordError::NotJson);
  EXPECT_EQ(make_log_record(R"({"a":1)", "s").error, LogRecordError::NotJson);
  EXPECT_EQ(make_log_record("{\"a\":\"\xff\xfe\"}", "s").error, LogRecordError::NotJson);
  EXPECT_EQ(make_log_record(R"([{"a":1}])", "s").error, LogRecordError::NotObject);
  EXPECT_EQ(make_log_record("42", "s").error, LogRecordError::NotObject);
  EXPECT_EQ(make_log_record("\"online\"", "s").error, LogRecordError::NotObject);
  EXPECT_EQ(make_log_record("null", "s").error, LogRecordError::NotObject);
  EXPECT_EQ(make_log_record(R"({"a":1,"a":2})", "s").error, LogRecordError::DuplicateMember);
  EXPECT_EQ(make_log_record(R"({"site":"a","site":"b"})", "s").error,
            LogRecordError::DuplicateMember);
  EXPECT_EQ(make_log_record(R"({"x":{"k":1,"k":1}})", "s").error,
            LogRecordError::DuplicateMember);
  // A rejected payload leaves nothing to write.
  EXPECT_TRUE(make_log_record("online", "s").line.empty());
}

TEST(LogRecord, BoundsSizeAndDepth) {
  const std::string padding(4070, 'x');
  const std::string fits = R"({"p":")" + padding + R"("})";
  EXPECT_LE(fits.size(), 4096u);
  EXPECT_TRUE(make_log_record(fits, "s").ok());
  const std::string too_big = R"({"p":")" + std::string(4100, 'x') + R"("})";
  EXPECT_EQ(make_log_record(too_big, "s").error, LogRecordError::TooLarge);

  std::string deep = R"({"a":)";
  for (int i = 0; i < 100; ++i) {
    deep += "[";
  }
  deep += std::string(100, ']') + "}";
  EXPECT_EQ(make_log_record(deep, "s").error, LogRecordError::TooDeep);
}

}  // namespace

// Strict JSON parsing: the rule that the library alone does not enforce
// (duplicate member names), limits, and every message fixture.
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include <gtest/gtest.h>

#include "opengate/json.h"

namespace {

using opengate::JsonError;
using opengate::parse_json;

std::string read_file(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  std::ostringstream out;
  out << in.rdbuf();
  return out.str();
}

TEST(Json, ParsesObjectsAndKeepsMemberOrder) {
  const auto result = parse_json(R"({"b":1,"a":{"z":true,"y":null},"c":[1,2,3]})");
  ASSERT_TRUE(result.ok());
  EXPECT_EQ(opengate::to_compact_json(result.value),
            R"({"b":1,"a":{"z":true,"y":null},"c":[1,2,3]})");
}

TEST(Json, RejectsDuplicateMemberNames) {
  EXPECT_EQ(parse_json(R"({"a":1,"a":2})").error, JsonError::DuplicateMember);
  EXPECT_EQ(parse_json(R"({"a":1,"b":2,"a":1})").error, JsonError::DuplicateMember);
  // Nested objects and objects inside arrays are checked too.
  EXPECT_EQ(parse_json(R"({"x":{"a":1,"a":2}})").error, JsonError::DuplicateMember);
  EXPECT_EQ(parse_json(R"([{"a":1},{"b":1,"b":2}])").error, JsonError::DuplicateMember);
  // An escaped spelling of the same name is the same name.
  EXPECT_EQ(parse_json(R"({"a":1,"\u0061":2})").error, JsonError::DuplicateMember);
}

TEST(Json, SameNameInDifferentObjectsIsFine) {
  EXPECT_TRUE(parse_json(R"({"a":{"a":1},"b":{"a":2}})").ok());
  EXPECT_TRUE(parse_json(R"([{"a":1},{"a":2}])").ok());
  EXPECT_TRUE(parse_json(R"({"a":1,"A":2})").ok());  // names are case-sensitive
}

TEST(Json, RejectsWhatIsNotOneJsonValue) {
  for (const char* text : {"", " ", "{", R"({"a":1)", R"({"a":1} x)", R"({"a":1}{"b":2})",
                           "{'a':1}", R"({"a":1,})", "[1,2,]", R"({"a":01})", "online",
                           R"({"a":1} // comment)", "NaN", R"({"a":1e999})"}) {
    EXPECT_EQ(parse_json(text).error, JsonError::Syntax) << text;
  }
}

TEST(Json, RejectsInvalidUtf8) {
  EXPECT_EQ(parse_json("{\"a\":\"\xff\"}").error, JsonError::Syntax);
  EXPECT_EQ(parse_json("{\"a\":\"\xc0\xaf\"}").error, JsonError::Syntax);      // overlong
  EXPECT_EQ(parse_json("{\"a\":\"\xed\xa0\x80\"}").error, JsonError::Syntax);  // surrogate
  EXPECT_EQ(parse_json("{\"a\":\"line\nbreak\"}").error, JsonError::Syntax);   // raw control
  EXPECT_TRUE(parse_json("{\"a\":\"caf\xc3\xa9 \xf0\x9f\x9a\xaa\"}").ok());
}

TEST(Json, EnforcesSizeAndDepthLimits) {
  opengate::JsonLimits limits;
  limits.max_bytes = 10;
  EXPECT_TRUE(parse_json(R"({"a":123})", limits).ok());              // 9 bytes
  EXPECT_TRUE(parse_json(R"({"a":1234})", limits).ok());             // 10 bytes
  EXPECT_EQ(parse_json(R"({"a":12345})", limits).error, JsonError::TooLarge);

  limits = opengate::JsonLimits{};
  limits.max_depth = 3;
  EXPECT_TRUE(parse_json(R"({"a":[{"b":1}]})", limits).ok());
  EXPECT_EQ(parse_json(R"({"a":[{"b":[1]}]})", limits).error, JsonError::TooDeep);
  // Deep nesting neither crashes nor slips through the default limit.
  const std::string deep = std::string(2000, '[') + std::string(2000, ']');
  EXPECT_EQ(parse_json(deep).error, JsonError::TooDeep);
}

TEST(Json, CheckedAccessors) {
  const auto result = parse_json(
      R"({"s":"text","t":true,"i":-5,"u":42,"f":1.0,"e":1e3,"n":null,
          "max":9007199254740991,"over":9007199254740992,"big":18446744073709551615})");
  ASSERT_TRUE(result.ok());
  const opengate::Json& doc = result.value;
  const auto member = [&](const char* name) -> const opengate::Json& {
    const opengate::Json* value = opengate::json_member(doc, name);
    EXPECT_NE(value, nullptr) << name;
    return *value;
  };

  EXPECT_EQ(opengate::json_member(doc, "missing"), nullptr);
  EXPECT_EQ(opengate::json_member(member("s"), "x"), nullptr);  // not an object

  EXPECT_EQ(opengate::json_string(member("s")), "text");
  EXPECT_FALSE(opengate::json_string(member("u")));
  EXPECT_EQ(opengate::json_bool(member("t")), true);
  EXPECT_FALSE(opengate::json_bool(member("u")));

  EXPECT_EQ(opengate::json_int(member("i")), -5);
  EXPECT_EQ(opengate::json_int(member("u")), 42);
  EXPECT_FALSE(opengate::json_int(member("f")));  // 1.0 is not an integer
  EXPECT_FALSE(opengate::json_int(member("e")));
  EXPECT_FALSE(opengate::json_int(member("s")));
  EXPECT_FALSE(opengate::json_int(member("n")));
  EXPECT_FALSE(opengate::json_int(member("big")));  // does not fit in 64 signed bits

  EXPECT_EQ(opengate::json_safe_uint(member("u")), 42u);
  EXPECT_EQ(opengate::json_safe_uint(member("max")), opengate::kJsonMaxSafeInteger);
  EXPECT_FALSE(opengate::json_safe_uint(member("over")));
  EXPECT_FALSE(opengate::json_safe_uint(member("i")));
  EXPECT_FALSE(opengate::json_safe_uint(member("f")));
}

TEST(Json, CompactOutputEscapesControlCharactersAndKeepsUnicode) {
  opengate::Json value = opengate::Json::object();
  value["text"] = std::string("a\nb\t\"q\" caf\xc3\xa9");
  EXPECT_EQ(opengate::to_compact_json(value), "{\"text\":\"a\\nb\\t\\\"q\\\" caf\xc3\xa9\"}");
  // Invalid UTF-8 built by the program is replaced, never thrown on.
  value["text"] = std::string("bad\xff");
  EXPECT_EQ(opengate::to_compact_json(value), "{\"text\":\"bad\xef\xbf\xbd\"}");
}

// Every message fixture goes through the strict parser: all well-formed
// examples parse, and the examples that are malformed as JSON fail for the
// stated reason.
TEST(Json, MessageFixtures) {
  const std::filesystem::path messages = std::filesystem::path(OPENGATE_FIXTURE_DIR) / "messages";
  int well_formed = 0;
  int duplicates = 0;
  int not_json = 0;
  for (const auto& entry : std::filesystem::recursive_directory_iterator(messages)) {
    if (!entry.is_regular_file() || entry.path().extension() != ".json") {
      continue;
    }
    const std::string kind = entry.path().parent_path().filename().string();
    const std::string name = entry.path().filename().string();
    const auto result = parse_json(read_file(entry.path()));
    if (kind == "well-formed") {
      EXPECT_TRUE(result.ok()) << entry.path();
      EXPECT_TRUE(result.value.is_object()) << entry.path();
      ++well_formed;
    } else if (name == "duplicate-member.json") {
      EXPECT_EQ(result.error, JsonError::DuplicateMember) << entry.path();
      ++duplicates;
    } else if (name == "not-json-truncated.json" || name == "empty-payload.json") {
      EXPECT_EQ(result.error, JsonError::Syntax) << entry.path();
      ++not_json;
    }
  }
  EXPECT_GE(well_formed, 30);
  EXPECT_EQ(duplicates, 6);  // one per message type
  EXPECT_EQ(not_json, 12);
}

}  // namespace

// Strict JSON for wire messages, configuration files and log records.
//
// The JSON library is nlohmann/json (MIT), pinned in
// libraries/opengate-core/CMakeLists.txt and projects/platformio-common.ini.
// The library by itself keeps the last of two members with the same name;
// parse_json() watches the parser's events and rejects such a document, as
// REQ-NODE-CONFIGURATION §6.1 requires. Always parse through parse_json().
//
// Nothing here throws. Read values with the checked helpers below: with
// exceptions disabled (ESP32) a wrong-type access through the library's own
// accessors would abort.
#ifndef OPENGATE_JSON_H
#define OPENGATE_JSON_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include <nlohmann/json.hpp>

namespace opengate {

// Object members keep the order in which they were parsed or added.
using Json = nlohmann::ordered_json;

// Largest integer every JSON implementation represents exactly (2^53 - 1);
// the upper bound of wire timestamps.
inline constexpr std::uint64_t kJsonMaxSafeInteger = 9007199254740991ULL;

enum class JsonError {
  None,
  TooLarge,         // more bytes than the limit; nothing was parsed
  Syntax,           // not one complete JSON value, or invalid UTF-8
  DuplicateMember,  // an object has two members with the same name
  TooDeep,          // arrays/objects nested deeper than the limit
};

const char* json_error_name(JsonError error);

struct JsonLimits {
  // The broker's maximum packet size bounds every MQTT payload.
  std::size_t max_bytes = 4096;
  std::size_t max_depth = 16;
};

struct JsonParseResult {
  Json value;  // null unless ok()
  JsonError error = JsonError::None;
  bool ok() const { return error == JsonError::None; }
};

// Parses exactly one JSON value (RFC 8259, UTF-8, no comments or trailing
// text) within the limits.
JsonParseResult parse_json(std::string_view text, const JsonLimits& limits = JsonLimits{});

// Compact serialization: no insignificant whitespace, non-ASCII characters
// written as UTF-8. Never throws; invalid UTF-8 in a string built by the
// program is replaced by U+FFFD.
std::string to_compact_json(const Json& value);

// The member `name` of `object`, or nullptr when `object` is not an object or
// has no such member.
const Json* json_member(const Json& object, std::string_view name);

// The value as a string / boolean, or nullopt for any other type.
std::optional<std::string> json_string(const Json& value);
std::optional<bool> json_bool(const Json& value);

// The value as an integer. Numbers written with a fraction or exponent are not
// integers, even when their value is whole (1.0, 1e3).
std::optional<std::int64_t> json_int(const Json& value);

// A nonnegative integer no larger than kJsonMaxSafeInteger.
std::optional<std::uint64_t> json_safe_uint(const Json& value);

}  // namespace opengate

#endif  // OPENGATE_JSON_H

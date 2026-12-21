#include "opengate/json.h"

#include <limits>
#include <vector>

namespace opengate {

const char* json_error_name(JsonError error) {
  switch (error) {
    case JsonError::None:
      return "none";
    case JsonError::TooLarge:
      return "too_large";
    case JsonError::Syntax:
      return "syntax";
    case JsonError::DuplicateMember:
      return "duplicate_member";
    case JsonError::TooDeep:
      return "too_deep";
  }
  return "unknown";
}

JsonParseResult parse_json(std::string_view text, const JsonLimits& limits) {
  JsonParseResult result;
  if (text.size() > limits.max_bytes) {
    result.error = JsonError::TooLarge;
    return result;
  }

  // One list of member names per object that is currently open.
  std::vector<std::vector<std::string>> open_objects;
  std::size_t depth = 0;
  bool duplicate = false;
  bool too_deep = false;

  const Json::parser_callback_t on_event = [&](int, Json::parse_event_t event, Json& parsed) {
    switch (event) {
      case Json::parse_event_t::object_start:
        open_objects.emplace_back();
        too_deep = too_deep || (++depth > limits.max_depth);
        break;
      case Json::parse_event_t::array_start:
        too_deep = too_deep || (++depth > limits.max_depth);
        break;
      case Json::parse_event_t::object_end:
        if (!open_objects.empty()) {
          open_objects.pop_back();
        }
        depth -= (depth > 0) ? 1 : 0;
        break;
      case Json::parse_event_t::array_end:
        depth -= (depth > 0) ? 1 : 0;
        break;
      case Json::parse_event_t::key:
        if (!open_objects.empty() && parsed.is_string()) {
          const std::string& name = parsed.get_ref<const std::string&>();
          for (const std::string& seen : open_objects.back()) {
            duplicate = duplicate || (seen == name);
          }
          open_objects.back().push_back(name);
        }
        break;
      case Json::parse_event_t::value:
        break;
    }
    return true;
  };

  Json value = Json::parse(text.begin(), text.end(), on_event, /*allow_exceptions=*/false);
  if (value.is_discarded()) {
    result.error = JsonError::Syntax;
  } else if (too_deep) {
    result.error = JsonError::TooDeep;
  } else if (duplicate) {
    result.error = JsonError::DuplicateMember;
  } else {
    result.value = std::move(value);
  }
  return result;
}

std::string to_compact_json(const Json& value) {
  return value.dump(-1, ' ', /*ensure_ascii=*/false, Json::error_handler_t::replace);
}

const Json* json_member(const Json& object, std::string_view name) {
  if (!object.is_object()) {
    return nullptr;
  }
  for (auto it = object.begin(); it != object.end(); ++it) {
    if (it.key() == name) {
      return &it.value();
    }
  }
  return nullptr;
}

std::optional<std::string> json_string(const Json& value) {
  if (!value.is_string()) {
    return std::nullopt;
  }
  return value.get_ref<const std::string&>();
}

std::optional<bool> json_bool(const Json& value) {
  if (!value.is_boolean()) {
    return std::nullopt;
  }
  return value.get<bool>();
}

std::optional<std::int64_t> json_int(const Json& value) {
  if (value.is_number_unsigned()) {
    const std::uint64_t number = value.get<std::uint64_t>();
    if (number > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
      return std::nullopt;
    }
    return static_cast<std::int64_t>(number);
  }
  if (value.is_number_integer()) {
    return value.get<std::int64_t>();
  }
  return std::nullopt;
}

std::optional<std::uint64_t> json_safe_uint(const Json& value) {
  if (!value.is_number_unsigned()) {
    return std::nullopt;  // negative integers are stored as signed
  }
  const std::uint64_t number = value.get<std::uint64_t>();
  if (number > kJsonMaxSafeInteger) {
    return std::nullopt;
  }
  return number;
}

}  // namespace opengate
